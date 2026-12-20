// Splitscreen: two players on one Mac, each with a controller, the screen split down the middle.
//
// Dirt Town has online co-op over Steam. This mod runs a second copy of the game beside the first and joins it to
// the first one's game over the Mac itself: the first copy (player 1) hosts, its window takes the left half of the
// screen; the second (player 2, started by this mod with "+connect") takes the right half. Each copy reads one
// controller: player 1 the first gamepad (by its USB/Bluetooth location), player 2 the second.
//
// How, all through the game's imports (ml_rebind):
// - Steam: the host's P2P listen socket becomes an IP one on 127.0.0.1, the guest's P2P connect an IP connect to
//   it. The guest gets its own Steam id (so its own data folder, sharing the host's mods) and name.
// - Controllers: the IOKit HID calls SDL enumerates devices with drop the other player's gamepad. The GameController
//   framework path is off (SDL_JOYSTICK_MFI=0), so every gamepad comes through IOKit.
// - Both copies read their controller in the background (SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS).
// The split starts from the mod's own "2 players" entry on a site's card (beside "host"), shown when two gamepads
// were connected at the game's start; "host" stays the game's own online hosting. Quitting player 1 ends player 2.
#include "macloader.h"
#include <IOKit/hid/IOHIDManager.h>
#include <crt_externs.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PORT 27531
#define STEAM_BASE 76561197960265728ULL
#define GUEST_ACCOUNT 4000000000ULL   // the guest's Steam account number: its data folder's name

static int g_player;          // 0: player 1 (the host), 1: player 2
static uint64_t g_host_id;    // player 1's Steam id
static pid_t g_guest;         // player 2's process, in player 1
static int g_place;           // the window still to be put on its half
static int g_on = 1;          // switched on in MAC MODS

// ---- controllers

static IOHIDManagerRef g_pads;   // our own view of the gamepads, to rank them

static int g_armed;   // player 1 picked "2 players": the next listen socket is the split's
static int g_split;   // two physical gamepads (or DT_SPLIT_ALWAYS): this copy plays with one of them

static int is_pad(IOHIDDeviceRef d) {
    CFStringRef t = IOHIDDeviceGetProperty(d, CFSTR(kIOHIDTransportKey));
    if (t && CFStringCompare(t, CFSTR("Virtual"), 0) == kCFCompareEqualTo) return 0;   // Steam Input's copies
    CFNumberRef p = IOHIDDeviceGetProperty(d, CFSTR(kIOHIDPrimaryUsagePageKey));
    CFNumberRef u = IOHIDDeviceGetProperty(d, CFSTR(kIOHIDPrimaryUsageKey));
    int page = 0, usage = 0;
    if (p) CFNumberGetValue(p, kCFNumberIntType, &page);
    if (u) CFNumberGetValue(u, kCFNumberIntType, &usage);
    return page == kHIDPage_GenericDesktop &&
           (usage == kHIDUsage_GD_Joystick || usage == kHIDUsage_GD_GamePad || usage == kHIDUsage_GD_MultiAxisController);
}

static long location(IOHIDDeviceRef d) {
    CFNumberRef n = IOHIDDeviceGetProperty(d, CFSTR(kIOHIDLocationIDKey));
    long v = 0;
    if (n) CFNumberGetValue(n, kCFNumberLongType, &v);
    return v;
}

// gamepads connected; *rank: d's place among them by location (-1 when d is none of them)
static int pads(IOHIDDeviceRef d, int *rank) {
    if (!g_pads) {
        g_pads = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
        IOHIDManagerSetDeviceMatching(g_pads, NULL);
        IOHIDManagerOpen(g_pads, kIOHIDOptionsTypeNone);
    }
    CFSetRef all = IOHIDManagerCopyDevices(g_pads);
    CFIndex n = all ? CFSetGetCount(all) : 0;
    IOHIDDeviceRef *ds = calloc((size_t)n + 1, sizeof *ds);
    if (all) CFSetGetValues(all, (const void **)ds);
    int count = 0, before = 0, found = 0;
    long mine = d ? location(d) : 0;
    for (CFIndex i = 0; i < n; i++) {
        if (!is_pad(ds[i])) continue;
        count++;
        if (d && location(ds[i]) < mine) before++;
        if (d && location(ds[i]) == mine) found = 1;
    }
    free(ds);
    if (all) CFRelease(all);
    if (rank) *rank = found ? before : -1;
    return count;
}

// a device SDL may have: anything but a gamepad of the other player
static int mine(IOHIDDeviceRef d) {
    if (!g_on || !g_split || !is_pad(d)) return 1;
    int rank;
    pads(d, &rank);
    return rank == g_player;
}

static CFSetRef (*real_copy)(IOHIDManagerRef);
static CFSetRef my_copy(IOHIDManagerRef m) {
    CFSetRef all = real_copy(m);
    if (!all) return all;
    CFMutableSetRef keep = CFSetCreateMutableCopy(kCFAllocatorDefault, 0, all);
    CFIndex n = CFSetGetCount(all);
    IOHIDDeviceRef *ds = calloc((size_t)n + 1, sizeof *ds);
    CFSetGetValues(all, (const void **)ds);
    for (CFIndex i = 0; i < n; i++)
        if (is_pad(ds[i]) && g_split) {
            CFStringRef name = IOHIDDeviceGetProperty(ds[i], CFSTR(kIOHIDProductKey));
            char buf[128] = "?";
            if (name) CFStringGetCString(name, buf, sizeof buf, kCFStringEncodingUTF8);
            ml_log("splitscreen: player %d %s %s", g_player + 1, mine(ds[i]) ? "takes" : "leaves", buf);
            if (!mine(ds[i])) CFSetRemoveValue(keep, ds[i]);
        }
    free(ds);
    CFRelease(all);
    return keep;
}

static struct { IOHIDManagerRef m; IOHIDDeviceCallback fn; void *ctx; } g_cb[8];
static void (*real_register)(IOHIDManagerRef, IOHIDDeviceCallback, void *);
static void matched(void *ctx, IOReturn r, void *sender, IOHIDDeviceRef d) {
    int i = (int)(intptr_t)ctx;
    if (mine(d)) g_cb[i].fn(g_cb[i].ctx, r, sender, d);
    else ml_log("splitscreen: player %d leaves a gamepad to the other player", g_player + 1);
}
static void my_register(IOHIDManagerRef m, IOHIDDeviceCallback fn, void *ctx) {
    for (int i = 0; i < 8; i++)
        if (!g_cb[i].fn || g_cb[i].m == m) {
            g_cb[i].m = m; g_cb[i].fn = fn; g_cb[i].ctx = ctx;
            real_register(m, fn ? matched : NULL, (void *)(intptr_t)i);
            return;
        }
    real_register(m, fn, ctx);
}

// ---- Steam

// Steam Input wraps a controller into a virtual one that every copy of the game sees, and its init tells SDL (by
// environment) to skip the real one. With two players each copy reads its own real controller instead.
static int (*real_init)(const char *, void *);
static int my_init(const char *versions, void *err) {
    int r = real_init(versions, err);
    if (g_split) {
        setenv("SDL_GAMECONTROLLER_IGNORE_DEVICES", "", 1);
        setenv("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD", "0", 1);
    }
    return r;
}

static void *ml_steam(const char *name) { return dlsym(RTLD_DEFAULT, name); }

typedef uint32_t (*listen_ip_t)(void *, const void *addr, int n, const void *opts);
typedef uint32_t (*connect_ip_t)(void *, const void *addr, int n, const void *opts);
typedef void (*set_ipv4_t)(void *addr, uint32_t ip, uint16_t port);

// Both copies run on one Steam account and one Mac: no Steam certificate is needed (or given) on 127.0.0.1.
static void loopback(uint8_t addr[32]) {
    void *utils = ((void *(*)(void))ml_steam("SteamAPI_SteamNetworkingUtils_SteamAPI_v004"))();
    ((int (*)(void *, int, int32_t))ml_steam("SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueInt32"))(
        utils, 23 /* k_ESteamNetworkingConfig_IP_AllowWithoutAuth */, 2);
    memset(addr, 0, 32);
    ((set_ipv4_t)ml_steam("SteamAPI_SteamNetworkingIPAddr_SetIPv4"))(addr, 0x7f000001, PORT);
}

static uint64_t (*real_steam_id)(void *);
static uint64_t my_steam_id(void *self) {
    uint64_t id = real_steam_id(self);
    if (g_player == 0) { g_host_id = id; return id; }
    return STEAM_BASE + GUEST_ACCOUNT;
}

static const char *(*real_name)(void *);
static const char *my_name(void *self) {
    static char name[128];
    snprintf(name, sizeof name, "%s (2)", real_name(self));
    return name;
}

static void prepare_guest_home(void);
static void start_guest(void);
static void keep_window(void);
static void zoom_out_further(void);

static uint32_t (*real_listen)(void *, int, int, const void *);
static uint32_t my_listen(void *self, int vport, int n, const void *opts) {
    if (!g_on || g_guest || !g_armed) return real_listen(self, vport, n, opts);
    g_armed = 0;
    zoom_out_further();
    uint8_t addr[32];
    loopback(addr);
    uint32_t h = ((listen_ip_t)ml_steam("SteamAPI_ISteamNetworkingSockets_CreateListenSocketIP"))(self, addr, n, opts);
    ml_log("splitscreen: player 1 listens on 127.0.0.1:%d (socket %u)", PORT, h);
    start_guest();
    return h;
}

static uint32_t (*real_connect)(void *, const void *, int, int, const void *);
static uint32_t my_connect(void *self, const void *identity, int vport, int n, const void *opts) {
    (void)identity; (void)vport;
    uint8_t addr[32];
    loopback(addr);
    uint32_t h = ((connect_ip_t)ml_steam("SteamAPI_ISteamNetworkingSockets_ConnectByIPAddress"))(self, addr, n, opts);
    ml_log("splitscreen: player 2 connects to 127.0.0.1:%d (connection %u)", PORT, h);
    return h;
}

// ---- player 2's process

static const char *home_root(void) {
    static char root[1024];
    snprintf(root, sizeof root, "%s/Library/Application Support/Dirt Town", getenv("HOME"));
    return root;
}

static void copy_file(const char *from, const char *to, int windowed) {
    FILE *f = fopen(from, "rb"), *t = f ? fopen(to, "wb") : NULL;
    char line[1024];
    while (t && fgets(line, sizeof line, f))
        fputs(windowed && !strncmp(line, "fullscreen", 10) ? "fullscreen = false\n" : line, t);
    if (f) fclose(f);
    if (t) fclose(t);
}

// player 2's data folder: its own settings and bindings (copied from player 1's the first time), player 1's mods
static void prepare_guest_home(void) {
    char host[1024], guest[1024], p[1200], q[1200];
    snprintf(host, sizeof host, "%s/%llu", home_root(), (unsigned long long)(uint32_t)g_host_id);
    snprintf(guest, sizeof guest, "%s/%llu", home_root(), GUEST_ACCOUNT);
    mkdir(guest, 0755);
    snprintf(p, sizeof p, "%s/player", guest);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/mods", guest);
    snprintf(q, sizeof q, "../%llu/mods", (unsigned long long)(uint32_t)g_host_id);
    struct stat st;
    if (lstat(p, &st)) symlink(q, p);
    snprintf(p, sizeof p, "%s/player/bindings.toml", guest);
    snprintf(q, sizeof q, "%s/player/bindings.toml", host);
    if (access(p, F_OK)) copy_file(q, p, 0);
    snprintf(p, sizeof p, "%s/settings.machine.toml", guest);
    snprintf(q, sizeof q, "%s/settings.machine.toml", access(p, F_OK) ? host : guest);
    char tmp[1300];
    snprintf(tmp, sizeof tmp, "%s.split", p);
    copy_file(q, tmp, 1);
    rename(tmp, p);
}

static void start_guest(void) {
    keep_window();
    prepare_guest_home();
    char exe[1024], id[32];
    uint32_t n = sizeof exe;
    _NSGetExecutablePath(exe, &n);
    snprintf(id, sizeof id, "%llu", (unsigned long long)g_host_id);
    char *argv[] = {exe, "+connect", id, NULL};
    char **env = *_NSGetEnviron();
    int k = 0;
    while (env[k]) k++;
    char **genv = calloc((size_t)k + 3, sizeof *genv);
    memcpy(genv, env, (size_t)k * sizeof *genv);
    genv[k] = "DT_SPLIT_ROLE=guest";
    genv[k + 1] = "ML_LOG=macloader.player2.log";
    int r = posix_spawn(&g_guest, exe, NULL, NULL, argv, genv);
    free(genv);
    if (r) { ml_log("splitscreen: player 2 did not start: %s", strerror(r)); g_guest = 0; return; }
    ml_log("splitscreen: player 2 started, pid %d, joining %s", g_guest, id);
    g_place = 1;
}

// player 1's window size and place as its settings had them before the split; the game saves the half window there
static char g_settings[1024], g_window[256];

static void keep_window(void) {
    snprintf(g_settings, sizeof g_settings, "%s/%llu/settings.machine.toml", home_root(), (unsigned long long)(uint32_t)g_host_id);
    FILE *f = fopen(g_settings, "r");
    char line[512];
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, "width ", 6) || !strncmp(line, "height ", 7) || !strncmp(line, "x ", 2) || !strncmp(line, "y ", 2))
            strlcat(g_window, line, sizeof g_window);
    if (f) fclose(f);
}

static void restore_window(void) {
    if (!*g_window) return;
    FILE *f = fopen(g_settings, "r");
    char out[16384] = "", line[512];
    while (f && fgets(line, sizeof line, f))
        if (strncmp(line, "width ", 6) && strncmp(line, "height ", 7) && strncmp(line, "x ", 2) && strncmp(line, "y ", 2))
            strlcat(out, line, sizeof out);
    if (f) fclose(f);
    f = fopen(g_settings, "w");
    if (f) { fputs(g_window, f); fputs(out, f); fclose(f); }
}

static void end_guest(void) {
    if (g_guest) kill(g_guest, SIGTERM);
    restore_window();
}

// ---- windows: player 1 on the left half, player 2 on the right

typedef struct { double x, y, w, h; } Frame;
static void place_window(void) {
    id app = ((id (*)(Class, SEL))objc_msgSend)(objc_getClass("NSApplication"), sel_getUid("sharedApplication"));
    id wins = ((id (*)(id, SEL))objc_msgSend)(app, sel_getUid("windows"));
    id win = ((id (*)(id, SEL))objc_msgSend)(wins, sel_getUid("firstObject"));
    id screen = ((id (*)(Class, SEL))objc_msgSend)(objc_getClass("NSScreen"), sel_getUid("mainScreen"));
    if (!win || !screen) return;
    if (((unsigned long (*)(id, SEL))objc_msgSend)(win, sel_getUid("styleMask")) & (1UL << 14)) {   // full screen
        static int asked;
        if (!asked++) ((void (*)(id, SEL, id))objc_msgSend)(win, sel_getUid("toggleFullScreen:"), nil);
        return;   // placed once the window has left full screen
    }
    Frame r = ((Frame (*)(id, SEL))objc_msgSend)(screen, sel_getUid("visibleFrame"));
    r.w /= 2;
    if (g_player) r.x += r.w;
    ((void (*)(id, SEL, Frame, BOOL))objc_msgSend)(win, sel_getUid("setFrame:display:"), r, YES);
    ml_log("splitscreen: player %d's window at %.0f,%.0f %.0fx%.0f", g_player + 1, r.x, r.y, r.w, r.h);
    g_place = 0;
}

// A half screen shows less: the chase camera may zoom out to 3 times its distance instead of 1.25.
// Two clamps hold the zoom: the mouse wheel's and the one on the zoom saved in the settings.
static void zoom_out_further(void) {
    const struct { uintptr_t at; uint32_t was, now; } p[] = {
        {ML_GAME_VALUE(0x100635358, 0x10067b73c, 0x100683990, 0x10066de14), 0x1e2e9001, 0x1e211001},   // fmov s1, #1.25 -> #3.0
        {ML_GAME_VALUE(0x10077ca44, 0x1007cb890, 0x1007d3dd8, 0x1007b0654), 0x1e2e9009, 0x1e211009},   // fmov s9, #1.25 -> #3.0
    };
    for (size_t i = 0; i < sizeof p / sizeof *p; i++) {
        uintptr_t at = p[i].at + ml_slide();
        if (*(uint32_t *)at != p[i].was) { ml_log("splitscreen: zoom clamp %lx not found, another game build?", (unsigned long)p[i].at); return; }
    }
    for (size_t i = 0; i < sizeof p / sizeof *p; i++) ml_write_code(p[i].at + ml_slide(), &p[i].now, 4);
    ml_log("splitscreen: zoom out to 3x");
}

// The site card's buttons: its builder fills a vector of {std::string label, int action, int}
// (0x20 bytes), the card draws each with the game's button function. Ours is a copy of the "host" entry (action 2)
// with our label; a click on it arms the split, then the game hosts as for "host".
static const char *g_label = "2 players";   // "2 Spieler" on a German Mac (the system's language, as the loader's)
typedef struct { char label[24]; int action, extra; } Entry;   // label: libc++ short string, its length in byte 23
static void (*push_entry)(void *vec, Entry *e);
static void (*real_build)(void **vec, void *site);
static Entry *entries_end(void **vec) {   // std::vector {begin, end}; CF5E3BC2 the game's own {begin, count, capacity}
    return ml_game_build() == ML_GAME_CF5E3BC2 ? (Entry *)vec[0] + (size_t)vec[1] : (Entry *)vec[1];
}
static void my_build(void **vec, void *site) {
    real_build(vec, site);
    if (!g_on || !g_split) return;
    Entry *host = NULL, *after = NULL;   // after the host entries: "host" (action 2), "host new" (3)
    for (Entry *e = vec[0]; e < entries_end(vec); e++) {
        if (e->action == 2) host = e;
        if (e->action == 2 || e->action == 3) after = e;
    }
    if (!host) return;
    size_t at = after + 1 - (Entry *)vec[0], n = strlen(g_label);
    Entry ours = {{0}, 2, host->extra};
    memcpy(ours.label, g_label, n);
    ours.label[23] = (char)n;
    push_entry(vec, &ours);
    // moved there by its bytes: a libc++ string holds no pointer into itself
    Entry *e = vec[0], last = entries_end(vec)[-1];
    size_t count = entries_end(vec) - e;
    memmove(e + at + 1, e + at, (count - 1 - at) * sizeof *e);
    e[at] = last;
}
static int (*real_button)(const char *, long, long, long, long, long, long, long, double, double, double, double,
                          double, double, double, double);
static int my_button(const char *label, long a, long b, long c, long d, long e, long f, long g, double f0, double f1,
                     double f2, double f3, double f4, double f5, double f6, double f7) {
    int hit = real_button(label, a, b, c, d, e, f, g, f0, f1, f2, f3, f4, f5, f6, f7);
    if (hit && label && !strcmp(label, g_label)) {
        g_armed = 1;
        ml_log("splitscreen: 2 players picked");
    }
    return hit;
}
static void card_button(void) {
    static const uint8_t build[16] = {0xff, 0x83, 0x03, 0xd1, 0xfc, 0x6f, 0x08, 0xa9,
                                      0xfa, 0x67, 0x09, 0xa9, 0xf8, 0x5f, 0x0a, 0xa9};
    static const uint8_t button[16] = {0xff, 0x83, 0x05, 0xd1, 0xef, 0x3b, 0x0c, 0x6d,
                                       0xed, 0x33, 0x0d, 0x6d, 0xeb, 0x2b, 0x0e, 0x6d};
    static const uint8_t push_old[4] = {0xf8, 0x5f, 0xbc, 0xa9}, push_cf5e[4] = {0xff, 0x83, 0x01, 0xd1};
    const uint8_t *push = ml_game_build() == ML_GAME_CF5E3BC2 ? push_cf5e : push_old;
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    char lang[16] = "";
    if (langs && CFArrayGetCount(langs) > 0)
        CFStringGetCString((CFStringRef)CFArrayGetValueAtIndex(langs, 0), lang, sizeof lang, kCFStringEncodingUTF8);
    if (langs) CFRelease(langs);
    if (!strncmp(lang, "de", 2)) g_label = "2 Spieler";
    uintptr_t s = ml_slide();
    if (memcmp((void *)(ML_GAME_VALUE(0x100c63fd4, 0x100cd1bac, 0x100ce05b4, 0x100c8d378) + s), push, 4) ||
        ml_hook(ML_GAME_VALUE(0x100c635a8, 0x100cd0f80, 0x100cdf988, 0x100c8c758) + s, build, (void *)my_build, (void **)&real_build) ||
        ml_hook(ML_GAME_VALUE(0x100ca1068, 0x100d1e360, 0x100d2cda0, 0x100cd9cfc) + s, button, (void *)my_button, (void **)&real_button)) {
        ml_log("splitscreen: site card not found, another game build?");
        return;
    }
    push_entry = (void (*)(void *, Entry *))(ML_GAME_VALUE(0x100c63fd4, 0x100cd1bac, 0x100ce05b4, 0x100c8d378) + s);
}

static void frame(void) {
    if (g_place) place_window();
}

ML_MOD_SWITCHED(int on) {
    g_on = on;
    if (!on) end_guest();
}

ML_MOD_START(const char *dir) {
    (void)dir;
    const char *role = getenv("DT_SPLIT_ROLE");
    g_player = role && !strcmp(role, "guest");
    // read the controller in the background, every gamepad through IOKit, a window that stays when it loses focus
    g_split = pads(NULL, NULL) >= 2 || getenv("DT_SPLIT_ALWAYS");   // DT_SPLIT_ALWAYS: test without pads
    ml_log("splitscreen: %d gamepad(s)%s", pads(NULL, NULL), g_split ? ", two players" : "");
    if (g_split) {
        setenv("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1", 1);
        setenv("SDL_JOYSTICK_MFI", "0", 1);   // every gamepad through IOKit, where each copy keeps its own
        setenv("SDL_VIDEO_MINIMIZE_ON_FOCUS_LOSS", "0", 1);
    }
    ml_rebind("SteamInternal_SteamAPI_Init", (void *)my_init, (void **)&real_init);
    ml_rebind("IOHIDManagerCopyDevices", (void *)my_copy, (void **)&real_copy);
    ml_rebind("IOHIDManagerRegisterDeviceMatchingCallback", (void *)my_register, (void **)&real_register);
    ml_rebind("SteamAPI_ISteamUser_GetSteamID", (void *)my_steam_id, (void **)&real_steam_id);
    if (g_player == 0) {
        ml_rebind("SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P", (void *)my_listen, (void **)&real_listen);
        atexit(end_guest);
        if (g_split) card_button();
    } else {
        unsetenv("DT_SPLIT_ROLE");
        ml_rebind("SteamAPI_ISteamNetworkingSockets_ConnectP2P", (void *)my_connect, (void **)&real_connect);
        ml_rebind("SteamAPI_ISteamFriends_GetPersonaName", (void *)my_name, (void **)&real_name);
        g_place = 1;
        zoom_out_further();
    }
    ml_on_frame(frame);
    ml_log("splitscreen: player %d", g_player + 1);
}
