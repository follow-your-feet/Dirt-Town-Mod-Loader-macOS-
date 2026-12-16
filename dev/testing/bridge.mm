// Opt-in, local test driver. All game reads happen inside the site's own step.
// IPC only passes values. Never give a client a pointer or run a developer command.
#import <AppKit/AppKit.h>
#include "macloader.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <cmath>
#include <string>
#include <unordered_map>

static int channel = -1;
static std::string replyDirectory;
static bool controls;
static uintptr_t lastSite;
static uint64_t ticks, frames;
static uint32_t nextID;
static std::unordered_map<uintptr_t, uint32_t> machines;
static void pollRequest(uintptr_t site, double now);
static double lastTick;

static NSDictionary *error(NSString *why) { return @{@"error": why}; }
static bool number(id n, double lo, double hi) {
    return [n isKindOfClass:NSNumber.class] && CFGetTypeID((__bridge CFTypeRef)n) != CFBooleanGetTypeID()
        && [n doubleValue] >= lo && [n doubleValue] <= hi;
}
static bool integer(id n, int lo, int hi) {
    return number(n, lo, hi) && [n doubleValue] == [n intValue];
}

static bool openChannel(const char *dir) {
    struct stat st;
    if (!dir || *dir != '/' || lstat(dir, &st) || !S_ISDIR(st.st_mode) ||
        st.st_uid != geteuid() || (st.st_mode & 077)) return false;
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    if (snprintf(addr.sun_path, sizeof addr.sun_path, "%s/game", dir) >= (int)sizeof addr.sun_path) return false;
    channel = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (channel < 0) return false;
    int size = 65536;
    if (setsockopt(channel, SOL_SOCKET, SO_SNDBUF, &size, sizeof size) ||
        bind(channel, (sockaddr *)&addr, sizeof addr)) {
        close(channel);
        channel = -1;
        return false;
    }
    replyDirectory = std::string(dir) + "/";
    return true;
}

// Only the game's own event queue receives these events. No global input or pointer warps.
struct Key { const char *name; unsigned short code; unichar ch; };
static const Key keys[] = {
    {"forward",13,'w'}, {"reverse",1,'s'}, {"left",0,'a'}, {"right",2,'d'},
    {"lift",125,NSDownArrowFunctionKey}, {"lower",126,NSUpArrowFunctionKey},
    {"tilt_left",123,NSLeftArrowFunctionKey}, {"tilt_right",124,NSRightArrowFunctionKey},
    {"reset",15,'r'}, {"float",45,'n'}, {"interact",3,'f'}, {"back",53,27},
    {"camera",8,'c'}, {"behind",9,'v'}, {"dump",100,NSF8FunctionKey},
    {"horn",46,'m'}, {"stow",15,'r'}, {"align",4,'h'}, {"follow",35,'p'},
    {"swing_left",0,'a'}, {"swing_right",2,'d'}, {"hold_grade",44,'/'},
    {"reach",14,'e'}, {"retract",12,'q'}, {"pitch_forward",6,'z'}, {"pitch_back",7,'x'},
    {"range_1",18,'1'}, {"range_2",19,'2'}, {"range_3",20,'3'}, {"range_4",21,'4'}, {"range_5",23,'5'},
};
static const Key *held;
static const Key *secondary;
static uintptr_t driver;
static NSInteger heldWindow;
static uint64_t releaseAt;
static double expires;
static void keyEvent(const Key *key, bool down) {
    NSString *s = [NSString stringWithCharacters:&key->ch length:1];
    NSEvent *e = [NSEvent keyEventWithType:down ? NSEventTypeKeyDown : NSEventTypeKeyUp
        location:NSZeroPoint modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime
        windowNumber:heldWindow context:nil characters:s charactersIgnoringModifiers:s
        isARepeat:NO keyCode:key->code];
    [NSApp postEvent:e atStart:NO];
}
static void releaseKey() {
    if (secondary) keyEvent(secondary, false);
    secondary = nullptr;
    if (held) keyEvent(held, false);
    held = nullptr;
    driver = 0;
}

static bool focused() {
    return NSApp.active && NSApp.keyWindow && NSApp.keyWindow == NSApp.mainWindow;
}

// Insert after the platform backend has polled the physical pointer. Keep the entire
// hover / press / release sequence in ImGui, even when the user has another display.
static int clickPhase, downPhase;
static double clickDeadline;
static ImVec2 point;
static void beforeFrame(ImGuiContext *ctx, ImGuiContextHook *) {
    if (!clickPhase) return;
    if (!focused() || NSProcessInfo.processInfo.systemUptime >= clickDeadline) clickPhase = 1;
    else ctx->IO.AddMousePosEvent(point.x, point.y);
    if (clickPhase == downPhase) ctx->IO.AddMouseButtonEvent(0, true);
    if (clickPhase == 1) ctx->IO.AddMouseButtonEvent(0, false);
    clickPhase--;
}

static void frame() {
    if (!ImGui::GetCurrentContext()) return;
    if (!frames && controls) {
        ImGuiContextHook h;
        h.Type = ImGuiContextHookType_NewFramePre;
        h.Callback = beforeFrame;
        ImGui::AddContextHook(ImGui::GetCurrentContext(), &h);
    }
    ++frames;
    double now = NSProcessInfo.processInfo.systemUptime;
    if (held && (!focused() || NSApp.keyWindow.windowNumber != heldWindow ||
                 now >= expires || now - lastTick > 0.2)) releaseKey();
    // The pause menu keeps drawing but no site step runs. Never dereference a
    // previous step's site from here, e.g. after Leave Site.
    if (now - lastTick > 0.2) pollRequest(0, now);
}

static NSDictionary *state(uintptr_t site) {
    NSMutableArray *list = [NSMutableArray array];
    size_t count;
    uintptr_t *all = ml_machines(site, &count);
    uintptr_t player = ml_controlled(site);
    NSNumber *current = @0;
    std::unordered_map<uintptr_t, uint32_t> live;
    for (size_t i = 0; i < count; ++i) {
        uintptr_t m = all[i];
        if (!m) continue;
        auto old = machines.find(m);
        uint32_t ident = old == machines.end() ? ++nextID : old->second;
        live[m] = ident;
        if (m == player) current = @(ident);
        double p[3];
        ml_pose(m, p);
        float yaw = ml_yaw(m);
        if (!isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2]) || !isfinite(yaw)) continue;
        // Like autopilot, only accept inline text. Some entries have no name.
        // Do not follow a possible long-string pointer in an unnamed entry.
        const char *name = reinterpret_cast<const char *>(m + 8);
        size_t n = 0;
        while (!(name[23] & 0x80) && n < 22 && (isalnum((unsigned char)name[n]) || name[n] == '_')) ++n;
        NSString *label = n ? [[NSString alloc] initWithBytes:name length:n encoding:NSUTF8StringEncoding] : nil;
        [list addObject:@{@"id":@(ident), @"kind":label ?: @"?", @"walker":@(ml_is_walker(m)),
                          @"x":@(p[0]), @"y":@(p[1]), @"z":@(p[2]), @"yaw":@(yaw)}];
    }
    machines.swap(live);
    return @{@"machines":list, @"controlled":current};
}

static NSDictionary *dispatchRequest(NSDictionary *r, uintptr_t site) {
    id op = r[@"op"];
    if ([op isEqual:@"state"]) {
        NSMutableDictionary *out = site ? [state(site) mutableCopy] : [NSMutableDictionary dictionary];
        NSMutableArray *names = [NSMutableArray array];
        if (ImGui::GetCurrentContext()) for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows)
            if (w->Active && names.count < 32) [names addObject:@(w->Name) ?: @"?"];
        ImVec2 display = ImGui::GetCurrentContext() ? ImGui::GetIO().DisplaySize : ImVec2();
        [out addEntriesFromDictionary:@{@"tick":@(ticks), @"frame":@(frames), @"active":@(focused()),
          @"stepping":@(site != 0), @"clicking":@(clickPhase > 0),
          @"controls":@(controls), @"held":held ? @(held->name) : @"", @"windows":names,
          @"width":@(display.x), @"height":@(display.y), @"window":@(NSApp.mainWindow.windowNumber)}];
        return out;
    }
    if ([op isEqual:@"ground"]) {
        if (!site) return error(@"Simulation paused.");
        if (!number(r[@"x"],-10000,10000) || !number(r[@"z"],-10000,10000))
            return error(@"Expected finite ground coordinates.");
        float y = ml_ground(site, [r[@"x"] floatValue], [r[@"z"] floatValue]);
        return isfinite(y) ? @{@"y":@(y)} : error(@"Ground unavailable.");
    }
    if (!controls) return error(@"Start the test game with controls enabled.");
    if ([op isEqual:@"stop"]) {
        releaseKey();
        if (clickPhase) clickPhase = 1;
        return @{@"released":@YES};
    }
    if (!focused()) return error(@"Game window needs focus.");
    if (held || clickPhase) return error(@"An action is still running.");
    if ([op isEqual:@"click"] && frames && ImGui::GetCurrentContext()) {
        ImVec2 size = ImGui::GetIO().DisplaySize;
        if (!number(r[@"x"],0,size.x-1) || !number(r[@"y"],0,size.y-1))
            return error(@"Point outside the game.");
        point = ImVec2([r[@"x"] floatValue], [r[@"y"] floatValue]);
        if (!integer(r[@"hold_frames"] ?: @2,1,90)) return error(@"Use 1 to 90 frames.");
        downPhase = [r[@"hold_frames"] ?: @2 intValue] + 1;
        clickPhase = downPhase + 2;
        clickDeadline = NSProcessInfo.processInfo.systemUptime + 3;
        return @{@"start_frame":@(frames)};
    }
    if (!site && !([op isEqual:@"press"] && [r[@"action"] isEqual:@"back"]))
        return error(@"Simulation paused.");
    if ([op isEqual:@"place"]) {
        if (!integer(r[@"machine"],1,INT_MAX) || !number(r[@"x"],-10000,10000) ||
            !number(r[@"z"],-10000,10000) || !number(r[@"yaw"],-M_PI,M_PI))
            return error(@"Invalid machine or placement.");
        size_t count;
        uintptr_t *all = ml_machines(site, &count);
        for (size_t i = 0; i < count; ++i) {
            uintptr_t m = all[i];
            auto entry = machines.find(m);
            if (!m || entry == machines.end() || entry->second != [r[@"machine"] unsignedIntValue]) continue;
            if (ml_is_walker(m) || m == ml_controlled(site)) break;
            if (!ml_place(site,m,[r[@"x"] floatValue],[r[@"z"] floatValue],[r[@"yaw"] floatValue]))
                return @{@"placed":r[@"machine"], @"tick":@(ticks)};
        }
        return error(@"Placement unavailable. Refresh machine IDs and choose an empty vehicle.");
    }
    if ([op isEqual:@"press"]) {
        if (!integer(r[@"ticks"],1,180)) return error(@"Use 1 to 180 ticks.");
        for (const auto &k : keys) if ([r[@"action"] isEqual:@(k.name)]) {
            if (r[@"also"]) {
                if (!site) return error(@"Simulation paused.");
                for (const auto &other : keys)
                    if (other.code != k.code && [r[@"also"] isEqual:@(other.name)]) secondary = &other;
                if (!secondary) return error(@"Choose a different second action.");
            }
            driver = site ? ml_controlled(site) : 0;
            heldWindow = NSApp.keyWindow.windowNumber;
            held = &k;
            releaseAt = ticks + [r[@"ticks"] intValue];
            expires = NSProcessInfo.processInfo.systemUptime + 4;
            keyEvent(held, true);
            if (secondary) keyEvent(secondary, true);
            return @{@"start":@(ticks), @"release":@(releaseAt)};
        }
    }
    return error(@"Unknown test action.");
}

static void step(uintptr_t site) {
    @autoreleasepool {
        ++ticks;
        double now = NSProcessInfo.processInfo.systemUptime;
        if (site != lastSite) {
            releaseKey();
            machines.clear();
            if (clickPhase) clickPhase = 1;
            lastSite = site;
        }
        if (held && (ticks >= releaseAt || now >= expires || now - lastTick > 0.2 ||
                     driver != ml_controlled(site) || !focused())) releaseKey();
        lastTick = now;
        pollRequest(site, now);
    }
}

static void pollRequest(uintptr_t site, double now) {
    @autoreleasepool {
        char bytes[1025];
        sockaddr_un peer = {};
        socklen_t len = sizeof peer;
        ssize_t n = recvfrom(channel, bytes, sizeof bytes, MSG_DONTWAIT, (sockaddr *)&peer, &len);
        if (n <= 0 || n >= (ssize_t)sizeof bytes || peer.sun_family != AF_UNIX) return;
        if (len > sizeof peer) return;
        std::string path(peer.sun_path, strnlen(peer.sun_path, sizeof peer.sun_path));
        if (path.compare(0, replyDirectory.size(), replyDirectory) != 0 ||
            path.size() != replyDirectory.size() + 10 ||
            path.find_first_not_of("0123456789abcdef", replyDirectory.size()) != std::string::npos) return;
        id r = [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:bytes length:n] options:0 error:nil];
        NSDictionary *result;
        if (![r isKindOfClass:NSDictionary.class] || !number(r[@"deadline"], now, now + 3))
            result = error(@"Invalid or expired request.");
        else result = dispatchRequest(r, site);
        NSData *json = [NSJSONSerialization dataWithJSONObject:result options:0 error:nil];
        if (json.length > 60000)
            json = [NSJSONSerialization dataWithJSONObject:error(@"Response too large.") options:0 error:nil];
        if (sendto(channel, json.bytes, json.length, MSG_DONTWAIT, (sockaddr *)&peer, len) < 0 &&
            errno != ENOENT) ml_log("testing: reply failed: %s", strerror(errno));
    }
}

ML_MOD_SWITCHED(int on) {
    if (!on) { releaseKey(); machines.clear(); if (clickPhase) clickPhase = 1; }
}
ML_MOD_START(const char *) {
    if (!openChannel(getenv("DT_TEST_DIR"))) { ml_log("testing: no private socket directory"); return; }
    controls = [@(getenv("DT_TEST_CONTROLS") ?: "") isEqual:@"1"];
    [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationWillResignActiveNotification
        object:nil queue:nil usingBlock:^(NSNotification *) {
            releaseKey();
            if (clickPhase) clickPhase = 1;
        }];
    ml_on_frame(frame);
    ml_on_site_step(step);
    ml_log("testing: ready, controls %s", controls ? "on" : "off");
}
