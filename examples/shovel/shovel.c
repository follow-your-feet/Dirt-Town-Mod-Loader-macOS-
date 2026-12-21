// The shovel, an example code mod: its key (9, see shovel_ui.cpp) takes it up, 1-8 put it away. On foot, holding the
// left button takes soil away where the player aims, holding the right one lays soil there, the mouse wheel sizes the
// disc. Only soil goes: rock (and any hard ground: quartz, concrete, asphalt, ice) and the rocks lying in the ground
// stay as they are.
//
// Addresses are for the Dirt Town 0.2.x beta and staging3, macOS arm64; docs/REVERSE_ENGINEERING.md says how they were
// found. On another build the loader does not run site steps, so the shovel stays off.
//
// The ground is a grid of columns (site + G_MAP, the "map"): each 32 bytes, a bottom, a material byte per layer
// and up to four layer thicknesses. Digging thins the soft layers of each column in a disc, from the top down to the
// first hard one; laying adds a layer with the game's own function. Both go through the map's own setter, which the
// game applies on its next step: the ground is redrawn and the soil slumps as the game's own does.
#include "shovel.h"
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../terrain.h"

#define COL_SET ML_GAME_VALUE(0x1005fe724, 0x10063ecac, 0x100646ee4, 0x1006337dc)   // void set(Map*, u64 id, u64 slot, const Col*)
#define COL_LAY ML_GAME_VALUE(0x100899114, 0x1008e9f20, 0x1008f3470, 0x1008c6d68)   // void lay(Site*, float below, float thickness, u32 cell, u64 material)
#define SURFACE ML_GAME_VALUE(0x10088c170, 0x1008dcf74, 0x1008e64c0, 0x1008ba3ac)   // float surface(Site*, float x, float z, float below)
#define AIM ML_GAME_VALUE(0x9a0, 0x9a0, 0x9c0, 0x9e0)   // double x, y, z: the ground point the player aims at
// The materials the breaker bites as hard and as rock, a bit per material index (examples/superhammer)
#define HARD_MASK ML_GAME_VALUE(0, 0, 0x10049d11c, 0x10049ea14)   // u32 mask(site + MATERIALS)
#define ROCK_MASK ML_GAME_VALUE(0, 0, 0x10049c99c, 0x10049e2f4)
#define MATERIALS ML_GAME_VALUE(0, 0, 0x2fd8, 0x2f78)             // site + : the materials' vector
static const uint8_t HARD_CF5E[16] = {0x0a, 0x04, 0x40, 0xf9, 0x08, 0x04, 0x80, 0x52, 0x5f, 0x81, 0x00, 0xf1, 0x48, 0x31, 0x88, 0x9a};
static const uint8_t HARD_CODE[16] = {0x09, 0x20, 0x40, 0xa9, 0x08, 0x01, 0x09, 0xeb, 0xe0, 0x01, 0x00, 0x54, 0x08, 0xfd, 0x43, 0x93};
static const uint8_t ROCK_CF5E[16] = {0x09, 0x04, 0x40, 0xf9, 0x08, 0x04, 0x80, 0x52, 0x3f, 0x81, 0x00, 0xf1, 0x28, 0x31, 0x88, 0x9a};
static const uint8_t ROCK_CODE[16] = {0x0a, 0x20, 0x40, 0xa9, 0x08, 0x01, 0x0a, 0xeb, 0xe0, 0x01, 0x00, 0x54, 0x08, 0xfd, 0x43, 0x93};

// The shovel's size and pace. ponytail: constants, a [shovel] table in a mod file once someone wants to tune them
#define REACH 1.1f               // metres ahead of the player, when the aim is off
#define AIM_MAX 6.0f             // metres: an aim further away is not the player's (a vehicle's, stale)
#define RADIUS_MIN 0.2f          // the mouse wheel's range for the disc's radius
#define RADIUS_MAX 4.0f
#define RATE 1.0f                // metres of soil a second, taken or laid, while a button is held
#define EVERY 4                  // site steps between two bites; ponytail: assumes the game's 60 steps a second
#define KEEP 0.05f               // never thins the bottom layer below this: the shovel does not dig through

typedef struct { uint64_t id; uint32_t slot; } ColRef;
typedef struct { float bottom, unused; uint32_t loose, materials; float layer[4]; } Col;

static uintptr_t g_slide;
volatile int shovel_on, shovel_foot, shovel_mouse_free;
volatile float shovel_radius = 0.45f;
char shovel_dir[1024];
static volatile int g_held;   // set by the event monitor, read by the tick: both on the main thread. 1 dig, 2 lay
static int g_material = -1;   // the soil last dug: what is laid where the ground has no soil
static float g_moved;         // m3 since the button was pressed
static uint32_t (*g_hard_mask)(uintptr_t), (*g_rock_mask)(uintptr_t);

static void *fn(uintptr_t addr) { return (void *)(addr + g_slide); }

// The cell under x, z; -1 off the grid.
static int64_t cell_at(uintptr_t site, float x, float z) {
    float cs = *(float *)(site + G_CELL);
    int w = *(int *)(site + G_W), h = *(int *)(site + G_H);
    int cx = (int)floorf(x / cs) - *(int *)(site + G_X0), cz = (int)floorf(z / cs) - *(int *)(site + G_Z0);
    return cx < 0 || cz < 0 || cx >= w || cz >= h ? -1 : (int64_t)cx + (int64_t)w * cz;
}

static Col col_get(uintptr_t site, ColRef r) {
    if ((int64_t)r.id < 0) return *((Col * (*)(uintptr_t, uint64_t)) fn(COL_GROUND))(site + G_MAP, r.id);
    uint32_t lo = (uint32_t)r.id, w = *(uint32_t *)(site + G_W), q = lo / w;
    uint32_t block = (q >> 5) * *(uint32_t *)(site + G_STRIDE) + ((lo - q * w) >> 5);
    uint64_t pages = *(uint64_t *)(*(uint64_t *)(site + G_PTAB) + block * 24ull);
    uint32_t page = *(uint32_t *)(pages + (r.id >> 32) * 4);
    return *(Col *)(*(uint64_t *)(site + G_PAGES) + ((uint64_t)page << 15) + r.slot * 32ull);
}

// The column under x, z; 0 off the grid.
static int col_at(uintptr_t site, float x, float z, ColRef *ref, Col *c) {
    ColRef (*find)(uintptr_t, uint32_t, float) = fn(COL_FIND);
    int64_t cell = cell_at(site, x, z);
    if (cell < 0) return 0;
    *ref = find(site + G_MAP, (uint32_t)cell, 1e30f);
    *c = col_get(site, *ref);
    return 1;
}

// The materials the shovel leaves: the game's hard and rock ones.
static uint32_t hard(uintptr_t site) { return g_hard_mask(site + MATERIALS) | g_rock_mask(site + MATERIALS); }

// The local player's walker when they are on foot, else 0.
static uintptr_t walker(uintptr_t site) {
    uintptr_t m = ml_controlled(site);
    return m && ml_is_walker(m) ? m : 0;
}

// Takes up to depth m of soil off each column in the disc: its soft layers from the top down, never a hard one or what
// lies under it. The same depth everywhere in the disc, so the ground keeps its shape. Returns the m3 taken.
static float dig(uintptr_t site, float x, float z, float radius, float depth) {
    void (*set)(uintptr_t, uint64_t, uint64_t, const Col *) = fn(COL_SET);
    uint32_t keep = hard(site);
    float cs = *(float *)(site + G_CELL), taken = 0;
    for (float dz = -radius; dz <= radius; dz += cs)
        for (float dx = -radius; dx <= radius; dx += cs) {
            ColRef ref;
            Col c;
            if (dx * dx + dz * dz > radius * radius || !col_at(site, x + dx, z + dz, &ref, &c)) continue;
            float got = 0;
            for (int i = 3; i >= 0 && got < depth; i--) {
                if (c.layer[i] <= 0) continue;
                unsigned m = (c.materials >> (8 * i)) & 0x1f;
                if (keep >> m & 1) break;   // rock: it and all under it stay
                float take = fminf(depth - got, c.layer[i] - (i == 0 ? KEEP : 0));
                if (take <= 0) continue;
                g_material = (int)m;
                c.layer[i] -= take;
                got += take;
            }
            if (got <= 0) continue;
            set(site + G_MAP, ref.id, ref.slot, &c);
            taken += got * cs * cs;
        }
    return taken;
}

// The top soft material at x, z, or the soil last dug; -1 for none.
static int soil_at(uintptr_t site, float x, float z) {
    ColRef ref;
    Col c;
    uint32_t keep = hard(site);
    if (col_at(site, x, z, &ref, &c))
        for (int i = 3; i >= 0; i--) {
            unsigned m = (c.materials >> (8 * i)) & 0x1f;
            if (c.layer[i] > 0 && !(keep >> m & 1)) return (int)m;
        }
    return g_material;
}

// Lays depth m of soil on each column in the disc. Returns the m3 laid.
static float lay(uintptr_t site, float x, float z, float radius, float depth, unsigned material) {
    void (*add)(uintptr_t, float, float, uint32_t, uint64_t) = fn(COL_LAY);
    float cs = *(float *)(site + G_CELL), laid = 0;
    for (float dz = -radius; dz <= radius; dz += cs)
        for (float dx = -radius; dx <= radius; dx += cs) {
            int64_t cell = cell_at(site, x + dx, z + dz);
            if (dx * dx + dz * dz > radius * radius || cell < 0) continue;
            add(site, 1e30f, depth, (uint32_t)cell, material);
            laid += depth * cs * cs;
        }
    return laid;
}

// One bite of the held button. The log gets a line when a button is pressed and when it is let go.
static void use(uintptr_t site, int laying, int first) {
    uintptr_t w = walker(site);
    if (!w) return;
    double p[3], *aim = (double *)(site + AIM);
    ml_pose(w, p);
    float x = (float)aim[0], z = (float)aim[2];
    if (hypotf(x - (float)p[0], z - (float)p[2]) > AIM_MAX) {
        float yaw = ml_yaw(w);
        x = (float)p[0] + REACH * sinf(yaw), z = (float)p[2] + REACH * cosf(yaw);
    }
    float radius = shovel_radius, depth = RATE * EVERY / 60.0f;
    if (first) {
        g_moved = 0;
        ml_log("shovel: %s at %.2f %.2f, radius %.2f, ground %.3f (player at %.2f %.2f)", laying ? "laying" : "digging", x,
               z, radius, ((float (*)(uintptr_t, float, float, float))fn(SURFACE))(site, x, z, 1e30f), p[0], p[2]);
    }
    int soil = laying ? soil_at(site, x, z) : -1;
    if (!laying) g_moved += dig(site, x, z, radius, depth);
    else if (soil >= 0) g_moved += lay(site, x, z, radius, depth, (unsigned)soil);
}

// Clicks and the wheel, from the game's own event queue: an AppKit local monitor sees each event before SDL does and
// can swallow it. Keys are read in src/shovel_ui.cpp, from Dear ImGui.
#define EV_LEFT_DOWN 1
#define EV_LEFT_UP 2
#define EV_RIGHT_DOWN 3
#define EV_RIGHT_UP 4
#define EV_SCROLL 22

// CoreGraphics, deprecated but there: the game hides the pointer while it has the mouse (looking around). A click
// while the pointer shows is the game's own, to take the mouse back after Cmd+Tab, or one in a menu.
extern int CGCursorIsVisible(void);

static void watch_clicks(void) {
    id (^handler)(id) = ^id(id ev) {
        unsigned long long type = ((unsigned long long (*)(id, SEL))objc_msgSend)(ev, sel_registerName("type"));
        if (type == EV_LEFT_UP || type == EV_RIGHT_UP) {   // the button the shovel took: its release is the shovel's too
            int mine = g_held == (type == EV_RIGHT_UP ? 2 : 1);
            if (mine) g_held = 0;
            return mine ? (id)0 : ev;
        }
        if (!(shovel_on && shovel_foot && shovel_mouse_free && !CGCursorIsVisible())) return ev;
        if (type == EV_SCROLL) {   // a notch of a mouse wheel is about 1, a trackpad sends many small steps
            double dy = ((double (*)(id, SEL))objc_msgSend)(ev, sel_registerName("deltaY"));
            shovel_radius = fminf(RADIUS_MAX, fmaxf(RADIUS_MIN, shovel_radius * expf(0.08f * (float)dy)));
        } else
            g_held = type == EV_RIGHT_DOWN ? 2 : 1;
        return (id)0;
    };
    id monitor = ((id (*)(Class, SEL, unsigned long long, id))objc_msgSend)(
        objc_getClass("NSEvent"), sel_registerName("addLocalMonitorForEventsMatchingMask:handler:"),
        1ull << EV_LEFT_DOWN | 1ull << EV_LEFT_UP | 1ull << EV_RIGHT_DOWN | 1ull << EV_RIGHT_UP | 1ull << EV_SCROLL,
        (id)handler);
    if (!monitor) ml_log("shovel: no event monitor, no clicks");
}

// SHOVEL_FAKE=dig|lay (tests/headless/shovel.sh): from the site's 300th step the left (or right) button is held for
// 60 steps with a 1 m disc, then for 60 more with a 4 m one.
static int fake(uintptr_t site) {
    static const char *what;
    static int n;
    if (!what) what = getenv("SHOVEL_FAKE") ? getenv("SHOVEL_FAKE") : "";
    if (!*what || !walker(site) || ++n < 300 || n >= 420) return 0;
    shovel_radius = n < 360 ? 1 : 4;
    return !strcmp(what, "dig") ? 1 : !strcmp(what, "lay") ? 2 : 0;
}

static void step(uintptr_t site) {
    static int watching, was, n;
    shovel_foot = walker(site) != 0;
    if (!watching) {   // here and not at start: AppKit is not up yet when the mod is started
        watching = 1;
        watch_clicks();
    }
    int held = fake(site);
    if (!held) held = shovel_on && shovel_foot ? g_held : 0;
    if (!g_hard_mask) held = 0;   // not this game build: the shovel would not know rock from soil
    if (held && (held != was || ++n % EVERY == 0)) use(site, held == 2, held != was);
    if (!held && was) {
        double *aim = (double *)(site + AIM);
        ml_log("shovel: let go, %.3f m3 moved, ground at the aim %.3f", g_moved, ((float (*)(uintptr_t, float, float, float))fn(SURFACE))(site, (float)aim[0], (float)aim[2], 1e30f));
    }
    was = held;
}

ML_MOD_SWITCHED(int on) {
    if (!on) shovel_on = 0;   // put away: its click monitor then lets every click through
    shovel_ground_switched(on);
}

ML_MOD_START(const char *dir) {
    snprintf(shovel_dir, sizeof shovel_dir, "%s", dir);
    g_slide = ml_slide();
    if (HARD_MASK && !memcmp(fn(HARD_MASK), ML_GAME_VALUE(HARD_CODE, HARD_CODE, HARD_CODE, HARD_CF5E), 16) &&
        !memcmp(fn(ROCK_MASK), ML_GAME_VALUE(ROCK_CODE, ROCK_CODE, ROCK_CODE, ROCK_CF5E), 16))
        g_hard_mask = fn(HARD_MASK), g_rock_mask = fn(ROCK_MASK);
    else
        ml_log("shovel: the game's rock masks are not where they were: the shovel stays off");
    shovel_ground_start();
    ml_on_site_step(step);
    ml_on_frame(shovel_ui_frame);
}
