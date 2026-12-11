// The shovel, an example code mod: its key (9, see shovel_ui.cpp) takes it up, 1-8 put it away. On foot a left click digs a small
// heap of soil where the player aims, the next click lays it down again where they aim then.
//
// Addresses are for Dirt Town 0.2.0 (5c25db8fe242), macOS arm64; docs/REVERSE_ENGINEERING.md says how they were
// found. On another build the loader does not run site steps, so the shovel stays off.
//
// The ground is a grid of columns (site + 0x3700, the "map"): each 32 bytes, a bottom, a material byte per layer
// and up to four layer thicknesses. Digging thins the top layer of each column in a small disc, laying adds a layer
// with the game's own function. Both go through the map's own setter, which the game applies on its next step:
// the ground is redrawn and the soil slumps as the game's own does.
#include "shovel.h"
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <string.h>

// functions (unslid)
#define COL_FIND 0x1005bb868     // ColRef find(Map*, u32 cell, float below): a stacked column, id < 0: the ground's own
#define COL_GROUND 0x1005af098   // Col *ground(Map*, u64 id): the ground's own column of a cell
#define COL_SET 0x1005bba88      // void set(Map*, u64 id, u64 slot, const Col*): applied on the next step
#define COL_LAY 0x1008547e8      // void lay(Site*, float below, float thickness, u32 cell, u64 material)
#define SURFACE 0x100847864      // float surface(Site*, float x, float z, float below)
// site fields
#define MACHINES 0x147c0         // std::vector<Machine*>; each machine's name (std::string) at +8
#define CONTROLLED 0x14b74       // int, the machine the local player controls: on foot their walker
#define AIM 0x9a0               // double x, y, z: the ground point the player aims at
#define MAP 0x3700
#define CELL_SIZE 0x379c         // float, metres
#define GRID_W 0x378c            // int cells
#define GRID_H 0x3790
#define GRID_X0 0x37ac           // int, the grid's first cell in x
#define GRID_Z0 0x37b0
#define PAGE_STRIDE 0x3794       // stacked columns: blocks of 32 x 32 cells, pages of 1024 columns
#define PAGE_TABLE 0x38f0
#define PAGES 0x3928
// walker fields
#define WALKER_POS 0x1480        // double x, y, z
#define WALKER_YAW 0x10f0        // float, radians; ahead is (sin, cos) in x, z

// The shovel's size. ponytail: constants, a [shovel] table in a mod file once someone wants to tune them
#define REACH 1.1f               // metres ahead of the player, when the aim is off
#define AIM_MAX 6.0f             // metres: an aim further away is not the player's (a vehicle's, stale)
#define RADIUS 0.45f             // of the disc dug or laid
#define DEPTH 0.3f               // at the disc's centre; a cone: about 0.06 m3 a scoop
#define KEEP 0.05f               // never thins the bottom layer below this: the shovel does not dig through

typedef struct { uint64_t id; uint32_t slot; } ColRef;
typedef struct { float bottom, unused; uint32_t loose, materials; float layer[4]; } Col;

static uintptr_t g_slide;
volatile int shovel_on, shovel_foot, shovel_mouse_free;
volatile float shovel_load;
char shovel_dir[1024];
static volatile int g_click;   // set by the event monitor, read by the tick: both on the main thread
static unsigned g_material;

static void *fn(uintptr_t addr) { return (void *)(addr + g_slide); }

// The cell under x, z; -1 off the grid.
static int64_t cell_at(uintptr_t site, float x, float z) {
    float cs = *(float *)(site + CELL_SIZE);
    int w = *(int *)(site + GRID_W), h = *(int *)(site + GRID_H);
    int cx = (int)floorf(x / cs) - *(int *)(site + GRID_X0), cz = (int)floorf(z / cs) - *(int *)(site + GRID_Z0);
    return cx < 0 || cz < 0 || cx >= w || cz >= h ? -1 : (int64_t)cx + (int64_t)w * cz;
}

static Col col_get(uintptr_t site, ColRef r) {
    if ((int64_t)r.id < 0) return *((Col * (*)(uintptr_t, uint64_t)) fn(COL_GROUND))(site + MAP, r.id);
    uint32_t lo = (uint32_t)r.id, w = *(uint32_t *)(site + GRID_W), q = lo / w;
    uint32_t block = (q >> 5) * *(uint32_t *)(site + PAGE_STRIDE) + ((lo - q * w) >> 5);
    uint64_t pages = *(uint64_t *)(*(uint64_t *)(site + PAGE_TABLE) + block * 24ull);
    uint32_t page = *(uint32_t *)(pages + (r.id >> 32) * 4);
    return *(Col *)(*(uint64_t *)(site + PAGES) + ((uint64_t)page << 15) + r.slot * 32ull);
}

// The local player's walker when they are on foot, else 0.
static uintptr_t walker(uintptr_t site) {
    uintptr_t *b = *(uintptr_t **)(site + MACHINES), *e = *(uintptr_t **)(site + MACHINES + 8);
    int i = *(int *)(site + CONTROLLED);
    if (!b || i < 0 || i >= e - b || !b[i]) return 0;
    return memcmp((char *)b[i] + 8, "walker", 6) == 0 ? b[i] : 0;   // the name, a short std::string, inline
}

// Thins the top layer of every column in the disc, deepest in the middle. Returns the m3 taken.
static float dig(uintptr_t site, float x, float z) {
    ColRef (*find)(uintptr_t, uint32_t, float) = fn(COL_FIND);
    void (*set)(uintptr_t, uint64_t, uint64_t, const Col *) = fn(COL_SET);
    float cs = *(float *)(site + CELL_SIZE), taken = 0;
    for (float dz = -RADIUS; dz <= RADIUS; dz += cs)
        for (float dx = -RADIUS; dx <= RADIUS; dx += cs) {
            float r = sqrtf(dx * dx + dz * dz);
            int64_t cell = cell_at(site, x + dx, z + dz);
            if (r > RADIUS || cell < 0) continue;
            ColRef ref = find(site + MAP, (uint32_t)cell, 1e30f);
            Col c = col_get(site, ref);
            float want = DEPTH * (1 - r / RADIUS), got = 0;
            for (int i = 3; i >= 0 && got < want; i--) {   // from the top layer down: soil laid is a thin layer
                float take = fminf(want - got, c.layer[i] - (i == 0 ? KEEP : 0));
                if (take <= 0) continue;
                if (taken == 0 && got == 0) g_material = (c.materials >> (8 * i)) & 0x1f;
                c.layer[i] -= take;
                got += take;
            }
            if (got <= 0) continue;
            set(site + MAP, ref.id, ref.slot, &c);
            taken += got * cs * cs;
        }
    return taken;
}

// Lays m3 of the shovel's material in the disc, as a cone.
static void lay(uintptr_t site, float x, float z, float m3) {
    void (*add)(uintptr_t, float, float, uint32_t, uint64_t) = fn(COL_LAY);
    float cs = *(float *)(site + CELL_SIZE), sum = 0;
    for (int pass = 0; pass < 2; pass++)
        for (float dz = -RADIUS; dz <= RADIUS; dz += cs)
            for (float dx = -RADIUS; dx <= RADIUS; dx += cs) {
                float r = sqrtf(dx * dx + dz * dz), wgt = 1 - r / RADIUS;
                int64_t cell = cell_at(site, x + dx, z + dz);
                if (r > RADIUS || cell < 0) continue;
                if (pass == 0) sum += wgt;
                else add(site, 1e30f, m3 * wgt / sum / (cs * cs), (uint32_t)cell, g_material);
            }
}

static void use(uintptr_t site) {
    uintptr_t w = walker(site);
    if (!w) return;
    double *p = (double *)(w + WALKER_POS), *aim = (double *)(site + AIM);
    float x = (float)aim[0], z = (float)aim[2];
    const char *where = "aim";
    if (hypotf(x - (float)p[0], z - (float)p[2]) > AIM_MAX) {
        float yaw = *(float *)(w + WALKER_YAW);
        x = (float)p[0] + REACH * sinf(yaw), z = (float)p[2] + REACH * cosf(yaw);
        where = "ahead, the aim is off";
    }
    if (shovel_load > 0) {
        lay(site, x, z, shovel_load);
        ml_log("shovel: laid %.3f m3 of material %u at %.2f %.2f (%s; player at %.2f %.2f)", shovel_load, g_material, x, z,
               where, p[0], p[2]);
        shovel_load = 0;
    } else {
        shovel_load = dig(site, x, z);
        ml_log("shovel: dug %.3f m3 of material %u at %.2f %.2f (%s; player at %.2f %.2f)", shovel_load, g_material, x, z,
               where, p[0], p[2]);
    }
}

// Clicks, from the game's own event queue: an AppKit local monitor sees each event before SDL does and can
// swallow it. Keys are read in src/shovel_ui.cpp, from Dear ImGui.
#define EV_LEFT_DOWN 1
#define EV_KEY_DOWN 10
#define KEY_1 18   // macOS key code of "1"

static id msg(id to, const char *sel) { return ((id (*)(id, SEL))objc_msgSend)(to, sel_registerName(sel)); }

// CoreGraphics, deprecated but there: the game hides the pointer while it has the mouse (looking around). A click
// while the pointer shows is the game's own, to take the mouse back after Cmd+Tab, or one in a menu.
extern int CGCursorIsVisible(void);

static void watch_clicks(void) {
    id (^handler)(id) = ^id(id ev) {
        if (shovel_on && shovel_foot && shovel_mouse_free && !CGCursorIsVisible()) {
            g_click = 1;
            return (id)0;
        }
        return ev;
    };
    id monitor = ((id (*)(Class, SEL, unsigned long long, id))objc_msgSend)(
        objc_getClass("NSEvent"), sel_registerName("addLocalMonitorForEventsMatchingMask:handler:"), 1ull << EV_LEFT_DOWN,
        (id)handler);
    if (!monitor) ml_log("shovel: no event monitor, no clicks");
}

// ponytail: the default key of player.belt_none; read bindings.toml if someone rebinds it
void shovel_hands_free(void) {
    id app = msg((id)objc_getClass("NSApplication"), "sharedApplication"), win = msg(app, "keyWindow");
    if (!win) return;
    long num = ((long (*)(id, SEL))objc_msgSend)(win, sel_registerName("windowNumber"));
    id one = ((id (*)(Class, SEL, const char *))objc_msgSend)(objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), "1");
    for (unsigned long type = EV_KEY_DOWN; type <= EV_KEY_DOWN + 1; type++) {   // down, then up (11)
        typedef struct { double x, y; } Pt;
        id ev = ((id (*)(Class, SEL, unsigned long, Pt, unsigned long, double, long, id, id, id, BOOL, unsigned short))objc_msgSend)(
            objc_getClass("NSEvent"),
            sel_registerName("keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:"
                             "charactersIgnoringModifiers:isARepeat:keyCode:"),
            type, (Pt){0, 0}, 0, 0.0, num, (id)0, one, one, NO, KEY_1);
        ((void (*)(id, SEL, id, BOOL))objc_msgSend)(app, sel_registerName("postEvent:atStart:"), ev, NO);
    }
}

static void step(uintptr_t site) {
    static int watching;
    shovel_foot = walker(site) != 0;
    if (!watching) {   // here and not at start: AppKit is not up yet when the mod is started
        watching = 1;
        watch_clicks();
    }
    if (g_click) {
        g_click = 0;
        use(site);
    }
}

ML_MOD_SWITCHED(int on) {
    if (!on) shovel_on = 0;   // put away: its click monitor then lets every click through
}

ML_MOD_START(const char *dir) {
    snprintf(shovel_dir, sizeof shovel_dir, "%s", dir);
    g_slide = ml_slide();
    ml_on_site_step(step);
    ml_on_frame(shovel_ui_frame);
}
