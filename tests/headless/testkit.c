// Test kit, a code mod for tests only (never shipped): a second copy of the game that runs in the background, under
// its own account folder, driven by a command file. tests/headless/run.sh builds and starts it.
//
// Commands, one a line, in $ML_ROOT/tk.txt (read and removed each frame; answers in the loader's log):
//   press TEXT     the next of the game's buttons whose label contains TEXT counts as clicked
//   labels         log the buttons drawn from now on (each label once)
//   speed N        N site steps for each of the game's
//   shot FILE      the window's picture as a PNG
//   click X Y      a left click at X, Y of the window's content (Dear ImGui's display coordinates)
//   wait N         N frames before the next command
//   sticks A X Z MARK ...   the game's grade sticks of area (colour) A, a plane: each at X, Z with its mark's height
//   view I D DEG   the player's walker put D m from machine I, on bearing DEG from it, facing it
//   machines       each machine's place
//   cam X Y Z TX TY TZ   the game's view from X Y Z toward TX TY TZ, until "cam off"
//   quit           leave the game
#include "macloader.h"
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define STEAM_BASE 76561197960265728ULL
#define BUTTON 0x100ca1068      // the game's button: int button(const char *label, ...), 1 when clicked
#define SITE_STEP 0x100a44264
#define SDL_FLAGS_SLOT 0x101334140   // SDL's jump table: SDL_GetWindowFlags(SDL_Window *)
#define SDL_RELMOUSE_SLOT 0x101334c30   // SDL_SetWindowRelativeMouseMode(SDL_Window *, bool)

void tk_mouse(float x, float y);
void tk_button(int down);
void tk_size(float out[2]);
static float g_click[2];
static int g_click_t;   // frames left of a click: moved there, pressed, let go

static char g_cmd[1100], g_press[8][64];
static int g_npress, g_labels, g_speed = 1, g_steps, g_in;
static char g_seen[512][48];
static int g_nseen;

static uint64_t (*real_steam_id)(void *);
static uint64_t my_steam_id(void *self) {
    (void)self;
    return STEAM_BASE + strtoull(getenv("TK_ACCOUNT"), 0, 10);
}

static int (*real_button)(const char *, long, long, long, long, long, long, long, double, double, double, double,
                          double, double, double, double);
static int my_button(const char *label, long a, long b, long c, long d, long e, long f, long g, double f0, double f1,
                     double f2, double f3, double f4, double f5, double f6, double f7) {
    int hit = real_button(label, a, b, c, d, e, f, g, f0, f1, f2, f3, f4, f5, f6, f7);
    if (!label) return hit;
    if (g_labels) {
        int k = 0;
        while (k < g_nseen && strncmp(g_seen[k], label, 47)) k++;
        if (k == g_nseen && g_nseen < 512) snprintf(g_seen[g_nseen++], 48, "%s", label), ml_log("tk: button '%s'", label);
    }
    for (int i = 0; i < g_npress; i++)
        if (strstr(label, g_press[i])) {
            ml_log("tk: pressed '%s'", label);
            memmove(g_press[i], g_press[i + 1], (size_t)(--g_npress - i) * sizeof g_press[0]);
            return 1;
        }
    return hit;
}

static uint64_t (*real_flags)(void *);
static uint64_t my_flags(void *w) { return real_flags(w) | 0x200; }   // SDL_WINDOW_INPUT_FOCUS
static int my_relmouse(void *w, int on) { (void)w, (void)on; return 1; }   // the user's pointer is never taken

static id window(void) {
    id app = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("NSApplication"), sel_getUid("sharedApplication"));
    id wins = ((id (*)(id, SEL))objc_msgSend)(app, sel_getUid("windows"));
    unsigned long n = ((unsigned long (*)(id, SEL))objc_msgSend)(wins, sel_getUid("count"));
    return n ? ((id (*)(id, SEL, unsigned long))objc_msgSend)(wins, sel_getUid("objectAtIndex:"), 0) : nil;
}

// The game's window put beyond the screens' edge and behind the others: drawn as ever, in nobody's way.
typedef struct { double x, y; } TkPt;
typedef struct { double x, y, w, h; } TkRect;
static void hide_window(void) {
    id w = window();
    if (!w) return;
    ((void (*)(id, SEL, TkPt))objc_msgSend)(w, sel_getUid("setFrameOrigin:"), (TkPt){-30000, -30000});
    ((void (*)(id, SEL, id))objc_msgSend)(w, sel_getUid("orderBack:"), nil);
}

// The window's picture into a PNG: a process may take its own windows without the screen recording permission.
static void shot(const char *path) {
    void *(*grab)(TkRect, uint32_t, uint32_t, uint32_t) = dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
    void *(*dest)(CFURLRef, CFStringRef, size_t, CFDictionaryRef) = dlsym(RTLD_DEFAULT, "CGImageDestinationCreateWithURL");
    void (*add)(void *, void *, CFDictionaryRef) = dlsym(RTLD_DEFAULT, "CGImageDestinationAddImage");
    int (*fin)(void *) = dlsym(RTLD_DEFAULT, "CGImageDestinationFinalize");
    id w = window();
    if (!grab || !dest || !add || !fin || !w) { ml_log("tk: shot: no window or no CGWindowListCreateImage"); return; }
    long num = ((long (*)(id, SEL))objc_msgSend)(w, sel_getUid("windowNumber"));
    TkRect null = {INFINITY, INFINITY, 0, 0};
    void *img = grab(null, 8 /* including window */, (uint32_t)num, 1 | 16 /* ignore framing, nominal resolution */);
    CFStringRef ps = CFStringCreateWithCString(0, path, kCFStringEncodingUTF8);
    CFURLRef url = CFURLCreateWithFileSystemPath(0, ps, kCFURLPOSIXPathStyle, 0);
    void *d = img ? dest(url, CFSTR("public.png"), 1, 0) : 0;
    if (d) add(d, img, 0), fin(d), CFRelease(d);
    ml_log("tk: shot %s: %s", path, d ? "written" : "failed");
    if (img) CFRelease(img);
    CFRelease(url), CFRelease(ps);
}

#define SITE_GRADE 0x14c8   // docs/REVERSE_ENGINEERING.md, "Grade sticks"
#define PLACE 0x100a34000
static uintptr_t g_site;
typedef struct { float x, z, mark, foot; int32_t steps; uint32_t id; } GStick;
static void sticks(const char *arg) {
    int a = 0, used = 0, n = 0;
    float v[3];
    if (!g_site || sscanf(arg, "%d%n", &a, &used) != 1) return;
    GStick *s = malloc(256 * sizeof *s);   // the game frees it as its own: operator delete is free()
    for (arg += used; n < 256 && sscanf(arg, "%f %f %f%n", &v[0], &v[1], &v[2], &used) == 3; arg += used, n++) {
        float foot = ml_ground(g_site, v[0], v[1]);
        s[n] = (GStick){v[0], v[1], v[2], foot, (int32_t)lroundf((v[2] - foot) / 0.02f), (uint32_t)n};
    }
    uint8_t *b = (uint8_t *)g_site + SITE_GRADE + 0x20 * (a & 7);
    b[0] = 0, *(uint32_t *)(b + 4) = (uint32_t)n;
    free(*(void **)(b + 8));
    *(GStick **)(b + 8) = s, *(GStick **)(b + 16) = s + n, *(GStick **)(b + 24) = s + 256;
    ml_log("tk: %d grade sticks in area %d", n, a & 7);
}
static void view(const char *arg) {
    int i = 0;
    float d = 12, deg = 0;
    size_t n;
    if (!g_site || sscanf(arg, "%d %f %f", &i, &d, &deg) < 1) return;
    uintptr_t *b = ml_machines(g_site, &n), me = ml_controlled(g_site);
    if (i < 0 || (size_t)i >= n || !b[i] || !me) return;
    double p[3];
    ml_pose(b[i], p);
    float a = deg * (float)M_PI / 180, x = (float)p[0] + d * sinf(a), z = (float)p[2] + d * cosf(a);
    for (size_t k = 0; k < n; k++)
        if (b[k] == me) ((void (*)(uintptr_t, size_t, uint64_t, float, float, float))(PLACE + ml_slide()))(g_site, k, 0, x, z, a + (float)M_PI);
    ml_log("tk: view of machine %d from %.1f %.1f", i, x, z);
}
static void machines(void) {
    size_t n;
    uintptr_t *b = g_site ? ml_machines(g_site, &n) : 0;
    for (size_t i = 0; b && i < n; i++) {
        double p[3];
        if (!b[i] || ml_is_walker(b[i])) continue;
        ml_pose(b[i], p);
        ml_log("tk: machine %zu %.15s at %.2f %.2f %.2f yaw %.2f", i, (const char *)b[i] + 8, p[0], p[1], p[2], ml_yaw(b[i]));
    }
}

// The game's view (docs, "The camera"), written over each step and frame.
#define VIEW_BELOW_SITE 0xed80
static int g_cam;
static double g_cam_pos[3];
static float g_cam_ang[2];
static void cam_apply(void) {
    if (!g_cam || !g_site) return;
    uint8_t *v = (uint8_t *)g_site - VIEW_BELOW_SITE;
    memcpy(v, g_cam_pos, 24), memcpy(v + 32, g_cam_ang, 8);
}
// Which way a yaw and a pitch look, asked of the game's own camera build (0x10065dd84: forward at +0x20).
typedef struct { uint8_t b[0x50]; } TkCamera;
static void forward(float yaw, float pitch, float f[3]) {
    uint8_t v[64] = {0};
    float a[4] = {yaw, pitch, 55, 0};
    memcpy(v + 32, a, 16);
    TkCamera c = ((TkCamera (*)(const void *, float, float))(0x10065dd84 + ml_slide()))(v, 960, 600);
    memcpy(f, c.b + 0x20, 12);
}
static void cam(const char *arg) {
    double t[3];
    g_cam = sscanf(arg, "%lf %lf %lf %lf %lf %lf", &g_cam_pos[0], &g_cam_pos[1], &g_cam_pos[2], &t[0], &t[1], &t[2]) == 6;
    if (!g_cam) return;
    float d[3] = {(float)(t[0] - g_cam_pos[0]), (float)(t[1] - g_cam_pos[1]), (float)(t[2] - g_cam_pos[2])};
    float f0[3], f1[3], fp[3];
    forward(0, 0, f0), forward((float)M_PI / 2, 0, f1), forward(0, 0.5f, fp);
    g_cam_ang[0] = atan2f(d[0] * f1[0] + d[2] * f1[2], d[0] * f0[0] + d[2] * f0[2]);
    g_cam_ang[1] = atan2f(d[1], hypotf(d[0], d[2])) * (fp[1] > 0 ? 1 : -1);
    ml_log("tk: cam yaw %.2f pitch %.2f (yaw 0 looks %.2f %.2f %.2f, pi/2 %.2f %.2f %.2f, pitch up %.2f)", g_cam_ang[0],
           g_cam_ang[1], f0[0], f0[1], f0[2], f1[0], f1[1], f1[2], fp[1]);
}

// One command a frame, in order; a click or a wait holds the next ones back.
static char g_q[64][4096];
static int g_nq, g_wait;
static void commands(void) {
    if (!access(g_cmd, R_OK)) {
        FILE *f = fopen(g_cmd, "r");
        while (f && g_nq < 64 && fgets(g_q[g_nq], sizeof g_q[0], f)) g_q[g_nq][strcspn(g_q[g_nq], "\r\n")] = 0, g_nq++;
        if (f) fclose(f);
        unlink(g_cmd);
    }
    if (g_wait > 0) { g_wait--; return; }
    if (!g_nq) return;
    static char line[4096];
    memcpy(line, g_q[0], sizeof line);
    memmove(g_q[0], g_q[1], (size_t)--g_nq * sizeof g_q[0]);
    if (!strncmp(line, "press ", 6) && g_npress < 8) snprintf(g_press[g_npress++], 64, "%s", line + 6);
    else if (!strcmp(line, "labels")) g_labels = 1, g_nseen = 0;
    else if (!strncmp(line, "speed ", 6)) g_speed = atoi(line + 6);
    else if (!strncmp(line, "wait ", 5)) g_wait = atoi(line + 5);
    else if (!strncmp(line, "shot ", 5)) shot(line + 5);
    else if (!strncmp(line, "sticks ", 7)) sticks(line + 7);
    else if (!strncmp(line, "view ", 5)) view(line + 5);
    else if (!strcmp(line, "machines")) machines();
    else if (!strncmp(line, "cam ", 4)) cam(line + 4);
    else if (sscanf(line, "click %f %f", &g_click[0], &g_click[1]) == 2) g_click_t = 9;
    else if (!strcmp(line, "quit")) { ml_log("tk: quit"); exit(0); }
    else if (*line) ml_log("tk: unknown '%s'", line);
}

static void frame(void) {
    static time_t last;
    static int frames, all;
    if (all < 600 && all % 20 == 0 && !getenv("TK_SHOW")) hide_window();
    frames++, all++;
    cam_apply();
    if (g_click_t) {
        if (g_click_t == 9) tk_mouse(g_click[0], g_click[1]);
        if (g_click_t == 6) tk_button(1);
        if (g_click_t == 3) tk_button(0);
        if (--g_click_t == 0) ml_log("tk: clicked %.0f %.0f", g_click[0], g_click[1]);
        return;   // the next command after the click
    }
    commands();
    time_t now = time(0);
    if (now - last >= 5) {
        if (last) ml_log("tk: %d frames, %d site steps in %ld s", frames, g_steps, (long)(now - last));
        last = now, frames = 0, g_steps = 0;
    }
}

static void step(uintptr_t site) {
    g_site = site;
    cam_apply();
    g_steps++;
    if (g_in || g_speed < 2) return;
    g_in = 1;
    for (int i = 1; i < g_speed; i++) ((void (*)(uintptr_t))(SITE_STEP + ml_slide()))(site);
    g_in = 0;
}

ML_MOD_START(const char *dir) {
    (void)dir;
    static const uint8_t button[16] = {0xff, 0x83, 0x05, 0xd1, 0xef, 0x3b, 0x0c, 0x6d,
                                       0xed, 0x33, 0x0d, 0x6d, 0xeb, 0x2b, 0x0e, 0x6d};
    snprintf(g_cmd, sizeof g_cmd, "%s/tk.txt", getenv("ML_ROOT") ? getenv("ML_ROOT") : "/tmp");
    unlink(g_cmd);
    if (getenv("TK_ACCOUNT")) ml_rebind("SteamAPI_ISteamUser_GetSteamID", (void *)my_steam_id, (void **)&real_steam_id);
    if (ml_hook(BUTTON + ml_slide(), button, (void *)my_button, (void **)&real_button)) ml_log("tk: no button hook");
    if (getenv("TK_FOCUS")) {
        void **slot = (void **)(SDL_FLAGS_SLOT + ml_slide());
        real_flags = (uint64_t (*)(void *))*slot;
        *slot = (void *)my_flags;
        *(void **)(SDL_RELMOUSE_SLOT + ml_slide()) = (void *)my_relmouse;
    }
    ml_on_frame(frame);
    ml_on_site_step(step);
    ml_log("tk: test kit, account %s, focus %s", getenv("TK_ACCOUNT") ? getenv("TK_ACCOUNT") : "the player's",
           getenv("TK_FOCUS") ? "forced" : "as it is");
}
