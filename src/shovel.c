// The shovel: key 9 takes it up (1-8 put it away), a left click on foot digs a small heap of soil just ahead of
// the player, the next click lays it down again just ahead of the player.
//
// Addresses are for Dirt Town 0.2.0 (5c25db8fe242), macOS arm64; docs/REVERSE_ENGINEERING.md says how they were
// found. Nothing is hooked on another build: the site tick's first bytes are checked first.
//
// The ground is a grid of columns (site + 0x3700, the "map"): each 32 bytes, a bottom, a material byte per layer
// and up to four layer thicknesses. Digging thins the top layer of each column in a small disc, laying adds a layer
// with the game's own function. Both go through the map's own setter, which the game applies on its next step:
// the ground is redrawn and the soil slumps as the game's own does.
#include "loader.h"
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <string.h>

// functions (unslid)
#define SITE_TICK 0x1009fe8f0    // void tick(Site*)
#define COL_FIND 0x1005bb868     // ColRef find(Map*, u32 cell, float below): a stacked column, id < 0: the ground's own
#define COL_GROUND 0x1005af098   // Col *ground(Map*, u64 id): the ground's own column of a cell
#define COL_SET 0x1005bba88      // void set(Map*, u64 id, u64 slot, const Col*): applied on the next step
#define COL_LAY 0x1008547e8      // void lay(Site*, float below, float thickness, u32 cell, u64 material)
#define SURFACE 0x100847864      // float surface(Site*, float x, float z, float below)
// site fields
#define MACHINES 0x147c0         // std::vector<Machine*>; each machine's name (std::string) at +8
#define CONTROLLED 0x14b74       // int, the machine the local player controls: on foot their walker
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
#define REACH 1.1f               // metres ahead of the player
#define RADIUS 0.45f             // of the disc dug or laid
#define DEPTH 0.3f               // at the disc's centre; a cone: about 0.06 m3 a scoop
#define KEEP 0.05f               // never thins a layer below this: one layer, the shovel does not dig through

static const uint8_t TICK_PROLOGUE[16] = {0xef, 0x3b, 0xb6, 0x6d, 0xed, 0x33, 0x01, 0x6d,
                                          0xeb, 0x2b, 0x02, 0x6d, 0xe9, 0x23, 0x03, 0x6d};

typedef struct { uint64_t id; uint32_t slot; } ColRef;
typedef struct { float bottom, unused; uint32_t loose, materials; float layer[4]; } Col;

static void (*g_tick)(uintptr_t site);
static uintptr_t g_slide;
static volatile int g_on, g_click;   // set by the event monitor, read by the tick: both on the main thread
static volatile int g_foot;          // set by the tick: the player is on foot
static float g_load;                 // m3 on the shovel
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
            int top = 3;
            while (top >= 0 && c.layer[top] <= 0) top--;
            if (top < 0) continue;
            float take = fminf(DEPTH * (1 - r / RADIUS), c.layer[top] - KEEP);
            if (take <= 0) continue;
            if (taken == 0) g_material = (c.materials >> (8 * top)) & 0x1f;
            c.layer[top] -= take;
            set(site + MAP, ref.id, ref.slot, &c);
            taken += take * cs * cs;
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
    double *p = (double *)(w + WALKER_POS);
    float yaw = *(float *)(w + WALKER_YAW);
    float x = (float)p[0] + REACH * sinf(yaw), z = (float)p[2] + REACH * cosf(yaw);
    if (g_load > 0) {
        lay(site, x, z, g_load);
        ml_log("shovel: laid %.3f m3 of material %u at %.2f %.2f", g_load, g_material, x, z);
        g_load = 0;
    } else {
        g_load = dig(site, x, z);
        ml_log("shovel: dug %.3f m3 of material %u at %.2f %.2f", g_load, g_material, x, z);
    }
}

// Keys and clicks, from the game's own event queue: an AppKit local monitor sees each event before SDL does
// and can swallow it. ponytail: hard keys, read [player.belt_*] from bindings.toml if anyone rebinds the belt
enum { KEY_1 = 18, KEY_2 = 19, KEY_3 = 20, KEY_4 = 21, KEY_5 = 23, KEY_6 = 22, KEY_7 = 26, KEY_8 = 28, KEY_9 = 25 };
enum { EV_LEFT_DOWN = 1, EV_KEY_DOWN = 10 };

static void watch_events(void) {
    id (^handler)(id) = ^id(id ev) {
        unsigned long type = ((unsigned long (*)(id, SEL))objc_msgSend)(ev, sel_registerName("type"));
        if (type == EV_KEY_DOWN) {
            unsigned short key = ((unsigned short (*)(id, SEL))objc_msgSend)(ev, sel_registerName("keyCode"));
            if (key == KEY_9) {
                if (!g_on) ml_log("shovel: taken up");
                g_on = 1;
                return (id)0;
            }
            if (g_on && (key == KEY_1 || key == KEY_2 || key == KEY_3 || key == KEY_4 || key == KEY_5 || key == KEY_6 ||
                         key == KEY_7 || key == KEY_8)) {
                g_on = 0;
                ml_log("shovel: put away");
            }
        } else if (type == EV_LEFT_DOWN && g_on && g_foot) {
            g_click = 1;
            return (id)0;
        }
        return ev;
    };
    id monitor = ((id (*)(Class, SEL, unsigned long long, id))objc_msgSend)(
        objc_getClass("NSEvent"), sel_registerName("addLocalMonitorForEventsMatchingMask:handler:"),
        (1ull << EV_LEFT_DOWN) | (1ull << EV_KEY_DOWN), (id)handler);
    ml_log(monitor ? "shovel: key 9 takes it up, a left click digs or lays" : "shovel: no event monitor, no keys");
}

static void tick_hook(uintptr_t site) {
    static int watching;
    g_tick(site);
    g_foot = walker(site) != 0;
    if (!watching) {   // here and not at load: AppKit is not up yet when the loader is loaded
        watching = 1;
        watch_events();
    }
    if (g_click) {
        g_click = 0;
        use(site);
    }
    ml_devcmd_tick(site);
}

void ml_shovel_init(void) {
    g_slide = ml_slide();
    ml_hook(SITE_TICK + g_slide, TICK_PROLOGUE, (void *)tick_hook, (void **)&g_tick);
}
