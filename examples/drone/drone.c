// Drone: flies the official mod item "drone" (assets/game, written into the game's mods folder) like a quadcopter.
//
// The item is a format 2 machine: one body, a seat, three controls (climb, fly ahead, fly aside) and, because the
// format asks for a drive, two tiny tracks as skids. The format has no way to fly, so while the local player sits in
// it this mod sets its Jolt body's motion each tick: no gravity, a velocity toward what the sticks ask (ahead and
// aside against where the camera looks, up and down on the triggers), kept level and on its heading.
// Out of the seat the drone is the game's again and falls to its skids.
//
// Build 35805539 (the 18 December update) only; docs/REVERSE_ENGINEERING.md, "Machines" and "The drone".
#include "macloader.h"
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <copyfile.h>
#include <dirent.h>
#include <math.h>
#include <removefile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// ponytail: tuning knobs as constants; a settings file once players ask for other figures.
#define SPEED 18.0f      // m/s flying ahead or aside at a full stick
#define CLIMB 5.0f       // m/s up or down at a full trigger
#define ACCEL 14.0f      // m/s² the drone changes its velocity at
#define LEVEL 8.0f       // rad/s per radian of lean it rights
#define LEAN 0.022f      // lean into the motion, per m/s
#define TICK (1.0f / 60)   // s a site step; the rig step is handed no time (its d0 reads 0)

#define RECORDS ML_GAME_VALUE(0, 0, 0x1b40, 0x1d80)      // rig machine: std::vector of body records, 0xe0 bytes; +0 the Jolt BodyID
#define PHYSICS ML_GAME_VALUE(0, 0, 0x4820, 0x47c0)      // site: the game's physics; +0x28 -> +0x38 the Jolt PhysicsSystem
#define BODY_IFACE 0x1a0    // PhysicsSystem: its BodyInterface {lock interface, BodyManager *, broad phase}
#define ACTIVATE ML_GAME_VALUE(0, 0, 0x100349ab8, 0x10035a2b0)   // void wake_body(site + PHYSICS, BodyID, bool): what the site's wake calls
#define VIEW_BELOW_SITE 0xed80   // the game's view, in the main loop's frame below the site (src/camera.c)
#define CAM_BUILD ML_GAME_VALUE(0, 0, 0x1006b4fbc, 0x10069af4c)    // Camera build(const View *, float w, float h): +0x20 the forward, float x, y, z
typedef struct { uint8_t b[0x50]; } Camera;
#define IN_CH 0x50          // input record: the item's control channels, a float each, in the file's order
static const uint8_t ACTIVATE_CODE[16] = {0xff, 0xc3, 0x00, 0xd1, 0xf4, 0x4f, 0x01, 0xa9,
                                          0xfd, 0x7b, 0x02, 0xa9, 0xfd, 0x83, 0x00, 0x91};

typedef uint64_t (*StepFn)(void *, void *, void *, double);
static struct { void **vt; StepFn orig; } g_vts[8];
static int g_nvt, g_on = 1;
static char g_dir[1024];
static uintptr_t g_site;
static float g_fake[3];
static int g_faking;

static int is_drone(uintptr_t m) { return strstr((const char *)m + 8, "drone") != NULL; }

// Jolt (double precision): Body +0 position, +0x20 rotation (x, y, z, w), +0x58 MotionProperties *, +0x80 BodyID.
// MotionProperties: +0 linear velocity, +0x10 angular velocity, +0x6c gravity factor.
static uintptr_t body_of(uintptr_t m, uint32_t *id) {
    uintptr_t rec = *(uintptr_t *)(m + RECORDS), phys = *(uintptr_t *)(g_site + PHYSICS + 0x28);
    if (!rec || !phys) return 0;
    uintptr_t sys = *(uintptr_t *)(phys + 0x38);
    uintptr_t mgr = sys ? *(uintptr_t *)(sys + BODY_IFACE + 8) : 0;
    *id = *(uint32_t *)rec;
    if (!mgr || *id == 0xffffffffu) return 0;
    size_t n = *(size_t *)mgr, i = *id & 0x7fffff;
    uintptr_t b = i < n ? (*(uintptr_t **)(mgr + 0x10))[i] : 0;
    return b && !(b & 1) && *(uint32_t *)(b + 0x80) == *id ? b : 0;
}

static void rotate(const float q[4], const float v[3], float out[3]) {   // q v q*
    float t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * t[0] + q[1] * t[2] - q[2] * t[1];
    out[1] = v[1] + q[3] * t[1] + q[2] * t[0] - q[0] * t[2];
    out[2] = v[2] + q[3] * t[2] + q[0] * t[1] - q[1] * t[0];
}

static float approach(float cur, float want, float step) { return cur + fmaxf(-step, fminf(step, want - cur)); }

static struct { uintptr_t m; float yaw; } g_held[8];   // the heading each flown drone keeps, from when it was taken

static float held_yaw(uintptr_t m, float now) {
    int i = 0;
    while (i < 8 && g_held[i].m && g_held[i].m != m) i++;
    if (i == 8) i = 0;
    if (g_held[i].m != m) g_held[i].m = m, g_held[i].yaw = now;
    return g_held[i].yaw;
}
static void let_go(uintptr_t m) {
    for (int i = 0; i < 8; i++) if (g_held[i].m == m) g_held[i].m = 0;
}

static void fly(uintptr_t m, const float *ch, float dt) {
    uint32_t id;
    uintptr_t b = body_of(m, &id);
    if (!b) return;
    ((void (*)(uintptr_t, uint32_t, int))(ACTIVATE + ml_slide()))(g_site + PHYSICS, id, 1);
    float *mp = *(float **)(b + 0x58), q[4];
    memcpy(q, (void *)(b + 0x20), 16);
    // The heading: where the camera looks (the game's camera built from its view), else the drone's own.
    static const float Z[3] = {0, 0, 1}, Y[3] = {0, 1, 0};
    float fw[3], up[3], look[3], right[3];
    rotate(q, Z, fw), rotate(q, Y, up);
    float yaw = atan2f(fw[0], fw[2]), head = yaw;
    Camera cam = ((Camera (*)(const void *, float, float))(CAM_BUILD + ml_slide()))((void *)(g_site - VIEW_BELOW_SITE), 960, 600);
    memcpy(look, cam.b + 0x20, 12), memcpy(right, cam.b + 0x30, 12);   // the camera's forward and screen right
    if (hypotf(look[0], look[2]) > 1e-3f) head = atan2f(look[0], look[2]);
    float fx = sinf(head), fz = cosf(head), rl = hypotf(right[0], right[2]);
    float rx = rl > 1e-3f ? right[0] / rl : -fz, rz = rl > 1e-3f ? right[2] / rl : fx;
    float climb = fmaxf(-1, fminf(1, ch[0])), ahead = fmaxf(-1, fminf(1, ch[1])), aside = fmaxf(-1, fminf(1, ch[2]));
    float want[3] = {(fx * ahead + rx * aside) * SPEED, climb * CLIMB, (fz * ahead + rz * aside) * SPEED};
    for (int k = 0; k < 3; k++) mp[k] = approach(mp[k], want[k], ACCEL * dt);
    mp[0x6c / 4] = 0;   // no gravity while flown
    // Stand up, leaning a little into the motion. It keeps its heading: the chase camera's orbit is reckoned from
    // the machine's heading, so a drone that turned toward the camera would drag the camera round with it.
    float tu[3] = {LEAN * mp[0], 1, LEAN * mp[2]}, tl = sqrtf(tu[0] * tu[0] + 1 + tu[2] * tu[2]);
    for (int k = 0; k < 3; k++) tu[k] /= tl;
    float ax[3] = {up[1] * tu[2] - up[2] * tu[1], up[2] * tu[0] - up[0] * tu[2], up[0] * tu[1] - up[1] * tu[0]};
    float turn = remainderf(held_yaw(m, yaw) - yaw, 2 * (float)M_PI);
    mp[4] = LEVEL * ax[0], mp[5] = LEVEL * ax[1] + LEVEL * turn, mp[6] = LEVEL * ax[2];
    static int t;
    if (getenv("DRONE_DEBUG") && t++ % (getenv("DRONE_DEBUG")[0] - 48) == 0) {
        const double *p = (const double *)b;
        ml_log("drone: dt %g body %.2f %.2f %.2f v %.2f %.2f %.2f active %d head %.2f yaw %.2f ch %.2f %.2f %.2f", dt, p[0], p[1], p[2],
               mp[0], mp[1], mp[2], *(int *)(mp + 0x70 / 4), head, yaw, ch[0], ch[1], ch[2]);
    }
}

// What the seat puts into the input record, in the log once an offset: the channels are assumed at IN_CH.
static void seen(uintptr_t m, const float *in) {
    static uint8_t logged[0xe4 / 4];
    for (int i = 0; i < 0xe4 / 4; i++)
        if (in[i] != 0 && fabsf(in[i]) <= 1 && !logged[i]) logged[i] = 1, ml_log("drone: %s's input +0x%x reads %.2f", (const char *)m + 8, i * 4, in[i]);
}

static uint64_t my_step(void *mv, void *ctx, void *input, double dt) {
    uintptr_t m = (uintptr_t)mv;
    StepFn orig = 0;
    for (int i = 0; i < g_nvt; i++) if (g_vts[i].vt == *(void ***)m) orig = g_vts[i].orig;
    uint64_t r = orig(mv, ctx, input, dt);
    if (!g_site || !is_drone(m)) return r;
    int flown = g_on && (m == ml_controlled(g_site) || g_faking);
    if (flown && input && !g_faking) seen(m, (const float *)input);
    if (flown && input) fly(m, g_faking ? g_fake : (const float *)((uint8_t *)input + IN_CH), TICK);
    else {
        uint32_t id;
        uintptr_t b = body_of(m, &id);
        if (b) (*(float **)(b + 0x58))[0x6c / 4] = 1;   // the game's gravity again
        let_go(m);
    }
    return r;
}

static void hook_class(uintptr_t m) {
    void **v = *(void ***)m;
    for (int i = 0; i < g_nvt; i++) if (g_vts[i].vt == v) return;
    if (g_nvt == 8) return;
    mach_vm_address_t page = (uintptr_t)&v[3] & ~(uintptr_t)0x3fff;
    if (mach_vm_protect(mach_task_self(), page, 0x4000, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY)) return;
    g_vts[g_nvt].vt = v, g_vts[g_nvt].orig = (StepFn)v[3], g_nvt++;
    v[3] = (void *)my_step;
    mach_vm_protect(mach_task_self(), page, 0x4000, 0, VM_PROT_READ);
    ml_log("drone: flying %s", (const char *)m + 8);
}

static void site_step(uintptr_t site) {
    g_site = site;
    size_t n;
    uintptr_t *b = ml_machines(site, &n);
    for (size_t i = 0; i < n; i++) if (b[i] && is_drone(b[i])) hook_class(b[i]);
}

// The item (assets/game) into the game's mods folder of every Steam account, <account>/mods/drone, where the game
// loads it as any official mod; taken away again when the mod is switched off. Both count from the game's next start.
static void each_account(int put) {
    const char *home = getenv("HOME");
    char root[1024];
    snprintf(root, sizeof root, "%s/Library/Application Support/Dirt Town", home ? home : "");
    DIR *d = opendir(root);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9' || e->d_name[strspn(e->d_name, "0123456789")]) continue;
        if (getenv("TK_ACCOUNT") && strcmp(getenv("TK_ACCOUNT"), e->d_name)) continue;   // the test copy: its own account alone
        char mods[1400], dir[1500];
        snprintf(mods, sizeof mods, "%s/%s/mods", root, e->d_name);
        struct stat st;
        if (!lstat(mods, &st) && S_ISLNK(st.st_mode)) continue;   // splitscreen's player 2 shares player 1's mods
        mkdir(mods, 0755);
        snprintf(dir, sizeof dir, "%s/drone", mods);
        removefile(dir, NULL, REMOVEFILE_RECURSIVE);   // afresh: copyfile copies into a folder that is there
        if (!put) continue;
        char from[1400];
        snprintf(from, sizeof from, "%s/assets/game", g_dir);
        if (copyfile(from, dir, NULL, COPYFILE_DATA | COPYFILE_RECURSIVE)) ml_log("drone: cannot write %s", dir);
    }
    if (d) closedir(d);
}

ML_MOD_START(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    each_account(1);
    if ((ml_game_build() != ML_GAME_35805539 && ml_game_build() != ML_GAME_CF5E3BC2) || memcmp((void *)(ACTIVATE + ml_slide()), ACTIVATE_CODE, 16)) {
        ml_log("drone: not this game build: the drone stands, it does not fly");
        return;
    }
    const char *f = getenv("DRONE_FAKE");   // tests: "climb ahead aside", flown as if someone sat in it
    g_faking = f && sscanf(f, "%f %f %f", &g_fake[0], &g_fake[1], &g_fake[2]) == 3;
    ml_on_site_step(site_step);
}

ML_MOD_SWITCHED(int on) {
    g_on = on;
    each_account(on);
}
