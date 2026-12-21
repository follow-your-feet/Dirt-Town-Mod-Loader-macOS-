// Autopilot, a code mod: road networks of sticks, and haul jobs that machines work on their own over them.
//
// A tool in slot 0 of the belt, used as the game's grade sticks: on foot, a stick goes where the player aims, a left
// click sets it, joined to the selected stick; F held removes one, Tab goes to the next network. Its window shows
// beside that (Alt held gives it the mouse pointer):
// - Road networks, each in its colour. One picked: its name and colour, and for the selected stick how each of its
//   stretches is driven, each way: forward, backing up, or not at all.
// - Jobs. "Haul material": a load stick and an unload stick, striped in the job's colour, each driven up to forward
//   or backing up; the machines; the load in tonnes a hauler waits for. Started, each machine is put at the load stick
//   and shuttles: loads, drives over the networks to the unload stick, tips, drives back. The two ways show in the
//   job's colour beside the stretches while the tool is in hand. "Load material": an excavator digs an area into a
//   haul job's haulers. "Grade": a dozer cuts and fills the ground to the game's own grade sticks of one colour, a
//   road (lanes wide) or a plane, so many cm a pass; spoil goes into low spots on the way, else onto piles beside.
// Each site has its own networks and jobs (autopilot-<site>.txt); the site's name comes from the game's own log.
//
// Dirt Town 0.2.x beta and staging3, macOS arm64; docs/REVERSE_ENGINEERING.md, "Machines", says how it was found. Every machine
// class has a vtable; slot 0x18 is step(machine, ctx, const Input *, dt), one tick with the driver's input record.
// The autopilot puts its own step there: for the machines it drives it changes the record before the class's step
// reads it.
#include "macloader.h"
#include "imgui.h"
#include <ctype.h>
#include <glob.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SLOT_STEP 3
#define IN_SIZE 0xe4
#define IN_THROTTLE 0x00     // -1..1, forward > 0
#define IN_STEER 0x04        // -1..1, left > 0; on a hauler left turns the yaw down
#define IN_LIFT 0x08         // the bed's tip on a hauler

#define IN_BRAKE 0x10
#define IN_HANDBRAKE 0x14
#define IN_TRACK_L 0x30      // crawlers: each track -1..1
#define IN_TRACK_R 0x34
#define HAULER_PAYLOAD ML_GAME_VALUE(0x13ac, 0x13ac, 0x13ec, 0x140c)   // hauler: float, kg in the bed (the game's "hauler tip .. payload_kg" debug line)
#define STEER_STATE ML_GAME_VALUE(0x1780, 0x17e0, 0x1820, 0x1840)   // hauler: -> its steering, the angle now at +0x28 (rad) (0x100234fa8)
#define STEER_CFG ML_GAME_VALUE(0x1158, 0x1158, 0x1198, 0x11b8)   // hauler: -> its settings, steer_max_deg at STEER_MAX
#define STEER_MAX ML_GAME_VALUE(0x804, 0x804, 0x814, 0x814)
#define MODE ML_GAME_VALUE(0xca4, 0xca4, 0xcd4, 0xcd4)   // machine: its engine (0 off, 1 cranking, 2 running), saved with the site; a hauler takes its
                         // steering only at 2 (0x100234fe8)
#define SITE_HAULERS ML_GAME_VALUE(0x10ca8, 0x10ef0, 0x10f50, 0x11230)    // site: the site's haulers, a pointer to {machine **begin, **end} (0x1008895ac)
#define SITE_EXCAVATORS ML_GAME_VALUE(0x10cc0, 0x10f08, 0x10f68, 0x11248) // site: its excavators, the same way (0x100889620; the debug dump's "joints slew ..")
#define SITE_LOADERS ML_GAME_VALUE(0x10b78, 0x10dc0, 0x10e20, 0x11100)    // site: its wheel loaders (0x100889368; "joints lift %.3f tilt %.3f")
#define SITE_DOZERS ML_GAME_VALUE(0x10c90, 0x10ed8, 0x10f38, 0x11218)     // site: its dozers (0x100889bb0, the debug dump)
#define GRADE_HOLD ML_GAME_VALUE(0x5b4, 0x5b4, 0x5e4, 0x5e4)   // machine: u8, the game's own grade hold on (the dump's "grade_hold holding")
#define EXC_JOINTS ML_GAME_VALUE(0x1284, 0x1804, 0x1844, 0x1864)       // excavator: float rad, slew, boom, stick, bucket, thumb (the same dump)
#define EXC_HOUSE_FWD ML_GAME_VALUE(0x11e0, 0x1760, 0x17a0, 0x17c0)    // excavator: float x, y, z, its house's forward, world (0x1001ea908 each step)
#define EXC_PIN ML_GAME_VALUE(0x1260, 0x17e0, 0x1820, 0x1840)          // excavator: double x, y, z, the stick's end (the bucket's pin), world (the same)
#define EXC_HOUSE_UP ML_GAME_VALUE(0x11d0, 0x1750, 0x1790, 0x17b0)   // excavator: float x, y, z, its house's up, world (the same): how far it leans
#define EXC_LIP ML_GAME_VALUE(0x1960, 0x1b20, 0x1b60, 0x1b80)        // excavator: double x, y, z, the bucket's cutting edge, world (the same: the bucket's
                                // point at +0x1980 and its axis times [bucket] lip_z, spec +0x12fc)
#define IN_TILT 0x0c            // an excavator's step (0x1001f43fc) takes reach, slew, lift and tilt from the record;
#define IN_SLEW 0x18            // by the game's key names excavator.stick, .slew, .lift (boom) and .curl (bucket).
#define IN_REACH 0x1c           // Which moves which, and which way: measured, see dig().

#define VERT_ACC 1.5f        // m/s²: up or down, where the ground's slope changes (a dip, a crest), at curve_speed 1
#define DEC 2.0f             // m/s²: how hard it plans to slow down before a bend or a stop
#define REV_MAX 2.5f         // m/s backing up
#define ENTRY_MAX 80.0f      // m: a stick or machine farther than this from every network stick drives straight
#define CLEAR 8.0f           // m: another of the jobs' machines this close to a load stick has it taken
#define POLE 2.2f            // m: a stick's height
#define MAX_NETS 16
#define MAX_NODES 2048
#define MAX_LINKS 4096
#define MAX_JOBS 32
#define MAX_DRIVES 32
#define MAX_PATH 1024
#define LEAVE_TICKS 300      // full at the load stick: 5 s until it leaves, to get the bucket out of the way
#define STUCK_NEAR 15.0f     // m from the unload stick: stuck there (no 0.3 m nearer in STUCK_S), it tips where it is
#define STUCK_S 6.0f
#define BLOCK_S 3.0f         // s with the throttle open and no headway: blocked; then it stands BLOCK_WAIT s, tries again
#define BLOCK_WAIT 5.0f
#define OBST_GAP 3.0f        // m: it stops this short of a machine or someone on its way
#define OBST_REPLAN 8.0f     // s standing for them: a way round them
#define TIP_TICKS 780        // tipping: bed up 4 s, shaken with it up 4 s (the rest slides off), down 5 s

typedef uint64_t (*StepFn)(void *, void *, void *, double);
struct Net { char name[32]; float col[3]; };
struct Node { float x, y, z; int net, turn; };   // turn: where the gear changes, the side it turns round to
                                                 // (0 either, 1 left, 2 right)
struct Link { int a, b; unsigned char g[2]; };   // g[0] a to b, g[1] b to a: 0 no, 1 forward, 2 backed up, 3 either
struct Stick { float x, y, z; int set, back; float yaw; int turn; };   // a job's stick; back: driven up to backing up;
                                                            // yaw: the machine's on it, NAN: from the network
enum { RUNNING, PAUSED, STOPPED };   // a job: paused, its machines stand and go on; stopped, they start at the load stick
#define MAX_AREA 64
enum { HAUL, LOAD, GRADE };
// A job. Haul: st[0] the load stick, st[1] the unload stick. Load: digs the area inside the game's grade sticks of
// colour garea, in the order placed, down to the plane through their marks (pl: y = pl[0] + pl[1] x + pl[2] z), into
// the haulers of haul job target as they stand at its load stick; area: those sticks as read each step (x, mark, z,
// the ground there now). Grade: a dozer cuts and fills the ground to the game's own grade sticks of colour garea (a
// road lanes wide), depth at most a pass.
struct Job {
    char name[32]; float col[3]; int paused; float fill_t; Stick st[2];
    int type, target; float depth; int na; float area[MAX_AREA][4], pl[3];
    int garea, lanes;
};
struct Way { float x, z; int rev; float y; };     // a planned point; rev: the stretch to it is backed up; y: ground
enum { SPAWN, TO_LOAD, LOADING, TO_UNLOAD, TIPPING, DIGGING, GRADING };
// An excavator's dig cycle, over and over: a stroke picked (a bearing, from far in to near, from the ground as it
// lies), swung there with the bucket open over its far end, the edge in, dragged in a cut deep, curled shut, lifted;
// a hauler at the load stick waited for, swung over its bed, tipped out.
enum { D_PICK, D_READY, D_DRAG, D_CURL, D_LIFT, D_WAIT, D_SWING, D_DUMP, D_DONE };
#define DIG_N 21   // a stroke's ground, sampled each DIG_DR from R_NEAR out
struct Bed { float t, n, kg; };    // a hauler's bed, to whoever loads it: its t as the last bucket went in, that
                                   // bucket's grains; t a grain
struct Dig {
    int step, t, stall;             // ticks in the step; times the cut was raised for no headway
    float yaw, r0, r1;              // the stroke: its bearing from the machine, from r0 in to r1
    float g0[DIG_N], cy[DIG_N];     // the ground along it as picked, and the cut's height under it
    float dz, up, vol, sr, t0;      // the cut raised by; the lean as it began; m³ cut so far; the nearest the edge
    float cr, ct, ey;               // the edge's reach, floor angle and height as the scoop began
    int in;                         // scooping: tipped in, now tucked in and curled shut
    int n, nb;                      // grains in the bucket, lifted; buckets tipped out
    Bed bed;
    float lr30, ly30, px, py;       // came; the hauler's t, tipping; the edge half a second ago; the pin, the cut done
};
// A dozer's grading: the push it works, as legs: each a line of points a metre apart, driven forward or backed up
// (rev), the blade raised or (blade) its edge on bt there (NAN: on the ground, carrying what it has). Piles: where it
// left spoil, to fill from later (ponytail: not saved; lost with a restart).
#define MAX_NEXT 160
enum { W_PICK, W_GO, W_FILL, W_CURL, W_BACK, W_WAIT, W_HAUL, W_DUMP, W_AWAY, W_DONE, W_RETRY };
struct Wl {                         // a wheel loader's cycle
    int step, t, n;                 // ticks in the step; grains in the bucket as it was curled
    uintptr_t bk;                   // its bucket (a machine of its own)
    float ax, az, ux, uz;           // where it goes into the heap and which way; to a hauler: ux, uz from the bed to it
    float sx, sz, t0, ti, still;    // where the step began; the hauler's t, tipping; throttle integral; s standing
    int nb;                         // buckets tipped out
    Bed bed;
    int turned, tries;              // backed round once for this heap: then on, however it stands; times at the bed again
    float fx, fz, bx, bz;           // backing: the point its front turns to; the bed its path is planned to
    Way nxt[MAX_NEXT];              // the way after this one (to the hauler, or back to the heap), for the preview
    int nnxt;
};
#define MAX_BT 160
struct GLeg { int n, rev, blade; float x[MAX_BT], z[MAX_BT], bt[MAX_BT]; };
struct Pile { float x, z, base; };   // base: the ground there before
enum { G_CAL, G_RUN };
struct Grade {
    int step, t, need, wait, nleg, leg, i, pivot, strip, flat, fflat, npile, done;
    float tsg, fsg, x0, z0, yaw0, px, pz, boff, stall, stuck, last, flast;   // tsg: 1 when the tracks' steer > 0 turns the
    uint64_t skip;                                                    // yaw down; fsg: -1 when they drive backwards
    GLeg legs[4];                                                     // skip: strips given up on, no headway there
    Pile pile[16];
};
struct Drive {                                    // a machine working a job
    uintptr_t m;
    int idx, job, phase, go, replan, fell;        // idx: its place in the site's machines, to find it again
    char kind[16];                                // its class: only one of that kind is taken for it
    Way path[MAX_PATH];
    int np, i, prv, wait, turn, full;             // path point approached and the one before; ticks at a stick
    float px, pz, py, travel, ix, iz, sx, sz, st;   // last position and yaw, throttle integral, sideways correction;
                                                    // a shunt's start and seconds
    float radius;                                   // m: the turns it drives at full lock, measured (logged)
    float load, load0, best, stuck;                 // t in the bed (-1 none) and as it began tipping; the nearest
                                                    // it came to the unload stick, seconds since
    int leave;                                      // ticks until it leaves the load stick, full
    int blocked;                                    // 1 something in the way, 2 too steep: it waits, a line says so
    float bt, bw;                                   // s: no headway with the throttle open; left to wait, blocked
    char status[96];
    int retry;                                      // plans made again, stuck short of the load stick
    float ow;                                       // s standing for a machine in the way
    float vx, vz;                                   // m/s: its speed, smoothed
    Dig dg;                                         // a load job's excavator
    Wl wl;                                          // a load job's wheel loader
    Grade gr;                                       // a grade job's dozer
};

static Net nets[MAX_NETS];
static Node nodes[MAX_NODES];
static Link links[MAX_LINKS];
static Job jobs[MAX_JOBS];
static Drive drives[MAX_DRIVES];
static int nnet, nn, nl, nj, nd;

static char g_dir[1024], g_site_name[64];   // g_site_name: "" until the game's log names the site
static uintptr_t g_cur;                     // the machine the player controls
static double g_dt = 1.0 / 60;
static int g_off;                           // the mod switched off in the game: machines left alone
static float s_max_kmh = 40, s_curve = 1.0f, s_steer = 6.0f;
static struct { void **vt; StepFn orig; } g_vts[64];   // one original step per machine class seen
static int g_nvt;

static const float PALETTE[8][3] = {{0.98f, 0.78f, 0.12f}, {0.22f, 0.76f, 0.96f}, {0.96f, 0.36f, 0.30f},
                                    {0.46f, 0.86f, 0.36f}, {0.76f, 0.46f, 0.96f}, {1.00f, 0.56f, 0.16f},
                                    {0.96f, 0.46f, 0.76f}, {0.36f, 0.96f, 0.80f}};

struct Pose { double x, y, z; };
static Pose pose(uintptr_t m) { double p[3]; ml_pose(m, p); return {p[0], p[1], p[2]}; }
static float wrap(float a) { while (a > M_PI) a -= 2 * M_PI; while (a < -M_PI) a += 2 * M_PI; return a; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float dxz(float ax, float az, float bx, float bz) { return hypotf(ax - bx, az - bz); }
static void kind(uintptr_t m, char out[16]) {   // the machine's class name ("hauler")
    const char *s = (const char *)m + 8;
    int i = 0;
    for (; i < 15 && (isalnum((unsigned char)s[i]) || s[i] == '_'); i++) out[i] = s[i];
    out[i] = 0;
    if (i < 2) out[0] = 0;   // not a name (a machine without one keeps other bytes there)
}

static uintptr_t g_site;

// What the frame shows, taken in the site's step: the frame never touches the game's objects, which may be gone by
// then (leaving a site frees its machines before the next frame).
#define AIM ML_GAME_VALUE(0x9a0, 0x9a0, 0x9c0, 0x9e0)   // site: double x, y, z, the ground point the player aims at (docs, "The aim")
#define AIM_MAX 12.0f   // m: an aim further from the player is stale; the stick goes 2 m ahead of them then
struct Mach { uintptr_t m; char kind[16]; int type; };   // m only compared, never read, in the frame; type: M_HAULER ...
static Mach g_mach[256];
static int g_nmach, g_foot, g_aim_ok, g_seat_ok;   // g_foot: the player walks; g_seat_ok: sits in a machine
static float g_aim[3], g_seat[4];                 // g_seat: that machine's x, y, z and yaw (its middle's line)

static const char *kind_of(uintptr_t m) {
    static char c[16];
    kind(m, c);
    return c[0] ? c : "machine";
}

// Whether a machine is in one of the site's lists of a kind (SITE_HAULERS, ...), as the game's own debug dump checks.
static int in_list(uintptr_t m, int off) {
    uintptr_t v = g_site ? *(uintptr_t *)(g_site + off) : 0;
    size_t n = v ? ml_vec_n(v, sizeof(uintptr_t)) : 0;
    for (size_t i = 0; i < n; i++)
        if ((*(uintptr_t **)v)[i] == m) return 1;
    return 0;
}
enum { M_OTHER, M_HAULER, M_EXCAVATOR, M_LOADER, M_DOZER };
static int mtype(uintptr_t m) {
    return in_list(m, SITE_HAULERS) ? M_HAULER : in_list(m, SITE_EXCAVATORS) ? M_EXCAVATOR : in_list(m, SITE_LOADERS) ? M_LOADER
         : in_list(m, SITE_DOZERS) ? M_DOZER : M_OTHER;
}

// The game's grade sticks (belt slot 5), read in the site's step for the frame and the dozers: 8 colours, each a road
// or a plane (pad), each stick with a mark, the height wanted there. docs/REVERSE_ENGINEERING.md, "Grade sticks".
#define SITE_GRADE ML_GAME_VALUE(0x14c8, 0x14c8, 0x14e8, 0x1508)   // site: 8 areas, 0x20 each: u8 road (1) or pad (0), u32 next id, std::vector<GStick>
#define SITE_GRADE_COL ML_GAME_VALUE(0x124c, 0x124c, 0x126c, 0x128c)   // site: float r, g, b per area
#define MAX_GS 256             // the game's own limit of sticks in an area
struct GStick { float x, z, mark, foot; int32_t steps; uint32_t id; };   // 0x18 bytes, as the game keeps them
struct GArea { int road, n; float col[3], x[MAX_GS], z[MAX_GS], y[MAX_GS]; };   // y: the mark; in the order placed
static GArea g_ga[8];

static void read_grade(uintptr_t site) {
    for (int a = 0; a < 8; a++) {
        GArea &g = g_ga[a];
        const uint8_t *b = (const uint8_t *)site + SITE_GRADE + 0x20 * a;
        const GStick *s0 = *(GStick *const *)(b + 8);
        size_t bytes = ml_vec_n((uintptr_t)b + 8, sizeof(GStick)) * sizeof(GStick);
        static uint32_t id[MAX_GS];
        g.n = 0, g.road = b[0] == 1;
        memcpy(g.col, (const void *)(site + SITE_GRADE_COL + 12 * a), sizeof g.col);
        if (bytes % sizeof(GStick) || bytes / sizeof(GStick) > MAX_GS) continue;   // not the layout looked for
        for (size_t i = 0; i < bytes / sizeof(GStick); i++) {   // by id: the order placed
            const GStick &s = s0[i];
            if (!isfinite(s.x) || !isfinite(s.z) || !isfinite(s.mark)) continue;
            int k = g.n++;
            for (; k > 0 && id[k - 1] > s.id; k--) id[k] = id[k - 1], g.x[k] = g.x[k - 1], g.z[k] = g.z[k - 1], g.y[k] = g.y[k - 1];
            id[k] = s.id, g.x[k] = s.x, g.z[k] = s.z, g.y[k] = s.mark;
        }
    }
}

// Tonnes in a hauler's bed, -1 for other machines.
static float payload_t(uintptr_t m) {
    if (!in_list(m, SITE_HAULERS)) return -1;
    float kg = *(float *)(m + HAULER_PAYLOAD);
    return kg >= 0 && kg < 1e6f ? kg / 1000 : -1;
}

static int machine_index(uintptr_t m) {
    size_t n;
    uintptr_t *b = g_site ? ml_machines(g_site, &n) : 0;
    for (size_t i = 0; b && i < n; i++) if (b[i] == m) return (int)i;
    return -1;
}

static float ground(float x, float z, float fallback) {
    float y = g_site ? ml_ground(g_site, x, z) : NAN;
    return isfinite(y) ? y : fallback;
}

// Whether there is ground at x, z: off the map there is none (always, without a site).
static bool on_map(float x, float z) { return !g_site || isfinite(ground(x, z, NAN)); }

// ---- the site's networks and jobs: autopilot-<site>.txt ----

static int g_ver;   // counts changes: the route previews are planned again when it moves

static void save(void) {
    char p[1200];
    g_ver++;
    if (!g_site_name[0]) return;
    snprintf(p, sizeof p, "%s/autopilot-%s.txt", g_dir, g_site_name);
    FILE *f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < nnet; i++)
        fprintf(f, "net %.3f %.3f %.3f %s\n", nets[i].col[0], nets[i].col[1], nets[i].col[2], nets[i].name);
    for (int i = 0; i < nn; i++)
        fprintf(f, "n %d %.2f %.2f %.2f %d\n", nodes[i].net, nodes[i].x, nodes[i].y, nodes[i].z, nodes[i].turn);
    for (int i = 0; i < nl; i++) fprintf(f, "l %d %d %d %d\n", links[i].a, links[i].b, links[i].g[0], links[i].g[1]);
    for (int i = 0; i < nj; i++) {
        const Job &j = jobs[i];
        fprintf(f, "job %.3f %.3f %.3f %d %.1f", j.col[0], j.col[1], j.col[2], j.paused, j.fill_t);
        for (int s = 0; s < 2; s++)
            fprintf(f, " %.2f %.2f %.2f %d %d %.4f", j.st[s].x, j.st[s].y, j.st[s].z, j.st[s].set, j.st[s].back, j.st[s].yaw);
        fprintf(f, " %s\njt %d %d\n", j.name, j.st[0].turn, j.st[1].turn);
        if (j.type == LOAD) fprintf(f, "jl %d\njla %d\n", j.target, j.garea);
        if (j.type == GRADE) fprintf(f, "jg %d %.3f %d\n", j.garea, j.depth, j.lanes);
    }
    // ponytail: a machine is found again by its place in the site's machines; by more if that turns out to move
    for (int i = 0; i < nd; i++)
        fprintf(f, "m %d %d %s\n", drives[i].job, drives[i].m ? machine_index(drives[i].m) : drives[i].idx,
                drives[i].kind[0] ? drives[i].kind : "-");
    fclose(f);
}

static int add_net(void) {
    if (nnet == MAX_NETS) return -1;
    Net &n = nets[nnet];
    snprintf(n.name, sizeof n.name, "Network %d", nnet + 1);
    memcpy(n.col, PALETTE[nnet % 8], sizeof n.col);
    return nnet++;
}

static int add_job(int type) {
    if (nj == MAX_JOBS) return -1;
    Job &j = jobs[nj];
    memset(&j, 0, sizeof j);
    snprintf(j.name, sizeof j.name, type == LOAD ? "Load %d" : type == GRADE ? "Grade %d" : "Haul %d", nj + 1);
    memcpy(j.col, PALETTE[(nj + 4) % 8], sizeof j.col);
    j.paused = STOPPED, j.fill_t = 20, j.st[0].yaw = j.st[1].yaw = NAN;
    j.type = type, j.target = -1, j.depth = type == GRADE ? 0.1f : 1, j.lanes = 2;
    for (int a = 7; a >= 0; a--) if (g_ga[a].n) j.garea = a;   // the first colour with sticks
    for (int k = nj - 1; type == LOAD && k >= 0 && j.target < 0; k--) if (jobs[k].type == HAUL) j.target = k;   // the last
    return nj++;                                                                                                // haul job
}

static void load(void) {
    char p[1200], line[512];
    nnet = nn = nl = nj = nd = 0;
    snprintf(p, sizeof p, "%s/autopilot-%s.txt", g_dir, g_site_name);
    FILE *f = g_site_name[0] ? fopen(p, "r") : 0;
    int old = 0;
    if (!f && g_site_name[0]) {   // the first autopilot's network-<site>.txt: one network
        snprintf(p, sizeof p, "%s/network-%s.txt", g_dir, g_site_name);
        if ((f = fopen(p, "r"))) old = 1, add_net();
    }
    while (f && fgets(line, sizeof line, f)) {
        Net n;
        Node v;
        Job j;
        int a, b, g0, g1, t;
        line[strcspn(line, "\n")] = 0;
        memset(&j, 0, sizeof j);
        v.turn = 0;
        if (old && nn < MAX_NODES && sscanf(line, "n %f %f %f %d", &v.x, &v.y, &v.z, &t) == 4) v.net = 0, nodes[nn++] = v;
        else if (!old && nn < MAX_NODES && sscanf(line, "n %d %f %f %f %d", &v.net, &v.x, &v.y, &v.z, &v.turn) >= 4 && v.net >= 0 &&
                 v.net < nnet)
            nodes[nn++] = v;
        else if (nl < MAX_LINKS && sscanf(line, "l %d %d %d %d", &a, &b, &g0, &g1) == 4 && a >= 0 && b >= 0 &&
                 a < nn && b < nn && a != b)
            links[nl++] = {a, b, {(unsigned char)g0, (unsigned char)g1}};
        else if (nnet < MAX_NETS && sscanf(line, "net %f %f %f %31[^\n]", &n.col[0], &n.col[1], &n.col[2], n.name) == 4)
            nets[nnet++] = n;
        else if (nj < MAX_JOBS &&   // each stick's yaw: none in files from before it had one ("nan" reads as NAN)
                 (sscanf(line, "job %f %f %f %d %f %f %f %f %d %d %f %f %f %f %d %d %f %31[^\n]", &j.col[0], &j.col[1],
                         &j.col[2], &j.paused, &j.fill_t, &j.st[0].x, &j.st[0].y, &j.st[0].z, &j.st[0].set, &j.st[0].back,
                         &j.st[0].yaw, &j.st[1].x, &j.st[1].y, &j.st[1].z, &j.st[1].set, &j.st[1].back, &j.st[1].yaw,
                         j.name) == 18 ||
                  (j.st[0].yaw = j.st[1].yaw = NAN,
                   sscanf(line, "job %f %f %f %d %f %f %f %f %d %d %f %f %f %d %d %31[^\n]", &j.col[0], &j.col[1],
                          &j.col[2], &j.paused, &j.fill_t, &j.st[0].x, &j.st[0].y, &j.st[0].z, &j.st[0].set,
                          &j.st[0].back, &j.st[1].x, &j.st[1].y, &j.st[1].z, &j.st[1].set, &j.st[1].back, j.name) == 16)))
            jobs[nj++] = j;
        else if (nj && sscanf(line, "jt %d %d", &a, &b) == 2) jobs[nj - 1].st[0].turn = a, jobs[nj - 1].st[1].turn = b;
        else if (nj && sscanf(line, "jla %d", &a) == 1) jobs[nj - 1].garea = a & 7;
        else if (nj && sscanf(line, "jl %d", &a) == 1) jobs[nj - 1].type = LOAD, jobs[nj - 1].target = a;
        else if (nj && sscanf(line, "jg %d %f %d", &a, &j.depth, &b) == 3) {
            Job &q = jobs[nj - 1];
            q.type = GRADE, q.garea = a & 7, q.depth = clampf(j.depth, 0.01f, 1), q.lanes = b < 1 ? 1 : b > 8 ? 8 : b;
        }
        else if (nd < MAX_DRIVES && sscanf(line, "m %d %d", &a, &b) == 2 && a >= 0 && a < nj && b >= 0) {
            memset(&drives[nd], 0, sizeof drives[nd]);
            drives[nd].job = a, drives[nd].idx = b, drives[nd].replan = 1;
            if (sscanf(line, "m %*d %*d %15s", drives[nd].kind) != 1 || !strcmp(drives[nd].kind, "-")) drives[nd].kind[0] = 0;
            nd++;
        }
    }
    if (f) fclose(f);
}

static int nearest_node(float x, float z, float max) {
    int best = -1;
    for (int i = 0; i < nn; i++) {
        float d = dxz(nodes[i].x, nodes[i].z, x, z);
        if (d < max) max = d, best = i;
    }
    return best;
}

static int find_link(int a, int b) {
    for (int i = 0; i < nl; i++)
        if ((links[i].a == a && links[i].b == b) || (links[i].a == b && links[i].b == a)) return i;
    return -1;
}

static void join(int a, int b) {
    if (a < 0 || b < 0 || a == b || find_link(a, b) >= 0 || nl == MAX_LINKS) return;
    links[nl++] = {a, b, {1, 1}};
}

static void del_link(int i) { links[i] = links[--nl]; }

static void del_node(int k) {
    for (int i = nl - 1; i >= 0; i--)
        if (links[i].a == k || links[i].b == k) del_link(i);
    for (int i = 0; i < nl; i++) {
        if (links[i].a > k) links[i].a--;
        if (links[i].b > k) links[i].b--;
    }
    memmove(nodes + k, nodes + k + 1, sizeof(Node) * (nn - k - 1));
    nn--;
}

static void del_net(int k) {
    for (int i = nn - 1; i >= 0; i--) if (nodes[i].net == k) del_node(i);
    for (int i = 0; i < nn; i++) if (nodes[i].net > k) nodes[i].net--;
    memmove(nets + k, nets + k + 1, sizeof(Net) * (nnet - k - 1));
    nnet--;
}

static void del_drive(int i) { drives[i] = drives[--nd]; }

static void del_job(int k) {
    for (int i = nd - 1; i >= 0; i--) if (drives[i].job == k) del_drive(i);
    for (int i = 0; i < nd; i++) if (drives[i].job > k) drives[i].job--;
    memmove(jobs + k, jobs + k + 1, sizeof(Job) * (nj - k - 1));
    nj--;
    for (int i = 0; i < nj; i++) if (jobs[i].type == LOAD && jobs[i].target >= k) jobs[i].target = jobs[i].target == k ? -1 : jobs[i].target - 1;
}

// ---- planning: Dijkstra over every network's stretches ----

static float g_dist[MAX_NODES];
static int g_from[MAX_NODES], g_from_rev[MAX_NODES];

static void dijkstra(int start, int rev0) {   // rev0: the gear it comes to start in
    static char done[MAX_NODES];
    for (int i = 0; i < nn; i++) g_dist[i] = 1e30f, g_from[i] = -1, g_from_rev[i] = 0, done[i] = 0;
    g_dist[start] = 0, g_from_rev[start] = rev0;
    for (;;) {   // ponytail: O(n²), fine for a few hundred sticks; a heap past that
        int u = -1;
        for (int i = 0; i < nn; i++) if (!done[i] && g_dist[i] < 1e29f && (u < 0 || g_dist[i] < g_dist[u])) u = i;
        if (u < 0) return;
        done[u] = 1;
        for (int i = 0; i < nl; i++) {
            const Link &l = links[i];
            int dir = l.a == u ? 0 : l.b == u ? 1 : -1;
            if (dir < 0 || !l.g[dir]) continue;
            // either: on in the gear it came in (no stop), forward from the start
            int v = dir ? l.a : l.b, rev = l.g[dir] == 2 || (l.g[dir] == 3 && g_from_rev[u]);
            float c = dxz(nodes[u].x, nodes[u].z, nodes[v].x, nodes[v].z) * (rev ? 3 : 1);
            if ((g_from[u] >= 0 || u == start) && g_from_rev[u] != rev) c += 20;   // a change of gear: a stop
            if (g_dist[u] + c < g_dist[v]) g_dist[v] = g_dist[u] + c, g_from[v] = u, g_from_rev[v] = rev;
        }
    }
}

// The network stick a machine at x, z heading yaw joins at: the nearest, ahead of it if one is about as near.
static int entry_node(float x, float z, float yaw) {
    float fx = sinf(yaw), fz = cosf(yaw), best = ENTRY_MAX;
    int k = -1;
    for (int i = 0; i < nn; i++) {
        float dx = nodes[i].x - x, dz = nodes[i].z - z;
        float c = hypotf(dx, dz) + (dx * fx + dz * fz < 0 ? 10 : 0);
        if (c < best) best = c, k = i;
    }
    return k;
}

// A hauler's articulation now and at full lock, in rad; 0 for other machines (not known).
static float steer_now(uintptr_t m, float *max) {
    *max = 0;
    if (payload_t(m) < 0) return 0;
    uintptr_t st = *(uintptr_t *)(m + STEER_STATE), cfg = *(uintptr_t *)(m + STEER_CFG);
    if (!st || !cfg) return 0;
    *max = *(float *)(cfg + STEER_MAX) * (float)M_PI / 180;
    return *(float *)(st + 0x28);
}

// The point a machine is planned and steered by, and its heading: a hauler's rear bogie and the rear's heading. Its
// rear axles slide no more than a car's, so the bogie moves as a car's rear axle does, the way Reeds-Shepp ways are
// made for, forward and backing up alike (hauler.toml: the joint 1.45 m behind the front's middle, the machine's
// position, the bogie 2.58 m behind the joint). Other machines: their position and yaw.
#define JOINT 1.45f
#define BOGIE 2.58f
#define FRONT_AXLE 0.425f   // m: a hauler's front axle behind its position
#define LOOK_M 2.5f         // m and s: how far ahead of its front axle a hauler aims, forward: LOOK_M + LOOK_S * speed
#define LOOK_S 0.6f
static void ref(uintptr_t m, float *x, float *z, float *yaw) {
    Pose p = pose(m);
    float lock, art = steer_now(m, &lock), yf = ml_yaw(m), yr = wrap(yf + art);
    *x = (float)p.x, *z = (float)p.z, *yaw = yf;
    if (lock > 0) *x -= JOINT * sinf(yf) + BOGIE * sinf(yr), *z -= JOINT * cosf(yf) + BOGIE * cosf(yr), *yaw = yr;
}
// Where that point is when the machine stands straight at x, z facing yaw; off: JOINT + BOGIE for a hauler, else 0.
static void ref_at(float x, float z, float yaw, float off, float *rx, float *rz) { *rx = x - off * sinf(yaw), *rz = z - off * cosf(yaw); }

static void add_way(Drive &d, float x, float z, int rev) {
    if (d.np && dxz(x, z, d.path[d.np - 1].x, d.path[d.np - 1].z) < 0.5f) return;
    if (d.np < MAX_PATH) d.path[d.np++] = {x, z, rev, ground(x, z, NAN)};
}

// Where a machine stands at a stick: as set (its yaw), else on it facing the way it drove up (away from the network
// stick nearest, or the other stick of the job, when driven up forward).
static float stick_yaw(const Stick &s, const Stick &other) {
    if (isfinite(s.yaw)) return s.yaw;
    int b = nearest_node(s.x, s.z, ENTRY_MAX);
    float fx = b >= 0 ? nodes[b].x : other.x, fz = b >= 0 ? nodes[b].z : other.z;
    float yaw = atan2f(s.x - fx, s.z - fz);
    return s.back ? wrap(yaw + (float)M_PI) : yaw;
}

// ---- turning: Reeds-Shepp paths (Reeds and Shepp 1990; the formulas as OMPL has them): the shortest ways from a
// pose to a pose for a machine that turns no tighter than a radius, forward and backing up. Of all of them the one
// with the fewest changes of gear wins: each costs as much as GEAR_COST m of driving, backing up REV_COST times
// forward. In the formulas' frame the heading th is ahead along (cos th, sin th) of (x, z), th = pi/2 - yaw. ----

#define GEAR_COST 25.0f   // m: what a stop to change gear is worth
#define REV_COST 2.0f     // a metre backed up against one forward
#define OFF_COST 1.5f     // a metre off the network against one on it: it keeps to the network where it can
enum { RS_N, RS_L, RS_S, RS_R };
static const unsigned char RS_TYPES[18][5] = {
    {RS_L, RS_R, RS_L}, {RS_R, RS_L, RS_R}, {RS_L, RS_R, RS_L, RS_R}, {RS_R, RS_L, RS_R, RS_L},
    {RS_L, RS_R, RS_S, RS_L}, {RS_R, RS_L, RS_S, RS_R}, {RS_L, RS_S, RS_R, RS_L}, {RS_R, RS_S, RS_L, RS_R},
    {RS_L, RS_R, RS_S, RS_R}, {RS_R, RS_L, RS_S, RS_L}, {RS_R, RS_S, RS_R, RS_L}, {RS_L, RS_S, RS_L, RS_R},
    {RS_L, RS_S, RS_R}, {RS_R, RS_S, RS_L}, {RS_L, RS_S, RS_L}, {RS_R, RS_S, RS_R},
    {RS_L, RS_R, RS_S, RS_L, RS_R}, {RS_R, RS_L, RS_S, RS_R, RS_L}};
struct Rs {
    int type;
    double len[5];   // per piece, in radii: below 0 backed up
    double x, z, th, r;   // where it starts, the radius
    float cost;
};

// Walks a path in steps of about step m: fn(x, z, yaw, rev) at each, the ends of every piece among them.
template <class F> static void rs_walk(const Rs &p, float step, F fn) {
    double x = 0, y = 0, ph = 0, c = cos(p.th), s = sin(p.th);
    auto out = [&](int rev) {
        fn((float)(p.x + p.r * (c * x - s * y)), (float)(p.z + p.r * (s * x + c * y)), wrap((float)(M_PI / 2 - (p.th + ph))), rev);
    };
    for (int i = 0; i < 5 && RS_TYPES[p.type][i]; i++) {
        double l = p.len[i];
        int n = (int)ceil(fabs(l) * p.r / step), t = RS_TYPES[p.type][i];
        for (int k = 1; k <= n; k++) {
            double v = l / n;
            if (t == RS_L) x += sin(ph + v) - sin(ph), y += -cos(ph + v) + cos(ph), ph += v;
            else if (t == RS_R) x += -sin(ph - v) + sin(ph), y += cos(ph - v) - cos(ph), ph -= v;
            else x += v * cos(ph), y += v * sin(ph);
            out(l < 0);
        }
    }
}

static int g_rs_end;   // the gear wanted at the end: 0 forward, 1 backed up, -1 either; at the end of the way to a
                       // stick it must (2 forward, 3 backed up): the straight into it is in that gear
static Rs g_rs;        // the best so far
static int g_rs_side;  // the side the way may swing out to, off the start's line: 0 either, 1 left, 2 right
static float g_rs_lx, g_rs_lz;   // the start's left
static float g_rs_stop[5];       // ax, az, bx, bz, on: no forward on the stretch a to b (to be backed up only), but
                                 // where it begins

static void rs_try(int type, double a, double b, double c, double d = 0, double e = 0) {
    Rs p = g_rs;
    p.type = type, p.len[0] = a, p.len[1] = b, p.len[2] = c, p.len[3] = d, p.len[4] = e;
    float cost = 0;
    int last = -1;
    for (int i = 0; i < 5; i++) {
        if (fabs(p.len[i]) < 1e-6) continue;
        int rev = p.len[i] < 0;
        cost += (float)(fabs(p.len[i]) * p.r) * (rev ? REV_COST : 1) * OFF_COST;
        if (last >= 0 && rev != last) cost += GEAR_COST;
        last = rev;
    }
    if (g_rs_end >= 0 && last >= 0 && last != (g_rs_end & 1)) cost += g_rs_end > 1 ? 1e6f : GEAR_COST;
    if (cost >= g_rs.cost) return;
    if (g_rs_stop[4] != 0) {
        bool past = false;
        const float *g = g_rs_stop;
        float dx = g[2] - g[0], dz = g[3] - g[1], l2 = fmaxf(dx * dx + dz * dz, 1e-4f);
        rs_walk(p, 1, [&](float x, float z, float, int rev) {
            if (rev || past || dxz(x, z, g[0], g[1]) < 5) return;
            float u = clampf(((x - g[0]) * dx + (z - g[1]) * dz) / l2, 0, 1);
            past = dxz(x, z, g[0] + dx * u, g[1] + dz * u) < 2.5f;
        });
        if (past) cost += 1e5f;
        if (cost >= g_rs.cost) return;
    }
    if (g_rs_side) {   // the side it swings furthest out to: the other side only if nothing else will do
        float far = 0;
        rs_walk(p, 1, [&](float x, float z, float, int) {
            float l = (x - p.x) * g_rs_lx + (z - p.z) * g_rs_lz;
            if (fabsf(l) > fabsf(far)) far = l;
        });
        if (fabsf(far) > 0.5f && (far > 0 ? 1 : 2) != g_rs_side) cost += 1e5f;
        if (cost >= g_rs.cost) return;
    }
    bool ok = true;   // all of it on ground: off the map it would fall
    rs_walk(p, 3, [&](float x, float z, float, int) { ok = ok && on_map(x, z); });
    if (ok) p.cost = cost, g_rs = p;
}

static double mod2pi(double x) {
    double v = fmod(x, 2 * M_PI);
    return v < -M_PI ? v + 2 * M_PI : v > M_PI ? v - 2 * M_PI : v;
}
static void polar(double x, double y, double &r, double &th) { r = sqrt(x * x + y * y), th = atan2(y, x); }
static void tau_omega(double u, double v, double xi, double eta, double phi, double &tau, double &omega) {
    double delta = mod2pi(u - v), A = sin(u) - sin(delta), B = cos(u) - cos(delta) - 1;
    double t1 = atan2(eta * A - xi * B, xi * A + eta * B), t2 = 2 * (cos(delta) - cos(v) - cos(u)) + 3;
    tau = t2 < 0 ? mod2pi(t1 + M_PI) : mod2pi(t1);
    omega = mod2pi(tau - u + v - phi);
}
#define RS_ZERO 1e-9
static bool LpSpLp(double x, double y, double phi, double &t, double &u, double &v) {
    polar(x - sin(phi), y - 1 + cos(phi), u, t);
    if (t >= -RS_ZERO && (v = mod2pi(phi - t)) >= -RS_ZERO) return true;
    return false;
}
static bool LpSpRp(double x, double y, double phi, double &t, double &u, double &v) {
    double t1, u1;
    polar(x + sin(phi), y - 1 - cos(phi), u1, t1);
    u1 = u1 * u1;
    if (u1 < 4) return false;
    u = sqrt(u1 - 4), t = mod2pi(t1 + atan2(2, u)), v = mod2pi(t - phi);
    return t >= -RS_ZERO && v >= -RS_ZERO;
}
static bool LpRmL(double x, double y, double phi, double &t, double &u, double &v) {
    double xi = x - sin(phi), eta = y - 1 + cos(phi), u1, th;
    polar(xi, eta, u1, th);
    if (u1 > 4) return false;
    u = -2 * asin(0.25 * u1), t = mod2pi(th + 0.5 * u + M_PI), v = mod2pi(phi - t + u);
    return t >= -RS_ZERO && u <= RS_ZERO;
}
static bool LpRupLumRm(double x, double y, double phi, double &t, double &u, double &v) {
    double xi = x + sin(phi), eta = y - 1 - cos(phi), rho = 0.25 * (2 + sqrt(xi * xi + eta * eta));
    if (rho > 1) return false;
    u = acos(rho);
    tau_omega(u, -u, xi, eta, phi, t, v);
    return t >= -RS_ZERO && v <= RS_ZERO;
}
static bool LpRumLumRp(double x, double y, double phi, double &t, double &u, double &v) {
    double xi = x + sin(phi), eta = y - 1 - cos(phi), rho = (20 - xi * xi - eta * eta) / 16;
    if (rho < 0 || rho > 1) return false;
    u = -acos(rho);
    if (u < -0.5 * M_PI) return false;
    tau_omega(u, u, xi, eta, phi, t, v);
    return t >= -RS_ZERO && v >= -RS_ZERO;
}
static bool LpRmSmLm(double x, double y, double phi, double &t, double &u, double &v) {
    double xi = x - sin(phi), eta = y - 1 + cos(phi), rho, th;
    polar(xi, eta, rho, th);
    if (rho < 2) return false;
    double r = sqrt(rho * rho - 4);
    u = 2 - r, t = mod2pi(th + atan2(r, -2)), v = mod2pi(phi - 0.5 * M_PI - t);
    return t >= -RS_ZERO && u <= RS_ZERO && v <= RS_ZERO;
}
static bool LpRmSmRm(double x, double y, double phi, double &t, double &u, double &v) {
    double xi = x + sin(phi), eta = y - 1 - cos(phi), rho, th;
    polar(-eta, xi, rho, th);
    if (rho < 2) return false;
    t = th, u = 2 - rho, v = mod2pi(t + 0.5 * M_PI - phi);
    return t >= -RS_ZERO && u <= RS_ZERO && v <= RS_ZERO;
}
static bool LpRmSLmRp(double x, double y, double phi, double &t, double &u, double &v) {
    double xi = x + sin(phi), eta = y - 1 - cos(phi), rho, th;
    polar(xi, eta, rho, th);
    if (rho < 2) return false;
    u = 4 - sqrt(rho * rho - 4);
    if (u > RS_ZERO) return false;
    t = mod2pi(atan2((4 - u) * xi - 2 * eta, -2 * xi + (u - 4) * eta)), v = mod2pi(t - phi);
    return t >= -RS_ZERO && v >= -RS_ZERO;
}

// The best way from pose (x0, z0, yaw0) to pose (x1, z1, yaw1) turning at radius r, ending in gear end (g_rs_end);
// its cost in g_rs.cost (1e30 when all of them leave the map).
static const Rs &rs_plan(float x0, float z0, float yaw0, float x1, float z1, float yaw1, float r, int end, int side = 0) {
    g_rs_side = side;
    double th0 = M_PI / 2 - yaw0, c = cos(th0), s = sin(th0), dx = x1 - x0, dz = z1 - z0;
    double x = (c * dx + s * dz) / r, y = (-s * dx + c * dz) / r, phi = mod2pi(yaw0 - yaw1), t, u, v;
    g_rs = Rs{0, {0}, x0, z0, th0, r, 1e30f};
    g_rs_end = end;
    g_rs_lx = cosf(yaw0), g_rs_lz = -sinf(yaw0);   // ponytail: left as in a right-handed world, y up; flip if wrong
    double xb = x * cos(phi) + y * sin(phi), yb = x * sin(phi) - y * cos(phi), h = 0.5 * M_PI;
    // the formulas, each also time flipped (-x), reflected (-y) and both; some backwards (xb, yb)
    if (LpSpLp(x, y, phi, t, u, v)) rs_try(14, t, u, v);
    if (LpSpLp(-x, y, -phi, t, u, v)) rs_try(14, -t, -u, -v);
    if (LpSpLp(x, -y, -phi, t, u, v)) rs_try(15, t, u, v);
    if (LpSpLp(-x, -y, phi, t, u, v)) rs_try(15, -t, -u, -v);
    if (LpSpRp(x, y, phi, t, u, v)) rs_try(12, t, u, v);
    if (LpSpRp(-x, y, -phi, t, u, v)) rs_try(12, -t, -u, -v);
    if (LpSpRp(x, -y, -phi, t, u, v)) rs_try(13, t, u, v);
    if (LpSpRp(-x, -y, phi, t, u, v)) rs_try(13, -t, -u, -v);
    if (LpRmL(x, y, phi, t, u, v)) rs_try(0, t, u, v);
    if (LpRmL(-x, y, -phi, t, u, v)) rs_try(0, -t, -u, -v);
    if (LpRmL(x, -y, -phi, t, u, v)) rs_try(1, t, u, v);
    if (LpRmL(-x, -y, phi, t, u, v)) rs_try(1, -t, -u, -v);
    if (LpRmL(xb, yb, phi, t, u, v)) rs_try(0, v, u, t);
    if (LpRmL(-xb, yb, -phi, t, u, v)) rs_try(0, -v, -u, -t);
    if (LpRmL(xb, -yb, -phi, t, u, v)) rs_try(1, v, u, t);
    if (LpRmL(-xb, -yb, phi, t, u, v)) rs_try(1, -v, -u, -t);
    if (LpRupLumRm(x, y, phi, t, u, v)) rs_try(2, t, u, -u, v);
    if (LpRupLumRm(-x, y, -phi, t, u, v)) rs_try(2, -t, -u, u, -v);
    if (LpRupLumRm(x, -y, -phi, t, u, v)) rs_try(3, t, u, -u, v);
    if (LpRupLumRm(-x, -y, phi, t, u, v)) rs_try(3, -t, -u, u, -v);
    if (LpRumLumRp(x, y, phi, t, u, v)) rs_try(2, t, u, u, v);
    if (LpRumLumRp(-x, y, -phi, t, u, v)) rs_try(2, -t, -u, -u, -v);
    if (LpRumLumRp(x, -y, -phi, t, u, v)) rs_try(3, t, u, u, v);
    if (LpRumLumRp(-x, -y, phi, t, u, v)) rs_try(3, -t, -u, -u, -v);
    if (LpRmSmLm(x, y, phi, t, u, v)) rs_try(4, t, -h, u, v);
    if (LpRmSmLm(-x, y, -phi, t, u, v)) rs_try(4, -t, h, -u, -v);
    if (LpRmSmLm(x, -y, -phi, t, u, v)) rs_try(5, t, -h, u, v);
    if (LpRmSmLm(-x, -y, phi, t, u, v)) rs_try(5, -t, h, -u, -v);
    if (LpRmSmRm(x, y, phi, t, u, v)) rs_try(8, t, -h, u, v);
    if (LpRmSmRm(-x, y, -phi, t, u, v)) rs_try(8, -t, h, -u, -v);
    if (LpRmSmRm(x, -y, -phi, t, u, v)) rs_try(9, t, -h, u, v);
    if (LpRmSmRm(-x, -y, phi, t, u, v)) rs_try(9, -t, h, -u, -v);
    if (LpRmSmLm(xb, yb, phi, t, u, v)) rs_try(6, v, u, -h, t);
    if (LpRmSmLm(-xb, yb, -phi, t, u, v)) rs_try(6, -v, -u, h, -t);
    if (LpRmSmLm(xb, -yb, -phi, t, u, v)) rs_try(7, v, u, -h, t);
    if (LpRmSmLm(-xb, -yb, phi, t, u, v)) rs_try(7, -v, -u, h, -t);
    if (LpRmSmRm(xb, yb, phi, t, u, v)) rs_try(10, v, u, -h, t);
    if (LpRmSmRm(-xb, yb, -phi, t, u, v)) rs_try(10, -v, -u, h, -t);
    if (LpRmSmRm(xb, -yb, -phi, t, u, v)) rs_try(11, v, u, -h, t);
    if (LpRmSmRm(-xb, -yb, phi, t, u, v)) rs_try(11, -v, -u, h, -t);
    if (LpRmSLmRp(x, y, phi, t, u, v)) rs_try(16, t, -h, u, -h, v);
    if (LpRmSLmRp(-x, y, -phi, t, u, v)) rs_try(16, -t, h, -u, h, -v);
    if (LpRmSLmRp(x, -y, -phi, t, u, v)) rs_try(17, t, -h, u, -h, v);
    if (LpRmSLmRp(-x, -y, phi, t, u, v)) rs_try(17, -t, h, -u, h, -v);
    return g_rs;
}

// ---- the way to a job's stick ----

#define SETTLE 8.0f   // m: the last stretch into a stick is straight, so it stands straight on it
#define REACH 40.0f
#define TURN_NEAR 10.0f      // m: where the network's gear changes it turns round at the stick, from no further before it   // m: how far along the network from its ends a way may join it or leave it
static float g_dbg[5];   // the self-check's trace: the last err, from, aim
static float s_turn_r = 6.5f;   // m: the turns planned; a hauler at full lock turns about 4.7 m (hauler.toml)

struct NetPt { float x, z, yaw, s, cost; int rev, seg, run; };   // a point on the network's way: yaw the machine's
                                                                // there, s metres and cost so far, run: gears changed

// The way of a machine's point (ref) from x, z (heading yaw) to stick to, to stand on it facing to_yaw (off: as ref_at): turning onto the network where that is
// cheapest within REACH of its start, along it, off it where cheapest within REACH of its end, and onto a point
// SETTLE short of the stick, from which straight into it: forward or backing up as the stick asks. The turns are
// Reeds-Shepp ways, as few changes of gear as can be. Without a network near, a turn straight to the stick. 0 when
// the networks do not join.
// A turn round where the network's gear changes at stick c: from p before it onto q after it, on c's side; on the
// stretch from c to n, to be driven in the other gear, it does not drive in this one.
static const Rs &turn_round(const NetPt &p, const NetPt &q, const Node &c, const Node &n) {
    g_rs_stop[0] = c.x, g_rs_stop[1] = c.z, g_rs_stop[2] = n.x, g_rs_stop[3] = n.z, g_rs_stop[4] = 1;
    const Rs &t = rs_plan(p.x, p.z, p.yaw, q.x, q.z, q.yaw, s_turn_r, q.rev ? 3 : 2, c.turn);
    g_rs_stop[4] = 0;
    return t;
}

#include "autopath.h"

static void smooth(Drive &d);

static int plan(Drive &d, float x, float z, float yaw, const Stick &to, float to_yaw, float off) {
    d.np = 0, d.best = 1e9f, d.stuck = 0, d.blocked = 0, d.bt = d.bw = 0;
    add_way(d, x, z, 0);
    float gx, gz;   // where its point is to be: the machine on the stick
    ref_at(to.x, to.z, to_yaw, off, &gx, &gz);
    float fx = sinf(to_yaw), fz = cosf(to_yaw), sg = to.back ? 1.0f : -1.0f;
    float px = gx + fx * SETTLE * sg, pz = gz + fz * SETTLE * sg;   // where the straight in starts
    int a = entry_node(x, z, yaw), b = nearest_node(gx, gz, ENTRY_MAX), n = 0;
    static Node W[MAX_NODES];   // the way's sticks: found over the ground and the networks (autopath.h), else the
    static int wr[MAX_NODES];   // networks' own; wr: the gear of the stretch to each
    ar_live = 0;
    if (s_auto && g_site) {   // no way found: none, the job says so (not straight across the country)
        if (!(n = route(x, z, px, pz, W, wr, MAX_NODES))) return 0;
        ar_live = 1;   // the turns onto and off it: only where route() found a way (rs_ok)
        if (n < 2) n = 0;
    } else if (a >= 0 && b >= 0) {
        static int seq[MAX_NODES];
        dijkstra(a, 0);
        if (b != a && g_from[b] < 0) return 0;
        for (int k = b; k != a && n < MAX_NODES - 1; k = g_from[k]) seq[n++] = k;
        seq[n++] = a;
        for (int i = 0; i < n; i++) W[i] = nodes[seq[n - 1 - i]], wr[i] = g_from_rev[seq[n - 1 - i]];
    }
    auto emit = [&](const Rs &p) { rs_walk(p, 1, [&](float wx, float wz, float, int rev) { add_way(d, wx, wz, rev); }); };
    if (n == 0) {   // no network near: one turn
        emit(rs_plan(x, z, yaw, px, pz, to_yaw, s_turn_r, to.back ? 3 : 2, to.turn));
    } else {
        // Points every 5 m along the network's way (each stick twice: once heading in, once heading on). The cheapest
        // way through them: joined within REACH of its start, left within REACH of its end; along the network, and
        // where its gear changes either on at once (the next stretch leaves about the way it backs: a junction) or
        // a turn round at the stick, from TURN_NEAR before it at most to within REACH after.
        static NetPt P[1024];
        static float best_[1024];
        static int from_[1024], how_[1024];   // the point before; 0 along the network, 1 a turn round, 2 joined
        static float chg_s[MAX_NODES];
        static int chg_n[MAX_NODES], chg_m[MAX_NODES];   // where run r begins: the stick, the next, its metres
        int np = 0, run = 0;
        float s = 0, cost = 0;
        if (n == 1) {   // one stick: there, facing the job's stick
            float h = atan2f(gx - W[0].x, gz - W[0].z);
            P[np++] = {W[0].x, W[0].z, h, 0, 0, 0, -1, 0};
        }
        for (int i = 0; i + 1 < n; i++) {
            const Node &u = W[i], &v = W[i + 1];
            int rev = wr[i + 1];
            float l = dxz(u.x, u.z, v.x, v.z), w = rev ? REV_COST : 1, h = atan2f(v.x - u.x, v.z - u.z);
            if (i > 0 && rev != wr[i]) run++, chg_s[run] = s, chg_n[run] = i, chg_m[run] = i + 1;
            float my = rev ? wrap(h + (float)M_PI) : h;
            int steps = (int)fmaxf(1, ceilf(l / 5));
            for (int k = 0; k <= steps && np < 1024; k++) {
                float f = (float)k / steps;
                P[np++] = {u.x + (v.x - u.x) * f, u.z + (v.z - u.z) * f, my, s + l * f, cost + l * f * w, rev, i, run};
            }
            s += l, cost += l * w;
        }
        float total = s;
        for (int k = 0; k < np; k++) {
            best_[k] = 1e30f, from_[k] = -1, how_[k] = 2;
            if (P[k].s <= REACH && P[k].run == 0) {
                const Rs &r = rs_plan(x, z, yaw, P[k].x, P[k].z, P[k].yaw, s_turn_r, P[k].rev);
                if (rs_ok(r)) best_[k] = r.cost;
            }
        }
        // the gear of a turn's first piece against the network's there: a stop
        auto first_gear = [](const Rs &r, int rev) {
            for (int q = 0; q < 5; q++) if (r.len[q] != 0) return (r.len[q] < 0) != rev ? GEAR_COST : 0.0f;
            return 0.0f;
        };
        for (int k = 0; k < np; k++) {
            if (best_[k] >= 1e29f) continue;
            const NetPt &p = P[k];
            if (k + 1 < np) {   // along
                const NetPt &q = P[k + 1];
                float c = -1;
                if (q.run == p.run) c = q.cost - p.cost;
                else if (fabsf(wrap(q.yaw - p.yaw)) < 0.6f) c = GEAR_COST;   // backs out the way it came: no turn
                if (c >= 0 && best_[k] + c < best_[k + 1]) best_[k + 1] = best_[k] + c, from_[k + 1] = k, how_[k + 1] = 0;
            }
            int r = p.run + 1;   // a turn round onto the next run
            if (r > run || p.s > chg_s[r] || chg_s[r] - p.s > TURN_NEAR) continue;
            for (int q = k + 1; q < np; q++) {
                if (P[q].run < r) continue;
                if (P[q].run > r || P[q].s - chg_s[r] > REACH) break;
                const Rs &t = turn_round(p, P[q], W[chg_n[r]], W[chg_m[r]]);
                float c = best_[k] + t.cost + first_gear(t, p.rev);
                if (c < best_[q] && rs_ok(t)) best_[q] = c, from_[q] = k, how_[q] = 1;
            }
        }
        float best = 1e30f;
        int bo = -1;
        for (int k = 0; k < np; k++) {
            if (best_[k] >= 1e29f || P[k].run != run || (P[k].s < total - REACH && n > 1)) continue;   // its gear changes
                                                                                                   // all driven
            const Rs &r = rs_plan(P[k].x, P[k].z, P[k].yaw, px, pz, to_yaw, s_turn_r, to.back ? 3 : 2, to.turn);
            float c = best_[k] + r.cost + first_gear(r, P[k].rev);
            if (c < best && rs_ok(r)) best = c, bo = k;
        }
        if (bo < 0) return 0;
        static int chain[1024];
        int nc = 0;
        for (int k = bo; k >= 0 && nc < 1024; k = how_[k] == 2 ? -1 : from_[k]) chain[nc++] = k;
        for (int c = nc - 1; c >= 0; c--) {
            const NetPt &q = P[chain[c]];
            if (how_[chain[c]] == 2) emit(rs_plan(x, z, yaw, q.x, q.z, q.yaw, s_turn_r, q.rev));
            else if (how_[chain[c]] == 1) {
                const NetPt &p = P[chain[c + 1]];
                emit(turn_round(p, q, W[chg_n[q.run]], W[chg_m[q.run]]));
            } else add_way(d, q.x, q.z, q.rev);
        }
        emit(rs_plan(P[bo].x, P[bo].z, P[bo].yaw, px, pz, to_yaw, s_turn_r, to.back ? 3 : 2, to.turn));
    }
    add_way(d, gx, gz, to.back);
    smooth(d);
    d.i = d.np > 1 ? 1 : 0, d.prv = 0, d.wait = 0, d.travel = 0, d.turn = 0, d.st = 0, d.ix = d.iz = 0, d.px = x, d.pz = z;
    int tip = s_auto && g_site ? way_tips(d.path, d.np) : -1;   // a turn on a hillside: none, rather than tip over
    if (tip >= 0) {
        ml_log("autopilot: the way to %.0f,%.0f would tip at %.0f,%.0f (steeper sideways than %.0f %%): none", to.x, to.z,
               d.path[tip].x, d.path[tip].z, SIDE_MAX * 100);
        d.np = 0;
        return 0;
    }
    return 1;
}

// The way's corners rounded. Within each stretch driven in one gear, a corner between two straights becomes an arc of
// radius s_turn_r where the straights allow (each gives a corner 0.45 of its length at most): a stick in a corner is
// then not on the way but outside it, and the machine can drive what is planned. Straights get a point every 5 m
// again (the ground's height there), arcs one a metre. A corner whose arc would leave the ground route() found a way
// over stays as it is.
static void smooth(Drive &d) {
    static Way in[MAX_PATH], out[MAX_PATH];
    static int keep[MAX_PATH];
    int n = d.np, nk = 0, m = 0;
    bool over = false;
    if (n < 3) return;
    memcpy(in, d.path, sizeof(Way) * n);
    auto stop = [&](int k) { return k == 0 || k == n - 1 || in[k + 1].rev != in[k].rev; };
    for (int k = 0; k < n; k++) {   // the points that matter: the ends, the stops, where the way turns
        if (!stop(k)) {
            const Way &a = in[keep[nk - 1]], &b = in[k], &c = in[k + 1];
            float ax = b.x - a.x, az = b.z - a.z, bx = c.x - b.x, bz = c.z - b.z, la = hypotf(ax, az), lb = hypotf(bx, bz);
            if (la < 0.05f || (lb > 0.05f && fabsf(ax * bz - az * bx) < 0.02f * la * lb && ax * bx + az * bz > 0)) continue;
        }
        keep[nk++] = k;
    }
    auto put = [&](float x, float z, int rev) {
        if (m) {
            float px = out[m - 1].x, pz = out[m - 1].z, l = dxz(px, pz, x, z);
            int steps = (int)ceilf(l / 5);
            for (int q = 1; q < steps && m < MAX_PATH; q++) {
                float f = (float)q / steps, mx = px + (x - px) * f, mz = pz + (z - pz) * f;
                out[m++] = {mx, mz, rev, ground(mx, mz, NAN)};
            }
        }
        if (m < MAX_PATH) out[m++] = {x, z, rev, ground(x, z, NAN)};
        else over = true;
    };
    for (int i = 0; i < nk; i++) {
        const Way &b = in[keep[i]];
        if (stop(keep[i])) { put(b.x, b.z, b.rev); continue; }
        const Way &a = in[keep[i - 1]], &c = in[keep[i + 1]];
        float ax = b.x - a.x, az = b.z - a.z, bx = c.x - b.x, bz = c.z - b.z, la = hypotf(ax, az), lb = hypotf(bx, bz);
        ax /= la, az /= la, bx /= lb, bz /= lb;
        float th = acosf(clampf(ax * bx + az * bz, -1, 1)), t = fminf(s_turn_r * tanf(th / 2), 0.45f * fminf(la, lb));
        if (th < 0.1f || th > 2.8f || t < 0.75f) { put(b.x, b.z, b.rev); continue; }
        float r = t / tanf(th / 2), sg = ax * bz - az * bx > 0 ? 1.0f : -1.0f;
        float cx = b.x - ax * t - sg * az * r, cz = b.z - az * t + sg * ax * r, vx = -(-sg * az * r), vz = -(sg * ax * r);
        int steps = (int)fmaxf(2, ceilf(r * th)), m0 = m;
        bool ok = true;
        for (int q = 0; q <= steps; q++) {
            float al = sg * th * q / steps, x = cx + vx * cosf(al) - vz * sinf(al), z = cz + vx * sinf(al) + vz * cosf(al);
            if (ar_live && cell_of(x, z) >= 0 && !isfinite(cell_cost(cell_of(x, z)))) ok = false;
            put(x, z, b.rev);
        }
        if (!ok) m = m0, put(b.x, b.z, b.rev);
    }
    if (over) return;   // ponytail: a way of more points than MAX_PATH stays unrounded
    memcpy(d.path, out, sizeof(Way) * m);
    d.np = m;
}

// A job's two ways as a machine on it drives them: load to unload and back. 0 each where the networks do not join.
static Way g_prev[MAX_JOBS][2][MAX_PATH];
static float g_prev_y[MAX_JOBS][2][MAX_PATH];   // the ground's height at each point
static int g_nprev[MAX_JOBS][2], g_prev_ver = -1;

static void preview(void) {
    if (g_prev_ver == g_ver) return;
    g_prev_ver = g_ver;
    static Drive d;
    for (int j = 0; j < nj; j++)
        for (int k = 0; k < 2; k++) {
            const Stick &from = jobs[j].st[k], &to = jobs[j].st[!k];
            g_nprev[j][k] = 0;
            if (!from.set || !to.set) continue;
            float fy = stick_yaw(from, to), rx, rz;   // as a hauler would drive it
            ref_at(from.x, from.z, fy, JOINT + BOGIE, &rx, &rz);
            if (plan(d, rx, rz, fy, to, stick_yaw(to, from), JOINT + BOGIE)) {
                memcpy(g_prev[j][k], d.path, sizeof(Way) * d.np);
                for (int q = 0; q < d.np; q++) g_prev_y[j][k][q] = ground(d.path[q].x, d.path[q].z, from.y);
                g_nprev[j][k] = d.np;
            }
        }
}

// ---- driving ----

// How fast it may be on a slope (rise over run, down below 0): downhill slower the steeper, it brakes worse there.
static float down_speed(float grade) {
    float down = -grade - 0.05f;
    return down <= 0 ? 1e9f : s_max_kmh / 3.6f * clampf(1 - 6 * down, 0.3f, 1);
}

// How fast it may be at path point k: 0 at the end and where the gear changes, else what the bend there allows.
#define TIP_K 0.45f   // the sideways pull (in g, with the slope across) a hauler loaded tips at, with a margin
static float point_speed(const Drive &d, int k) {
    if (k >= d.np - 1 || d.path[k + 1].rev != d.path[k].rev) return 0;
    if (k == 0) return 1e9f;
    Way p = d.path[k - 1], q = d.path[k], r = d.path[k + 1];
    float ab = dxz(p.x, p.z, q.x, q.z), bc = dxz(q.x, q.z, r.x, r.z), ca = dxz(r.x, r.z, p.x, p.z);
    float cross = fabsf((q.x - p.x) * (r.z - p.z) - (q.z - p.z) * (r.x - p.x));
    float kap = ab * bc * ca > 1e-3f ? 2 * cross / (ab * bc * ca) : 0;   // 1 / radius
    // 2.5 m/s² sideways at curve_speed 1; in a turn tighter than 15 m slower still: the steering (a hauler's takes
    // 1.3 s to full lock) has to keep up as the turns change
    // sideways: less loaded, and less on a slope across the way (it tips the sooner): none past TIP_K
    float side = ab > 0.1f && bc > 0.1f ? side_slope(q.x, q.z, (r.x - p.x) / (ab + bc), (r.z - p.z) / (ab + bc)) : 0;
    float lat = fminf((d.load > 1 ? 2.0f : 2.5f) * s_curve, 9.81f * fmaxf(TIP_K - side, 0.02f));
    float lim = kap < 1e-4f ? 1e9f : fminf(sqrtf(lat / kap), kap > 1 / 15.0f ? 2.5f * s_curve : 1e9f);
    if (isfinite(p.y) && isfinite(q.y) && isfinite(r.y) && ab > 0.3f && bc > 0.3f) {
        float g1 = (q.y - p.y) / ab, g2 = (r.y - q.y) / bc, kv = fabsf(g2 - g1) / ((ab + bc) / 2);
        if (kv > 1e-3f) lim = fminf(lim, sqrtf(VERT_ACC * s_curve / kv));   // a dip or a crest: no harder than this
        lim = fminf(lim, down_speed(fminf(g1, g2)));
    }
    return fminf(lim, soil_speed(q.x, q.z));   // loose soil, topsoil: slower (autopath.h)
}

static int taken(const Stick &s, const Drive &self) {   // by a hauler; the excavator loading there takes nothing, nor a dozer
    for (int i = 0; i < nd; i++) {
        if (!drives[i].m || drives[i].m == self.m || jobs[drives[i].job].type != HAUL) continue;
        Pose p = pose(drives[i].m);
        if (dxz((float)p.x, (float)p.z, s.x, s.z) < CLEAR) return 1;
    }
    return 0;
}

static void leg(Drive &d, int phase) {   // on from the stick it stands at to the job's other stick
    const Job &j = jobs[d.job];
    const Stick &from = j.st[phase == TO_UNLOAD ? 0 : 1], &to = j.st[phase == TO_UNLOAD ? 1 : 0];
    d.phase = phase;
    float x, z, yaw, lock;
    ref(d.m, &x, &z, &yaw);
    steer_now(d.m, &lock);
    g_nobst = machines_around(d.m, to.x, to.z, 9, g_obst, 96);   // standing in the way: round them
    int ok = plan(d, x, z, yaw, to, stick_yaw(to, from), lock > 0 ? JOINT + BOGIE : 0);
    g_nobst = 0;
    if (!ok) {
        snprintf(d.status, sizeof d.status, "no road between the sticks");
        d.np = 0, d.replan = 1;
        ml_log("autopilot: %s: no road from the %s stick", j.name, phase == TO_UNLOAD ? "load" : "unload");
        return;
    }
    // ponytail: the way logged in full, while driving the networks is new; drop once it is proven
    char w[600];
    int n = 0;
    for (int k = 0; k < d.np && n < (int)sizeof w - 32; k++)
        n += snprintf(w + n, sizeof w - n, " %.0f,%.0f%s", d.path[k].x, d.path[k].z, d.path[k].rev ? "R" : "");
    ml_log("autopilot: %s to the %s stick, %.1f t, yaw %.2f:%s", j.name, phase == TO_UNLOAD ? "unload" : "load",
           payload_t(d.m), ml_yaw(d.m), w);
}

static void arrived(Drive &d) {
    d.np = 0;
    if (d.phase == TO_LOAD) d.phase = LOADING, d.full = 0, d.go = 0, d.leave = 0;
    else if (d.phase == TO_UNLOAD) d.phase = TIPPING, d.wait = TIP_TICKS, d.load0 = payload_t(d.m);
    d.best = 1e9f, d.stuck = 0, d.retry = 0, d.ow = 0;
}


// How far x, z is off d's planned way: to the nearest of its stretches.
static float off_way(const Drive &d, float x, float z) {
    float m = 1e9f;
    for (int q = 1; q < d.np; q++) {
        float dx = d.path[q].x - d.path[q - 1].x, dz = d.path[q].z - d.path[q - 1].z, l2 = dx * dx + dz * dz;
        float u = l2 > 0 ? clampf(((x - d.path[q - 1].x) * dx + (z - d.path[q - 1].z) * dz) / l2, 0, 1) : 0;
        m = fminf(m, dxz(x, z, d.path[q - 1].x + dx * u, d.path[q - 1].z + dz * u));
    }
    return m;
}

// One tick of a machine at work: follows the planned path stretch by stretch: steers at a point a few metres along
// the path ahead of where the machine is level with it (pure pursuit), plus a slow correction for any steady offset
// beside the path; picks the speed from the bends, gear changes and the end ahead, braking DEC for them in time.
// Loading and tipping at the sticks; brakes while paused or waiting.
static void drive(Drive &d, uint8_t *in) {
    const Job &j = jobs[d.job];
    float lock, art = steer_now(d.m, &lock), x, z, y, dt = (float)g_dt;
    ref(d.m, &x, &z, &y);
    // Its speed over a few ticks: standing with its steering working, the point shakes a few cm a tick (1.5 m/s
    // read tick by tick, and a change of gear waits for it to stand).
    float raw = dxz(x, z, d.px, d.pz) / dt, yr = fabsf(wrap(y - d.py)) / dt;
    d.vx += ((x - d.px) / dt - d.vx) * 0.15f, d.vz += ((z - d.pz) / dt - d.vz) * 0.15f;
    if (!isfinite(d.vx) || !isfinite(d.vz) || raw > 40) d.vx = d.vz = 0;   // placed anew
    float v = hypotf(d.vx, d.vz);
    d.px = x, d.pz = z, d.py = y;
    if (lock > 0 && fabsf(art) > 0.9f * lock && v > 1 && yr > 0.01f) d.radius += (v / yr - d.radius) * 0.05f;
    float throttle = 0, steer = 0, brake = 1, lift = 0;
    int hold = 1;   // standing: handbrake on
    d.load = payload_t(d.m);

    if (j.paused || d.phase == SPAWN || !j.st[0].set || !j.st[1].set) {
    } else if (d.phase == LOADING) {   // until the bed holds the load asked for (2 s on end), or Drive on
        float t = payload_t(d.m);
        d.full = j.fill_t > 0 && t >= j.fill_t ? d.full + 1 : 0;
        if (d.full > 120 && !d.leave) d.leave = LEAVE_TICKS;   // full: a few seconds yet to get the bucket away
        if (d.leave) snprintf(d.status, sizeof d.status, "full, leaves in %d s", (d.leave + 59) / 60);
        else if (t >= 0 && j.fill_t > 0) snprintf(d.status, sizeof d.status, "loading %.1f of %.0f t", t, j.fill_t);
        else if (t >= 0) snprintf(d.status, sizeof d.status, "loading %.1f t, until Drive on", t);
        else snprintf(d.status, sizeof d.status, "at the load stick, until Drive on");
        static int go = getenv("AP_GO") ? 1 : 0;   // AP_GO=1: it drives on empty (tests/headless)
        if ((d.leave && --d.leave == 0) || d.go || go) d.go = 0, d.leave = 0, leg(d, TO_UNLOAD);
    } else if (d.phase == TIPPING) {
        lift = d.wait > 300 ? 1 : -1;
        // the bed up: a jolt on, brake, a jolt back, brake, so the rest slides off where it stands
        int t = TIP_TICKS - 240 - d.wait;
        if (t >= 0 && d.wait > 300) {
            int c = t % 90;
            hold = 0;
            if (c < 18) throttle = 0.7f, brake = 0;
            else if (c >= 45 && c < 63) throttle = -0.7f, brake = 0;
        }
        snprintf(d.status, sizeof d.status, "tipping");
        if (--d.wait <= 0) leg(d, TO_LOAD);
    } else if (d.np > 1) {
        float s = 0;
        for (int guard = 0; guard < 64 && d.np; guard++) {
            Way b = d.path[d.i];
            int last = d.i == d.np - 1, change = !last && d.path[d.i + 1].rev != b.rev;
            float near = dxz(x, z, b.x, b.z), tol = last ? 0.3f : change ? 1.5f : 1;   // the last: on it
            Way a = d.path[d.prv];
            float dx = b.x - a.x, dz = b.z - a.z, l2 = dx * dx + dz * dz;
            s = l2 > 1e-4f ? ((x - a.x) * dx + (z - a.z) * dz) / l2 : 1;
            // there: level with it or near it; where it changes gear, only once it stands (else on to the next point
            // while it still rolls this way); the last, level with it counts only near it
            if (((s < 1 || (last && v > 0.6f && near > 6)) && near > tol) || (change && v > 0.6f)) break;
            if (last) { arrived(d); break; }
            if (change) d.ix = d.iz = 0, d.turn = 0, d.st = 0;
            d.prv = d.i++, s = 0;
        }
        const Stick &ls = j.st[0];
        if (d.np && d.phase == TO_LOAD && dxz(x, z, ls.x, ls.z) < 30 && taken(ls, d)) {
            snprintf(d.status, sizeof d.status, "waiting: the load stick is taken");
        } else if (d.np) {
            hold = 0;
            int rev = d.path[d.i].rev;
            float hy = rev ? wrap(y + (float)M_PI) : y;   // the way it moves
            // A hauler forward is steered by its front axle (FRONT_AXLE behind its position) and its front's heading:
            // the front follows the way and the rear after it, 0.3 m inside in the tightest turn. (Steered by the
            // rear's heading it weaved from lock to lock: the rear swings out first as the joint turns, and the aim
            // was hardly ahead of its nose.) The aim: LOOK_S s ahead of the front axle, its steering takes that long.
            int fwd = lock > 0 && !rev;
            float look = fwd ? JOINT + BOGIE - FRONT_AXLE + clampf(LOOK_M + LOOK_S * v, 3, 14) : (rev ? 3.5f : 4) + 0.35f * v;
            Way a = d.path[d.prv];
            float tx, tz, sc = clampf(s, 0, 1), cx = a.x + (d.path[d.i].x - a.x) * sc, cz = a.z + (d.path[d.i].z - a.z) * sc;
            float left = look;
            // A steady offset beside the path (the machine steers other than the gain assumes): aim that much further
            // out, slowly, and let it fade on straights.
            d.ix += (cx - x) * 0.3f * dt, d.iz += (cz - z) * 0.3f * dt;
            if (rev || fwd) d.ix = d.iz = 0;   // backing it swings the machine off: none; a hauler forward needs none
            d.ix *= 1 - 0.1f * dt, d.iz *= 1 - 0.1f * dt;
            float il = hypotf(d.ix, d.iz);
            if (il > 3) d.ix *= 3 / il, d.iz *= 3 / il;
            int k = d.i;
            while (k < d.np - 1 && d.path[k + 1].rev == d.path[k].rev && left > dxz(cx, cz, d.path[k].x, d.path[k].z)) {
                left -= dxz(cx, cz, d.path[k].x, d.path[k].z);
                cx = d.path[k].x, cz = d.path[k].z;
                k++;
            }
            float dk = dxz(cx, cz, d.path[k].x, d.path[k].z);
            if (left < dk && dk > 1e-3f) tx = cx + (d.path[k].x - cx) * left / dk, tz = cz + (d.path[k].z - cz) * left / dk;
            else {   // the end of the path or of this gear: aim on beyond it along its last stretch, else the aim comes
                // onto the machine and the last metres steer hard (a kink as it stops)
                const Way &e = d.path[k], &f = d.path[k > 0 ? k - 1 : 0];
                float ex = e.x - f.x, ez = e.z - f.z, el = hypotf(ex, ez), more = left - dk;
                tx = e.x, tz = e.z;
                if (el > 1e-3f) tx += ex / el * more, tz += ez / el * more;
            }
            tx += d.ix, tz += d.iz;
            float ox = x, oz = z, oy = hy;   // where it steers from, and its heading there
            if (fwd) {
                Pose fp = pose(d.m);
                oy = ml_yaw(d.m), ox = (float)fp.x - FRONT_AXLE * sinf(oy), oz = (float)fp.z - FRONT_AXLE * cosf(oy);
            }
            float dist = fmaxf(dxz(ox, oz, tx, tz), 1.0f);
            float err = wrap(atan2f(tx - ox, tz - oz) - oy);
            int shunt = 0;
            g_dbg[0] = err, g_dbg[1] = x, g_dbg[2] = z, g_dbg[3] = tx, g_dbg[4] = tz;
            // The point too far round to reach (and 2 m on since the last shunt): a few metres the other way on the
            // other lock, which turns it the same way, then on again. A turn on the spot, not a wide circle.
            if (d.turn || (fabsf(err) > (rev ? 1.3f : 1.6f) && (d.st == 0 || dxz(x, z, d.sx, d.sz) > 2))) {
                if (!d.turn) d.turn = err > 0 ? 1 : -1, d.sx = x, d.sz = z, d.st = 0;
                steer = (float)(rev ? -d.turn : d.turn), shunt = 1, d.st += dt;
                if (fabsf(err) < (rev ? 0.4f : 0.6f) || dxz(x, z, d.sx, d.sz) > 5 || d.st > 10)
                    d.turn = 0, d.sx = x, d.sz = z, d.st = 1e-3f;   // from here 2 m on before another
            } else if (fwd) {
                // pure pursuit: the front axle's curve 2 sin(err) / distance, and the joint's angle that drives it:
                // curve = sin(angle) / (LF cos(angle) + BOGIE), LF the front axle ahead of the joint
                const float LF = JOINT - FRONT_AXLE;
                float kap = 2 * sinf(err) / dist, a = asinf(clampf(kap * BOGIE / sqrtf(1 + kap * kap * LF * LF), -1, 1)) + atanf(kap * LF);
                d.turn = 0, steer = clampf(-a / lock * s_steer / 6, -1, 1);
            } else {
                d.turn = 0;
                // pure pursuit: curvature 2 sin(err) / distance; backing up, the same steering turns the other way
                steer = clampf((rev ? 1.2f : -1) * s_steer * 2 * sinf(err) / dist, -1, 1);
            }
            float want = rev ? REV_MAX : s_max_kmh / 3.6f;
            // to stop on a stop point (the end, a change of gear): there 0.3 m short, past it at once
            float ahead = s >= 1 ? 0 : dxz(x, z, d.path[d.i].x, d.path[d.i].z), dec = d.load > 1 ? DEC * 0.7f : DEC;
            for (int q = d.i; q < d.np && ahead < v * v / (2 * dec) + 20; q++) {
                float ps = point_speed(d, q);
                want = fminf(want, sqrtf(ps * ps + 2 * dec * fmaxf(ahead - (ps == 0 ? 0.3f : 0), 0)));
                if (ps == 0) break;
                if (q + 1 < d.np) ahead += dxz(d.path[q].x, d.path[q].z, d.path[q + 1].x, d.path[q + 1].z);
            }
            if (d.prv > 0 && d.path[d.prv].rev == rev) {   // the stretch it is on: what the points at its ends allow
                float p0 = point_speed(d, d.prv), p1 = point_speed(d, d.i);
                if (p0 > 0 && p1 > 0) want = fminf(want, fmaxf(p0, p1));
            }
            // A machine or someone on the way ahead: it stops OBST_GAP short of them in good time, braking as gently
            // as a loaded hauler must (its front 7 m ahead of its point forward, 2 m backing). Standing for them
            // OBST_REPLAN s, a way round them.
            static Obst ob[96];
            const Stick &tgt = j.st[d.phase == TO_LOAD ? 0 : 1];
            int no = machines_around(d.m, tgt.x, tgt.z, 9, ob, 96), waiting = 0;
            float mo = machine_ahead(d, x, z, ob, no);
            if (mo < 1e8f) {
                float room = mo - (lock > 0 ? (rev ? 2.0f : 7.0f) : 3.0f) - OBST_GAP;
                want = fminf(want, sqrtf(2 * (d.load > 1 ? 1.2f : 1.6f) * fmaxf(room, 0)));
                waiting = room < 0.5f;
            }
            if (waiting && v < 0.3f) d.ow += dt;
            else if (!waiting) d.ow = 0;
            if (fabsf(err) > 0.6f) want = fminf(want, 2.5f);   // well off the line or turning round: slowly
            if (d.i == d.np - 1) want = fminf(want, REV_MAX);   // the straight onto the stick: slowly, to stand straight
            {   // downhill on this stretch
                const Way &a = d.path[d.prv], &b = d.path[d.i];
                float l = dxz(a.x, a.z, b.x, b.z);
                if (l > 0.3f && isfinite(a.y) && isfinite(b.y)) want = fminf(want, down_speed((b.y - a.y) / l));
            }
            d.travel = clampf(d.travel + 0.3f * (want - v) * dt, 0, 1);
            throttle = clampf(d.travel + 0.25f * (want - v), 0, 1);
            brake = clampf(0.8f * (v - want - 0.2f), 0, 1);
            if (brake > 0.3f) d.travel = 0, throttle = 0;
            if (shunt) throttle = (v < 1.5f ? clampf(0.4f + 0.2f * d.st, 0, 1) : 0) * (rev ? 1 : -1), brake = 0;   // more
            else if (rev) throttle = -throttle;                                                                    // standing
            if (v < 1.0f && lock > 0 && fabsf(steer * lock - art) > 0.15f) throttle = 0, brake = 1, d.travel = 0;   // steer first
            // Near the unload stick and no nearer for a while (a heap from the last loads in the way): tips here.
            float du = dxz(x, z, j.st[1].x, j.st[1].z);
            const Way &end = d.path[d.np - 1];
            float dl = dxz(x, z, end.x, end.z);   // to where it is to stand at the load stick
            if (d.phase == TO_UNLOAD) {
                if (du < d.best - 0.3f) d.best = du, d.stuck = 0;
                else if (du < STUCK_NEAR && !waiting) d.stuck += dt;
                if (d.stuck > STUCK_S) {
                    ml_log("autopilot: %s: no nearer the unload stick than %.1f m for %.0f s, tips here", j.name, du, STUCK_S);
                    arrived(d);
                    throttle = 0, brake = 1, hold = 1;
                }
            }
            // Short of where it is to stand at the load stick and no nearer for a while (soil spilt there, the ground
            // changed): a way planned again from here, twice; then it stands where it got, if the excavator reaches
            // it there (its bed within R_MAX), else it says so.
            if (d.phase == TO_LOAD) {
                if (dl < d.best - 0.3f) d.best = dl, d.stuck = 0;
                else if (dl < STUCK_NEAR && !waiting) d.stuck += dt;
                if (d.stuck > STUCK_S) {
                    throttle = 0, brake = 1, hold = 1;
                    if (dl < 4 || (d.retry >= 2 && dl < 7)) {
                        ml_log("autopilot: %s: no nearer where it loads than %.1f m, loads here", j.name, dl);
                        arrived(d);
                    } else if (d.retry < 2) {
                        ml_log("autopilot: %s: no nearer where it loads than %.1f m, plans again", j.name, dl);
                        int r = d.retry + 1;
                        leg(d, TO_LOAD);
                        d.retry = r;
                    } else {
                        ml_log("autopilot: %s: cannot get nearer the load stick than %.1f m", j.name, dl);
                        d.stuck = 0, d.blocked = 1, d.bw = BLOCK_WAIT;
                    }
                }
            }
            if (d.ow > OBST_REPLAN && d.np) {
                ml_log("autopilot: %s: a machine in the way for %.0f s, plans round it", j.name, OBST_REPLAN);
                d.ow = 0;
                leg(d, d.phase);
                throttle = 0, brake = 1, hold = 1;
            }
            // No headway with the throttle open elsewhere: something in the way, or too steep. It stands a few seconds
            // (a line on screen says why) and tries again; the line goes once it moves.
            if (v > 1) d.blocked = 0, d.bt = 0;
            if (d.bw > 0) {
                d.bw -= dt, throttle = 0, brake = 1, hold = 1, d.travel = 0;
            } else if ((d.phase == TO_UNLOAD && du < STUCK_NEAR) || (d.phase == TO_LOAD && dl < STUCK_NEAR) || waiting) {
                d.bt = 0;   // there the heap rules above
            } else if (!shunt && fabsf(throttle) > 0.85f && v < 0.3f && (d.bt += dt) > BLOCK_S) {
                float ahead = ground(x + sinf(hy) * 4, z + cosf(hy) * 4, NAN), here = ground(x, z, NAN);
                d.blocked = isfinite(ahead) && isfinite(here) && (ahead - here) / 4 > 0.12f ? 2 : 1, d.bt = 0, d.bw = BLOCK_WAIT;
                ml_log("autopilot: %s: no headway at %.1f %.1f, %s", j.name, x, z, d.blocked == 2 ? "too steep" : "blocked");
            } else if (fabsf(throttle) <= 0.85f || v >= 0.3f) d.bt = 0;
            snprintf(d.status, sizeof d.status, "%s %s  %.0f km/h", shunt ? "shunting at" : rev ? "backing to" : "to",
                     d.phase == TO_LOAD ? "load" : "unload", v * 3.6f);
            if (d.blocked) snprintf(d.status, sizeof d.status, "%s", d.blocked == 2 ? "too steep" : "blocked");
            else if (waiting) snprintf(d.status, sizeof d.status, "waiting: something in the way");
            static int dbg = getenv("AP_DIGDBG") ? 1 : 0;   // AP_DIGDBG=1: a trace in the log (tests/headless)
            static int trc;
            if (dbg && trc++ % 6 == 0) {
                Pose fp = pose(d.m);
                ml_log("hl: %s %.2f %.2f yaw %.3f front %.2f %.2f yaw %.3f art %.3f v %.2f want %.2f steer %.2f thr %.2f "
                       "br %.2f err %.2f off %.2f front off %.2f pt %d/%d", rev ? "R" : "F", x, z, y, fp.x, fp.z, ml_yaw(d.m),
                       art, v, want, steer, throttle, brake, err, off_way(d, x, z), off_way(d, (float)fp.x, (float)fp.z), d.i, d.np);
            }
            static int tick;   // ponytail: a line every 2 s while the network driving is new; drop once it is proven
            if (tick++ % 120 == 0)
                ml_log("autopilot: %s at %.1f %.1f yaw %.2f, point %d of %d (%.1f %.1f%s), aim %.1f %.1f, err %.2f, "
                       "steer %.2f, throttle %.2f, %.1f m/s (raw %.1f), art %.2f, full lock turns %.1f m", j.name, x, z, y, d.i,
                       d.np, d.path[d.i].x, d.path[d.i].z, rev ? " R" : "", tx, tz, err, steer, throttle, v, raw, art, d.radius);
        }
    } else if (!d.replan && (d.phase == TO_LOAD || d.phase == TO_UNLOAD)) arrived(d);   // planned where it stands
    if (d.phase == TO_LOAD) lift = -1;   // the bed down, all the way
    float tl = clampf(throttle - steer, -1, 1), tr = clampf(throttle + steer, -1, 1), hb = hold ? 1.0f : 0.0f;
    memcpy(in + IN_THROTTLE, &throttle, 4);
    memcpy(in + IN_STEER, &steer, 4);
    memcpy(in + IN_LIFT, &lift, 4);
    memcpy(in + IN_BRAKE, &brake, 4);
    memcpy(in + IN_HANDBRAKE, &hb, 4);
    memcpy(in + IN_TRACK_L, &tl, 4);
    memcpy(in + IN_TRACK_R, &tr, 4);
}

// ---- loading: an excavator digs a load job's area and fills the haulers at its haul job's load stick ----

// Whether x, z is inside the area its sticks close in, in the order placed (even-odd).
static int in_area(const Job &j, float x, float z) {
    int in = 0;
    for (int i = 0, k = j.na - 1; i < j.na; k = i++) {
        const float *a = j.area[i], *b = j.area[k];
        if ((a[2] > z) != (b[2] > z) && x < (b[0] - a[0]) * (z - a[2]) / (b[2] - a[2]) + a[0]) in = !in;
    }
    return in;
}

// The height it digs down to at x, z: on the plane through the sticks' marks (pl, read_sticks).
static float level_at(const Job &j, float x, float z) { return j.na >= 3 ? j.pl[0] + j.pl[1] * x + j.pl[2] * z : NAN; }

// The plane through area's points (x, mark, z), least squares: exact through 3, level when they stand in a line.
static void fit_plane(Job &j) {
    float mx = 0, my = 0, mz = 0, xx = 0, xz = 0, zz = 0, xy = 0, zy = 0;
    for (int i = 0; i < j.na; i++) mx += j.area[i][0] / j.na, my += j.area[i][1] / j.na, mz += j.area[i][2] / j.na;
    for (int i = 0; i < j.na; i++) {
        float x = j.area[i][0] - mx, y = j.area[i][1] - my, z = j.area[i][2] - mz;
        xx += x * x, xz += x * z, zz += z * z, xy += x * y, zy += z * y;
    }
    float det = xx * zz - xz * xz, a = 0, c = 0;
    if (det > 1e-3f * (xx + zz) * (xx + zz) + 1e-6f) a = (xy * zz - zy * xz) / det, c = (zy * xx - xy * xz) / det;
    j.pl[0] = my - a * mx - c * mz, j.pl[1] = a, j.pl[2] = c;
}

// A load job's area from the game's grade sticks of its colour (g_ga, read_grade), and its plane.
static void read_sticks(Job &j) {
    if (!g_site) return;   // the self-check fills the area itself
    const GArea &g = g_ga[j.garea & 7];
    j.na = 0;
    for (int i = 0; i < g.n && j.na < MAX_AREA; i++) {   // ponytail: 64 sticks; the game holds 256
        float *q = j.area[j.na++];
        q[0] = g.x[i], q[1] = g.y[i], q[2] = g.z[i], q[3] = ground(g.x[i], g.z[i], g.y[i]);
    }
    fit_plane(j);
}

#define DIG_CELL 1.0f   // m: the area is dug in cells this wide
#define DIG_TOL 0.1f    // m: a cell this near the level is done
#define R_FOOT 3.0f     // m from the slew's middle: its tracks' ground; dug no deeper below it than 1:1 beyond this,
                        // else the bank under it gives (ponytail: 45 deg for any soil)
// The lowest a cut may go at x, z: the level, or the bank under the excavator at mx, mz.
static float dig_floor(const Job &j, float x, float z, float mx, float mz) {
    return fmaxf(level_at(j, x, z), ground(mx, mz, -1e9f) - (dxz(x, z, mx, mz) - R_FOOT));
}
// A hauler of haul job k standing at its load stick, loading and not yet leaving: its bed's middle (x, z) and rail
// height (y), and its tonnes. hauler.toml: the joint 1.75 m behind the front's middle (hinge_front_z), the bed's
// middle 3.41 m behind the joint (hinge_rear_z 2.525, [bed] pivot -2.075, lip -1.2 to front 3.58), its rail about
// 1.6 m above the machine's position (pivot y 0.55, rail_y 1.01).
#define HINGE_F 1.75f
#define BED_BACK 3.41f
#define BED_RIM 1.6f
static int hauler_at(int k, float bed[3], float *t, float *yaw = 0) {
    if (k < 0 || k >= nj || jobs[k].type != HAUL || jobs[k].paused) return 0;
    for (int i = 0; i < nd; i++) {
        const Drive &h = drives[i];
        if (h.job != k || !h.m || h.phase != LOADING || h.leave || payload_t(h.m) < 0) continue;
        Pose p = pose(h.m);
        float lock, yf = ml_yaw(h.m), yr = wrap(yf + steer_now(h.m, &lock));
        bed[0] = (float)p.x - HINGE_F * sinf(yf) - BED_BACK * sinf(yr), bed[2] = (float)p.z - HINGE_F * cosf(yf) - BED_BACK * cosf(yr);
        bed[1] = (float)p.y + BED_RIM, *t = payload_t(h.m);
        if (yaw) *yaw = yr;
        return 1;
    }
    return 0;
}

// A bed can be full long before it weighs what its job asks (sand is light): full is the bed that would not hold
// most of the next bucket (BED_L, by the weight a grain has shown to have), or that took less than half of the last
// one. Its hauler is then sent off as if it had its load. Asked as the next bucket is about to go in (the last one
// has settled by then): t the bed's load now, n this bucket's grains.
#define BED_L 10000.0f    // grains (about a litre each) a hauler's bed holds, heaped (ponytail: hauler.toml's bed;
                          // another bed is found full by what it no longer takes)
#define GRAIN_T 0.0009f   // t a grain of soil, until a bucket has shown it: 0.83 kg of sand, 1.05 kg of dirt
static bool bed_full(int k, float t, int n, Bed *b) {
    if (!(b->kg > 0)) b->kg = GRAIN_T;
    if (b->n > 500 && b->t < 0.3f && t > b->t) b->kg = clampf((t - b->t) / b->n, 0.0005f, 0.0015f);   // into an empty bed: all of it
    // (b->t > 0.3: a first bucket tipped beside an empty bed is not a full bed)
    bool full = (b->n > 250 && b->t > 0.3f && t > b->t - 0.5f && t - b->t < 0.5f * b->n * b->kg) || t / b->kg + 0.8f * n > BED_L;
    b->t = t, b->n = full ? 0 : n;
    for (int i = 0; full && i < nd; i++) {
        Drive &h = drives[i];
        if (h.job != k || !h.m || h.phase != LOADING || h.leave) continue;
        h.leave = LEAVE_TICKS;
        ml_log("autopilot: %s: its bed takes no more at %.1f t, it leaves", jobs[k].name, t);
    }
    return full;
}

#define R_NEAR 3.75f    // m from the slew's axis: the edge no nearer (its tracks)
#define DIG_DR 0.25f
// The excavator's arm, measured in the game (tests/headless/exc_cal.tk; excavator.toml [arm] has the same lengths):
// the boom's foot on the house, ahead of the slew's axis and above the machine's position; the boom's angle up from
// level, the stick's down from the boom's line (120 at 30: it hangs straight down), the bucket's curled in from the
// stick's line. The bucket ([bucket] profile, in its own frame: z from its origin to the point the game
// reports, EXC_LIP, which is the top of its mouth; y toward its back): its floor ends 0.25 m under that point and
// its teeth reach 0.23 m on, TIP_F along z and TIP_U along y from it; that tip is TIP_L from the pin, TIP_A below
// the stick's line less the bucket's angle (BK_A: the bucket's z from that line), and the floor points TEETH_A
// below it there (the angle a cut wants is the floor's).
// The levers: lift + raises the boom, reach + folds the stick in, tilt + curls the bucket, slew + turns the house's
// heading down; RATE rad/s at a full lever.
#define FOOT_Y 1.395f
#define FOOT_Z 0.3069f
#define BOOM_L 5.9985f
#define STICK_L 2.976f
#define TIP_L 2.54f
#define TIP_A 0.343f
#define TIP_F 0.0898f
#define TIP_U -0.456f
#define BK_A 0.052f
#define TEETH_A 1.108f
static const float JMIN[4] = {-1e9f, -45 * (float)M_PI / 180, 35 * (float)M_PI / 180, -40 * (float)M_PI / 180};
static const float JMAX[4] = {1e9f, 65 * (float)M_PI / 180, 165 * (float)M_PI / 180, 120 * (float)M_PI / 180};
static const float RATE[4] = {0.676f, 0.269f, 0.448f, 1.005f};
static const int IN_ARM[4] = {IN_SLEW, IN_LIFT, IN_REACH, IN_TILT};

#define T_ENTER -2.2f    // rad: the bucket's floor going in (0 level and away from the machine, -pi/2 down)
#define T_DRAG -2.85f    // dragged in: 17 deg under level, the teeth toward the machine
#define RAKE 0.0f        // rad: the bucket's floor turned this far toward its mouth from the way its edge moves (none:
                         // raked, it pushes a heap ahead of its edge and lifts out a fifth of it; flat, the heap rides in)
#define ENTER_SLOPE 0.8f // the edge goes in down this slope
#define T_IN -3.55f      // rad: the bucket's floor tipped in this far about its edge, the soil on its front slides to its back
#define SCOOP 0.4f       // m: a stroke ends this far out from its near end, the rest of the way the bucket tips in
#define T_CARRY -4.45f   // rad: curled shut, its mouth up
#define K_DUMP -0.55f    // rad, the bucket's joint: open, tipped out
#define CUT 0.45f        // m: how deep a stroke cuts below the ground as it lay
#define BUCKET_M3 2.0f   // m³: a bucket full (ponytail: from its drawing, 1.4 m wide)
#define BUCKET_W 1.4f
#define LEAN 0.04f       // rad: leaning this much further than as the stroke began, the cut is raised; twice, given up
#define OVER_BED 2.9f    // m: the pin above the bed's rail, swinging over it and tipping (the edge passes 2.3 m below)
#define BED_PAST -0.3f   // m: the pin past the bed's middle, tipping (short of it: the load slides out forward)
#define DUMP_LEVER 0.35f // the bucket's lever tipping out: faster, it throws its load past the bed
#define R_CARRY 4.8f     // m: the pin from the slew's axis, the bucket carried

// Whether the arm can hold its edge r from the slew's axis and h above the machine's position, the bucket's floor at ta.
static int arm_reach(float r, float h, float ta) {
    float a3 = ta + TEETH_A - TIP_A, pr = r - TIP_L * cosf(a3) - FOOT_Z, ph = h - TIP_L * sinf(a3) - FOOT_Y, dc = hypotf(pr, ph);
    float bs = 2 * BOOM_L * STICK_L, sq = BOOM_L * BOOM_L + STICK_L * STICK_L;
    if (dc * dc < sq + bs * cosf(JMAX[2]) + 0.3f || dc * dc > sq + bs * cosf(JMIN[2]) - 0.5f) return 0;
    float b = atan2f(ph, pr) + acosf(clampf((BOOM_L * BOOM_L + dc * dc - STICK_L * STICK_L) / (2 * BOOM_L * dc), -1, 1));
    float k = b - acosf(clampf((dc * dc - sq) / bs, -1, 1)) - ta - TEETH_A;
    return b > JMIN[1] + 0.03f && b < JMAX[1] - 0.03f && k > JMIN[3] + 0.03f && k < JMAX[3] - 0.03f;
}

// The next stroke for an excavator at mx, my, mz: of the bearings all round the one whose ground, read from far to
// near, gives the fullest bucket (the higher above its level the better, a little toward bearing pref); the stroke
// from the farthest ground to dig in until the bucket is full, the ground along it and the cut under it kept (g.g0,
// g.cy). Only inside the area a bucket wide, above dig_floor, where the arm reaches. 0 when none.
static int dig_pick(const Job &j, float mx, float my, float mz, float pref, Dig &g) {
    float best = 0.08f;   // m³: less is no stroke
    int found = 0;
    for (int a = 0; a < 72; a++) {
        float yaw = wrap(a * (float)M_PI / 36), sx = sinf(yaw), cx = cosf(yaw), vol = 0, top = 0, r0 = 0, r1 = 0, g0[DIG_N], cy[DIG_N];
        for (int i = DIG_N - 1; i >= 0; i--) {
            float r = R_NEAR + i * DIG_DR, x = mx + sx * r, z = mz + cx * r, fl = dig_floor(j, x, z, mx, mz);
            g0[i] = ground(x, z, fl), cy[i] = fmaxf(fl, g0[i] - CUT);
            if (r1 || vol >= BUCKET_M3 * 1.15f) continue;   // full, or ended
            bool ok = in_area(j, x + cx * BUCKET_W / 2, z - sx * BUCKET_W / 2) && in_area(j, x - cx * BUCKET_W / 2, z + sx * BUCKET_W / 2) &&
                      arm_reach(r, cy[i] - my, r0 ? T_DRAG : T_ENTER);
            float above = g0[i] - fl;
            if (!r0 && ok && above > DIG_TOL) r0 = r;
            if (r0 && !ok && r0 - r < 0.75f) { r0 = 0, vol = 0, top = 0; continue; }   // no stroke from out there: nearer
            if (r0 && !ok) { r1 = r + DIG_DR; continue; }
            if (r0) vol += fminf(above, CUT) > 0 ? fminf(above, CUT) * DIG_DR * BUCKET_W : 0, top = fmaxf(top, above);
        }
        if (!r0) continue;
        if (!r1) r1 = R_NEAR;
        for (; r1 < r0 - 1.0f; r1 += DIG_DR) {   // nothing to cut at its near end: stopped short of that
            int i = (int)((r1 - R_NEAR) / DIG_DR + 0.5f);
            if (g0[i] - cy[i] > DIG_TOL) break;
        }
        float score = fminf(vol, BUCKET_M3) + 0.25f * fminf(top, 2) - 0.1f * fabsf(wrap(yaw - pref));
        if (vol > 0.08f && r0 - r1 >= 0.75f && score > best) {
            best = score, found = 1, g.yaw = yaw, g.r0 = r0, g.r1 = r1;
            memcpy(g.g0, g0, sizeof g0), memcpy(g.cy, cy, sizeof cy);
        }
    }
    return found;
}

// How many m² of the area still stand above the level.
static int dig_left(const Job &j) {
    float x0 = 1e9f, z0 = 1e9f, x1 = -1e9f, z1 = -1e9f;
    for (int i = 0; i < j.na; i++)
        x0 = fminf(x0, j.area[i][0]), x1 = fmaxf(x1, j.area[i][0]), z0 = fminf(z0, j.area[i][2]), z1 = fmaxf(z1, j.area[i][2]);
    int left = 0;
    if (j.na < 3 || (x1 - x0) * (z1 - z0) > 250000) return 0;   // ponytail: 500 m square at most, a coarser grid past that
    for (float cz = floorf(z0) + 0.5f; cz < z1; cz += 1)
        for (float cx = floorf(x0) + 0.5f; cx < x1; cx += 1)
            left += in_area(j, cx, cz) && ground(cx, cz, NAN) - level_at(j, cx, cz) > DIG_TOL;
    return left;
}

// A value of the stroke's g0 or cy at r.
static float dig_at(const float *v, float r) {
    float f = clampf((r - R_NEAR) / DIG_DR, 0, DIG_N - 1.001f);
    int i = (int)f;
    return v[i] + (v[i + 1] - v[i]) * (f - i);
}

// One tick of an excavator on a load job.
// The soil in an excavator's bucket, in grains (the game's loose soil; about a litre each): the site's own list of
// them (0x30 bytes each: float x, y, z, then at 0x10 its velocity, at 0x1c a u32 that is 0 for a dead one; the debug
// dump's "mirror_alive" counts it at 0x100b5ae44), those inside the bucket's outline in the arm's plane. The outline
// in the bucket's own frame (z from its hinge to its edge, y toward its back; the box the game holds soil in,
// excavator.toml's [bucket]: 1.65 m long, 0.96 m deep under its mouth), from the teeth's tip at tr out and th high,
// the floor's angle teeth; heap: m out of its mouth still counted. The arm stands 0.22 m beside the slew's axis.
#define SITE_GRAINS ML_GAME_VALUE(0x4cb8, 0x4d30, 0x4d70, 0x4d10)
static int bucket_grains(uintptr_t site, float mx, float mz, float house, float tr, float th, float teeth, float heap) {
    const uint8_t *b = *(const uint8_t **)(site + SITE_GRAINS), *e = b + ml_vec_n(site + SITE_GRAINS, 0x30) * 0x30;
    if (!b || e < b || e - b > 0x30 * 2000000) return 0;
    float ez = teeth + 1.16f, cz = cosf(ez), sz = sinf(ez), sh = sinf(house), ch = cosf(house);
    tr -= 0.23f * cosf(teeth), th -= 0.23f * sinf(teeth);   // from the teeth's tip to the edge they stand on
    int n = 0;
    for (; b < e; b += 0x30) {
        float q[3];
        uint32_t alive;
        memcpy(q, b, 12), memcpy(&alive, b + 0x1c, 4);
        if (!alive) continue;
        float dx = q[0] - mx, dz = q[2] - mz, r = dx * sh + dz * ch - tr, h = q[1] - th;
        float z = 1.72f + r * cz + h * sz, y = -0.25f - r * sz + h * cz;
        n += fabsf(dx * ch - dz * sh + 0.22f) < 0.75f && z > 0 && z < 1.8f && y < 1.05f && y > 0.1f - 0.207f * z - heap;
    }
    return n;
}

static void dig(Drive &d, uint8_t *in) {
    const Job &j = jobs[d.job];
    Dig &g = d.dg;
    float cmd[4] = {0, 0, 0, 0}, jn[4];
    memcpy(jn, (const void *)(d.m + EXC_JOINTS), sizeof jn);
    Pose p = pose(d.m);
    float mx = (float)p.x, my = (float)p.y, mz = (float)p.z;
    // as the game has them: the house's heading (0x10020b5a8: the body's turned by -slew), the bucket's pin and edge,
    // how far the house leans
    const float *hf = (const float *)(d.m + EXC_HOUSE_FWD), *hu = (const float *)(d.m + EXC_HOUSE_UP);
    const double *pin = (const double *)(d.m + EXC_PIN), *lp = (const double *)(d.m + EXC_LIP);
    float house = atan2f(hf[0], hf[2]), pr = dxz((float)pin[0], (float)pin[2], mx, mz), py = (float)pin[1];
    float a1 = jn[1], a2 = a1 - jn[2], teeth = a2 - jn[3] - TEETH_A, bk = a2 - jn[3] + BK_A, lean = acosf(clampf(hu[1], -1, 1));
    // the teeth's tip (lr from the slew's axis, at height ly): from the point the game reports, along the bucket's frame
    float lr = dxz((float)lp[0], (float)lp[2], mx, mz) + TIP_F * cosf(bk) - TIP_U * sinf(bk);
    float ly = (float)lp[1] + TIP_F * sinf(bk) + TIP_U * cosf(bk);
    bool sane = isfinite(house) && isfinite(pr) && isfinite(lr) && isfinite(ly) && isfinite(lean) && isfinite(teeth) && pr < 15 && lr < 15;
    // the levers for the joints' rates (boom, stick, bucket; rad/s): all slowed alike when one would be past full
    auto rates = [&](float rb, float rs, float rk) {
        float q[3] = {rb, rs, rk}, m = 1;
        for (int i = 0; i < 3; i++) {
            if ((q[i] > 0 && jn[i + 1] > JMAX[i + 1] - 0.01f) || (q[i] < 0 && jn[i + 1] < JMIN[i + 1] + 0.01f)) q[i] = 0;
            m = fmaxf(m, fabsf(q[i]) / RATE[i + 1]);
        }
        for (int i = 0; i < 3; i++) cmd[i + 1] = q[i] / RATE[i + 1] / m;
    };
    // the boom's and the stick's rates that move a point of the bucket (len from the pin, at angle a3 from level,
    // turning at w) by vr outward and vh up: r = FOOT_Z + B cos a1 + S cos a2 + len cos a3, h likewise with sines
    auto solve = [&](float vr, float vh, float len, float a3, float w, float *rb, float *rs) {
        float A = -BOOM_L * sinf(a1), B = -STICK_L * sinf(a2), C = BOOM_L * cosf(a1), D = STICK_L * cosf(a2);
        float rr = vr + len * sinf(a3) * w, hh = vh - len * cosf(a3) * w, det = A * D - B * C;   // det = -B S sin(stick)
        *rb = (rr * D - B * hh) / det, *rs = *rb - (A * hh - C * rr) / det;
    };
    // toward a point at most v m/s, slower the nearer
    auto toward = [&](float er, float eh, float v, float *vr, float *vh) {
        float n = hypotf(er, eh), sp = fminf(v, 2.5f * n);
        *vr = n > 1e-4f ? er / n * sp : 0, *vh = n > 1e-4f ? eh / n * sp : 0;
    };
    // the edge toward r from the slew's axis and height y, the bucket's floor toward angle ta
    auto edge_to = [&](float r, float y, float ta, float v) {
        float vr, vh, rb, rs, w = clampf(3 * (ta - teeth), -0.9f, 0.9f);
        toward(r - lr, y - ly, v, &vr, &vh);
        solve(vr, vh, TIP_L, a2 - jn[3] - TIP_A, w, &rb, &rs);
        rates(rb, rs, rb - rs - w);
    };
    // the pin toward r and y, the bucket's joint toward k (as far as it goes)
    auto pin_to = [&](float r, float y, float k, float v) {
        float vr, vh, rb, rs;
        toward(r - pr, y - py, v, &vr, &vh);
        solve(vr, vh, 0, 0, 0, &rb, &rs);
        rates(rb, rs, clampf(4 * (clampf(k, JMIN[3] + 0.02f, JMAX[3] - 0.02f) - jn[3]), -RATE[3], RATE[3]));
    };
    auto carry = [&]() { return a2 - TEETH_A - T_CARRY; };   // the bucket's joint that holds its mouth up
    // the house toward bearing yaw (if it may turn); how far off it is
    auto slew_to = [&](float yaw, bool may) {
        float e = wrap(yaw - house);
        if (may && fabsf(e) > 0.008f) cmd[0] = -copysignf(clampf(2.5f * fabsf(e), 0.1f, 1), e);
        return fabsf(e);
    };
    // the highest ground under the bucket and a bucket's width to either side of it
    auto under = [&]() {
        float top = -1e9f, sx = sinf(house), cx = cosf(house);
        for (float q = fminf(pr, lr) - 0.5f; q <= fmaxf(pr, lr) + 0.5f; q += 0.5f)
            for (float s = -BUCKET_W; s <= BUCKET_W; s += BUCKET_W)
                top = fmaxf(top, ground(mx + sx * q + cx * s, mz + cx * q - sx * s, my));
        return top;
    };
    auto next = [&](int step) { g.step = step, g.t = 0; };
    float bed[3], tl, s = g.t * (float)g_dt;
    float byaw = 0;
    int have = hauler_at(j.target, bed, &tl, &byaw);
    if (have) bed[0] += (g.nb % 3 - 1) * 1.1f * sinf(byaw), bed[2] += (g.nb % 3 - 1) * 1.1f * cosf(byaw);   // along the bed, bucket by bucket
    float over = (have ? bed[1] : my + BED_RIM) + OVER_BED;   // the pin's height carrying
    if (d.phase != DIGGING || j.paused || !sane) {
        if (!sane) snprintf(d.status, sizeof d.status, "its arm reads wrong");
    } else if (g.step == D_PICK) {
        float pref = have ? atan2f(bed[0] - mx, bed[2] - mz) : house;
        if (dig_pick(j, mx, my, mz, pref, g)) {
            g.dz = 0, g.vol = 0, g.stall = 0, next(D_READY);
        } else if (int left = dig_left(j)) {
            snprintf(d.status, sizeof d.status, "nothing left in reach (%d m² to go): move the excavator", left);
            pin_to(R_CARRY, over - 1, carry(), 0.8f);
        } else {
            next(D_DONE);
            ml_log("autopilot: %s: the area is dug down to its sticks' marks", j.name);
        }
    } else if (g.step == D_DONE) {
        snprintf(d.status, sizeof d.status, "done: dug down to the level");
    } else {
        g.t++;
        float sx = sinf(g.yaw), cx = cosf(g.yaw);
        // the cut's path: in at the stroke's far end and down on a slope, then a cut under the ground as it lay
        auto path = [&](float q) { return fmaxf(dig_at(g.cy, q), dig_at(g.g0, g.r0) + 0.1f - (g.r0 - q) * ENTER_SLOPE) + g.dz; };
        float ta = 0;
        if (g.step == D_READY) {   // swung to the stroke, the bucket open over its far end; turned only clear of the ground
            float r = g.r0 + 0.5f, y = dig_at(g.g0, g.r0) + 0.1f + 0.5f * ENTER_SLOPE, e = slew_to(g.yaw, ly > under() + 0.5f && (py > over - 1.2f || !have || fabsf(wrap(g.yaw - house)) < 0.6f));
            ta = atan2f(-ENTER_SLOPE, -1) + RAKE;
            if (e > 0.5f) pin_to(R_CARRY, over, K_DUMP, 1.0f);   // far round yet: the arm kept high (a hauler in between)
            else if (e > 0.06f) edge_to(r, fmaxf(y, under() + 1.0f), ta, 1.2f);
            else edge_to(r, y, ta, 1.2f);
            snprintf(d.status, sizeof d.status, "to its next cut");
            if ((e < 0.03f && hypotf(lr - r, ly - y) < 0.2f && fabsf(teeth - ta) < 0.15f) || s > 25)
                g.up = lean, g.sr = lr, g.lr30 = lr, g.ly30 = ly, next(D_DRAG);
        } else if (g.step == D_DRAG) {
            // dragged in along the path; leaning further than as it began (its tracks lifting) or no headway (the
            // ground too hard for this depth), the cut raised; a lot, given up
            // the tip toward a point of the path ahead; the bucket's floor turned RAKE toward its mouth from the way
            // the tip goes, and the tip never sent where the floor's back would push into the ground (that the
            // ground does not give way to: a tool's face meets at most the material's cut, its back the bearing)
            float q = fmaxf(g.r1, lr - 0.6f), depth = dig_at(g.g0, lr) - ly, dir = atan2f(path(q) - ly, q - lr);
            if (dir > 0) dir -= 2 * (float)M_PI;
            ta = clampf(dir + RAKE, -3.3f, -1.75f);
            dir = fminf(dir, teeth - 0.0f);
            slew_to(g.yaw, true);
            edge_to(lr + 0.6f * cosf(dir), ly + 0.6f * sinf(dir), ta, 0.9f);
            if (g.sr > lr) g.vol += (g.sr - lr) * BUCKET_W * clampf(depth, 0, 1), g.sr = lr;
            if (lean - g.up > LEAN) g.dz += 0.004f;
            if (lean - g.up > LEAN / 3 && cmd[1] < 0) cmd[1] = 0;   // its tracks lifting: the boom never pressed down
            if (g.t % 30 == 0) {
                if (hypotf(g.lr30 - lr, g.ly30 - ly) < 0.06f) g.dz += 0.1f, g.stall++;
                g.lr30 = lr, g.ly30 = ly;
            }
            snprintf(d.status, sizeof d.status, "cutting %.2f m deep, %.1f m³ in the bucket", fmaxf(depth, 0), g.vol);
            if (lean - g.up > 3 * LEAN || g.stall > 8 || lr < g.r1 + SCOOP || g.vol >= BUCKET_M3 || s > 20) {
                if (lean - g.up > 3 * LEAN) ml_log("autopilot: %s: leans %.0f deg further, the cut given up", j.name, (lean - g.up) * 57.3f);
                g.cr = lr, g.ct = teeth, g.ey = ly, g.in = 0, next(D_CURL);
            }
        } else if (g.step == D_CURL && !g.in) {
            // tipped in: what a drag cuts lies as a heap on the bucket's front and before its edge, and the game
            // holds soil in a bucket as in a box (excavator.toml, [bucket]: its front a plate square to its mouth
            // through the edge), where it slides only once that plate is steeper than the soil's repose. Lifted
            // as it lies, most of the heap falls off the edge. So the bucket is first turned about its edge, the
            // edge staying low under the heap, until the heap has slid to its back
            float ta2 = fmaxf(T_IN, g.ct - 0.5f * s), f = clampf((g.ct - teeth) / (g.ct - T_IN), 0, 1);
            slew_to(g.yaw, true);
            edge_to(g.cr - 0.3f * f, g.ey + 0.35f * f, ta2, 0.5f);
            if (lean - g.up > LEAN / 3 && cmd[1] < 0) cmd[1] = 0;
            snprintf(d.status, sizeof d.status, "scooping");
            if (teeth < T_IN + 0.05f || s > 6) g.in = 1, g.px = pr, g.py = py, g.t = 0;
        } else if (g.step == D_CURL) {   // tucked in: curled shut, the stick drawn in upright, the pin rising a little
            float rt = fminf(g.px, 4.8f);
            pin_to(rt, g.py + 0.5f, carry(), 0.5f);
            cmd[3] = fminf(cmd[3], 0.6f / RATE[3]);
            snprintf(d.status, sizeof d.status, "scooping");
            if ((jn[3] > fminf(carry(), JMAX[3]) - 0.06f && pr < rt + 0.2f) || s > 8) {
                ml_log("autopilot: %s: a cut %.1f to %.1f m out, %.2f m³, raised %.2f m, %d stalls", j.name, g.r0, g.cr, g.vol, g.dz, g.stall);
                next(D_LIFT);
            }
        } else if (g.step == D_LIFT) {   // up, the bucket kept level
            pin_to(R_CARRY, over, carry(), 1.0f);
            if (py > under() + 2.2f || s > 8) g.n = bucket_grains(g_site, mx, mz, house, lr, ly, teeth, 0.5f);
            if (py > under() + 2.2f || s > 8) next(g.n < 150 ? D_PICK : D_WAIT);
        } else if (g.step == D_WAIT) {   // the bucket full, until a hauler stands at the load stick
            snprintf(d.status, sizeof d.status, "bucket full: waiting for a hauler at %s's load stick",
                     j.target >= 0 && j.target < nj ? jobs[j.target].name : "?");
            pin_to(R_CARRY, over, carry(), 1.0f);
            if (have) next(D_SWING);
        } else if (g.step == D_SWING) {   // over the bed: turned once the pin is up there, tipped once over it
            float rb = have ? dxz(bed[0], bed[2], mx, mz) + BED_PAST : 0;
            if (!have) next(D_WAIT);
            else if (rb < 4.5f || rb > 8.3f) {
                snprintf(d.status, sizeof d.status, "the hauler's bed is %.1f m away: out of reach", rb - BED_PAST);
                pin_to(R_CARRY, over, carry(), 1.0f);
            } else {
                float e = slew_to(atan2f(bed[0] - mx, bed[2] - mz), py > over - 0.6f);
                pin_to(e > 0.5f ? R_CARRY : rb, over, carry(), 1.0f);
                snprintf(d.status, sizeof d.status, "loading the hauler, %.1f t", tl);
                if ((e < 0.04f && fabsf(pr - rb) < 0.3f && py > over - 0.3f) || s > 20) {
                    if (bed_full(j.target, tl, g.n, &g.bed)) next(D_WAIT);
                    else g.t0 = tl, next(D_DUMP);
                }
            }
        } else if (g.step == D_DUMP) {   // held over the bed, tipped out
            pin_to(pr, over, K_DUMP, 0.5f);
            cmd[3] = fmaxf(cmd[3], -DUMP_LEVER);   // slowly: tipped out fast, the bucket throws its load past the bed
            if (have) slew_to(atan2f(bed[0] - mx, bed[2] - mz), true);
            if ((jn[3] < K_DUMP + 0.1f && s > 2.2f) || s > 12) {
                ml_log("autopilot: %s: a bucket of %d l into the hauler, %.1f t then %.1f t", j.name, g.n, g.t0, have ? tl : -1.0f);
                g.nb++, next(D_PICK);
            }
        }
        (void)sx, (void)cx;
        static int dbg = getenv("AP_DIGDBG") ? 1 : 0;   // AP_DIGDBG=1: a trace in the log (tests/headless)
        if (dbg && g.t % 15 == 0)
            ml_log("dig: step %d t %d yaw %.2f house %.2f r0 %.2f r1 %.2f lip %.2f %.2f (ground %.2f, path %.2f, ta %.2f) pin %.2f %.2f teeth %.2f j %.2f %.2f %.2f dz %.2f vol %.2f lean %.3f cmd %.2f %.2f %.2f %.2f",
                   g.step, g.t, g.yaw, house, g.r0, g.r1, lr, ly, ground(mx + sinf(house) * lr, mz + cosf(house) * lr, 0), path(lr), ta, pr, py, teeth, jn[1], jn[2], jn[3], g.dz, g.vol, lean, cmd[0], cmd[1], cmd[2], cmd[3]);
    }
    for (int i = 0; i < 4; i++) memcpy(in + IN_ARM[i], &cmd[i], 4);
    float zero = 0;   // it stands: no tracks, no brakes worked (a press would toggle the parking brake)
    memcpy(in + IN_THROTTLE, &zero, 4), memcpy(in + IN_TRACK_L, &zero, 4), memcpy(in + IN_TRACK_R, &zero, 4);
    memcpy(in + IN_BRAKE, &zero, 4), memcpy(in + IN_HANDBRAKE, &zero, 4);
}

// ---- loading: a wheel loader takes what stands above a load job's level into the haulers ----

// As an operator works a heap: straight at it with the bucket flat on the ground, in until the bucket is full, the
// bucket curled back and lifted a little, backed out turning, forward to the hauler's side with the arms going up,
// tipped out over the bed, backed away turning toward the heap again (the "V" of a loading cycle).
// large_loader.toml: its two halves hinge 0.88 m ahead of the rear's middle (the machine's position) and 1.32 m
// behind the front's; the axles 0.88 m behind and 0.44 m ahead of those; it bends 40 deg; the arms 3.14 m.
#define SITE_TOOLS ML_GAME_VALUE(0x10b88, 0x10dd0, 0x10e30, 0x11110)   // site: the machines another carries (buckets), machine **begin, **end (0x100b52584); each has
#define CARRIER ML_GAME_VALUE(0xfe8, 0xff0, 0x1030, 0x1050)          // machine: -> the machine carrying it
#define WL_LIFT ML_GAME_VALUE(0x1354, 0x1354, 0x1394, 0x13b4)   // wheel loader: float rad, its arms (-0.717 down, 0.767 up), then its bucket's tilt (0 its
#define WL_TILT ML_GAME_VALUE(0x1358, 0x1358, 0x1398, 0x13b8)   // floor level, 0.785 curled back, -0.96 tipped out); lift > 0 and tilt > 0 raise and curl
#define WL_LIP 1.36f         // m: the bucket's edge ahead of the bucket's own position, along its floor
#define WL_REAR 0.88f
#define WL_FRONT 1.76f       // m: the front axle ahead of the hinge
#define WL_LOCK 0.698f       // rad
#define WL_TOL 0.15f         // m: ground this far above the level is taken
#define WL_FULL 2800   // grains: a bucket full (its box holds 3.3 m³)
#define WL_PEN 3.0f     // m: into the heap at most
#define WL_UP 0.74f      // rad: the arms tipping out over a bed: all the way up (lower, the bucket rams a hauler that
                         // stands higher than the loader)
#define WL_OVER 0.5f   // m: the edge short of the bed's middle, tipping
#define WL_OUT 10.0f   // m out from the bed's side: where it backs to, to come at the bed again

static uintptr_t carried(uintptr_t m) {
    uintptr_t *p = g_site ? *(uintptr_t **)(g_site + SITE_TOOLS) : 0, *e = p ? p + ml_vec_n(g_site + SITE_TOOLS, sizeof *p) : 0;
    for (; p && p < e && e - p < 4096; p++)
        if (*p && *(uintptr_t *)(*p + CARRIER) == m) return *p;
    return 0;
}

// The grains in a loader's bucket: over its floor (from its position 1.4 m along f), between its sides.
static int wl_grains(const Pose &b, const float f[3]) {
    const uint8_t *p = g_site ? *(const uint8_t **)(g_site + SITE_GRAINS) : 0, *e = p ? p + ml_vec_n(g_site + SITE_GRAINS, 0x30) * 0x30 : 0;
    float hl = hypotf(f[0], f[2]);
    if (!p || e < p || e - p > 0x30 * 2000000 || hl < 0.1f) return 0;
    float hx = f[0] / hl, hz = f[2] / hl;
    int n = 0;
    for (; p < e; p += 0x30) {
        float q[3];
        uint32_t alive;
        memcpy(q, p, 12), memcpy(&alive, p + 0x1c, 4);
        if (!alive) continue;
        float x = q[0] - (float)b.x, y = q[1] - (float)b.y, z = q[2] - (float)b.z;
        float along = x * f[0] + y * f[1] + z * f[2], up = -f[1] * (x * hx + z * hz) + hl * y;
        n += along > -0.2f && along < 1.5f && up > -0.1f && up < 1.8f && fabsf(x * hz - z * hx) < 1.5f;
    }
    return n;
}

// The nearest ground of the area above its level, from x, z heading yaw (a turn counts as 4 m a rad). 0 none.
static int wl_pick(const Job &j, float x, float z, float yaw, float *ax, float *az) {
    float x0 = 1e9f, z0 = 1e9f, x1 = -1e9f, z1 = -1e9f, best = 1e9f;
    for (int i = 0; i < j.na; i++)
        x0 = fminf(x0, j.area[i][0]), x1 = fmaxf(x1, j.area[i][0]), z0 = fminf(z0, j.area[i][2]), z1 = fmaxf(z1, j.area[i][2]);
    if (j.na < 3 || (x1 - x0) * (z1 - z0) > 250000) return 0;
    float st = fmaxf(0.5f, sqrtf((x1 - x0) * (z1 - z0)) / 80);   // ponytail: 6400 cells looked at, coarser on a big area
    for (float cz = z0 + st / 2; cz < z1; cz += st)
        for (float cx = x0 + st / 2; cx < x1; cx += st) {
            if (!in_area(j, cx, cz) || ground(cx, cz, NAN) - level_at(j, cx, cz) < WL_TOL) continue;
            float c = dxz(cx, cz, x, z) + 4 * fabsf(wrap(atan2f(cx - x, cz - z) - yaw));
            if (c < best) best = c, *ax = cx, *az = cz;
        }
    return best < 1e9f;
}

// ---- a wheel loader's ways: over ground as level as there is ----
#define LW_N 128         // cells a side at most: 1 m each, coarser where its way is long
#define LW_SIDE 0.18f    // the slope across its way: steeper (10 degrees) is no way, it could tip over with its bucket full
#define LW_GRADE 0.35f   // and along its way
static float lw_h[LW_N * LW_N], lw_gx[LW_N * LW_N], lw_gz[LW_N * LW_N], lw_g[LW_N * LW_N];
static int lw_from[LW_N * LW_N];
static unsigned char lw_done[LW_N * LW_N];

// The way from x, z to tx, tz for machine self, as few and as long straights as cost no more: a metre costs 1 on the
// level, more up or down a slope, much more across one; no way across a slope steeper than LW_SIDE, up one steeper
// than LW_GRADE, or within 2 m of another machine. Within free_r of the goal (a heap it goes into) and 4 m of the
// start no slope stops it. Its points into out (their number; 0 none found), what it costs into cost.
static int level_way(uintptr_t self, float x, float z, float tx, float tz, float free_r, Way *out, int max, float *cost) {
    float mg = 25 + 0.3f * dxz(x, z, tx, tz);   // m around its start and goal the way may swing out
    float x0 = fminf(x, tx) - mg, z0 = fminf(z, tz) - mg, sx_ = fabsf(x - tx) + 2 * mg, sz_ = fabsf(z - tz) + 2 * mg;
    float cs = fmaxf(1, fmaxf(sx_, sz_) / LW_N);
    int w = (int)fminf(ceilf(sx_ / cs), LW_N), h = (int)fminf(ceilf(sz_ / cs), LW_N);
    if (max < 2 || cs > 3) return 0;
    static Obst ob[96];
    int no = machines_around(self, x, z, 5, ob, 96);   // not its own bucket
    for (int c = 0; c < w * h; c++) lw_h[c] = NAN, lw_g[c] = INFINITY, lw_done[c] = 0;
    auto px = [&](int c) { return x0 + (c % w + 0.5f) * cs; };
    auto pz = [&](int c) { return z0 + (c / w + 0.5f) * cs; };
    auto at = [&](float qx, float qz) {
        int cx = (int)floorf((qx - x0) / cs), cz = (int)floorf((qz - z0) / cs);
        return cx < 0 || cz < 0 || cx >= w || cz >= h ? -1 : cx + cz * w;
    };
    // what a metre through cell c costs heading dx, dz (a unit vector); INFINITY: no way
    auto pass = [&](int c, float dx, float dz) {
        if (c < 0) return INFINITY;
        float qx = px(c), qz = pz(c);
        if (isnan(lw_h[c])) {
            // the slope over 4 m: what its wheels stand on, a step beside its way among it
            float h0 = ground(qx, qz, NAN), e = ground(qx + 2, qz, NAN), w_ = ground(qx - 2, qz, NAN);
            float n = ground(qx, qz + 2, NAN), s_ = ground(qx, qz - 2, NAN);
            lw_h[c] = isfinite(h0 + e + w_ + n + s_) ? h0 : INFINITY, lw_gx[c] = (e - w_) / 4, lw_gz[c] = (n - s_) / 4;
            for (int q = 0; q < no; q++) if (dxz(qx, qz, ob[q].x, ob[q].z) < ob[q].r + 2) lw_h[c] = INFINITY;
        }
        if (!isfinite(lw_h[c])) return INFINITY;
        float side = fabsf(lw_gx[c] * dz - lw_gz[c] * dx), along = fabsf(lw_gx[c] * dx + lw_gz[c] * dz);
        bool fr = dxz(qx, qz, tx, tz) < free_r || dxz(qx, qz, x, z) < 4;
        if (!fr && (side > LW_SIDE || along > LW_GRADE)) return INFINITY;
        return 1 + 3 * along + 30 * side * side;
    };
    int src = at(x, z), dst = at(tx, tz);
    if (src < 0 || dst < 0) return 0;
    if (src == dst) {   // there already
        out[0] = {x, z, 0, ground(x, z, NAN)}, out[1] = {tx, tz, 0, ground(tx, tz, NAN)};
        if (cost) *cost = dxz(x, z, tx, tz);
        return 2;
    }
    typedef std::pair<float, int> Q;
    std::priority_queue<Q, std::vector<Q>, std::greater<Q>> pq;
    lw_g[src] = 0, lw_from[src] = -1, pq.push({0, src});
    while (!pq.empty() && !lw_done[dst]) {
        int u = pq.top().second;
        pq.pop();
        if (lw_done[u]) continue;
        lw_done[u] = 1;
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                int ux = u % w + dx, uz = u / w + dz, v = ux + uz * w;
                if ((!dx && !dz) || ux < 0 || uz < 0 || ux >= w || uz >= h || lw_done[v]) continue;
                float l = dx && dz ? 1.4142f : 1, c = pass(v, dx / l, dz / l), g = lw_g[u] + c * l * cs;
                if (g < lw_g[v]) lw_g[v] = g, lw_from[v] = u, pq.push({g + dxz(px(v), pz(v), tx, tz), v});
            }
    }
    if (!lw_done[dst]) return 0;
    static int seq[LW_N * LW_N];
    int n = 0;
    for (int v = dst; v >= 0; v = lw_from[v]) seq[n++] = v;
    for (int i = 0; i < n / 2; i++) { int t = seq[i]; seq[i] = seq[n - 1 - i]; seq[n - 1 - i] = t; }
    auto qx = [&](int i) { return i == 0 ? x : i == n - 1 ? tx : px(seq[i]); };
    auto qz = [&](int i) { return i == 0 ? z : i == n - 1 ? tz : pz(seq[i]); };
    auto straight = [&](int i, int k) {   // what the straight from point i to point k costs
        float ax = qx(i), az = qz(i), bx = qx(k), bz = qz(k);
        float l = fmaxf(dxz(ax, az, bx, bz), 1e-3f), dx = (bx - ax) / l, dz = (bz - az) / l, sum = 0;
        int steps = (int)ceilf(l / (0.5f * cs));
        for (int q = 0; q < steps && isfinite(sum); q++) sum += pass(at(ax + dx * l * (q + 0.5f) / steps, az + dz * l * (q + 0.5f) / steps), dx, dz) * l / steps;
        return sum;
    };
    int m = 0;
    out[m++] = {x, z, 0, ground(x, z, NAN)};
    for (int i = 0; i < n - 1 && m < max;) {
        int j = i + 1;
        for (int k = n - 1 < i + 80 ? n - 1 : i + 80; k > i + 1; k--)   // ponytail: straights of 80 cells at most
            if (straight(i, k) <= (lw_g[seq[k]] - lw_g[seq[i]]) * 1.05f + 0.5f) { j = k; break; }
        out[m++] = {qx(j), qz(j), 0, ground(qx(j), qz(j), NAN)};
        i = j;
    }
    if (cost) *cost = lw_g[dst];
    return m;
}

// A way of n points as d's path, its corners rounded.
static void wl_path(Drive &d, const Way *p, int n) {
    d.np = 0;
    for (int i = 0; i < n; i++) add_way(d, p[i].x, p[i].z, 0);
    ar_live = 0;
    smooth(d);
    d.i = d.np > 1 ? 1 : 0, d.prv = 0;
}

// d's path to the heap at ax, az from x, z: level_way's, less its last 6 m, then straight on through the heap 6 m
// past ax, az; ux, uz the way it goes in. 0: no level way (ux, uz then straight at it).
static int wl_to_heap(Drive &d, float x, float z, float ax, float az, float *ux, float *uz) {
    static Way p[256];
    float l = fmaxf(dxz(x, z, ax, az), 0.1f);
    *ux = (ax - x) / l, *uz = (az - z) / l, d.np = 0;
    int n = level_way(d.m, x, z, ax, az, 7, p, 254, 0);
    if (n < 2) return 0;
    float cut = 6;
    while (n > 2 && dxz(p[n - 2].x, p[n - 2].z, p[n - 1].x, p[n - 1].z) < cut) cut -= dxz(p[n - 2].x, p[n - 2].z, p[n - 1].x, p[n - 1].z), n--;
    float e = dxz(p[n - 2].x, p[n - 2].z, p[n - 1].x, p[n - 1].z);
    if (e > 0.1f) *ux = (p[n - 1].x - p[n - 2].x) / e, *uz = (p[n - 1].z - p[n - 2].z) / e;
    p[n - 1] = {ax + 6 * *ux, az + 6 * *uz, 0, 0};   // its last straight on through the heap
    wl_path(d, p, n);
    return 1;
}

// d's path to a hauler's bed (its middle, heading byaw) from x, z; it comes at the bed square to its side or up to
// 0.5 rad off that. From within that of either side and level: the one straight from where it stands. Else
// level_way's to a point 20 m (or 16 m) out, square or 0.5 rad off it, and from there straight in: room to turn onto
// the straight (counted as 15 m more, 3 m more off square; none that turns more than 1.3 rad there: ponytail: it
// turns round nowhere). The cheapest of them; ux, uz: the way it comes, from the bed out. 0: no level way.
static int wl_to_bed(Drive &d, float x, float z, const float bed[3], float byaw, float *ux, float *uz) {
    static Way p[256], best[256];
    float bc = INFINITY, bx = 0, bz = 0, here = atan2f(x - bed[0], z - bed[2]);
    int bn = 0;
    for (int k = 0; k < 8; k++) {
        float sq = byaw + (k & 1 ? -1 : 1) * (float)M_PI / 2, c;
        if (k < 2) {   // straight from here
            if (fabsf(wrap(here - sq)) > 0.5f || dxz(x, z, bed[0], bed[2]) < 7) continue;
            float vx = sinf(here), vz = cosf(here);
            if (level_way(d.m, x, z, bed[0] + vx * 6, bed[2] + vz * 6, 0, p, 254, &c) == 2 && c < bc) bc = c, bx = vx, bz = vz, bn = 2, memcpy(best, p, sizeof(Way) * 2);
            continue;
        }
        float a = sq + (k < 4 ? 0 : k < 6 ? 0.5f : -0.5f), vx = sinf(a), vz = cosf(a), more = k < 4 ? 15 : 18;
        float mx = bed[0] + vx * 6, mz = bed[2] + vz * 6;
        for (float out : {20.0f, 16.0f}) {
            static Way in[4];
            float gx = bed[0] + vx * out, gz = bed[2] + vz * out;
            if (level_way(d.m, gx, gz, mx, mz, 0, in, 4, 0) != 2) continue;   // from there in: straight
            int n = level_way(d.m, x, z, gx, gz, 0, p, 253, &c);
            if (n < 2 || c + more >= bc) continue;
            float tx = p[n - 1].x - p[n - 2].x, tz = p[n - 1].z - p[n - 2].z;
            if (fabsf(wrap(atan2f(-vx, -vz) - atan2f(tx, tz))) > 1.3f) continue;
            p[n++] = {mx, mz, 0, 0};
            bc = c + more, bx = vx, bz = vz, bn = n, memcpy(best, p, sizeof(Way) * n);
            break;
        }
    }
    d.np = 0;
    if (!bn) return 0;
    best[bn++] = {bed[0] + bx, bed[2] + bz, 0, 0};
    wl_path(d, best, bn);
    *ux = bx, *uz = bz;
    return 1;
}

// The point on d's path m metres along it from its start (the point a machine backing round turns its front to).
static void wl_along(const Drive &d, float m, float *x, float *z) {
    for (int k = 1; k < d.np; k++) {
        float l = dxz(d.path[k - 1].x, d.path[k - 1].z, d.path[k].x, d.path[k].z);
        if (m <= l || k == d.np - 1) {
            float f = l > 1e-3f ? fminf(m / l, 1) : 1;
            *x = d.path[k - 1].x + (d.path[k].x - d.path[k - 1].x) * f, *z = d.path[k - 1].z + (d.path[k].z - d.path[k - 1].z) * f;
            return;
        }
        m -= l;
    }
}

static void way_log(const Drive &d, const char *what) {   // AP_DIGDBG=1: a way planned, in the log
    static int dbg = getenv("AP_DIGDBG") ? 1 : 0;
    char t[700];
    int n = 0;
    for (int k = 0; dbg && k < d.np && n < (int)sizeof t - 20; k++) n += snprintf(t + n, sizeof t - n, " %.1f,%.1f", d.path[k].x, d.path[k].z);
    if (dbg) ml_log("wl: way %s, %d points:%s", what, d.np, n ? t : "");
}

static void wload(Drive &d, uint8_t *in) {
    const Job &j = jobs[d.job];
    Wl &w = d.wl;
    float throttle = 0, steer = 0, brake = 1, lift = 0, tilt = 0, dt = (float)g_dt, s = w.t * dt;
    w.bk = carried(d.m);
    Pose r = pose(d.m), b = r;
    float f[3] = {0, 0, 1}, yr = ml_yaw(d.m);
    if (w.bk) b = pose(w.bk), ml_forward(w.bk, f);
    float yf = atan2f(f[0], f[2]), rx = (float)r.x, rz = (float)r.z;
    float hx = rx + WL_REAR * sinf(yr), hz = rz + WL_REAR * cosf(yr);                     // the hinge
    float fax = hx + WL_FRONT * sinf(yf), faz = hz + WL_FRONT * cosf(yf);                 // the front axle
    float lx = (float)b.x + WL_LIP * f[0], lz = (float)b.z + WL_LIP * f[2];               // the bucket's edge
    float v = ((rx - d.px) * sinf(yr) + (rz - d.pz) * cosf(yr)) / dt;                     // forward > 0
    d.px = rx, d.pz = rz;
    float la = *(float *)(d.m + WL_LIFT), ta = *(float *)(d.m + WL_TILT), gb = ground((float)b.x, (float)b.z, (float)r.y - 1.2f);
    bool sane = w.bk && isfinite(yf) && isfinite(la) && isfinite(ta) && fabsf(v) < 30;
    auto next = [&](int step) { w.step = step, w.t = 0, w.still = 0, w.sx = fax, w.sz = faz; };
    // the speed wanted (backing < 0)
    auto speed = [&](float want) {
        float e = want - v;
        w.ti = clampf(w.ti + 0.5f * e * dt, -1, 1);
        throttle = clampf(0.4f * e + w.ti, -1, 1), brake = 0;
        if (want == 0 || v * want < -0.3f || fabsf(v) > fabsf(want) + 0.6f) throttle = 0, w.ti = 0, brake = want == 0 ? 1 : 0.6f;
    };
    // forward, its front toward x, z; backing, its front turned toward x, z
    auto go = [&](float x, float z, float want) {
        float err = wrap(atan2f(x - fax, z - faz) - yf), dist = fmaxf(dxz(x, z, fax, faz), 2.5f);
        steer = clampf(-2 * atanf(WL_FRONT * 2 * sinf(err) / dist) / WL_LOCK * 1.5f, -1, 1);
        speed(fabsf(err) > 0.7f ? fminf(want, 1.2f) : want);
        return err;
    };
    float remain = 0;   // m of its path left, as follow() last saw
    // forward along its path, its front axle on it: at the point 3.5 m on from where it is level with (past the
    // path's end, on along its last stretch); with no path, toward x, z
    auto follow = [&](float x, float z, float want) {
        remain = 0;
        if (d.np < 2) return go(x, z, want);
        float sc = 0;
        for (; d.i < d.np; d.prv = d.i++) {
            const Way &a = d.path[d.prv], &p = d.path[d.i];
            float dx = p.x - a.x, dz = p.z - a.z, l2 = dx * dx + dz * dz;
            sc = l2 > 1e-4f ? ((fax - a.x) * dx + (faz - a.z) * dz) / l2 : 1;
            if (sc < 1 || d.i == d.np - 1) break;
        }
        if (d.i >= d.np) d.i = d.np - 1;
        const Way &a = d.path[d.prv];
        sc = clampf(sc, 0, 1);
        float cx = a.x + (d.path[d.i].x - a.x) * sc, cz = a.z + (d.path[d.i].z - a.z) * sc, left = 3.5f;
        int k = d.i;
        remain = dxz(cx, cz, d.path[k].x, d.path[k].z);
        for (int q = k + 1; q < d.np; q++) remain += dxz(d.path[q - 1].x, d.path[q - 1].z, d.path[q].x, d.path[q].z);
        while (k < d.np - 1 && left > dxz(cx, cz, d.path[k].x, d.path[k].z)) left -= dxz(cx, cz, d.path[k].x, d.path[k].z), cx = d.path[k].x, cz = d.path[k].z, k++;
        float dk = dxz(cx, cz, d.path[k].x, d.path[k].z), ex = d.path[k].x - d.path[k - 1].x, ez = d.path[k].z - d.path[k - 1].z, el = hypotf(ex, ez);
        if (left < dk) cx += (d.path[k].x - cx) * left / dk, cz += (d.path[k].z - cz) * left / dk;
        else if (el > 1e-3f) cx = d.path[k].x + ex / el * (left - dk), cz = d.path[k].z + ez / el * (left - dk);
        return go(cx, cz, want);
    };
    auto back = [&](float x, float z, float want) {
        float err = wrap(atan2f(x - fax, z - faz) - yf);
        steer = dxz(fax, faz, w.sx, w.sz) < 1.5f ? 0 : clampf(2.5f * err, -1, 1);   // straight out first
        speed(-want);
        return err;
    };
    // the arms: the bucket's own place h over the ground under it, or the arms at an angle; the bucket's tilt
    auto arms_h = [&](float h) { lift = clampf(3 * (gb + h - (float)b.y), -1, 1); };
    auto arms_a = [&](float a) { lift = clampf(5 * (a - la), -1, 1); };
    auto tilt_to = [&](float a) { tilt = clampf(5 * (a - ta), -1, 1); };
    float bed[3], tl, byaw = 0;
    int have = hauler_at(j.target, bed, &tl, &byaw);
    if (have) bed[0] += (w.nb % 2 - 0.5f) * 1.1f * sinf(byaw), bed[2] += (w.nb % 2 - 0.5f) * 1.1f * cosf(byaw);   // along the bed, bucket by bucket
    static Drive nd_;   // the way after this one, planned for the preview
    auto keep_next = [&](void) {
        w.nnxt = nd_.np < MAX_NEXT ? nd_.np : MAX_NEXT;
        memcpy(w.nxt, nd_.path, sizeof(Way) * w.nnxt);
    };
    // its path to the heap at w.ax, w.az and the point it turns its front to, backing round; then, for the preview,
    // the way from where it will have backed out of the heap to the hauler
    auto plan_heap = [&](void) {
        if (wl_to_heap(d, fax, faz, w.ax, w.az, &w.ux, &w.uz)) wl_along(d, 6, &w.fx, &w.fz);
        else w.fx = w.ax, w.fz = w.az;
        nd_.m = d.m, nd_.np = 0;
        float vx = 0, vz = 0;
        if (have) wl_to_bed(nd_, w.ax - 8 * w.ux, w.az - 8 * w.uz, bed, byaw, &vx, &vz);
        keep_next();
    };
    // its path to the hauler's bed, and that point; then, for the preview, the way from there back to the heap
    auto plan_bed = [&](void) {
        w.bx = bed[0], w.bz = bed[2];
        if (wl_to_bed(d, fax, faz, bed, byaw, &w.ux, &w.uz)) wl_along(d, 6, &w.fx, &w.fz);
        else {   // none: straight at the side it is on, from where it stands if that is no more than 0.5 rad off square
            float nx = cosf(byaw), nz = -sinf(byaw), sd = (fax - bed[0]) * nx + (faz - bed[2]) * nz < 0 ? -1.0f : 1.0f;
            float sq = atan2f(sd * nx, sd * nz), a = sq + clampf(wrap(atan2f(fax - bed[0], faz - bed[2]) - sq), -0.5f, 0.5f);
            w.ux = sinf(a), w.uz = cosf(a);
            w.fx = bed[0] + w.ux * 7, w.fz = bed[2] + w.uz * 7;
        }
        float gx = bed[0] + w.ux * WL_OUT, gz = bed[2] + w.uz * WL_OUT, ax, az, ux, uz;
        nd_.m = d.m, nd_.np = 0;
        if (wl_pick(j, gx, gz, atan2f(w.ux, w.uz), &ax, &az)) wl_to_heap(nd_, gx, gz, ax, az, &ux, &uz);
        keep_next();
    };
    if (d.phase != DIGGING || j.paused || !sane) {
        if (!w.bk) snprintf(d.status, sizeof d.status, "it carries no bucket");
        else if (!sane) snprintf(d.status, sizeof d.status, "its arms read wrong");
        w.ti = 0;
    } else if (w.step == W_PICK) {
        if (!wl_pick(j, fax, faz, yf, &w.ax, &w.az)) {
            ml_log("autopilot: %s: the area is down to its sticks' marks", j.name);
            d.np = w.nnxt = 0, next(W_DONE);
        } else {
            plan_heap();
            if (d.np < 2) ml_log("autopilot: %s: no level way to the heap at %.0f %.0f, straight at it", j.name, w.ax, w.az);
            way_log(d, "to the heap");
            float dist = dxz(w.ax, w.az, fax, faz), err = wrap(atan2f(w.fx - fax, w.fz - faz) - yf);
            if ((dist < 5 || fabsf(err) > 0.8f) && !w.turned) w.turned = 1, next(W_AWAY);   // no room to come at it: back first
            else w.turned = 0, next(W_GO);
        }
    } else if (w.step == W_GO) {   // to the heap along its path, the bucket coming down flat for the last metres
        float to = (lx - w.ax) * w.ux + (lz - w.az) * w.uz;
        float err = follow(w.ax + 6 * w.ux, w.az + 6 * w.uz, to < -8 ? 3.0f : 1.5f);
        if (to > -8) arms_h(level_at(j, (float)b.x, (float)b.z) - gb + 0.05f);
        else arms_h(0.5f);
        tilt_to(0);
        snprintf(d.status, sizeof d.status, "to the heap");
        if (to > -0.3f) next(W_FILL), w.sx = lx, w.sz = lz, w.n = 0;
        else if ((fabsf(err) > 1.2f && to > -4) || s > 90) next(W_AWAY);
    } else if (w.step == W_FILL) {   // into it, until the bucket is full or it gets no further
        float in_m = (lx - w.sx) * w.ux + (lz - w.sz) * w.uz;
        follow(w.ax + 9 * w.ux, w.az + 9 * w.uz, 1.2f);
        arms_h(level_at(j, (float)b.x, (float)b.z) - gb + 0.05f), tilt_to(0);
        w.still = fabsf(v) < 0.15f ? w.still + dt : 0;
        if (w.t % 10 == 0) w.n = wl_grains(b, f);
        snprintf(d.status, sizeof d.status, "filling the bucket, %d l", w.n);
        if (w.n >= WL_FULL || in_m > WL_PEN || w.still > 0.8f || s > 15) next(W_CURL);
    } else if (w.step == W_CURL) {   // curled back and lifted a little, still pushing at first
        tilt = 1, arms_h(0.6f);
        if (s < 1.0f) speed(0.6f);
        snprintf(d.status, sizeof d.status, "filling the bucket");
        if (ta > 0.72f || s > 4) {
            w.n = wl_grains(b, f);
            ml_log("autopilot: %s: %d l in the bucket, %.1f m into the heap", j.name, w.n, dxz(lx, lz, w.ax, w.az));
            w.ux = w.uz = 0, w.fx = fax, w.fz = faz, d.np = 0;
            next(w.n < 100 ? W_AWAY : W_BACK);
        }
    } else if (w.step == W_BACK) {   // backed out, its front turning to where its path to the hauler begins
        float away = dxz(fax, faz, w.sx, w.sz);
        if (have && w.t % 60 == 1) plan_bed();   // a step's first tick is 1
        float err = back(w.fx, w.fz, 2.0f);
        arms_h(0.6f), tilt_to(0.785f);
        snprintf(d.status, sizeof d.status, "backing out, %d l in the bucket", w.n);
        if ((away > 6 && (!have || fabsf(err) < 0.4f)) || away > 13 || s > 20) next(have ? W_HAUL : W_WAIT);
    } else if (w.step == W_WAIT) {
        snprintf(d.status, sizeof d.status, "bucket full: waiting for a hauler at %s's load stick",
                 j.target >= 0 && j.target < nj ? jobs[j.target].name : "?");
        arms_h(0.6f), tilt_to(0.785f);
        d.np = w.nnxt = 0;
        // out of the way of the hauler coming back: 16 m from where the last one stood (it stops for a machine in its way)
        if ((w.bx != 0 || w.bz != 0) && dxz(fax, faz, w.bx, w.bz) < 16 && s < 15) back(w.bx, w.bz, 1.5f);
        if (have) next(W_HAUL);
    } else if (w.step == W_HAUL) {   // along its path, square at the bed's side, the arms up before the bucket is at the rail
        if (!have) next(W_WAIT);
        else {
            if (w.t == 1 || dxz(bed[0], bed[2], w.bx, w.bz) > 1) {   // planned from here; again where the hauler moved
                if (w.t != 1) w.tries = 0;
                plan_bed();
                if (w.t == 1 && d.np < 2) ml_log("autopilot: %s: no level way to the hauler's side, straight at it", j.name);
                if (w.t == 1) way_log(d, "to the hauler");
            }
            float sf = (fax - bed[0]) * w.ux + (faz - bed[2]) * w.uz, sl = (lx - bed[0]) * w.ux + (lz - bed[2]) * w.uz;
            float ti = w.ti;
            follow(bed[0], bed[2], 0), w.ti = ti;   // (only for how much of its path is left: its throttle integral kept)
            if (d.np > 1 && remain > 14 && s < 90) {   // not yet at the bed: along its path
                follow(bed[0], bed[2], 2.5f), arms_h(0.6f), tilt_to(0.785f);
                snprintf(d.status, sizeof d.status, "to the hauler, %d l in the bucket", w.n);
                sl = sf = 1e9f;
            }
            float carrot = fmaxf(sf - 4, 0);
            float lat = (lx - bed[0]) * sinf(byaw) + (lz - bed[2]) * cosf(byaw);   // along the bed, off where it tips
            // The bucket goes up only once it stands square at the bed and steers no more than a little: full and up,
            // a turn tips the loader over. Not square by 5.5 m: back and at it again (twice; then as it stands).
            // (where its bucket's edge will be along the bed, driving on as it stands: within 1 m of where it tips)
            float cu = -(sinf(yf) * w.ux + cosf(yf) * w.uz), run = cu > 0.3f ? fmaxf(sl - WL_OVER, 0) / cu : 1e9f;
            float lat1 = (lx + sinf(yf) * run - bed[0]) * sinf(byaw) + (lz + cosf(yf) * run - bed[2]) * cosf(byaw);
            bool up = la > WL_UP - 0.04f, square = cu > 0.8f && fabsf(lat1) < 1.2f && fabsf(wrap(yf - yr)) < 0.35f;
            float tiltd = fmaxf(side_slope(fax, faz, sinf(yf), cosf(yf)), side_slope(rx, rz, sinf(yr), cosf(yr)));
            bool flat = tiltd < 0.1f;   // on a slope across it the bucket stays down: it waits, a line says why
            bool raise = sl < 9 && flat && (square || la > 0);
            if (sl > 1e8f) {   // under way round, above
            } else {
            follow(bed[0] + w.ux * carrot, bed[2] + w.uz * carrot, sl > 9 ? 2.5f : !raise ? 1.2f : sl > 4.5f || up ? 0.8f : 0);
            if (raise && sl < 4.5f && !up) speed(0);   // not on toward the rail before the bucket is all the way up
            if (la > -0.2f) steer = clampf(steer, -0.35f, 0.35f);
            if (raise) arms_a(WL_UP + 0.03f); else arms_h(0.6f);
            tilt_to(0.785f);
            snprintf(d.status, sizeof d.status, "loading the hauler, %.1f t", tl);
            }
            if (sl > 1e8f) {
            } else if (!flat && sl < 9) {
                speed(0), snprintf(d.status, sizeof d.status, "the ground at the hauler slopes too much to tip out");
            } else if (!raise && sl < 5.5f && w.tries >= 4) {   // (it looks again once the hauler has moved)
                speed(0), snprintf(d.status, sizeof d.status, "cannot get square at the hauler's side: move the hauler");
            } else if (!raise && sl < 5.5f) {
                ml_log("autopilot: %s: not square at the bed (%.1f m off along it, %.0f deg), at it again", j.name, lat, acosf(clampf(cu, -1, 1)) * 57.3f);
                w.tries++, next(W_RETRY);
            } else if (sl < WL_OVER || sf < 3.0f) {
                if (bed_full(j.target, tl, w.n, &w.bed)) next(W_BACK);
                else if (fabsf(lat) > 1.3f && w.tries < 4) {   // it would tip beside the bed
                    ml_log("autopilot: %s: %.1f m off along the bed, at it again", j.name, lat);
                    w.tries++, next(W_RETRY);
                } else w.t0 = tl, w.tries = 0, next(W_DUMP);
            }
        }
    } else if (w.step == W_RETRY) {   // back from the bed, its front kept at where it tips
        float sf = dxz(fax, faz, bed[0], bed[2]);
        back(bed[0], bed[2], 1.5f);
        if (sf > 6) arms_h(0.6f); else arms_a(la);   // clear of the bed first
        tilt_to(0.785f);
        snprintf(d.status, sizeof d.status, "loading the hauler: at it again");
        float err = wrap(atan2f(bed[0] - fax, bed[2] - faz) - yf);
        if (!have || sf > WL_OUT + 4 || (sf > WL_OUT - 1 && fabsf(err) < 0.2f && fabsf(wrap(yf - yr)) < 0.25f && s > 2) || s > 10) {
            next(W_HAUL);   // (its way planned anew from here)
        }
    } else if (w.step == W_DUMP) {   // tipped out, standing
        arms_a(WL_UP + 0.03f), tilt = s < 4.5f ? -0.5f : 0;   // slowly: tipped out fast, the load flies over the bed
        if (s > 5.0f) {
            ml_log("autopilot: %s: a bucket of %d l into the hauler, %.1f t then %.1f t", j.name, w.n, w.t0, have ? tl : -1.0f);
            w.nb++, w.turned = 1, w.fx = fax, w.fz = faz, d.np = 0, next(W_AWAY);
        }
    } else if (w.step == W_AWAY) {   // backed away, its front turning to where its path to the heap begins; the bucket
        float away = dxz(fax, faz, w.sx, w.sz);   // level again, low
        if (w.t % 60 == 1 && wl_pick(j, fax, faz, yf, &w.ax, &w.az)) plan_heap();
        float err = back(w.fx, w.fz, 2.0f);
        if (away > 2) arms_h(0.5f), tilt_to(0);
        else arms_a(la), tilt_to(0.3f);   // clear of the bed first
        snprintf(d.status, sizeof d.status, "backing");
        if ((away > 6 && fabsf(err) < 0.5f) || away > 13 || s > 20) next(W_PICK);
    } else {   // W_DONE: looks again now and then
        snprintf(d.status, sizeof d.status, "done: the area is down to its sticks' marks");
        arms_h(0.4f), tilt_to(0);
        float ax, az;
        if (w.t % 300 == 299 && wl_pick(j, fax, faz, yf, &ax, &az)) next(W_PICK);
    }
    w.t++;
    float zero = 0;   // ponytail: nothing looks out for a machine or someone coming into its way, as the haulers' driving does
    memcpy(in + IN_THROTTLE, &throttle, 4), memcpy(in + IN_STEER, &steer, 4), memcpy(in + IN_LIFT, &lift, 4);
    memcpy(in + IN_TILT, &tilt, 4), memcpy(in + IN_BRAKE, &brake, 4), memcpy(in + IN_HANDBRAKE, &zero, 4);
    static int dbg = getenv("AP_DIGDBG") ? 1 : 0;   // AP_DIGDBG=1: a trace in the log (tests/headless)
    if (dbg && w.t % 30 == 0)
        ml_log("wl: step %d t %d front %.1f %.1f yaw %.2f %.2f v %.2f lip %.1f %.1f bucket y %.2f (ground %.2f) lift %.2f tilt %.2f n %d cmd thr %.2f st %.2f br %.1f lift %.2f tilt %.2f off %.2f pt %d/%d slope %.2f",
               w.step, w.t, fax, faz, yr, yf, v, lx, lz, b.y, gb, la, ta, w.n, throttle, steer, brake, lift, tilt,
               d.np > 1 ? off_way(d, fax, faz) : -1.0f, d.i, d.np, side_slope(fax, faz, sinf(yf), cosf(yf)));
}

// ---- grading: a dozer cuts and fills the ground to the game's own grade sticks ----

#define LANE_W 3.25f     // m: a lane (roads.toml, street lane_width)
#define PASS_W 3.6f      // m: a pass: the blade's 4.08 m (dozer.toml) less some overlap
#define GRADE_TOL 0.05f  // m: this near the target is done
#define BLADE_EDGE ML_GAME_VALUE(0x1001d8520, 0x1001fb2e8, 0x1002027e0, 0x1002150f8)   // dozer: its blade's lowest point, world double x, y, z, w, returned through x8 (the
                                 // debug dump's "blade_edge"; the game's own grade hold servos lift on its y, 0x1001d9608)
static float s_blade_m3 = 3;     // m³ the blade pushes before it carries it off (ponytail: the game has no figure)

// The ground wanted, from one colour's sticks. ponytail: how the game itself joins its sticks was not found; this is
// a model of it: a road runs through its sticks in the order placed, level across, lanes * LANE_W wide, its height
// in a straight line from stick to stick; a pad is the plane that fits its sticks' marks best, inside their hull.
struct Surf { int road, n, nh; float hw, a, b, c, x[MAX_GS], z[MAX_GS], y[MAX_GS], hx[MAX_GS], hz[MAX_GS]; };
static float cross3(float ax, float az, float bx, float bz, float px, float pz) { return (bx - ax) * (pz - az) - (bz - az) * (px - ax); }
static int surf(const GArea &g, int lanes, Surf &s) {
    s.road = g.road, s.n = g.n, s.nh = 0, s.hw = clampf((float)lanes, 1, 8) * LANE_W / 2, s.a = s.b = s.c = 0;
    memcpy(s.x, g.x, sizeof s.x), memcpy(s.z, g.z, sizeof s.z), memcpy(s.y, g.y, sizeof s.y);
    if (s.road) return s.n >= 2;
    if (s.n < 3) return 0;
    float mx = 0, mz = 0, my = 0, xx = 0, xz = 0, zz = 0, xy = 0, zy = 0;
    for (int i = 0; i < s.n; i++) mx += s.x[i] / s.n, mz += s.z[i] / s.n, my += s.y[i] / s.n;
    for (int i = 0; i < s.n; i++) {
        float dx = s.x[i] - mx, dz = s.z[i] - mz, dy = s.y[i] - my;
        xx += dx * dx, xz += dx * dz, zz += dz * dz, xy += dx * dy, zy += dz * dy;
    }
    float det = xx * zz - xz * xz;
    if (det > 1e-4f * (xx + zz) * (xx + zz)) s.b = (xy * zz - zy * xz) / det, s.c = (zy * xx - xy * xz) / det;
    s.a = my - s.b * mx - s.c * mz;
    static int o[MAX_GS];   // the hull: Andrew's monotone chain, counter-clockwise
    static float H[2 * MAX_GS][2];
    for (int i = 0; i < s.n; i++) {
        int k = i;
        for (; k > 0 && (s.x[o[k - 1]] > s.x[i] || (s.x[o[k - 1]] == s.x[i] && s.z[o[k - 1]] > s.z[i])); k--) o[k] = o[k - 1];
        o[k] = i;
    }
    int k = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int q = pass ? s.n - 2 : 0, lo = pass ? k + 1 : 2; pass ? q >= 0 : q < s.n; q += pass ? -1 : 1) {
            float px = s.x[o[q]], pz = s.z[o[q]];
            while (k >= lo && cross3(H[k - 2][0], H[k - 2][1], H[k - 1][0], H[k - 1][1], px, pz) <= 0) k--;
            H[k][0] = px, H[k][1] = pz, k++;
        }
    for (int q = 0; q + 1 < k && s.nh < MAX_GS; q++) s.hx[s.nh] = H[q][0], s.hz[s.nh++] = H[q][1];
    return s.nh >= 3;
}

// The height wanted at x, z; NAN outside.
static float surf_y(const Surf &s, float x, float z) {
    if (!s.road) {
        for (int i = 0; i < s.nh; i++) {
            int k = (i + 1) % s.nh;
            if (cross3(s.hx[i], s.hz[i], s.hx[k], s.hz[k], x, z) < -1e-3f) return NAN;
        }
        return s.nh >= 3 ? s.a + s.b * x + s.c * z : NAN;
    }
    float best = s.hw, y = NAN;
    for (int i = 0; i + 1 < s.n; i++) {
        float dx = s.x[i + 1] - s.x[i], dz = s.z[i + 1] - s.z[i], l2 = dx * dx + dz * dz;
        if (l2 < 1e-6f) continue;
        float u = ((x - s.x[i]) * dx + (z - s.z[i]) * dz) / l2;
        if ((u < 0 && i == 0) || (u > 1 && i + 2 == s.n)) continue;   // square ends
        u = clampf(u, 0, 1);
        float d = dxz(x, z, s.x[i] + dx * u, s.z[i] + dz * u);
        if (d <= best) best = d, y = s.y[i] + (s.y[i + 1] - s.y[i]) * u;
    }
    return y;
}

// The passes: lines a blade's width apart, each a station a metre, its target height. A road's run along it (side,
// edge: to which side, +1 left, and how far its edge is); a pad's along its hull's longest side, across it.
#define MAX_STRIPS 64
#define MAX_ST 512
struct Strip { int n; float side, edge, x[MAX_ST], z[MAX_ST], t[MAX_ST]; };
static Strip g_strip[MAX_STRIPS];
static int strips(const Surf &s, Strip *out) {
    int ns = 0;
    if (s.road) {
        int m = (int)fminf(MAX_STRIPS, fmaxf(1, ceilf(2 * s.hw / PASS_W - 0.01f)));
        for (int i = 0; i < m; i++) {
            Strip &st = out[ns++];
            float o = -s.hw + (i + 0.5f) * 2 * s.hw / m;
            st.n = 0, st.side = o >= 0 ? 1.0f : -1.0f, st.edge = s.hw - fabsf(o);
            for (int k = 0; k + 1 < s.n; k++) {
                float dx = s.x[k + 1] - s.x[k], dz = s.z[k + 1] - s.z[k], l = hypotf(dx, dz);
                if (l < 1e-3f) continue;
                float lx = dz / l * o, lz = -dx / l * o;   // left: (cos yaw, -sin yaw), as rs_plan's
                int steps = (int)ceilf(l);
                for (int q = st.n ? 1 : 0; q <= steps && st.n < MAX_ST; q++) {
                    float f = (float)q / steps;
                    st.x[st.n] = s.x[k] + dx * f + lx, st.z[st.n] = s.z[k] + dz * f + lz, st.t[st.n] = s.y[k] + (s.y[k + 1] - s.y[k]) * f;
                    st.n++;
                }
            }
        }
        return ns;
    }
    if (s.nh < 3) return 0;
    int e = 0;
    float best = 0;
    for (int i = 0; i < s.nh; i++) {
        float l = dxz(s.hx[i], s.hz[i], s.hx[(i + 1) % s.nh], s.hz[(i + 1) % s.nh]);
        if (l > best) best = l, e = i;
    }
    float ux = (s.hx[(e + 1) % s.nh] - s.hx[e]) / best, uz = (s.hz[(e + 1) % s.nh] - s.hz[e]) / best, vx = uz, vz = -ux;
    float c0 = 1e9f, c1 = -1e9f, t0 = 1e9f, t1 = -1e9f;
    for (int i = 0; i < s.nh; i++) {
        float c = s.hx[i] * vx + s.hz[i] * vz, t = s.hx[i] * ux + s.hz[i] * uz;
        c0 = fminf(c0, c), c1 = fmaxf(c1, c), t0 = fminf(t0, t), t1 = fmaxf(t1, t);
    }
    int m = (int)fminf(MAX_STRIPS, fmaxf(1, ceilf((c1 - c0) / PASS_W - 0.01f)));
    for (int i = 0; i < m; i++) {
        Strip &st = out[ns];
        float c = c0 + (i + 0.5f) * (c1 - c0) / m;
        st.n = 0, st.side = 0, st.edge = 0;
        for (float t = floorf(t0); t <= t1 + 1 && st.n < MAX_ST; t += 1) {
            float x = c * vx + t * ux, z = c * vz + t * uz, y = surf_y(s, x, z);
            if (isfinite(y)) st.x[st.n] = x, st.z[st.n] = z, st.t[st.n++] = y;
        }
        if (st.n >= 2) ns++;
    }
    return ns;
}

// A strip's ground now, across the blade at each station (left, middle, right); a missing ground reads as the target.
static float g_gs[MAX_ST][3];
static void sample(const Strip &st) {
    for (int k = 0; k < st.n; k++) {
        int a = k > 0 ? k - 1 : k, b = k + 1 < st.n ? k + 1 : k;
        float dx = st.x[b] - st.x[a], dz = st.z[b] - st.z[a], l = hypotf(dx, dz);
        if (l < 1e-3f) dx = 0, dz = l = 1;
        for (int q = 0; q < 3; q++) g_gs[k][q] = ground(st.x[k] + dz / l * (q - 1) * 1.5f, st.z[k] - dx / l * (q - 1) * 1.5f, st.t[k]);
    }
}
static float hi_at(int k) { return fmaxf(g_gs[k][0], fmaxf(g_gs[k][1], g_gs[k][2])); }
static float lo_at(int k) { return fminf(g_gs[k][0], fminf(g_gs[k][1], g_gs[k][2])); }
static float cut_at(int k, float b) {   // m³ a metre of the pass cuts with the blade's edge at b, and fills
    float v = 0;
    for (int q = 0; q < 3; q++) v += fmaxf(0, g_gs[k][q] - b);
    return v * PASS_W / 3;
}
static float fill_at(int k, float b) {
    float v = 0;
    for (int q = 0; q < 3; q++) v += fmaxf(0, b - g_gs[k][q]);
    return v * PASS_W / 3;
}

static void leg_pt(GLeg &L, float x, float z, float bt) {
    if (L.n < MAX_BT) L.x[L.n] = x, L.z[L.n] = z, L.bt[L.n] = bt, L.n++;
}
static GLeg &new_leg(Grade &g, int rev, int blade) {
    GLeg &L = g.legs[g.nleg < 4 ? g.nleg++ : 3];
    L.n = 0, L.rev = rev, L.blade = blade;
    return L;
}
// A leg to tx, tz, the blade raised: backed up when that lies behind, near its line.
static void travel(Grade &g, float x, float z, float yaw, float tx, float tz) {
    float d = dxz(x, z, tx, tz);
    if (d < 1) return;
    GLeg &L = new_leg(g, d < 40 && fabsf(wrap(atan2f(tx - x, tz - z) - yaw - (float)M_PI)) < 0.6f, 0);
    int n = (int)fminf(ceilf(d), MAX_BT - 1);
    for (int q = 0; q <= n; q++) leg_pt(L, x + (tx - x) * q / n, z + (tz - z) * q / n, NAN);
}
static void tangent(const Strip &st, int k, int dir, float *ux, float *uz) {   // the way along it at k, dir
    int a = clampf(k - dir, 0, st.n - 1), b = clampf(k + dir, 0, st.n - 1);
    float dx = st.x[b] - st.x[a], dz = st.z[b] - st.z[a], l = fmaxf(hypotf(dx, dz), 1e-3f);
    *ux = dx / l, *uz = dz / l;
}
// What lies on a pile now, m³: measured from the ground within 4 m, not counted (the count drifts from the ground).
static float pile_vol(const Pile &p) {
    float v = 0;
    for (int i = -4; i <= 4; i++)
        for (int k = -4; k <= 4; k++) v += fmaxf(0, ground(p.x + i, p.z + k, p.base) - p.base);
    return v;
}
static void add_pile(Grade &g, float x, float z) {
    for (int p = 0; p < g.npile; p++) if (dxz(g.pile[p].x, g.pile[p].z, x, z) < 4) return;   // onto one there
    int at = g.npile < 16 ? g.npile++ : 0;
    for (int p = 1; at == 0 && p < 16; p++) if (pile_vol(g.pile[p]) < pile_vol(g.pile[at])) at = p;   // 16: the least
    g.pile[at] = {x, z, ground(x, z, 0)};                                                              // one's spot
}

// Every push ends off the ground graded, so what is still on the blade falls where it does no harm: a road's veering
// off over its edge (no turn on the spot full: it would spill), a pad's on along the strip and off its end, its blade
// over the ground there. A pile is noted where it falls when the blade has some on it by the count.
static void push_off(Grade &g, GLeg &L, const Strip &st, int kl, int dir, float load) {
    float ux, uz, px, pz;
    if (st.edge > 0 && kl + dir >= 0 && kl + dir < st.n) {
        tangent(st, kl, dir, &ux, &uz);
        float nx = uz * st.side, nz = -ux * st.side, out = st.edge + PASS_W / 2 + 2;   // left as in strips()
        px = st.x[kl], pz = st.z[kl];
        for (float q = 1, lat = 0; lat < out && L.n < MAX_BT; q += 1) {
            lat = fminf(out, q * q / 16);   // a curve of about 8 m radius
            float sx = st.x[kl] + ux * q + nx * lat, sz = st.z[kl] + uz * q + nz * lat;
            leg_pt(L, sx, sz, lat < st.edge + PASS_W / 2 ? fmaxf(st.t[kl], ground(sx, sz, st.t[kl])) : NAN);
            px = sx + nx * 1.5f, pz = sz + nz * 1.5f;
        }
    } else {
        int k = kl + dir;
        for (; k >= 0 && k < st.n && L.n < MAX_BT - 5; k += dir) leg_pt(L, st.x[k], st.z[k], fmaxf(st.t[k], hi_at(k)));
        k = (int)clampf(k - dir, 0, st.n - 1);
        tangent(st, k, dir, &ux, &uz);
        for (int q = 1; q <= 4; q++) leg_pt(L, st.x[k] + ux * q, st.z[k] + uz * q, NAN);
        px = st.x[k] + ux * 5.5f, pz = st.z[k] + uz * 5.5f;
    }
    if (load >= 0.05f) add_pile(g, px, pz);
}

// The next push on a (sampled) strip with ground too high: from its first spot too high, in the way that carries the
// spoil toward the strip's low spots (else toward its nearer end), the edge depth below the ground at most and never
// below the target. Full, it carries on to a low spot within 20 m, else out: a road's over its edge to the side, a
// pad's off the strip's end; there it leaves a pile. x, z, yaw: the dozer now; ahead: its blade's edge ahead of it.
static int plan_push(Grade &g, const Strip &st, float depth, float x, float z, float yaw, float ahead) {
    int n = st.n, k0 = -1, k1 = -1;
    float cc = 0, cw = 0, fc = 0, fw = 0;
    for (int k = 0; k < n; k++) {
        float c = hi_at(k) - st.t[k], f = st.t[k] - lo_at(k);
        if (c > GRADE_TOL) cc += k * c, cw += c, k1 = k, k0 = k0 < 0 ? k : k0;
        if (f > GRADE_TOL) fc += k * f, fw += f;
    }
    if (cw <= 0) return 0;
    int dir = fw > 0 ? (fc / fw > cc / cw ? 1 : -1) : (cc / cw < n / 2.0f ? -1 : 1);
    int ks = (int)clampf((dir > 0 ? k0 : k1) - 2 * dir, 0, n - 1);
    float ux, uz;
    tangent(st, ks, dir, &ux, &uz);
    travel(g, x, z, yaw, st.x[ks] - ux * (ahead + 2), st.z[ks] - uz * (ahead + 2));
    GLeg &L = new_leg(g, 0, 1);
    float load = 0, cap = s_blade_m3;
    int k = ks, kl = ks;
    for (; k >= 0 && k < n && L.n < MAX_BT - 12; k += dir) {
        float t = st.t[k], h = hi_at(k), b = h > t + GRADE_TOL ? (load < cap ? fmaxf(t, h - depth) : h) : t;   // full:
        float c = cut_at(k, b), f = fminf(fill_at(k, b), load + c);                                        // over it
        load += c - f, kl = k;
        leg_pt(L, st.x[k], st.z[k], b);
        int kn = k + dir, cut_next = kn >= 0 && kn < n && hi_at(kn) > st.t[kn] + GRADE_TOL;
        if (load >= cap || ((k - (dir > 0 ? k1 : k0)) * dir >= 0 && !cut_next)) {   // full, or past the cut
            if (load < 0.05f) break;                                                // empty: done
            int low = 0;   // on to a low spot near, else out
            for (int q = kn; q >= 0 && q < n && abs(q - k) <= 20 && !low; q += dir) low = lo_at(q) < st.t[q] - GRADE_TOL;
            if (!low) break;
        }
    }
    push_off(g, L, st, kl, dir, load);
    return L.n >= 2;
}

// No ground left too high: a push from a pile to a low spot, the nearest for what the pile holds, along its strip from there until the
// blade is empty. 0 when there is no pile left (*short: m³ still missing then).
static int plan_fill(Grade &g, int ns, float x, float z, float yaw, float ahead, float *missing) {
    float best = 1e30f, have[16];
    int bs = -1, bk = -1, bp = -1;
    *missing = 0;
    for (int p = 0; p < g.npile; p++) have[p] = pile_vol(g.pile[p]);
    for (int si = 0; si < ns; si++) {
        const Strip &st = g_strip[si];
        sample(st);
        for (int k = 0; k < st.n; k++) {
            if (lo_at(k) >= st.t[k] - GRADE_TOL) continue;
            *missing += fill_at(k, st.t[k]);
            for (int p = 0; p < g.npile; p++) {
                float d = dxz(g.pile[p].x, g.pile[p].z, st.x[k], st.z[k]) / fminf(have[p], s_blade_m3);   // m a m³
                if (have[p] > 0.5f && d < best) best = d, bs = si, bk = k, bp = p;
            }
        }
    }
    if (bs < 0) return 0;
    const Strip &st = g_strip[bs];
    sample(st);
    Pile &p = g.pile[bp];
    float dx = st.x[bk] - p.x, dz = st.z[bk] - p.z, l = fmaxf(hypotf(dx, dz), 1e-3f), ux = dx / l, uz = dz / l;
    travel(g, x, z, yaw, p.x - ux * (ahead + 3), p.z - uz * (ahead + 3));
    GLeg &L = new_leg(g, 0, 1);
    for (float q = -1.5f; q < l; q += 1)   // through the pile on its base, then carried on the ground (above it, the
        leg_pt(L, p.x + ux * q, p.z + uz * q, q < 3 ? p.base : NAN);   // spoil would spread on the way)
    float load = fminf(have[bp], s_blade_m3);
    int dir = bk + 1 < st.n && lo_at(bk + 1) < st.t[bk + 1] - GRADE_TOL ? 1 : -1, kl = bk;
    for (int k = bk; k >= 0 && k < st.n && load > 0.05f && L.n < MAX_BT - 20; k += dir) {
        load -= fminf(fill_at(k, st.t[k]), load), kl = k;
        leg_pt(L, st.x[k], st.z[k], st.t[k]);
    }
    push_off(g, L, st, kl, dir, load);
    return L.n >= 2;
}

#ifndef AP_SELFTEST
struct EdgeRet { double x, y, z; uint64_t w; };   // not all doubles: so returned through x8, as the game's
static int blade_edge(uintptr_t m, float e[3]) {
    static const uint8_t CODE[16] = {0x00, 0x18, 0xc5, 0x3d, 0x01, 0x1c, 0xc5, 0x3d, 0x00, 0x05, 0x00, 0xad, 0x09, 0xe8, 0x49, 0xf9};
    static int ok = -1;
    static const uint8_t STAGING_CODE[16] = {0x00, 0xd0, 0xc6, 0x3d, 0x01, 0xd4, 0xc6, 0x3d, 0x00, 0x05, 0x00, 0xad, 0x09, 0x58, 0x4d, 0xf9};
    static const uint8_t CF5E_CODE[16] = {0x00, 0xf8, 0xc6, 0x3d, 0x01, 0xfc, 0xc6, 0x3d, 0x00, 0x05, 0x00, 0xad, 0x0a, 0xac, 0x4d, 0xf9};
    static const uint8_t B358_CODE[16] = {0x00, 0xf0, 0xc6, 0x3d, 0x01, 0xf4, 0xc6, 0x3d, 0x00, 0x05, 0x00, 0xad, 0x09, 0x98, 0x4d, 0xf9};
    if (ok < 0 && !(ok = !memcmp((const void *)(BLADE_EDGE + ml_slide()), ML_GAME_VALUE(CODE, STAGING_CODE, B358_CODE, CF5E_CODE), sizeof CODE)))
        ml_log("autopilot: the dozer's blade edge is not at 0x%lx in this build: no grading", (unsigned long)BLADE_EDGE);
    if (!ok || !in_list(m, SITE_DOZERS)) return 0;
    EdgeRet r = ((EdgeRet (*)(uintptr_t))(BLADE_EDGE + ml_slide()))(m);
    Pose p = pose(m);
    e[0] = (float)r.x, e[1] = (float)r.y, e[2] = (float)r.z;
    return isfinite(e[0]) && isfinite(e[1]) && isfinite(e[2]) && dxz(e[0], e[2], (float)p.x, (float)p.z) < 10;
}
#else
static float s_edge[3];   // the self-check's dozer
static int blade_edge(uintptr_t, float e[3]) { memcpy(e, s_edge, sizeof s_edge); return 1; }
#endif

// The next push for a grade job's dozer, from the ground as it is now: the first strip from the last one on that has
// ground too high; none left, a fill from a pile; none, done (looked at again in 10 s).
static void grade_plan(Drive &d, const Job &j) {
    Grade &g = d.gr;
    static Surf s;
    Pose p = pose(d.m);
    float e[3], x = (float)p.x, z = (float)p.z, yaw = ml_yaw(d.m);
    float ahead = blade_edge(d.m, e) ? dxz(e[0], e[2], x, z) : 3.5f;
    g.nleg = g.leg = g.i = 0, g.pivot = 1, g.boff = 0, g.stall = 0, g.stuck = 0, g.need = 0, g.done = 0;
    if (!surf(g_ga[j.garea & 7], j.lanes, s)) {
        snprintf(d.status, sizeof d.status, "%s", g_ga[j.garea & 7].road ? "place 2 or more grade sticks of its colour"
                                                                         : "place 3 or more grade sticks of its colour");
        g.wait = 120;
        return;
    }
    int ns = strips(s, g_strip);
    for (int q = 0; q < ns; q++) {
        int si = (g.strip + q) % ns;
        if (si < 64 && (g.skip >> si & 1)) continue;
        const Strip &st = g_strip[si];
        sample(st);
        float left = 0;
        for (int k = 0; k < st.n; k++) if (hi_at(k) > st.t[k] + GRADE_TOL) left += cut_at(k, st.t[k]);
        if (left <= 0) continue;
        if (si != g.strip || g.last == 0) g.strip = si, g.flat = 0, g.last = 1e30f;
        if (left < g.last * 0.97f) g.flat = 0, g.last = left;
        else if (++g.flat >= 6) {   // six pushes and no less to cut here than at best: given up on
            g.skip |= 1ull << si;
            ml_log("autopilot: %s: strip %d: no headway, %.1f m³ left there", j.name, si + 1, left);
            continue;
        }
        if (plan_push(g, st, j.depth, x, z, yaw, ahead)) {
            snprintf(d.status, sizeof d.status, "pass %d of %d: %.0f m³ to cut there", si + 1, ns, left);
            return;
        }
        g.nleg = 0;
    }
    float missing;
    if (plan_fill(g, ns, x, z, yaw, ahead, &missing)) {
        if (g.flast == 0 || missing < g.flast * 0.97f) g.fflat = 0, g.flast = missing;
        if (++g.fflat <= 6) {   // six fills and no less missing than at best: given up on
            snprintf(d.status, sizeof d.status, "filling from a pile: %.0f m³ to go", missing);
            return;
        }
        g.nleg = 0;
    }
    if (missing > 0.5f) snprintf(d.status, sizeof d.status, "cut done; %.0f m³ still too low: no spoil left that it can bring", missing);
    else snprintf(d.status, sizeof d.status, "done: on grade%s", g.skip ? " (some strips given up)" : "");
    g.done = 1, g.wait = 600;
}

// One tick of a grade job's dozer: first which way its tracks drive and turn it, then its legs: on the spot round
// to each, along it steering at a point 3 m on (pure pursuit), the blade's edge servoed on the heights wanted (as the
// game's own grade hold does: lift = gain * (wanted - edge)). Stalls pushing: the blade 5 cm up each time.
static void grade(Drive &d, uint8_t *in) {
    const Job &j = jobs[d.job];
    Grade &g = d.gr;
    float dt = (float)g_dt, e[3], lift = 0, steer = 0, fwd = 0;
    Pose p = pose(d.m);
    float x = (float)p.x, z = (float)p.z, yaw = ml_yaw(d.m);
    float v = ((x - g.px) * sinf(yaw) + (z - g.pz) * cosf(yaw)) / dt;   // m/s ahead
    g.px = x, g.pz = z;
    int edge = blade_edge(d.m, e);
    float gy = edge ? ground(e[0], e[2], e[1]) : 0, want = gy + 0.4f;   // the blade: raised, unless on a push
    if (d.phase != GRADING || j.paused) {
    } else if (!edge) {
        snprintf(d.status, sizeof d.status, "its blade is not found in this game build");
    } else if (g.step == G_CAL) {
        int t = g.t++;
        if (t == 0) g.x0 = x, g.z0 = z, g.yaw0 = yaw, g.tsg = g.fsg = 1;
        if (t < 60) fwd = 0.5f;
        else if (t == 60) {
            float m = (x - g.x0) * sinf(yaw) + (z - g.z0) * cosf(yaw);
            if (m < -0.05f) g.fsg = -1;
            g.yaw0 = yaw;
        } else if (t < 120) steer = 0.6f;
        else {
            float r = wrap(yaw - g.yaw0);
            if (r > 0.01f) g.tsg = -1;
            g.step = G_RUN, g.need = 1;
            ml_log("autopilot: %s: dozer %d: tracks %s, steer %s, blade %.1f m ahead", j.name, d.idx, g.fsg > 0 ? "ahead" : "reversed",
                   g.tsg > 0 ? "as a hauler's" : "the other way", dxz(e[0], e[2], x, z));
        }
        snprintf(d.status, sizeof d.status, "trying its tracks");
    } else if (g.leg >= g.nleg) {
        if (!g.need && g.wait-- <= 0) g.need = 1;   // planned in work()
    } else {
        GLeg &L = g.legs[g.leg];
        float rx = L.blade ? e[0] : x, rz = L.blade ? e[2] : z;   // pushing, the blade's edge keeps to the line
        for (int q = g.i + 1; q < L.n && q <= g.i + 12; q++)
            if (dxz(rx, rz, L.x[q], L.z[q]) < dxz(rx, rz, L.x[g.i], L.z[g.i])) g.i = q;
        int a = L.n > 1 ? L.n - 2 : 0, b = L.n - 1;
        float tx = L.x[b] - L.x[a], tz = L.z[b] - L.z[a], tl = fmaxf(hypotf(tx, tz), 1e-3f);
        if (g.i >= L.n - 2 && ((rx - L.x[b]) * tx + (rz - L.z[b]) * tz) / tl > -0.3f) {   // past its end
            g.leg++, g.i = 0, g.pivot = 1, g.stall = g.stuck = 0;
        } else {
            int k = g.i + 3;
            float ax = k < L.n ? L.x[k] : L.x[b] + tx / tl * (k - b), az = k < L.n ? L.z[k] : L.z[b] + tz / tl * (k - b);
            float err = wrap(atan2f(ax - x, az - z) - (L.rev ? yaw + (float)M_PI : yaw));
            if (g.pivot && fabsf(err) < 0.08f) g.pivot = 0;
            if (!g.pivot && fabsf(err) > 0.6f) g.pivot = 1;
            float c = g.pivot ? copysignf(clampf(fabsf(err) * 1.5f, 0.3f, 0.7f), err) : clampf(2.5f * err, -0.5f, 0.5f);
            steer = -g.tsg * c;   // steer > 0 turns the yaw down when tsg is 1
            if (!g.pivot) {
                float sp = (L.blade ? 0.45f : 0.8f) * (L.n - 1 - g.i < 4 ? 0.6f : 1);
                fwd = L.rev ? -sp : sp;
            }
            if (L.blade) {
                float bt = L.bt[g.i];
                want = g.pivot ? gy + 0.05f : isfinite(bt) ? bt + g.boff : gy + 0.02f;
            }
            if (L.blade && !g.pivot && v < 0.15f) g.stall += dt;
            else g.stall = fmaxf(0, g.stall - dt);
            if (g.stall > 1.5f) {
                g.boff += 0.05f, g.stall = 0;
                ml_log("autopilot: %s: the dozer stalls: its blade %.2f m over the plan", j.name, g.boff);
            }
            if (!L.blade && !g.pivot && fabsf(v) < 0.1f) g.stuck += dt;
            else g.stuck = 0;
            if (g.stuck > 6) {   // no headway getting somewhere: on with the next leg from here
                ml_log("autopilot: %s: the dozer gets no further at %.1f %.1f", j.name, x, z);
                g.leg++, g.i = 0, g.pivot = 1, g.stuck = 0;
            }
        }
    }
    if (edge) lift = clampf(4 * (want - e[1]), -1, 1);
    float tl = clampf(g.fsg * fwd - steer, -1, 1), tr = clampf(g.fsg * fwd + steer, -1, 1), zero = 0;
    memcpy(in + IN_TRACK_L, &tl, 4), memcpy(in + IN_TRACK_R, &tr, 4), memcpy(in + IN_LIFT, &lift, 4);
    memcpy(in + IN_THROTTLE, &zero, 4), memcpy(in + IN_STEER, &zero, 4), memcpy(in + IN_TILT, &zero, 4);
    memcpy(in + IN_SLEW, &zero, 4), memcpy(in + IN_REACH, &zero, 4);   // the blade's angle and pitch: left
    memcpy(in + IN_BRAKE, &zero, 4), memcpy(in + IN_HANDBRAKE, &zero, 4);
}

// The game lets a machine's soil tools cut only while the machine is awake: a player in its seat, or its input
// record (the site's own, 0xe4 bytes a machine in the list's order, pointed to by site + 0x14308) other than neutral.
// A resting machine's bucket bears on the ground and cuts nothing (the debug dump's "resting", cut_recent 0). The
// site's step makes the records of machines nobody drives neutral, then decides who rests (WAKE, 0x1008e9cfc), then
// steps the machines, handing each a copy. So the levers of the last tick go into the game's record just before it
// decides; the next tick makes them neutral again by itself, so a machine let go rests at once.
#define SITE_INPUTS ML_GAME_VALUE(0x14308, 0x14578, 0x14648, 0x14928)
#define WAKE ML_GAME_VALUE(0x1008e9cfc, 0x10093dd68, 0x1009478dc, 0x10091c0b4)   // void wake(Site *): each machine's resting byte (site + 0x22f20, staging3 0x23530) from its seat and record
static const uint8_t WAKE_CF5E[16] = {0xff, 0xc3, 0x05, 0xd1, 0xfc, 0x6f, 0x11, 0xa9,
                                      0xfa, 0x67, 0x12, 0xa9, 0xf8, 0x5f, 0x13, 0xa9};
static const uint8_t WAKE_CODE[16] = {0xff, 0x43, 0x06, 0xd1, 0xfc, 0x6f, 0x13, 0xa9,
                                      0xfa, 0x67, 0x14, 0xa9, 0xf8, 0x5f, 0x15, 0xa9};
static struct { uintptr_t m; int tick; uint8_t in[IN_SIZE]; } g_held[MAX_DRIVES];
static int g_nheld, g_tick;
static void neutral(uint8_t *rec) {   // as the game leaves the record of a machine nobody drives
    float gain;
    memcpy(&gain, rec + 0x3c, 4);   // its lever gain, 1
    memset(rec, 0, IN_SIZE);
    memcpy(rec + 0x3c, &gain, 4);
}
static void hold(uintptr_t m, const uint8_t *in) {
    int h = 0;
    while (h < g_nheld && g_held[h].m != m) h++;
    if (h == MAX_DRIVES) return;
    if (h == g_nheld) g_nheld++;
    g_held[h].m = m, g_held[h].tick = g_tick, memcpy(g_held[h].in, in, IN_SIZE);
}
static void (*real_wake)(uintptr_t);
static void my_wake(uintptr_t site) {
    size_t n;
    uintptr_t *b = site == g_site ? ml_machines(site, &n) : 0;
    uint8_t *recs = b ? *(uint8_t **)(site + SITE_INPUTS) : 0;
    for (int h = 0; h < g_nheld; h++) {
        size_t k = 0;
        while (recs && k < n && b[k] != g_held[h].m) k++;
        if (!recs || k == n || g_tick - g_held[h].tick > 1 || g_held[h].m == g_cur) g_held[h--] = g_held[--g_nheld];
        else memcpy(recs + k * IN_SIZE, g_held[h].in, IN_SIZE);
    }
    g_tick++;
    real_wake(site);
}

static uint64_t step_hook(void *m, void *ctx, void *input, double dt) {
    void **v = *(void ***)m;
    StepFn orig = 0;
    for (int i = 0; i < g_nvt; i++) if (g_vts[i].vt == v) orig = g_vts[i].orig;
    if (!orig) return 0;   // cannot be: only patched vtables call here
    float f;   // dt comes in d0, as a double or as a float in its low half: whichever reads as a tick
    memcpy(&f, &dt, 4);
    if (dt > 0.001 && dt < 0.1) g_dt = dt;
    else if (f > 0.001f && f < 0.1f) g_dt = f;
    for (int i = 0; input && !g_off && i < nd; i++)
        if (drives[i].m == (uintptr_t)m && (uintptr_t)m != g_cur) {
            uint8_t in[IN_SIZE];
            memcpy(in, input, IN_SIZE);
            neutral(in);   // the step's copy may be of the record the last tick's levers went into
            int type = jobs[drives[i].job].type;
            if (type == LOAD && mtype((uintptr_t)m) == M_LOADER) wload(drives[i], in);
            else if (type == LOAD) dig(drives[i], in);
            else if (type == GRADE) grade(drives[i], in);
            else drive(drives[i], in);
            hold((uintptr_t)m, in);
            uint8_t *mode = (uint8_t *)m + MODE, was = *mode, *hold = (uint8_t *)m + GRADE_HOLD, held = *hold;
            *mode = 2;   // the engine running: a hauler takes its steering only then (docs)
            if (type == GRADE) *hold = 0;   // the game's own grade hold (on at mode 2) would fight for the blade
            uint64_t r = orig(m, ctx, in, dt);
            if (*mode == 2) *mode = was;
            if (type == GRADE) *hold = held;
            return r;
        }
    return orig(m, ctx, input, dt);
}

static void hook_vtable(void **v, uintptr_t m) {
    for (int i = 0; i < g_nvt; i++) if (g_vts[i].vt == v) return;
    if (g_nvt == 64) return;
    char k[16];
    kind(m, k);   // ponytail: logged while the hauler's steering is looked into
    ml_log("autopilot: %s: vtable 0x%lx, step 0x%lx", k, (unsigned long)((uintptr_t)v - ml_slide()),
           (unsigned long)((uintptr_t)v[SLOT_STEP] - ml_slide()));
    mach_vm_address_t page = (uintptr_t)&v[SLOT_STEP] & ~(uintptr_t)0x3fff;
    if (mach_vm_protect(mach_task_self(), page, 0x4000, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY)) {
        ml_log("autopilot: cannot write a vtable at %p", (void *)v);
        return;
    }
    g_vts[g_nvt].vt = v, g_vts[g_nvt].orig = (StepFn)v[SLOT_STEP];
    g_nvt++;
    v[SLOT_STEP] = (void *)step_hook;
    mach_vm_protect(mach_task_self(), page, 0x4000, 0, VM_PROT_READ);
}

// A machine's work outside its ticks: found again after a load, put at the load stick when it starts, its way planned
// again after a pause.
static void work(Drive &d) {
    const Job &j = jobs[d.job];
    size_t n;
    uintptr_t *b = ml_machines(g_site, &n);
    int at = d.m ? machine_index(d.m) : -1;
    if (at < 0) {   // gone or not yet found: its place in the list, if a machine of its kind is there, else one of
        d.m = 0;    // its kind no other job drives. Never another kind of machine.
        auto ok = [&](uintptr_t c) {
            if (!c || ml_is_walker(c) || !d.kind[0] || strcmp(kind_of(c), d.kind)) return false;   // its own name only
            for (int k = 0; k < nd; k++) if (&drives[k] != &d && drives[k].m == c) return false;
            return true;
        };
        if (d.idx >= 0 && (size_t)d.idx < n && ok(b[d.idx])) d.m = b[d.idx];
        for (size_t i = 0; !d.m && i < n; i++) if (ok(b[i])) d.m = b[i], d.idx = (int)i;
        if (d.m) {
            ml_log("autopilot: %s: %s %d found", j.name, d.kind, d.idx);
            if (d.phase != SPAWN) d.replan = 1;
            memset(&d.dg, 0, sizeof d.dg);   // its levers tried again
            memset(&d.wl, 0, sizeof d.wl);
            memset(&d.gr, 0, sizeof d.gr);
        }
    } else d.idx = at;
    if (!d.m) { snprintf(d.status, sizeof d.status, "%s not found", d.kind[0] ? d.kind : "machine"); return; }
    if (j.type == GRADE) {   // a dozer: its next push planned here, driven in grade()
        const GArea &ga = g_ga[j.garea & 7];
        const char *no = mtype(d.m) != M_DOZER ? "not a dozer" : ga.n < (ga.road ? 2 : 3)
                       ? (ga.road ? "place 2 or more grade sticks of its colour" : "place 3 or more grade sticks of its colour")
                       : j.paused == STOPPED ? "stopped" : j.paused ? "paused" : 0;
        if (no) {
            snprintf(d.status, sizeof d.status, "%s", no);
            if (j.paused == STOPPED) d.gr.nleg = 0, d.gr.need = d.gr.step == G_RUN;   // started again: planned afresh
            d.phase = SPAWN;
        } else {
            d.phase = GRADING;
            if (d.gr.step == G_RUN && d.gr.need) grade_plan(d, j);
        }
        return;
    }
    if (j.type == LOAD) {   // an excavator stays where it stands and digs (dig()) once all is set
        int t = mtype(d.m);
        const char *no = t != M_EXCAVATOR && t != M_LOADER ? "not an excavator or a wheel loader"
                       : j.na < 3 ? "its grade sticks' colour needs 3 or more sticks round the area"
                       : g_site && g_ga[j.garea & 7].road ? "its grade sticks are a road: make them a plane" : j.target < 0 || j.target >= nj ? "pick the haul job it loads"
                       : j.paused == STOPPED ? "stopped" : j.paused ? "paused" : 0;
        if (no) {
            snprintf(d.status, sizeof d.status, "%s", no);
            if (j.paused == STOPPED) d.dg.step = D_PICK, d.wl.step = W_PICK;   // started again: from a fresh cut
            d.phase = SPAWN;
        } else d.phase = DIGGING;
        return;
    }
    if (!j.st[0].set || !j.st[1].set) { snprintf(d.status, sizeof d.status, "place the load and unload sticks"); return; }
    if (j.paused) {
        snprintf(d.status, sizeof d.status, "%s", j.paused == STOPPED ? "stopped" : "paused");
        if (j.paused == STOPPED) d.phase = SPAWN;   // started again: put at the load stick
        d.replan = 1;
        return;
    }
    Pose p = pose(d.m);
    float gy = ml_ground(g_site, (float)p.x, (float)p.z);
    if (d.phase != SPAWN && (!isfinite(gy) || p.y < gy - 5 || p.y < -100)) {   // fell off the map: put back
        ml_log("autopilot: %s: %s %d off the ground at %.0f %.0f %.0f, put back", j.name, d.kind, d.idx, p.x, p.y, p.z);
        d.phase = SPAWN, d.fell = 1, d.np = 0;
    }
    if (d.phase == SPAWN && d.m == g_cur && !d.fell) d.phase = TO_LOAD, d.replan = 1;   // the game puts no machine
                                                                                       // anyone sits in: it drives there
    if (d.phase == SPAWN) {
        if (taken(j.st[0], d)) { snprintf(d.status, sizeof d.status, "waiting: the load stick is taken"); return; }
        float yaw = stick_yaw(j.st[0], j.st[1]);
        if (ml_place(g_site, d.m, j.st[0].x, j.st[0].z, yaw)) { snprintf(d.status, sizeof d.status, "cannot be put there"); return; }
        ml_log("autopilot: %s: %s %d put at the load stick, yaw %.2f asked, %.2f got, hauler %s", j.name, kind_of(d.m),
               d.idx, yaw, ml_yaw(d.m), payload_t(d.m) >= 0 ? "yes" : "no");
        d.phase = LOADING, d.full = 0, d.go = 0, d.replan = 0, d.fell = 0;
    } else if (d.replan && (d.phase == TO_LOAD || d.phase == TO_UNLOAD)) {
        static int wait;
        if (wait-- > 0) return;
        wait = 60;
        int w = d.phase == TO_LOAD ? 0 : 1;
        float x, z, yaw, lock;
        ref(d.m, &x, &z, &yaw);
        steer_now(d.m, &lock);
        if (plan(d, x, z, yaw, j.st[w], stick_yaw(j.st[w], j.st[!w]), lock > 0 ? JOINT + BOGIE : 0)) d.replan = 0;
        else snprintf(d.status, sizeof d.status, "no road to the %s stick", d.phase == TO_LOAD ? "load" : "unload");
    } else d.replan = 0;
}

// ---- the site: its name from the game's own log, run.<time>.<pid>.log, "site '<name>' loaded in ..." ----

// The tool: g_net the network sticks go into; g_sel the selected stick; g_place 1 or 2: the next click places job g_job's
// load or unload stick.
static int g_net, g_sel = -1, g_place, g_job = -1;

static int g_named;   // the site's name read since it changed: until then its machines are left alone

static void switch_site(const char *name) {
    if (!strcmp(name, g_site_name)) return;
    snprintf(g_site_name, sizeof g_site_name, "%s", name);
    ::load();
    g_ver++;   // the previews: planned again for these jobs
    g_sel = -1, g_place = 0, g_net = 0, g_job = -1;
    ml_log("autopilot: site %s, %d networks, %d sticks, %d jobs", g_site_name, nnet, nn, nj);
}

static void poll_site(void) {
    static FILE *log;
    static long pos;
    if (!log) {
        char pat[1100];
        glob_t g;
        snprintf(pat, sizeof pat, "%s/Library/Application Support/Dirt Town/*/log/run.*.%d.log", getenv("HOME"), getpid());
        if (glob(pat, 0, 0, &g) == 0 && g.gl_pathc) log = fopen(g.gl_pathv[0], "r");
        globfree(&g);
        if (!log) return;
    }
    char line[512], name[64];
    fseek(log, pos, SEEK_SET);
    while (fgets(line, sizeof line, log)) {
        if (!strchr(line, '\n') && feof(log)) break;   // a line still being written: read it next time
        pos = ftell(log);   // (a line longer than the buffer comes in pieces)
        if (sscanf(line, "site '%63[^']' loaded", name) == 1) switch_site(name), g_named = 1;
    }
}

// Felled wood cleared (the hub's button): every felled tree and log on the site, their root wads with them, as the
// game clears wood gone off the map (0x100c9a698, build 35805539 only): its toppled trees through 0x100c9a3f8(site, i), its trees
// with a body (felled, logs) through 0x100c69cb4(site, i), from the last, on the site's step.
#define WOOD_TREES ML_GAME_VALUE(0, 0, 0xfce0, 0xffc0)     // site: the trees, {begin, end}, 0x2e0 each: +0xe0 u8 standing, +0xe1 u8 a log, +0x2c4 its body
#define WOOD_TOPPLED ML_GAME_VALUE(0, 0, 0xfe90, 0x10170)   // site: the toppled trees, 0x1c0 each: +0x88 its body, +0x194 u8 down
#define WOOD_CROWNS ML_GAME_VALUE(0, 0, 0xfdf0, 0x100d0)   // site: the shed crowns (limbs on the ground), an unordered_map: {buckets, count, first, size}
#define WOOD_PEER ML_GAME_VALUE(0, 0, 0x16004, 0x162fc)     // site: u32, its low bits set where the game leaves wood to another peer
static const uint8_t DROP_TREE_CODE[16] = {0xff, 0x43, 0x01, 0xd1, 0xf8, 0x5f, 0x01, 0xa9, 0xf6, 0x57, 0x02, 0xa9, 0xf4, 0x4f, 0x03, 0xa9};
static const uint8_t DROP_TOPPLED_CF5E[16] = {0xff, 0xc3, 0x02, 0xd1, 0xfa, 0x67, 0x06, 0xa9,
                                              0xf8, 0x5f, 0x07, 0xa9, 0xf6, 0x57, 0x08, 0xa9};
static const uint8_t DROP_TOPPLED_CODE[16] = {0xff, 0x03, 0x02, 0xd1, 0xe9, 0x23, 0x01, 0x6d, 0xfc, 0x6f, 0x02, 0xa9, 0xfa, 0x67, 0x03, 0xa9};
static volatile int g_clear_wood;   // asked in the window, done in the site's step
static int g_wood_cleared = -1;     // how many the last clearing took, for the window (-1: none yet; -2: not this game)

static void clear_wood(uintptr_t site) {
    int known = ml_game_build() == ML_GAME_35805539 || ml_game_build() == ML_GAME_CF5E3BC2;
    void (*drop_tree)(uintptr_t, size_t) = (void (*)(uintptr_t, size_t))(ML_GAME_VALUE(0, 0, 0x100c69cb4, 0x100c18214) + ml_slide());
    void (*drop_toppled)(uintptr_t, size_t) = (void (*)(uintptr_t, size_t))(ML_GAME_VALUE(0, 0, 0x100c9a3f8, 0x100c48450) + ml_slide());
    if (!known || memcmp((const void *)drop_tree, DROP_TREE_CODE, 16) ||
        memcmp((const void *)drop_toppled, ML_GAME_VALUE(DROP_TOPPLED_CODE, DROP_TOPPLED_CODE, DROP_TOPPLED_CODE, DROP_TOPPLED_CF5E), 16) ||
        (*(uint32_t *)(site + WOOD_PEER) & 3)) {
        g_wood_cleared = -2;
        ml_log("autopilot: felled wood not cleared: not this game build, or the site's wood is another peer's (%x)",
               *(uint32_t *)(site + WOOD_PEER));
        return;
    }
    int n = 0;
    for (size_t i = ml_vec_n(site + WOOD_TOPPLED, 0x1c0); i-- > 0;) {
        uint8_t *t = *(uint8_t **)(site + WOOD_TOPPLED) + i * 0x1c0;
        if (t[0x194] == 1 && *(int32_t *)(t + 0x88) != -1) drop_toppled(site, i), n++;
    }
    for (size_t i = ml_vec_n(site + WOOD_TREES, 0x2e0); i-- > 0;) {
        uint8_t *t = *(uint8_t **)(site + WOOD_TREES) + i * 0x2e0;
        if (!(t[0xe0] & 1) && *(int32_t *)(t + 0x2c4) != -1) drop_tree(site, i), n++;   // down, with a body
    }
    // The crowns: the map emptied, its nodes left allocated (ponytail: leaks a few KB a crown, nothing frees them
    // short of the site's reset; freeing would need the game's own node destructor).
    uintptr_t *map = (uintptr_t *)(site + WOOD_CROWNS);
    size_t walked = 0;
    for (uintptr_t *q = (uintptr_t *)map[2]; q && walked <= map[3]; q = (uintptr_t *)*q) walked++;
    if (walked == map[3] && map[1] < (1u << 24)) {
        memset((void *)map[0], 0, map[1] * sizeof(uintptr_t));
        map[2] = 0, map[3] = 0, n += (int)walked;
    } else
        ml_log("autopilot: crowns left: the map reads %zu node(s) for a size of %zu", walked, (size_t)map[3]);
    g_wood_cleared = n;
    ml_log("autopilot: felled wood cleared, %d piece(s), %zu crown(s)", n, walked);
}

static void step(uintptr_t site) {
    static int ticks;   // tests: AP_CLEAR_WOOD=N clears at the Nth step of a site
    ticks = site == g_site ? ticks + 1 : 0;
    if (getenv("AP_CLEAR_WOOD") && ticks == atoi(getenv("AP_CLEAR_WOOD"))) g_clear_wood = 1;
    if (g_clear_wood) g_clear_wood = 0, clear_wood(site);
    if (site != g_site) {   // another site: the jobs' machines are gone with the last one
        for (int i = 0; i < nd; i++) drives[i].m = 0;
        g_named = 0;
    }
    g_site = site;
    if (!g_named) poll_site();
    static char logged[64];
    if (g_site_name[0] && strcmp(logged, g_site_name)) {   // the site's machines, to read the jobs' lines by
        size_t n;
        uintptr_t *b = ml_machines(site, &n);
        char line[1000];
        int k = 0;
        for (size_t i = 0; b && i < n && k < (int)sizeof line - 40; i++)
            if (b[i]) {
                static const char *T[] = {"", " (hauler)", " (excavator)", " (wheel loader)", " (dozer)"};
                k += snprintf(line + k, sizeof line - k, " %zu %s%s", i, kind_of(b[i]), T[mtype(b[i])]);
            }
        if (k) ml_log("autopilot: machines:%s", line), snprintf(logged, sizeof logged, "%s", g_site_name);
    }
    static int poll;
    if (poll++ % 60 == 0) poll_site();
    size_t n;
    uintptr_t *b = ml_machines(site, &n);
    for (size_t i = 0; i < n; i++) if (b[i]) hook_vtable(*(void ***)b[i], b[i]);
    g_cur = ml_controlled(site);
    read_grade(site);
    for (int i = 0; g_named && i < nd; i++) work(drives[i]);
    // for the frame
    g_nmach = 0;
    for (size_t i = 0; i < n && g_nmach < 256; i++) {
        g_mach[g_nmach].m = b[i];
        if (b[i]) kind(b[i], g_mach[g_nmach].kind);
        else g_mach[g_nmach].kind[0] = 0;
        g_mach[g_nmach].type = b[i] ? mtype(b[i]) : M_OTHER;
        g_nmach++;
    }
    g_foot = g_cur && ml_is_walker(g_cur);
    g_seat_ok = g_cur && !g_foot;
    if (g_seat_ok) {
        double p[3];
        float lock, art = steer_now(g_cur, &lock);
        ml_pose(g_cur, p);
        g_seat[0] = (float)p[0], g_seat[1] = (float)p[1], g_seat[2] = (float)p[2], g_seat[3] = wrap(ml_yaw(g_cur) + art / 2);
    }
    g_aim_ok = 0;
    if (g_foot) {   // where the player aims, on the ground: the game's aim, or 2 m ahead of them when it is stale
        double p[3], *a = (double *)(site + AIM);
        ml_pose(g_cur, p);
        float x = (float)a[0], z = (float)a[2];
        if (!(hypotf(x - (float)p[0], z - (float)p[2]) <= AIM_MAX)) {
            float yaw = ml_yaw(g_cur);
            x = (float)p[0] + 2 * sinf(yaw), z = (float)p[2] + 2 * cosf(yaw);
        }
        g_aim[0] = x, g_aim[2] = z, g_aim[1] = ground(x, z, (float)p[1]), g_aim_ok = 1;
    }
    static int k;   // the sticks' heights, a few a step
    for (int q = 0; q < 64 && nn; q++, k++) nodes[k % nn].y = ground(nodes[k % nn].x, nodes[k % nn].z, nodes[k % nn].y);
    for (int j = 0; j < nj; j++)
        for (int w = 0; w < 2; w++)
            if (jobs[j].st[w].set) jobs[j].st[w].y = ground(jobs[j].st[w].x, jobs[j].st[w].z, jobs[j].st[w].y);
    for (int j = 0; j < nj; j++) if (jobs[j].type == LOAD) read_sticks(jobs[j]);
    preview();
}

static void load_settings(void) {
    char p[1100], line[256], key[64];
    float val;
    snprintf(p, sizeof p, "%s/autopilot.toml", g_dir);
    FILE *f = fopen(p, "r");
    if (!f && (f = fopen(p, "w"))) {   // first start: the defaults, to edit
        fputs("# Autopilot settings, read when the game starts\n"
              "max_speed_kmh = 40   # top speed\n"
              "curve_speed = 1.0    # how fast it takes bends: 0.5 careful, 1.5 brave\n"
              "steer_gain = 6       # how hard it steers onto the line: lower if it weaves, higher if it runs wide\n"
              "turn_radius = 6.5    # m: the turns planned to turn round; higher if it cannot follow them\n"
              "auto_route = 1       # 1: finds its way over the ground, taking networks near it; 0: networks only\n"
              "network_cost = 1.0   # a metre on a network, against 1 on a road, 2 raw dirt: lower keeps to them more\n"
              "blade_m3 = 3         # m3 a dozer's blade pushes before it carries it off to a pile\n", f);
        fclose(f);
        return;
    }
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " %63[a-z_] = %f", key, &val) == 2) {
            if (!strcmp(key, "max_speed_kmh")) s_max_kmh = clampf(val, 3, 80);
            if (!strcmp(key, "curve_speed")) s_curve = clampf(val, 0.2f, 3);
            if (!strcmp(key, "steer_gain")) s_steer = clampf(val, 1, 20);
            if (!strcmp(key, "turn_radius")) s_turn_r = clampf(val, 3, 30);
            if (!strcmp(key, "auto_route")) s_auto = val != 0;
            if (!strcmp(key, "network_cost")) s_net_cost = clampf(val, 0.2f, 3);
            if (!strcmp(key, "blade_m3")) s_blade_m3 = clampf(val, 0.5f, 20);
        }
    if (f) fclose(f);
}

#ifndef AP_SELFTEST
// ---- the tool: slot 0 of the belt, its controls card, its window, the sticks over the world ----
// Dear ImGui at the end of each of the game's frames. Taken up with 0 on foot, it works as the game's grade sticks:
// the player walks and looks as ever, a stick goes where they aim, a left click sets it. The window shows beside
// that; Alt held gives it the mouse pointer.
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>

extern "C" int CGCursorIsVisible(void);   // CoreGraphics, deprecated but there: hidden while the game has the mouse
#define HOVER 1.2f      // m: a stick this near the aim is the one aimed at; a stretch within 1 m
#define HOLD 0.6f       // s: F held this long removes
#define KEY_F 3         // macOS key codes
#define KEY_TAB 48

static int g_on, g_show = 1, g_view, g_hub = 1;   // g_on: in hand; g_view: 0 the lists, 1 network g_net, 2 job g_job; g_hub: the window shows the Mac Mod Loader level
static int g_typing, g_ignore_1, g_free;   // g_free: Alt gave the window the mouse pointer   // g_ignore_1: frames the "1" ml_tool_away pressed is no tool taken up
static volatile int g_click, g_tab, g_f_down;   // from the event monitor; it and the frame run on the main thread
static double g_f_since;
static int g_f_kind, g_f_k, g_f_done;  // what F went down on: 0 nothing, 1 a stick, 2 a stretch, 3 a job's stick
static void *g_icon;
static bool g_de;
static const char *tr(const char *en, const char *de) { return g_de ? de : en; }

// Clicks, F and Tab while the tool is in hand on foot, from the game's own event queue: an AppKit local monitor sees
// each event before SDL does and swallows these, so the game does not use them for its own "no tool" (F, use) or belt
// (Tab, swap). A click while the pointer shows (Alt held, a menu) is not the tool's.
static void watch_events(void) {
    id (^handler)(id) = ^id(id ev) {
        if (!g_on || !g_foot || g_typing) return ev;
        unsigned long type = ((unsigned long (*)(id, SEL))objc_msgSend)(ev, sel_registerName("type"));
        if (type == 1) {
            if (CGCursorIsVisible()) return ev;
            g_click = 1;
            return (id)0;
        }
        unsigned short key = ((unsigned short (*)(id, SEL))objc_msgSend)(ev, sel_registerName("keyCode"));
        if (key != KEY_F && key != KEY_TAB) return ev;
        bool repeat = type == 10 && ((bool (*)(id, SEL))objc_msgSend)(ev, sel_registerName("isARepeat"));
        if (type == 10 && !repeat) (key == KEY_TAB ? g_tab : g_f_down) = 1;
        if (type == 11 && key == KEY_F) g_f_down = 0;
        return (id)0;
    };
    id m = ((id (*)(Class, SEL, unsigned long long, id))objc_msgSend)(
        objc_getClass("NSEvent"), sel_registerName("addLocalMonitorForEventsMatchingMask:handler:"),
        (1ull << 1) | (1ull << 10) | (1ull << 11), (id)handler);
    if (!m) ml_log("autopilot: no event monitor, no clicks");
}

static ImU32 col(const float c[3], float a) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], a)); }

static bool screen(float x, float y, float z, ImVec2 &out) {
    double w[3] = {x, y, z};
    float s[2];
    if (!ml_to_screen(w, s)) return false;
    out = ImVec2(s[0], s[1]);
    return true;
}

static bool aim(float out[3]) {
    if (!g_aim_ok) return false;
    memcpy(out, g_aim, sizeof g_aim);
    return true;
}

// The stick aimed at (1; a job's: 3, k = job * 2 + which), else the stretch (2), else nothing (0).
static void aimed(const float at[3], int *kind, int *k) {
    float best = HOVER;
    *kind = 0, *k = -1;
    for (int j = 0; j < nj; j++)
        for (int w = 0; w < 2; w++) {
            float d = jobs[j].st[w].set ? dxz(jobs[j].st[w].x, jobs[j].st[w].z, at[0], at[2]) : 1e9f;
            if (d < best) best = d, *kind = 3, *k = j * 2 + w;
        }
    for (int i = 0; i < nn; i++) {
        float d = dxz(nodes[i].x, nodes[i].z, at[0], at[2]);
        if (d < best) best = d, *kind = 1, *k = i;
    }
    if (*kind) return;
    best = 1;
    for (int i = 0; i < nl; i++) {
        const Node &a = nodes[links[i].a], &b = nodes[links[i].b];
        float dx = b.x - a.x, dz = b.z - a.z, l2 = dx * dx + dz * dz;
        float t = l2 > 0 ? clampf(((at[0] - a.x) * dx + (at[2] - a.z) * dz) / l2, 0, 1) : 0;
        float d = dxz(a.x + dx * t, a.z + dz * t, at[0], at[2]);
        if (d < best) best = d, *kind = 2, *k = i;
    }
}

static int ordinal(int i) {   // a stick's number in its network, as the window and the world show it
    int n = 1;
    for (int k = 0; k < i; k++) n += nodes[k].net == nodes[i].net;
    return n;
}

// The yaw a job's stick being placed gets: the machine drives into it the way the camera looks (backing up, it faces
// back at the camera).
static float place_yaw(void) {
    ImVec2 d = ImGui::GetIO().DisplaySize;
    float c[2] = {d.x / 2, d.y / 2};
    double o[3], v[3];
    float yaw = ml_screen_ray(c, o, v) ? atan2f((float)v[0], (float)v[2]) : 0;
    bool back = g_place && g_job >= 0 && g_job < nj && jobs[g_job].st[g_place - 1].back;
    return back ? wrap(yaw + (float)M_PI) : yaw;
}

static void put_away(void) { g_on = 0, g_place = 0, g_free = 0, g_click = g_tab = g_f_down = 0; }

// The tool's keys, as the grade sticks': a click sets a stick at the aim, joined to the selected one; on a stick it
// selects it, or joins it to the selected one; shift click moves the selected one there. F short on a stick: it (or
// its job) in the window; at nothing: none selected. F held on a stick or a stretch removes it. Tab: the next
// network. Placing a job's stick, a click sets that.
static void use(const float at[3], int hk, int hi) {
    if (g_tab) {
        g_tab = 0, g_sel = -1, g_place = 0;
        if (nnet) g_net = (g_net + 1) % nnet;
        else g_net = add_net(), save();
    }
    if (g_click) {
        g_click = 0;
        if (g_place && g_job >= 0 && g_job < nj) {
            Stick &s = jobs[g_job].st[g_place - 1];
            s.yaw = place_yaw();
            s.x = at[0], s.y = at[1], s.z = at[2], s.set = 1;
            g_place = 0;
        } else if (hk == 3) {   // a job's stick: its job in the window
            g_view = 2, g_job = hi / 2;
        } else if (hk == 1) {
            if (g_sel == hi) g_sel = -1;
            else join(g_sel, hi), g_sel = hi, g_net = nodes[hi].net;
        } else if (ImGui::GetIO().KeyShift && g_sel >= 0)
            nodes[g_sel].x = at[0], nodes[g_sel].y = at[1], nodes[g_sel].z = at[2];
        else if (nn < MAX_NODES) {
            if (g_net >= nnet) g_net = add_net();
            if (g_net < 0) return;
            nodes[nn] = {at[0], at[1], at[2], g_net, 0};
            join(g_sel, nn);
            g_sel = nn++;
        }
        save();
    }
    static int was;
    double now = ImGui::GetTime();
    if (g_f_down && !was) g_f_since = now, g_f_kind = hk, g_f_k = hi, g_f_done = 0;
    if (g_f_down && !g_f_done && g_f_kind && now - g_f_since > HOLD) {
        if (g_f_kind == 3) jobs[g_f_k / 2].st[g_f_k % 2].set = 0;
        else if (g_f_kind == 2) del_link(g_f_k);
        else {
            if (g_sel == g_f_k) g_sel = -1;
            else if (g_sel > g_f_k) g_sel--;
            del_node(g_f_k);
        }
        g_f_done = 1;
        save();
    }
    if (!g_f_down && was && !g_f_done) {   // F short: what it aims at in the window; at nothing, none selected
        if (g_f_kind == 3) g_view = 2, g_job = g_f_k / 2, g_place = 0;
        else if (g_f_kind == 1) g_view = 1, g_sel = g_f_k, g_net = nodes[g_f_k].net;
        else g_sel = -1;
    }
    was = g_f_down;
}

static ImU32 shade(const float c[3], float f, float a) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(fminf(c[0] * f, 1), fminf(c[1] * f, 1), fminf(c[2] * f, 1), a));
}

// A stake as a grade stick stands: 7 cm of wood POLE tall, sized by the camera's perspective, lit from the left, its
// shadow on the ground, marking tape in its colour round the top with a tail of it. Striped (a job's stick): bands
// of the colour and white all the way up. ponytail: drawn over the picture, so a hill does not hide it; in the world
// would mean the game's renderer. Returns its half width on screen, 0 when it is not in view.
static float stake(ImDrawList *dl, float x, float y, float z, const float c[3], bool striped, float a, ImVec2 *top) {
    static const float WOOD[3] = {0.80f, 0.64f, 0.43f}, WHITE[3] = {0.96f, 0.96f, 0.94f};
    ImVec2 b0, t0;
    if (!screen(x, y, z, b0) || !screen(x, y + POLE, z, t0)) return 0;
    float h = fmaxf(hypotf(t0.x - b0.x, t0.y - b0.y), 1);
    float w = clampf(h / POLE * 0.035f, 1.2f, 12);
    ImVec2 u((t0.x - b0.x) / h, (t0.y - b0.y) / h), ax(-u.y * w, u.x * w);   // up the stake; across it, half its width
    auto at = [&](float t) { return ImVec2(b0.x + (t0.x - b0.x) * t, b0.y + (t0.y - b0.y) * t); };
    dl->AddEllipseFilled(b0, ImVec2(w * 3, w * 1.1f), IM_COL32(0, 0, 0, (int)(80 * a)));
    const int bands = striped ? 8 : 2;
    for (int i = 0; i < bands; i++) {   // the wood and the tape round the top, or the stripes
        float t0_ = striped ? (float)i / bands : i ? 0.78f : 0, t1 = striped ? (float)(i + 1) / bands : i ? 0.94f : 1;
        const float *k = striped ? (i % 2 ? WHITE : c) : i ? c : WOOD;
        ImVec2 p0 = at(t0_), p1 = at(t1);
        dl->AddQuadFilled(ImVec2(p0.x - ax.x, p0.y - ax.y), p0, p1, ImVec2(p1.x - ax.x, p1.y - ax.y), shade(k, 1.12f, a));
        dl->AddQuadFilled(p0, ImVec2(p0.x + ax.x, p0.y + ax.y), ImVec2(p1.x + ax.x, p1.y + ax.y), p1, shade(k, 0.72f, a));
    }
    ImVec2 r0 = at(0.92f), r1 = at(0.82f), side(ax.x / w, ax.y / w);   // the tape's tail, blown to the side
    ImVec2 tip(r1.x + ax.x + side.x * w * 5 - u.x * w * 2, r1.y + ax.y + side.y * w * 5 - u.y * w * 2);
    dl->AddTriangleFilled(ImVec2(r0.x + ax.x, r0.y + ax.y), ImVec2(r1.x + ax.x, r1.y + ax.y), tip, shade(c, 0.95f, a));
    dl->AddQuad(ImVec2(b0.x - ax.x, b0.y - ax.y), ImVec2(b0.x + ax.x, b0.y + ax.y), ImVec2(t0.x + ax.x, t0.y + ax.y),
                ImVec2(t0.x - ax.x, t0.y - ax.y), IM_COL32(35, 28, 20, (int)(150 * a)), 1);
    if (top) *top = t0;
    return w;
}

static void ring(ImDrawList *dl, float x, float y, float z, float grow, ImU32 c, float thick) {
    ImVec2 a, b;
    if (screen(x, y + POLE * 0.5f, z, b) && screen(x, y, z, a)) dl->AddCircle(b, fabsf(b.y - a.y) + grow, c, 0, thick);
}

// An arrow along a to b at t of the way: filled driven forward, an outline backed up.
static void arrow(ImDrawList *dl, ImVec2 a, ImVec2 b, float t, ImU32 c, bool back) {
    ImVec2 d(b.x - a.x, b.y - a.y);
    float len = sqrtf(d.x * d.x + d.y * d.y);
    if (len < 3) return;
    d = ImVec2(d.x / len * 7, d.y / len * 7);
    ImVec2 m(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t), p(m.x + d.x, m.y + d.y);
    ImVec2 l(m.x - d.x - d.y * 0.8f, m.y - d.y + d.x * 0.8f), r(m.x - d.x + d.y * 0.8f, m.y - d.y - d.x * 0.8f);
    if (back) dl->AddTriangle(p, l, r, c, 2);
    else dl->AddTriangleFilled(p, l, r, c);
}

// A hauler as it will stand at x, z facing yaw, its outline on the ground: the front with its cab, the rear with its
// bed, from hauler.toml ([body], [wheels]). ponytail: the machine's position taken as the front's middle; the game's
// machines all drawn as a hauler, the only kind that hauls.
#define TRACK 2.18f   // m: between a hauler's wheels
static const float AXLES[3] = {-0.425f, -3.525f + 0.405f, -3.525f - 1.405f};   // m ahead of its position
static void ghost(ImDrawList *dl, float x, float y, float z, float yaw, const float c[3], float a) {
    float fx = sinf(yaw), fz = cosf(yaw), rx = fz, rz = -fx;   // ahead, to the right
    auto box = [&](float along, float half_l, float half_w, float h, ImU32 fill, ImU32 line) {
        ImVec2 p[4];
        static const float K[4][2] = {{1, 1}, {1, -1}, {-1, -1}, {-1, 1}};
        for (int i = 0; i < 4; i++) {
            float l = along + K[i][0] * half_l, w = K[i][1] * half_w;
            if (!screen(x + fx * l + rx * w, y + h, z + fz * l + rz * w, p[i])) return;
        }
        dl->AddQuadFilled(p[0], p[1], p[2], p[3], fill);
        dl->AddQuad(p[0], p[1], p[2], p[3], line, 2);
    };
    ImU32 fill = col(c, 0.25f * a), line = col(c, a), dark = IM_COL32(20, 20, 20, (int)(140 * a));
    for (int s = -1; s <= 1; s += 2)   // the tyres: the front axle, the rear bogie's two
        for (float al : AXLES) {
            float w = s * TRACK / 2;
            ImVec2 p0, p1;
            if (screen(x + fx * (al + 0.84f) + rx * w, y + 0.3f, z + fz * (al + 0.84f) + rz * w, p0) &&
                screen(x + fx * (al - 0.84f) + rx * w, y + 0.3f, z + fz * (al - 0.84f) + rz * w, p1))
                dl->AddLine(p0, p1, dark, 5);
        }
    box(0, 1.45f, 1.1f, 0.9f, fill, line);              // the front, engine and cab
    box(-0.5f, 0.85f, 0.75f, 2.2f, fill, line);         // the cab
    box(-3.525f, 2.075f, 1.43f, 1.4f, fill, line);      // the rear, its bed
    ImVec2 t0, t1;   // which way it faces
    if (screen(x + fx * 1.5f, y + 1, z + fz * 1.5f, t0) && screen(x + fx * 3.5f, y + 1, z + fz * 3.5f, t1))
        arrow(dl, t0, t1, 1, line, false);
}

// What a job's machine at a stick has in its bed: the stick (0 load, 1 unload, -1 none), how far on (0..1) and
// a line for it. Read from the drives, which the game's step fills: no game objects here.
static int job_bar(int k, float *frac, char *txt, size_t n) {
    for (int i = 0; i < nd; i++) {
        const Drive &d = drives[i];
        if (d.job != k || jobs[k].paused || d.load < 0) continue;
        if (d.phase == LOADING) {
            float f = jobs[k].fill_t;
            *frac = f > 0 ? clampf(d.load / f, 0, 1) : 0;
            if (f > 0) snprintf(txt, n, "%.1f / %.0f t", d.load, f);
            else snprintf(txt, n, "%.1f t", d.load);
            return 0;
        }
        if (d.phase == TIPPING && d.load0 > 0.05f) {
            *frac = clampf(1 - d.load / d.load0, 0, 1);
            snprintf(txt, n, tr("%.1f of %.1f t off", "%.1f von %.1f t abgeladen"), fmaxf(d.load0 - d.load, 0), d.load0);
            return 1;
        }
    }
    return -1;
}

static void draw(ImDrawList *dl, const float at[3], bool have_at, int hk, int hi) {
    ImVec2 a, b;
    // the stretches on the ground; arrows where one is not driven forward both ways: one per way it is driven
    for (int i = 0; i < nl; i++) {
        const Link &l = links[i];
        const Node &na = nodes[l.a], &nb = nodes[l.b];
        if (!screen(na.x, na.y + 0.3f, na.z, a) || !screen(nb.x, nb.y + 0.3f, nb.z, b)) continue;
        ImU32 c = l.g[0] || l.g[1] ? col(nets[na.net].col, 0.85f) : IM_COL32(150, 150, 150, 160);
        dl->AddLine(a, b, c, g_on && hk == 2 && hi == i ? 5 : 3);
        if (l.g[0] == 1 && l.g[1] == 1) continue;
        for (int w = 0; w < 2; w++) {   // forward: filled; backing up: an outline; either: both
            int g = l.g[w];
            ImVec2 p = w ? b : a, q = w ? a : b;
            if (g == 1 || g == 3) arrow(dl, p, q, 0.35f, c, false);
            if (g == 2 || g == 3) arrow(dl, p, q, 0.45f, c, true);
        }
    }
    // the jobs' ways, in their colour: along the network beside its stretches, each way on its own side, so there
    // and back run side by side. Off it (onto a stick, a turn) as the tyres' two tracks; where it changes gear, the
    // machine as it stands there. Backing up: dashed, with arrows.
    if (g_on)
        for (int j = 0; j < nj; j++)
            for (int k = 0; k < 2; k++) {
                const Way *w = g_prev[j][k];
                const float *wy = g_prev_y[j][k];
                int np = g_nprev[j][k];
                for (int q = 1; q < np; q++) {
                    const Way &p = w[q - 1], &r = w[q];
                    float dx = r.x - p.x, dz = r.z - p.z, l = hypotf(dx, dz);
                    if (l < 0.1f) continue;
                    int on_net = nearest_node(p.x, p.z, 0.05f) >= 0 && nearest_node(r.x, r.z, 0.05f) >= 0;
                    float sx = -dz / l, sz = dx / l;   // to the side
                    ImU32 c = col(jobs[j].col, r.rev ? 1 : 0.8f);
                    int parts = r.rev ? (int)fmaxf(2, l / 0.5f) : 1;   // backing: dashes
                    for (int side = on_net ? 0 : -1; side <= (on_net ? 0 : 1); side += 2) {
                        float o = on_net ? 0.9f : side * TRACK / 2, ox = sx * o, oz = sz * o;
                        for (int t = 0; t < parts; t += r.rev ? 2 : 1) {
                            float f0 = (float)t / parts, f1 = (float)(t + 1) / parts;
                            float y0 = wy[q - 1] + (wy[q] - wy[q - 1]) * f0 + 0.15f, y1 = wy[q - 1] + (wy[q] - wy[q - 1]) * f1 + 0.15f;
                            if (screen(p.x + dx * f0 + ox, y0, p.z + dz * f0 + oz, a) && screen(p.x + dx * f1 + ox, y1, p.z + dz * f1 + oz, b))
                                dl->AddLine(a, b, c, on_net ? 2.5f : 2);
                        }
                    }
                    float my = (wy[q - 1] + wy[q]) / 2 + 0.15f;
                    if ((on_net || q % 4 == 0) && screen(p.x + dx * 0.4f, my, p.z + dz * 0.4f, a) && screen(p.x + dx * 0.6f, my, p.z + dz * 0.6f, b))
                        arrow(dl, a, b, 0.5f, col(jobs[j].col, 1), r.rev);
                    if (q + 1 < np && w[q + 1].rev != r.rev) {   // it stops here and changes gear
                        float yaw = atan2f(dx, dz) + (r.rev ? (float)M_PI : 0);
                        ghost(dl, r.x, wy[q], r.z, yaw, jobs[j].col, 0.35f);
                    }
                }
            }
    // a wheel loader's way now, from where it is, and (fainter) the one after: to the hauler and back to the heap
    if (g_on)
        for (int i = 0; i < nd; i++) {
            const Drive &d = drives[i];
            if (!d.m || jobs[d.job].type != LOAD || !d.wl.bk || jobs[d.job].paused) continue;
            for (int leg_ = 0; leg_ < 2; leg_++) {
                const Way *w = leg_ ? d.wl.nxt : d.path;
                int np = leg_ ? d.wl.nnxt : d.np, from = leg_ ? 1 : d.i > 1 ? d.i : 1;
                if (np > (leg_ ? MAX_NEXT : MAX_PATH)) continue;
                ImU32 c = col(jobs[d.job].col, leg_ ? 0.45f : 0.9f);
                for (int q = from; q < np; q++) {
                    const Way &p = w[q - 1], &r = w[q];
                    float dx = r.x - p.x, dz = r.z - p.z, l = hypotf(dx, dz), y0 = isfinite(p.y) ? p.y : r.y, y1 = isfinite(r.y) ? r.y : y0;
                    if (l < 0.1f || !isfinite(y0 + y1)) continue;
                    for (int side = -1; side <= 1; side += 2) {   // its tyres' two tracks
                        float ox = -dz / l * side * 1.2f, oz = dx / l * side * 1.2f;
                        if (screen(p.x + ox, y0 + 0.15f, p.z + oz, a) && screen(r.x + ox, y1 + 0.15f, r.z + oz, b)) dl->AddLine(a, b, c, 2);
                    }
                    if (q % 4 == 0 && screen(p.x + dx * 0.3f, (y0 + y1) / 2 + 0.15f, p.z + dz * 0.3f, a) && screen(p.x + dx * 0.7f, (y0 + y1) / 2 + 0.15f, p.z + dz * 0.7f, b))
                        arrow(dl, a, b, 0.5f, c, false);
                }
            }
        }
    for (int i = 0; i < nn; i++) {
        const Node &n = nodes[i];
        float w = stake(dl, n.x, n.y, n.z, nets[n.net].col, false, 1, &b);
        if (w && g_on && n.net == g_net) {
            char t[8];
            snprintf(t, sizeof t, "%d", ordinal(i));
            dl->AddText(ImVec2(b.x + w + 3, b.y - 14), IM_COL32(255, 255, 255, 220), t);
        }
    }
    for (int i = 0; i < nj; i++)
        for (int s = 0; s < 2; s++) {
            Stick &st = jobs[i].st[s];
            if (!st.set) continue;
            if (g_on) ghost(dl, st.x, st.y, st.z, stick_yaw(st, jobs[i].st[!s]), jobs[i].col, 0.55f);
            if (!stake(dl, st.x, st.y, st.z, jobs[i].col, true, 1, &b)) continue;
            char t[64];
            snprintf(t, sizeof t, "%s %s%s", jobs[i].name, s ? tr("UNLOAD", "ABLADEN") : tr("LOAD", "LADEN"),
                     st.back ? tr(" (backing up)", " (rückwärts)") : "");
            dl->AddText(ImVec2(b.x + 8, b.y - 8), col(jobs[i].col, 1), t);
            float f;
            char bt[64];
            if (job_bar(i, &f, bt, sizeof bt) == s) {   // under it, how full (loading) or how far tipped
                ImVec2 p(b.x + 8, b.y + 10), q(p.x + 140, p.y + 8);
                dl->AddRectFilled(p, q, IM_COL32(0, 0, 0, 150), 3);
                if (f > 0) dl->AddRectFilled(p, ImVec2(p.x + 140 * f, q.y), col(jobs[i].col, 1), 3);
                dl->AddRect(p, q, IM_COL32(255, 255, 255, 160), 3);
                dl->AddText(ImVec2(q.x + 6, p.y - 4), IM_COL32(255, 255, 255, 230), bt);
            }
        }
    for (int i = 0; i < nj; i++) {   // a load job's area: the line round its grade sticks at the level it digs down to
        const Job &j = jobs[i];      // (in the ground: drawn through it), a thin one from the ground down to it at each
        if (j.type != LOAD || j.na < 3) continue;
        for (int n = 0; n < j.na; n++) {
            const float *p = j.area[n], *q = j.area[(n + 1) % j.na];
            float yp = level_at(j, p[0], p[2]), yq = level_at(j, q[0], q[2]);
            if (screen(p[0], yp, p[2], a) && screen(q[0], yq, q[2], b)) dl->AddLine(a, b, col(j.col, 0.9f), 3);
            if (screen(p[0], p[3], p[2], a) && screen(p[0], yp, p[2], b)) dl->AddLine(a, b, col(j.col, 0.6f), 1.5f);
        }
        if (g_on && screen(j.area[0][0], j.area[0][3] + 1.5f, j.area[0][2], b))
            dl->AddText(ImVec2(b.x + 6, b.y - 14), col(j.col, 1), j.name);
    }
    for (int i = 0; g_on && i < nj; i++) {   // a grade job: its road's edges or its plane's rim, at the height wanted
        static Surf s;
        if (jobs[i].type != GRADE || !surf(g_ga[jobs[i].garea & 7], jobs[i].lanes, s)) continue;
        ImU32 c = col(jobs[i].col, 0.9f);
        for (int k = 0; s.road && k + 1 < s.n; k++) {
            float dx = s.x[k + 1] - s.x[k], dz = s.z[k + 1] - s.z[k], l = hypotf(dx, dz);
            for (int side = -1; l > 1e-3f && side <= 1; side += 2) {
                float ox = dz / l * s.hw * side, oz = -dx / l * s.hw * side;
                if (screen(s.x[k] + ox, s.y[k] + 0.1f, s.z[k] + oz, a) && screen(s.x[k + 1] + ox, s.y[k + 1] + 0.1f, s.z[k + 1] + oz, b))
                    dl->AddLine(a, b, c, 3);
            }
        }
        for (int k = 0; !s.road && k < s.nh; k++) {
            int q = (k + 1) % s.nh;
            if (screen(s.hx[k], s.a + s.b * s.hx[k] + s.c * s.hz[k] + 0.1f, s.hz[k], a) &&
                screen(s.hx[q], s.a + s.b * s.hx[q] + s.c * s.hz[q] + 0.1f, s.hz[q], b))
                dl->AddLine(a, b, c, 3);
        }
    }
    if (!g_on) return;
    if (g_sel >= 0 && g_sel < nn) ring(dl, nodes[g_sel].x, nodes[g_sel].y, nodes[g_sel].z, 8, IM_COL32(255, 255, 255, 230), 3);
    if (hk == 1 && !g_place) ring(dl, nodes[hi].x, nodes[hi].y, nodes[hi].z, 4, IM_COL32(255, 255, 255, 150), 2);
    if (hk == 3 && !g_place) {
        const Stick &st = jobs[hi / 2].st[hi % 2];
        ring(dl, st.x, st.y, st.z, 4, IM_COL32(255, 255, 255, 150), 2);
    }
    if (g_f_down && g_f_kind && !g_f_done) {   // F held: how long until it removes
        ImVec2 d = ImGui::GetIO().DisplaySize, c(d.x / 2, d.y / 2);
        float f = clampf((float)(ImGui::GetTime() - g_f_since) / HOLD, 0, 1);
        dl->PathArcTo(c, 14, (float)-M_PI / 2, (float)(-M_PI / 2 + f * 2 * M_PI), 32);
        dl->PathStroke(IM_COL32(255, 80, 60, 230), 4.0f);
    }
    if (!have_at || ((hk == 1 || hk == 3) && !g_place)) return;
    // the stick a click sets, half seen, and the stretch it joins with
    bool job = g_place && g_job >= 0 && g_job < nj;
    const float *c = job ? jobs[g_job].col : g_net < nnet ? nets[g_net].col : PALETTE[nnet % 8];
    bool moving = !job && ImGui::GetIO().KeyShift && g_sel >= 0;
    if (job) ghost(dl, at[0], at[1], at[2], place_yaw(), c, 0.5f);
    stake(dl, at[0], at[1], at[2], c, job, 0.5f, 0);
    if (!job && !moving && g_sel >= 0 && screen(nodes[g_sel].x, nodes[g_sel].y + 0.3f, nodes[g_sel].z, a) &&
        screen(at[0], at[1] + 0.3f, at[2], b))
        dl->AddLine(a, b, col(c, 0.5f), 3);
}

// Above the belt, as the game's box of the grade sticks' group: the network sticks go into, or the job stick next.
static void group_box(void) {
    MlBelt b;
    if (!ml_belt(&b)) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float u = b.u, fs = u * 0.27f;
    char name[80], count[48];
    const float *c;
    if (g_place && g_job >= 0 && g_job < nj) {
        snprintf(name, sizeof name, "%s", jobs[g_job].name);
        snprintf(count, sizeof count, "%s", g_place == 1 ? tr("load stick", "Ladepflock") : tr("unload stick", "Abladepflock"));
        c = jobs[g_job].col;
    } else if (g_net < nnet) {
        int n = 0;
        for (int i = 0; i < nn; i++) n += nodes[i].net == g_net;
        snprintf(name, sizeof name, "%s", nets[g_net].name);
        if (n) snprintf(count, sizeof count, "%d %s", n, tr(n == 1 ? "stick" : "sticks", n == 1 ? "Pflock" : "Pflöcke"));
        else snprintf(count, sizeof count, "%s", ml_tr("no sticks"));
        c = nets[g_net].col;
    } else {
        snprintf(name, sizeof name, "%s", tr("New network", "Neues Netz"));
        snprintf(count, sizeof count, "%s", ml_tr("no sticks"));
        c = PALETTE[nnet % 8];
    }
    float nw = font->CalcTextSizeA(fs, FLT_MAX, 0, name).x, cw = font->CalcTextSizeA(fs, FLT_MAX, 0, count).x;
    float pill = nw + u * 0.4f, w = u * 0.3f + pill + u * 0.25f + cw + u * 0.3f, h = u * 0.75f;
    float cx = (b.x0 + b.x1) / 2, y1 = b.y0 - u * 0.38f;
    ImVec2 lo(cx - w / 2, y1 - h), hi(cx + w / 2, y1);
    dl->AddRectFilled(lo, hi, b.color, u * 0.15f);
    float cy = (lo.y + hi.y) / 2, px = lo.x + u * 0.3f;
    bool light = c[0] * 0.3f + c[1] * 0.59f + c[2] * 0.11f > 0.6f;
    dl->AddRectFilled(ImVec2(px, cy - u * 0.2f), ImVec2(px + pill, cy + u * 0.2f), col(c, 1), u * 0.2f);
    dl->AddText(font, fs, ImVec2(px + u * 0.2f, cy - fs / 2), light ? IM_COL32(17, 17, 17, 255) : IM_COL32_WHITE, name);
    dl->AddText(font, fs, ImVec2(px + pill + u * 0.25f, cy - fs / 2), IM_COL32(255, 255, 255, 0xe6), count);
}

static void hints(int hk, int hi) {
    const char *lmb = ml_tr("LMB");
    if (g_place) ml_hint(g_place == 1 ? tr("Place the load stick", "Ladepflock setzen") : tr("Place the unload stick", "Abladepflock setzen"), lmb);
    if (g_place) ml_hint(tr("It drives in the way you look", "Fährt in Blickrichtung hinein"), tr("Camera", "Kamera"));
    else if (hk == 3) ml_hint(tr("Show its job", "Auftrag zeigen"), lmb);
    else if (hk == 1 && g_sel == hi) ml_hint(tr("Deselect", "Abwählen"), lmb);
    else if (hk == 1) ml_hint(g_sel >= 0 ? tr("Join", "Verbinden") : tr("Select", "Auswählen"), lmb);
    else ml_hint(ml_tr("Place a stick"), lmb);
    if (g_sel >= 0 && !g_place) ml_hint(tr("Move the selected stick", "Gewählten Pflock versetzen"), "Shift");
    if (hk == 2) ml_hint(tr("Remove the stretch (hold)", "Strecke entfernen (halten)"), "F");
    else ml_hint(ml_tr("Remove a stick (hold)"), "F");
    if (hk == 1 || hk == 3) ml_hint(tr("Settings", "Einstellungen"), "F");
    else if (g_sel >= 0) ml_hint(tr("Select none", "Nichts auswählen"), "F");
    ml_hint(tr("Next network", "Nächstes Netz"), "Tab");
    ml_hint(tr("Use the window", "Fenster bedienen"), "Alt");
    ml_hint(ml_tr("No tool"), "1");
}

// ---- the window: the lists, or one network or job ----

static bool delete_button(const char *what) {   // with its question; true once asked and answered yes
    bool yes = false;
    if (ImGui::Button(tr("Delete", "Löschen"))) ImGui::OpenPopup("delete");
    if (ImGui::BeginPopup("delete")) {
        ImGui::Text("%s %s?", tr("Delete", "Löschen:"), what);
        if (ImGui::Button(tr("Delete", "Löschen"))) yes = true, ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button(tr("Keep", "Behalten"))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return yes;
}

static void lists(void) {
    ImGui::SeparatorText(tr("Road networks", "Straßennetze"));
    for (int k = 0; k < nnet; k++) {
        ImGui::PushID(k);
        ImGui::ColorButton("##c", ImVec4(nets[k].col[0], nets[k].col[1], nets[k].col[2], 1), ImGuiColorEditFlags_NoTooltip);
        ImGui::SameLine();
        int n = 0;
        for (int i = 0; i < nn; i++) n += nodes[i].net == k;
        char label[96];
        snprintf(label, sizeof label, "%s  (%d)%s", nets[k].name, n, k == g_net ? tr("  - sticks go here", "  - Pflöcke kommen hierhin") : "");
        if (ImGui::Selectable(label, k == g_net)) g_view = 1, g_net = k, g_sel = -1, g_place = 0;
        ImGui::PopID();
    }
    if (ImGui::Button(tr("+ Network", "+ Netz"))) {
        int k = add_net();
        if (k >= 0) g_net = k, g_view = 1, g_sel = -1, save();
    }
    ImGui::SeparatorText(tr("Jobs", "Aufträge"));
    for (int k = 0; k < nj; k++) {
        Job &j = jobs[k];
        ImGui::PushID(1000 + k);
        ImGui::ColorButton("##c", ImVec4(j.col[0], j.col[1], j.col[2], 1), ImGuiColorEditFlags_NoTooltip);
        ImGui::SameLine();
        const char *st = j.paused == STOPPED ? tr("stopped", "gestoppt") : j.paused ? tr("paused", "pausiert") : tr("no machine", "keine Maschine");
        for (int i = 0; i < nd; i++)
            if (drives[i].job == k && !j.paused) st = drives[i].status;
        char label[160];
        snprintf(label, sizeof label, "%s:  %s", j.name, st);
        if (ImGui::Selectable(label, false, 0, ImVec2(300, 0))) g_view = 2, g_job = k, g_place = 0;
        ImGui::SameLine();
        if (ImGui::SmallButton(j.paused == RUNNING ? tr("Pause", "Pause") : j.paused == PAUSED ? tr("Go on", "Weiter") : tr("Start", "Start")))
            j.paused = j.paused == RUNNING ? PAUSED : RUNNING, save();
        float f;
        char bt[64];
        if (job_bar(k, &f, bt, sizeof bt) >= 0) {
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(j.col[0], j.col[1], j.col[2], 1));
            ImGui::ProgressBar(f, ImVec2(300, 0), bt);
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    if (ImGui::Button(tr("+ Haul material", "+ Material fahren"))) {
        int k = add_job(HAUL);
        if (k >= 0) g_job = k, g_view = 2, g_place = 0, save();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("+ Load material", "+ Material laden"))) {
        int k = add_job(LOAD);
        if (k >= 0) g_job = k, g_view = 2, g_place = 0, save();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("+ Grade", "+ Planieren"))) {
        int k = add_job(GRADE);
        if (k >= 0) g_job = k, g_view = 2, g_place = 0, save();
    }
    ImGui::Separator();
    bool show = g_show;
    if (ImGui::Checkbox(tr("Sticks shown with the tool put away", "Pflöcke auch ohne Werkzeug zeigen"), &show)) g_show = show;
}

// The side a machine turns round to, to back up from here: either, left, right.
static void turn_side(int &t) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("Turns round", "Wenden"));
    const char *n[] = {tr("either side", "egal"), tr("left", "links"), tr("right", "rechts")};
    for (int k = 0; k < 3; k++) {
        ImGui::SameLine();
        ImGui::PushID(k);
        if (ImGui::RadioButton(n[k], t == k)) t = k, save();
        ImGui::PopID();
    }
}

static void net_view(void) {
    Net &n = nets[g_net];
    if (ImGui::Button(tr("< Back", "< Zurück"))) g_view = 0;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200);
    ImGui::InputText("##name", n.name, sizeof n.name);
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    ImGui::SameLine();
    if (ImGui::ColorEdit3("##col", n.col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) save();
    ImGui::SameLine();
    if (delete_button(n.name)) {
        del_net(g_net);
        g_net = 0, g_sel = -1, g_view = 0;
        save();
        return;
    }
    ImGui::SeparatorText(tr("Driving directions", "Fahrtrichtungen"));
    if (g_sel < 0 || g_sel >= nn || nodes[g_sel].net != g_net) {
        // ponytail: lines broken by hand; Dear ImGui's wrap breaks words at umlauts in the game's font
        ImGui::TextDisabled("%s", tr("Aim at a stick and press F: here each stretch to\n"
                                     "its neighbours is set to forward only, backing up\n"
                                     "only, either, or not driven, each way.",
                                     "Auf einen Pflock zielen und F dr\xc3\xbc" "cken: hier wird jede\n"
                                     "Strecke zu seinen Nachbarn eingestellt, je Richtung:\n"
                                     "nur vorw\xc3\xa4rts, nur r\xc3\xbc" "ckw\xc3\xa4rts, beides oder gesperrt."));
    } else {
        const char *gears[] = {tr("not driven", "gesperrt"), tr("forward only", "nur vorwärts"),
                               tr("backing up only", "nur rückwärts"), tr("either", "beides")};
        int me = ordinal(g_sel), rows = 0;
        for (int i = 0; i < nl; i++) {
            Link &l = links[i];
            if (l.a != g_sel && l.b != g_sel) continue;
            int d = l.a == g_sel ? 0 : 1, other = ordinal(d ? l.a : l.b);   // g[d]: from the selected stick
            for (int w = 0; w < 2; w++) {
                int gi = w ? !d : d;
                ImGui::PushID(i * 2 + w);
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%d  ->  %d", w ? other : me, w ? me : other);
                ImGui::SameLine(110);
                int v = l.g[gi];
                ImGui::SetNextItemWidth(150);
                if (ImGui::Combo("##g", &v, gears, 4)) l.g[gi] = (unsigned char)v, save();
                ImGui::PopID();
            }
            rows++;
        }
        if (!rows) ImGui::TextDisabled("%s %d %s", tr("Stick", "Pflock"), me, tr("has no stretches yet", "hat noch keine Strecken"));
        // where the gear can change here (a stretch on backed up only): the side it turns round to
        bool change = false;
        for (int i = 0; i < nl; i++)
            if ((links[i].a == g_sel || links[i].b == g_sel) && (links[i].g[0] == 2 || links[i].g[1] == 2)) change = true;
        if (change) turn_side(nodes[g_sel].turn);
    }
    ImGui::Separator();
    ImGui::TextDisabled("%s", tr("Left click: a stick, joined to the selected one;\n"
                                 "on a stick: select it, or join it.\n"
                                 "Shift and click: the selected stick moves there.\n"
                                 "F on a stick: its settings. F held: remove it.\n"
                                 "Tab: the next network.",
                                 "Linksklick: ein Pflock, verbunden mit dem gew\xc3\xa4hlten;\n"
                                 "auf einem Pflock: ihn w\xc3\xa4hlen oder verbinden.\n"
                                 "Shift und Klick: der gew\xc3\xa4hlte Pflock kommt dorthin.\n"
                                 "F auf einem Pflock: seine Einstellungen. F halten: entfernen.\n"
                                 "Tab: n\xc3\xa4" "chstes Netz."));
}

static void haul_load(Job &j);
static void machines(Job &j);
static void load_view(Job &j);
static void grade_view(Job &j);

static void job_view(void) {
    Job &j = jobs[g_job];
    if (ImGui::Button(tr("< Back", "< Zurück"))) g_view = 0, g_place = 0;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160);
    ImGui::InputText("##name", j.name, sizeof j.name);
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    ImGui::SameLine();
    if (ImGui::ColorEdit3("##col", j.col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) save();
    ImGui::SameLine();
    if (ImGui::Button(j.paused == RUNNING ? tr("Pause", "Pause") : j.paused == PAUSED ? tr("Go on", "Weiter") : tr("Start", "Start")))
        j.paused = j.paused == RUNNING ? PAUSED : RUNNING, save();
    if (j.paused != STOPPED) {
        ImGui::SameLine();
        if (ImGui::Button(tr("Stop", "Stopp"))) j.paused = STOPPED, save();
    }
    ImGui::SameLine();
    if (delete_button(j.name)) {
        del_job(g_job);
        g_job = -1, g_view = 0, g_place = 0;
        save();
        return;
    }
    if (j.type == LOAD) load_view(j);
    if (j.type == GRADE) grade_view(j);
    for (int s = 0; s < 2 && j.type == HAUL; s++) {
        Stick &st = j.st[s];
        ImGui::PushID(s);
        ImGui::SeparatorText(s ? tr("Unload stick", "Abladepflock") : tr("Load stick", "Ladepflock"));
        bool placing = g_place == s + 1;
        if (ImGui::Button(placing ? tr("Aim, left click...", "Zielen, Linksklick...") : st.set ? tr("Move", "Versetzen") : tr("Place", "Setzen")))
            g_place = placing ? 0 : s + 1;
        if (placing && !g_foot) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("(on foot)", "(zu Fuß)"));
        }
        ImGui::SameLine();
        if (ImGui::RadioButton(tr("forward", "vorwärts"), !st.back)) st.back = 0, save();
        ImGui::SameLine();
        if (ImGui::RadioButton(tr("backing up", "rückwärts"), st.back)) st.back = 1, save();
        if (st.back) turn_side(st.turn);
        if (st.set) {   // which way the machine stands on it
            float deg = stick_yaw(st, j.st[!s]) * 180 / (float)M_PI;
            if (deg < 0) deg += 360;
            ImGui::SetNextItemWidth(160);
            if (ImGui::SliderFloat("##yaw", &deg, 0, 360, tr("faces %.0f°", "Richtung %.0f°"))) st.yaw = wrap(deg * (float)M_PI / 180), save();
            ImGui::SameLine();
            if (ImGui::Button("180°")) st.yaw = wrap(stick_yaw(st, j.st[!s]) + (float)M_PI), save();
            ImGui::SameLine();
            if (isfinite(st.yaw) && ImGui::Button(tr("From the network", "Vom Netz"))) st.yaw = NAN, save();
        }
        if (g_seat_ok) {   // in a machine: the stick where it stands, as it stands
            if (ImGui::Button(tr("Here, as I stand", "Hier, wie ich stehe")))
                st.x = g_seat[0], st.y = g_seat[1], st.z = g_seat[2], st.yaw = g_seat[3], st.set = 1, g_place = 0, save();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The machine you sit in: the job's machine will stand just so here.",
                                                                  "Die Maschine, in der du sitzt: die des Auftrags steht dann genau so hier."));
        }
        if (st.set) {
            int b = nearest_node(st.x, st.z, ENTRY_MAX);
            if (b >= 0) ImGui::TextDisabled("%s %d, %s %.0f m", tr("joins at stick", "an Pflock"), ordinal(b), nets[nodes[b].net].name,
                                            dxz(st.x, st.z, nodes[b].x, nodes[b].z));
            else ImGui::TextDisabled("%s", tr("no network within 80 m: driven straight", "kein Netz in 80 m: fährt gerade"));
        }
        ImGui::PopID();
    }
    if (j.type == HAUL) haul_load(j);
    machines(j);
}

static void haul_load(Job &j) {
    ImGui::SeparatorText(tr("Load", "Ladung"));
    if (j.st[0].set && j.st[1].set && (!g_nprev[g_job][0] || !g_nprev[g_job][1]))
        ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", s_auto ? tr("No drivable way between the two sticks (too steep or rough): set a network.",
                       "Kein befahrbarer Weg zwischen den zwei Pflöcken (zu steil oder uneben): Netz setzen.")
                : tr("The networks do not join the two sticks.", "Die Netze verbinden die zwei Pflöcke nicht."));
    ImGui::SetNextItemWidth(200);
    ImGui::SliderFloat("##fill", &j.fill_t, 0, 60, j.fill_t > 0 ? "%.0f t" : tr("until Drive on", "bis Weiterfahren"));
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    // ponytail: tonnes only; the game's bed has no capacity figure (its load lies at repose over the bed's shape)
}

// The machines a job may take: a haul job haulers (machines with a bed), a load job excavators and wheel loaders, a
// grade job dozers; those it has are shown whatever they are.
static void machines(Job &j) {
    ImGui::SeparatorText(tr("Machines", "Maschinen"));
    // three columns, else a big site's list runs off the screen; the machine you sit in marked
    if (ImGui::BeginTable("##mach", 3, ImGuiTableFlags_SizingStretchSame)) {
        for (int i = 0; i < g_nmach; i++) {
            const Mach &mc = g_mach[i];
            if (!mc.m || !strncmp(mc.kind, "walker", 6)) continue;
            int mine = -1, other = -1;
            for (int k = 0; k < nd; k++)
                if (drives[k].m == mc.m) (drives[k].job == g_job ? mine : other) = k;
            bool fits = j.type == HAUL ? mc.type == M_HAULER : j.type == GRADE ? mc.type == M_DOZER : mc.type == M_EXCAVATOR || mc.type == M_LOADER;
            if (!fits && mine < 0) continue;
            bool me = mc.m == g_cur;
            char label[96];
            snprintf(label, sizeof label, "%s %d%s", mc.kind[0] ? mc.kind : "machine", i, me ? tr(" (you)", " (du)") : "");
            if (other >= 0) snprintf(label + strlen(label), sizeof label - strlen(label), " (%s)", jobs[drives[other].job].name);
            bool on = mine >= 0;
            ImGui::TableNextColumn();
            if (me) ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, IM_COL32(230, 180, 30, 90));
            ImGui::PushID((int)i);
            if (me) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.85f, 0.3f, 1));
            if (ImGui::Checkbox(label, &on)) {
                if (!on) del_drive(mine);
                else if (other >= 0) {
                    drives[other].job = g_job, drives[other].phase = SPAWN, drives[other].np = 0;
                    memset(&drives[other].dg, 0, sizeof drives[other].dg);
                    memset(&drives[other].gr, 0, sizeof drives[other].gr);
                }
                else if (nd < MAX_DRIVES) {
                    memset(&drives[nd], 0, sizeof drives[nd]);
                    drives[nd].m = mc.m, drives[nd].idx = i, drives[nd].job = g_job;
                    snprintf(drives[nd].kind, sizeof drives[nd].kind, "%s", mc.kind);
                    nd++;
                }
                save();
            }
            if (me) ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    for (int k = 0; k < nd; k++) {   // what this job's machines do
        if (drives[k].job != g_job) continue;
        ImGui::PushID(5000 + k);
        ImGui::TextDisabled("%s %d:  %s", drives[k].kind[0] ? drives[k].kind : "machine", drives[k].idx, drives[k].status);
        if (drives[k].phase == LOADING && !j.paused) {
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Drive on", "Weiterfahren"))) drives[k].go = 1;
        }
        ImGui::PopID();
    }
}

// A load job's own settings: the haul job it loads, its area, how deep.
static void load_view(Job &j) {
    ImGui::SeparatorText(tr("Loads the haulers of", "Belädt die Muldenkipper von"));
    ImGui::SetNextItemWidth(200);
    if (ImGui::BeginCombo("##target", j.target >= 0 && j.target < nj ? jobs[j.target].name : tr("pick a haul job", "Fahrauftrag wählen"))) {
        for (int k = 0; k < nj; k++)
            if (jobs[k].type == HAUL && ImGui::Selectable(jobs[k].name, k == j.target)) j.target = k, save();
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("as they stand at its load stick", "wenn sie an dessen Ladepflock stehen"));
    ImGui::SeparatorText(tr("Area to dig: the game's grade sticks", "Aushubfläche: Vermessungspflöcke des Spiels"));
    for (int g = 0; g < 8; g++) {   // the groups as the game colours them (Tab in its grade sticks tool)
        char id[16];
        snprintf(id, sizeof id, "##grp%d", g);
        if (g) ImGui::SameLine();
        const float *c = g_ga[g].col;
        if (ImGui::ColorButton(id, ImVec4(c[0], c[1], c[2], 1), ImGuiColorEditFlags_NoTooltip, ImVec2(22, 22))) j.garea = g, save();
        if (g == j.garea) ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32_WHITE, 0.0f, 0, 3.0f);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s %d: %d %s", tr("colour", "Farbe"), j.garea + 1, j.na, tr("sticks", "Pflöcke"));
    if (j.na < 3) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", tr("3 sticks or more close in an area.", "Erst ab 3 Pflöcken ist es eine Fläche."));
    else if (g_ga[j.garea & 7].road) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", tr("These sticks are a road: make them a plane.", "Diese Pflöcke sind eine Straße: auf Planum stellen."));
    else {
        float lo = 1e9f, hi = -1e9f;
        for (int n = 0; n < j.na; n++) lo = fminf(lo, j.area[n][1]), hi = fmaxf(hi, j.area[n][1]);
        ImGui::TextDisabled("%s %.2f .. %.2f m", tr("down to the plane through their marks:", "bis zur Ebene durch ihre Marken:"), lo, hi);
    }
    ImGui::TextDisabled("%s", tr("Plant the sticks with the game's grade sticks tool and set\n"
                                 "each one's mark there; they join in the order planted.\n"
                                 "The excavator digs from where it stands: park it by the area,\n"
                                 "the haul job's load stick within 8 m of it. A wheel loader drives:\n"
                                 "it takes what stands above the marks (a heap) to the hauler.",
                                 "Pfl\xc3\xb6" "cke mit dem Vermessungswerkzeug des Spiels setzen und dort\n"
                                 "je Pflock die Marke einstellen; sie verbinden sich in der Reihenfolge des Setzens.\n"
                                 "Der Bagger gr\xc3\xa4" "bt von seinem Standplatz aus: neben der Fl\xc3\xa4" "che abstellen,\n"
                                 "der Ladepflock des Fahrauftrags h\xc3\xb6" "chstens 8 m entfernt. Ein Radlader f\xc3\xa4" "hrt selbst:\n"
                                 "er bringt, was \xc3\xbc" "ber den Marken steht (einen Haufen), zum Kipper."));
}

// A grade job's own settings: which colour of the game's grade sticks it follows (only those placed), how deep a
// pass cuts, a road's lanes.
static void grade_view(Job &j) {
    ImGui::SeparatorText(tr("Grade sticks", "Planierpflöcke"));
    char lab[96];
    auto name = [&](int a) {
        snprintf(lab, sizeof lab, "%s %d: %s, %d %s", tr("Colour", "Farbe"), a + 1, g_ga[a].road ? tr("road", "Straße") : tr("plane", "Planum"),
                 g_ga[a].n, tr("sticks", "Pflöcke"));
        return lab;
    };
    const GArea &cur = g_ga[j.garea & 7];
    bool any = false;
    for (int a = 0; a < 8; a++) any |= g_ga[a].n > 0;
    ImGui::ColorButton("##gc", ImVec4(cur.col[0], cur.col[1], cur.col[2], 1), ImGuiColorEditFlags_NoTooltip);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(260);
    if (ImGui::BeginCombo("##garea", name(j.garea & 7))) {
        for (int a = 0; a < 8; a++) {
            if (!g_ga[a].n) continue;   // only the colours with sticks placed
            ImGui::PushID(a);
            ImGui::ColorButton("##c", ImVec4(g_ga[a].col[0], g_ga[a].col[1], g_ga[a].col[2], 1), ImGuiColorEditFlags_NoTooltip);
            ImGui::SameLine();
            if (ImGui::Selectable(name(a), a == j.garea)) j.garea = a, save();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (!any) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", tr("No grade sticks yet: place the game's own (belt slot 5).",
                                                                      "Noch keine Planierpflöcke: die des Spiels setzen (Gürtel, Platz 5)."));
    float cm = j.depth * 100;
    ImGui::SetNextItemWidth(200);
    if (ImGui::SliderFloat("##cm", &cm, 2, 50, tr("%.0f cm a pass", "%.0f cm je Durchgang"))) j.depth = cm / 100;
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    if (cur.road) {
        ImGui::SetNextItemWidth(200);
        ImGui::SliderInt("##lanes", &j.lanes, 1, 8, tr("%d lanes", "%d Spuren"));
        if (ImGui::IsItemDeactivatedAfterEdit()) save();
        ImGui::SameLine();
        ImGui::TextDisabled("%.1f m", j.lanes * LANE_W);
    }
    ImGui::TextDisabled("%s", tr("Road: through its sticks in the order placed, level\n"
                                 "across. Plane: the best plane through its sticks,\n"
                                 "inside them. Spoil goes to low spots, else to piles\n"
                                 "beside it; the piles fill what is left low.",
                                 "Stra\xc3\x9f" "e: durch ihre Pfl\xc3\xb6" "cke in Setzreihenfolge, quer\n"
                                 "waagrecht. Planum: die beste Ebene durch ihre Pfl\xc3\xb6" "cke,\n"
                                 "innerhalb davon. Aushub geht in Senken, sonst auf\n"
                                 "Haufen daneben; die f\xc3\xbc" "llen, was zu tief bleibt."));
}

// The window's first level, the Mac Mod Loader's: the autopilot one level down, and the other code mods' switches.
// Destruction mode (examples/superhammer) and the shovel's ground view (examples/shovel) are mods of their own: each
// switch is an int the mod exports, shown while that mod is loaded and not switched off (its "live" int).
static int *mod_switch(const char *mod, const char *on_name, const char *live_name) {
    char p[1200];
    snprintf(p, sizeof p, "%s/../%s/%s.dylib", g_dir, mod, mod);
    void *h = dlopen(p, RTLD_NOLOAD | RTLD_LAZY);
    int *on = h ? (int *)dlsym(h, on_name) : 0, *live = h ? (int *)dlsym(h, live_name) : 0;
    return on && live && *live ? on : 0;
}
static void hub(void) {
    if (ImGui::Selectable("Autopilot  >", false, 0, ImVec2(300, 0))) g_hub = 0;
    if (int *on = mod_switch("superhammer", "superhammer_on", "superhammer_live")) {
        bool b = *on;
        if (ImGui::Checkbox("Destruction Mode", &b)) *on = b;
        ImGui::TextDisabled("%s", tr("Breakers, dozers and rollers turn any rock they touch into gravel.",
                                     "Hydraulikhammer, Planierraupen und Walzen machen jeden ber\xc3\xbc" "hrten Stein zu Schotter."));
    }
    if (int *on = mod_switch("shovel", "shovel_hide_ground", "shovel_ground_live")) {
        bool b = *on;
        if (ImGui::Checkbox(tr("Hide the ground", "Erde ausblenden"), &b)) *on = b;
        ImGui::TextDisabled("%s", tr("The ground is not drawn: shows rocks and all else in it.",
                                     "Der Boden wird nicht gezeichnet: zeigt Steine und alles andere darin."));
    }
    ImGui::Separator();
    if (ImGui::Button(tr("Remove felled trees", "Gef\xc3\xa4" "llte B\xc3\xa4" "ume entfernen"))) g_clear_wood = 1;
    if (g_wood_cleared == -2) ImGui::TextDisabled("%s", tr("Not with this game version, or as a guest.", "Nicht mit dieser Spielversion oder als Gast."));
    else if (g_wood_cleared >= 0) ImGui::TextDisabled(tr("%d removed.", "%d entfernt."), g_wood_cleared);
}

static void window(void) {
    ImGui::SetNextWindowPos(ImVec2(16, 70), ImGuiCond_FirstUseEver);
    // the game's style has see-through frames: check boxes, radio buttons, sliders and lists need their own
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.32f, 0.32f, 0.32f, 0.9f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.42f, 0.42f, 0.42f, 0.9f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.5f, 0.5f, 0.5f, 0.9f));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, ImVec4(1, 1, 1, 1));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.85f, 0.85f, 0.85f, 1));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(1, 1, 1, 1));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.12f, 0.12f, 0.12f, 0.97f));
    ImGui::Begin(g_hub ? "Mac Mod Loader###autopilot" : "Autopilot###autopilot", 0,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize);
    if (!g_hub && g_view == 0 && ImGui::Button("< Mac Mod Loader")) g_hub = 1;
    if (g_hub) hub();
    else if (!g_site_name[0]) ImGui::TextDisabled("%s", tr("Waiting for the game to name the site...", "Warte auf den Namen der Baustelle..."));
    else if (g_view == 1 && g_net < nnet) net_view();
    else if (g_view == 2 && g_job >= 0 && g_job < nj) job_view();
    else g_view = 0, lists();
    ImGui::Separator();
    ImGui::TextDisabled("%s", g_free ? tr("Alt: back to looking around.", "Alt: zurück zum Umschauen.")
                                     : tr("Alt: use the window.", "Alt: Fenster bedienen."));
    ImGui::End();
    ImGui::PopStyleColor(7);
}

// A line at the top of the screen for each job's machine full at the load stick (counting down to leaving) or held up.
static void banner(void) {
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    float y = 90;
    for (int i = 0; i < nd; i++) {
        const Drive &d = drives[i];
        if (jobs[d.job].paused) continue;
        char t[160];
        if (d.phase == LOADING && d.leave)
            snprintf(t, sizeof t, tr("%s: full (%.1f t), leaves in %d s", "%s: voll (%.1f t), fährt in %d s ab"),
                     jobs[d.job].name, d.load, (d.leave + 59) / 60);
        else if ((d.phase == TO_LOAD || d.phase == TO_UNLOAD) && d.blocked == 1)
            snprintf(t, sizeof t, tr("%s: the machine is blocked", "%s: Fahrzeug wird blockiert"), jobs[d.job].name);
        else if ((d.phase == TO_LOAD || d.phase == TO_UNLOAD) && d.blocked == 2)
            snprintf(t, sizeof t, tr("%s: the machine cannot get up the slope", "%s: Fahrzeug kommt den Hang nicht hoch"),
                     jobs[d.job].name);
        else continue;
        ImVec2 ts = ImGui::CalcTextSize(t), c(ImGui::GetIO().DisplaySize.x / 2, y);
        dl->AddRectFilled(ImVec2(c.x - ts.x / 2 - 14, y - 8), ImVec2(c.x + ts.x / 2 + 14, y + ts.y + 8), IM_COL32(0, 0, 0, 170), 6);
        dl->AddRect(ImVec2(c.x - ts.x / 2 - 14, y - 8), ImVec2(c.x + ts.x / 2 + 14, y + ts.y + 8), col(jobs[d.job].col, 1), 6.0f, 0, 2.0f);
        dl->AddText(ImVec2(c.x - ts.x / 2, y), IM_COL32(255, 255, 255, 240), t);
        y += ts.y + 24;
    }
}

static void frame(void) {
    static bool started;
    if (!started) {   // here and not at start: AppKit is not up yet when the mod is started
        started = true;
        CFArrayRef langs = CFLocaleCopyPreferredLanguages();
        char lang[16] = "";
        if (langs && CFArrayGetCount(langs) > 0)
            CFStringGetCString((CFStringRef)CFArrayGetValueAtIndex(langs, 0), lang, sizeof lang, kCFStringEncodingUTF8);
        if (langs) CFRelease(langs);
        g_de = strncmp(lang, "de", 2) == 0;
        watch_events();
        char p[1200];
        snprintf(p, sizeof p, "%s/assets/autopilot.png", g_dir);
        g_icon = ml_icon(p);
    }
    ImGuiIO &io = ImGui::GetIO();
    g_typing = ImGui::IsAnyItemActive();
    // 0 takes the tool up (puts it away again); on foot any other tool's key puts it away. Not while the game's own
    // text field has the keys. In a machine 1 to 9 are its gears: there only 0 counts.
    if (g_ignore_1 > 0) g_ignore_1--;
    static int on = getenv("AP_ON") ? 1 : 0;   // AP_ON=1: the tool in hand from the start (tests/headless: the previews)
    if (on && g_site && nd) g_on = 1;
    if (!g_typing && (g_on || !io.WantTextInput)) {
        if (ImGui::IsKeyPressed(ImGuiKey_0, false)) {
            if (g_on) put_away();
            else {
                g_on = 1, g_hub = 1;
                if (g_foot) ml_tool_away(), g_ignore_1 = 30;
            }
        }
        for (int k = ImGuiKey_1; k <= ImGuiKey_9 && g_on && g_foot; k++)
            if (ImGui::IsKeyPressed((ImGuiKey)k, false) && !(k == ImGuiKey_1 && g_ignore_1)) put_away();
    }
    if (g_foot && g_icon) {
        MlBelt b;
        if (ml_belt(&b)) ml_belt_slot("0", g_icon, g_on);
    }
    float at[3] = {0, 0, 0};
    int hk = 0, hi = -1;
    bool have = g_on && aim(at);
    if (have) aimed(at, &hk, &hi), use(at, hk, hi);
    if (hk == 1 && hi >= nn) hk = 0;   // removed by use()
    if (hk == 2 && hi >= nl) hk = 0;
    if (g_on || g_show) draw(ImGui::GetBackgroundDrawList(), at, have, hk, hi);
    banner();
    if (!g_on) return;
    if (g_foot) hints(hk, hi), group_box();
    if (!g_typing && (ImGui::IsKeyPressed(ImGuiKey_LeftAlt, false) || ImGui::IsKeyPressed(ImGuiKey_RightAlt, false)))
        g_free = !g_free;
    if (g_free) ml_free_mouse();
    window();
}

ML_MOD_SWITCHED(int on) {
    g_off = !on;
    if (!on) put_away();
    for (int i = 0; i < nd; i++) drives[i].replan = 1;
}

ML_MOD_START(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    load_settings();
    ml_log("autopilot: 0 takes up its tool");
    ml_on_site_step(step);
    ml_on_frame(frame);
    if (ml_hook(WAKE + ml_slide(), ML_GAME_VALUE(WAKE_CODE, WAKE_CODE, WAKE_CODE, WAKE_CF5E), (void *)my_wake, (void **)&real_wake))
        ml_log("autopilot: no wake hook (another game build?): buckets and blades will not cut");
}

#else
// ---- self-check: c++ -std=c++17 -DAP_SELFTEST -Iinclude -Ithird_party/imgui examples/autopilot/autopilot.cpp ----
// The planner on a straight road and on the TEST site's network, then a hauler driven along the plans: its body as
// hauler.toml has it (front axle 1.03 m ahead of the joint, the rear bogie 2.58 m behind, 45 degrees at most, turning
// 0.6 rad/s), its speed simply from throttle and brake. Not the game's physics: what it shows is that the plan can be
// driven and that the driving ends on the stick, straight.
#include <assert.h>
static struct {   // the simulated hauler
    double x, z, yaw, art, v;   // its position (the front's middle), the front's yaw, articulation, speed ahead
} S;
static float s_map = 1e9f;   // the map's edge: x and z from 0 to this
static uint8_t s_mach[0x2000], s_site[0x11000], s_steering[0x40], s_cfg[0x900];
static uintptr_t s_list[2];
extern "C" {
uint32_t ml_game_build(void) { return getenv("AP_B358") ? ML_GAME_35805539 : getenv("AP_STAGING3") ? ML_GAME_C490278E : ML_GAME_D2C66119; }
void ml_log(const char *, ...) {}
static struct { double x, z, yaw; } s_other[4];   // other machines, standing (not haulers)
static int s_nother;
static uintptr_t s_mlist[5];
uintptr_t *ml_machines(uintptr_t, size_t *n) {
    if (!s_nother) { *n = 0; return 0; }
    s_mlist[0] = (uintptr_t)s_mach;
    for (int i = 0; i < s_nother; i++) s_mlist[1 + i] = (uintptr_t)&s_other[i];
    *n = 1 + s_nother;
    return s_mlist;
}
static int other(uintptr_t m) { return m >= (uintptr_t)s_other && m < (uintptr_t)(s_other + 4) ? (int)((m - (uintptr_t)s_other) / sizeof s_other[0]) : -1; }
uintptr_t ml_controlled(uintptr_t) { return 0; }
void ml_pose(uintptr_t m, double o[3]) {
    int k = other(m);
    o[0] = k >= 0 ? s_other[k].x : S.x, o[1] = 0, o[2] = k >= 0 ? s_other[k].z : S.z;
}
float ml_yaw(uintptr_t m) { return (float)(other(m) >= 0 ? s_other[other(m)].yaw : S.yaw); }
int ml_is_walker(uintptr_t) { return 0; }
float (*s_hill)(float, float);   // the ground's height, 0 without
float ml_ground(uintptr_t, float x, float z) { return x >= 0 && z >= 0 && x <= s_map && z <= s_map ? s_hill ? s_hill(x, z) : 0 : NAN; }
int ml_place(uintptr_t, uintptr_t, float, float, float) { return 0; }
}

// One tick of the hauler with the input drive() wrote.
static float s_heap[3];   // x, z, radius: a heap the hauler's point cannot get into (0: none)
static void sim(const uint8_t *in, double dt) {
    double ox = S.x, oz = S.z, oyaw = S.yaw;
    float th, steer, brake, hb;
    memcpy(&th, in + IN_THROTTLE, 4), memcpy(&steer, in + IN_STEER, 4), memcpy(&brake, in + IN_BRAKE, 4), memcpy(&hb, in + IN_HANDBRAKE, 4);
    const double A = 1.025, B = 2.575, LOCK = M_PI / 4, RATE = 0.6;
    double want = clampf(steer, -1, 1) * LOCK, da = clampf((float)(want - S.art), (float)(-RATE * dt), (float)(RATE * dt));
    S.v += (4 * th - 0.3 * S.v) * dt;
    double stop = (8 * brake + 8 * hb) * dt;
    S.v = fabs(S.v) <= stop ? 0 : S.v - copysign(stop, S.v);
    double g = -S.art, gd = -da / dt;   // the front's yaw against the rear's: the other sign of the articulation
    // the front axle (0.425 m behind the position) moves along the front; the front turns as the joint lets it
    double fx = S.x - 0.425 * sin(S.yaw), fz = S.z - 0.425 * cos(S.yaw);
    S.yaw += (S.v * sin(g) + B * gd) / (A * cos(g) + B) * dt;
    fx += S.v * sin(S.yaw) * dt, fz += S.v * cos(S.yaw) * dt;
    S.x = fx + 0.425 * sin(S.yaw), S.z = fz + 0.425 * cos(S.yaw), S.art += da;
    float rx, rz, ry;
    ref((uintptr_t)s_mach, &rx, &rz, &ry);
    if (s_heap[2] > 0 && dxz(rx, rz, s_heap[0], s_heap[1]) < s_heap[2]) S.x = ox, S.z = oz, S.yaw = oyaw, S.v = 0;
    *(float *)(s_steering + 0x28) = (float)S.art;
}

static int changes(const Drive &d) {
    int n = 0;
    for (int q = 2; q < d.np; q++) n += d.path[q].rev != d.path[q - 1].rev;
    return n;
}

// Drives job 0's leg from where the hauler stands to stick w; how far off the stick and its yaw it ends, its gear
// changes and its widest miss of the plan.
struct Run { float off, yaw_off, miss, mx, mz; int changes, planned, ok; };
static Run run(int w) {
    static Drive d;
    memset(&d, 0, sizeof d);
    d.m = (uintptr_t)s_mach, d.job = 0;
    leg(d, w ? TO_UNLOAD : TO_LOAD);
    static Way plan_[MAX_PATH];
    int np = d.np;
    memcpy(plan_, d.path, sizeof(Way) * np);
    if (getenv("AP_TRACE"))
        for (int q = 0; q < np; q++) printf("  plan %d %.1f %.1f%s\n", q, plan_[q].x, plan_[q].z, plan_[q].rev ? " R" : "");
    Run r = {0, 0, 0, 0, 0, 0, changes(d), 0};
    int gear = -1;
    for (int t = 0; t < 60 * 300 && (d.phase == TO_LOAD || d.phase == TO_UNLOAD); t++) {
        uint8_t in[IN_SIZE] = {0};
        drive(d, in);
        sim(in, 1.0 / 60);
        if (getenv("AP_TRACE") && t % (getenv("AP_FINE") ? 6 : 30) == 0) {
            float st_;
            memcpy(&st_, in + IN_STEER, 4);
            printf("  t %5.1f  %6.2f %6.2f yaw %5.2f art %5.2f v %5.2f steer %5.2f  pt %d/%d (%.1f %.1f%s) err %.2f from %.1f %.1f "
                   "aim %.1f %.1f\n", t / 60.0, S.x, S.z, S.yaw, S.art, S.v, st_, d.i, d.np, d.path[d.i].x, d.path[d.i].z,
                   d.path[d.i].rev ? " R" : "", g_dbg[0], g_dbg[1], g_dbg[2], g_dbg[3], g_dbg[4]);
        }
        if (fabs(S.v) > 0.3 && t > 60) {   // the first second: still rolling from the last stick
            int g2 = S.v < 0;
            if (gear >= 0 && g2 != gear) {
                r.changes++;
                if (getenv("AP_TRACE")) printf("  CHANGE at %.1f %.1f t %.1f pt %d\n", S.x, S.z, t / 60.0, d.i);
            }
            gear = g2;
        }
        float m = 1e9f, rx, rz, ry;   // off the plan (its point's): to the nearest of its stretches
        ref(d.m, &rx, &rz, &ry);
        for (int q = 1; q < np; q++) {
            float dx = plan_[q].x - plan_[q - 1].x, dz = plan_[q].z - plan_[q - 1].z, l2 = dx * dx + dz * dz;
            float u = l2 > 0 ? clampf(((rx - plan_[q - 1].x) * dx + (rz - plan_[q - 1].z) * dz) / l2, 0, 1) : 0;
            m = fminf(m, dxz(rx, rz, plan_[q - 1].x + dx * u, plan_[q - 1].z + dz * u));
        }
        if (m > r.miss) r.miss = m, r.mx = rx, r.mz = rz;
    }
    const Stick &st = jobs[0].st[w];
    r.ok = d.phase == (w ? TIPPING : LOADING);
    r.off = dxz((float)S.x, (float)S.z, st.x, st.z);
    r.yaw_off = fabsf(wrap((float)S.yaw + (float)S.art / 2 - stick_yaw(st, jobs[0].st[!w])));
    return r;
}

int main() {
    // AP_SITE=<dir>/<name>: that site's saved jobs planned (flat ground), the ways printed
    if (getenv("AP_SITE")) {
        char *e = strrchr(getenv("AP_SITE"), '/');
        snprintf(g_dir, sizeof g_dir, "%.*s", (int)(e - getenv("AP_SITE")), getenv("AP_SITE"));
        snprintf(g_site_name, sizeof g_site_name, "%s", e + 1);
        ::load();
        for (int k = 0; k < nj; k++)
            for (int w = 1; w >= 0; w--) {
                const Stick &from = jobs[k].st[!w], &to = jobs[k].st[w];
                static Drive d;
                float fy = stick_yaw(from, to), rx, rz;
                ref_at(from.x, from.z, fy, JOINT + BOGIE, &rx, &rz);
                int ok = plan(d, rx, rz, fy, to, stick_yaw(to, from), JOINT + BOGIE);
                printf("%s to the %s stick: %s, %d points\n", jobs[k].name, w ? "unload" : "load", ok ? "planned" : "NO WAY", d.np);
                for (int q = 0; q < d.np; q++) {
                    int near = nearest_node(d.path[q].x, d.path[q].z, 3);
                    printf("  %.1f,%.1f%s%s", d.path[q].x, d.path[q].z, d.path[q].rev ? "R" : "", near >= 0 ? "" : "");
                    if (near >= 0) printf("[%d]", near + 1);   // one network: its number
                    if (q % 8 == 7) printf("\n");
                }
                printf("\n");
            }
        return 0;
    }
    // Reeds-Shepp: each way found ends where it was asked to
    for (int i = 0; i < 400; i++) {
        float x1 = (float)(i % 20) * 3 - 30, z1 = (float)(i / 20) * 3 - 30, y0 = (float)i * 0.7f, y1 = (float)i * 1.3f;
        const Rs &p = rs_plan(0, 0, wrap(y0), x1, z1, wrap(y1), 6, -1);
        float ex = 0, ez = 0, ey = 0;
        rs_walk(p, 1, [&](float x, float z, float yaw, int) { ex = x, ez = z, ey = yaw; });
        assert(p.cost < 1e29f && dxz(ex, ez, x1, z1) < 1e-2f && fabsf(wrap(ey - wrap(y1))) < 1e-3f);
    }
    // straight ahead, 30 m: one piece forward; turned round where it stands: a three-point turn at most
    assert(rs_plan(0, 0, 0, 0, 30, 0, 6, 0).cost < 30.01f * OFF_COST);
    const Rs &u = rs_plan(0, 0, 0, 0, 0, (float)M_PI, 6, -1);
    int pieces = 0;
    for (int q = 0; q < 5; q++) pieces += fabs(u.len[q]) > 1e-6;
    assert(pieces <= 3);

    // a road along z from 0 to 40, sticks every 10 m; load 5 m to the side of its start, unload beside its end
    nnet = 1;
    for (int i = 0; i < 5; i++) nodes[nn++] = {0, 0, 10.0f * i, 0};
    for (int i = 0; i < 4; i++) join(i, i + 1);
    Stick load = {5, 0, 0, 1, 0, NAN}, unload = {6, 0, 40, 1, 1, NAN};
    static Drive d;
    assert(plan(d, 5, 0, stick_yaw(load, unload), unload, stick_yaw(unload, load), 0));
    if (getenv("AP_TRACE"))
        for (int q = 0; q < d.np; q++) printf("  road %d %.1f %.1f%s\n", q, d.path[q].x, d.path[q].z, d.path[q].rev ? " R" : "");
    Way e = d.path[d.np - 1];
    assert(e.x == 6 && e.z == 40 && e.rev && d.path[d.np - 2].rev);   // backed in, the last stretch too
    assert(changes(d) <= 2);
    // no network near: one turn straight to the stick
    Stick far1 = {500, 0, 500, 1, 0, NAN}, far2 = {600, 0, 500, 1, 0, NAN};
    assert(plan(d, 500, 500, 0, far2, stick_yaw(far2, far1), 0) && d.path[d.np - 1].x == 600 && changes(d) == 0);
    // two networks that do not join: no way
    nodes[nn++] = {300, 0, 0, 0};
    Stick near3 = {305, 0, 0, 1, 0, NAN};
    assert(!plan(d, 5, 0, 0, near3, 0, 0));
    // the stick's yaw as set: it stands so
    Stick turned = {6, 0, 40, 1, 1, 0.5f};
    assert(stick_yaw(turned, load) == 0.5f);
    // the load stick faces away from the road when driven onto forward
    assert(fabsf(stick_yaw(load, unload) - (float)M_PI / 2) < 1e-3f);

    // a job saved before the sticks had a yaw reads with none; saved and read again, a yaw set stays
    snprintf(g_dir, sizeof g_dir, "%s", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    snprintf(g_site_name, sizeof g_site_name, "apcheck");
    char fp[1200];
    snprintf(fp, sizeof fp, "%s/autopilot-apcheck.txt", g_dir);
    FILE *f = fopen(fp, "w");
    fputs("net 0.980 0.780 0.120 Test\njob 0.760 0.460 0.960 0 2.0 59.54 30.00 83.38 1 1 6.02 30.00 54.56 1 1 Haul 1\n", f);
    fclose(f);
    ::load();
    assert(nj == 1 && !strcmp(jobs[0].name, "Haul 1") && isnan(jobs[0].st[0].yaw) && jobs[0].st[1].back == 1);
    jobs[0].st[1].yaw = 1.25f;
    save();
    ::load();
    assert(nj == 1 && !strcmp(jobs[0].name, "Haul 1") && isnan(jobs[0].st[0].yaw) && jobs[0].st[1].yaw == 1.25f);
    remove(fp);
    // the TEST site: its network and Haul 1, the unload stick 6 m from the map's edge (x 0)
    nn = nl = 0;
    static const float N[10][2] = {{45.48f, 46.20f}, {29.92f, 35.97f}, {59.57f, 74.57f}, {59.37f, 67.44f}, {56.65f, 59.33f},
                                   {53.08f, 53.22f}, {22.16f, 32.73f}, {16.57f, 34.88f}, {13.35f, 40.22f}, {7.29f, 47.35f}};
    static const int L[9][2] = {{5, 0}, {0, 1}, {2, 3}, {3, 4}, {4, 5}, {1, 6}, {6, 7}, {7, 8}, {8, 9}};
    for (auto &n : N) nodes[nn++] = {n[0], 0, n[1], 0};
    for (auto &l : L) join(l[0], l[1]);
    nj = 1;
    jobs[0] = Job{"Haul 1", {1, 1, 1}, RUNNING, 0, {{59.54f, 0, 83.38f, 1, 1, NAN}, {6.02f, 0, 54.56f, 1, 1, NAN}}};
    s_map = 100;
    // the fake machine: in the site's haulers, its steering and settings where the game keeps them
    *(uintptr_t *)(s_mach + STEER_STATE) = (uintptr_t)s_steering, *(uintptr_t *)(s_mach + STEER_CFG) = (uintptr_t)s_cfg;
    *(float *)(s_cfg + STEER_MAX) = 45;
    s_list[0] = (uintptr_t)s_mach, s_list[1] = (uintptr_t)s_mach;
    static uintptr_t v[2] = {(uintptr_t)&s_list[0], (uintptr_t)&s_list[1]};
    *(uintptr_t **)(s_site + SITE_HAULERS) = v;
    g_site = (uintptr_t)s_site;
    if (getenv("AP_R")) s_turn_r = (float)atof(getenv("AP_R"));
    const Stick &ls = jobs[0].st[0];
    S = {ls.x, ls.z, stick_yaw(ls, jobs[0].st[1]), 0, 0};
    for (int lap = 0; lap < 2; lap++)
        for (int w = 1; w >= 0; w--) {
            Run r = run(w);
            printf("lap %d to the %s stick: %s, %.2f m and %.1f deg off, %d gear changes (%d planned), %.1f m off the plan "
                   "at most (at %.0f %.0f)\n", lap, w ? "unload" : "load", r.ok ? "there" : "NOT there", r.off,
                   r.yaw_off * 180 / M_PI, r.changes, r.planned, r.miss, r.mx, r.mz);
            assert(r.ok && r.off < 0.5f && r.yaw_off < 0.035f && r.changes == r.planned && r.miss < 1.5f);
        }
    // a heap on the unload stick: it backs up to it, gets no nearer and tips there
    {
        const Stick &u = jobs[0].st[1];
        s_heap[0] = u.x, s_heap[1] = u.z, s_heap[2] = 4;
        Run r = run(1);
        s_heap[2] = 0;
        printf("a heap on the unload stick: %s, %.1f m off\n", r.ok ? "tips" : "does NOT tip", r.off);
        assert(r.ok && r.off > 3.5f && r.off < 9);   // off: the front's middle, 4 m on from its point
        run(0);
    }
    // soil spilt where it stands at the load stick: no nearer, it plans again twice, then loads where it got
    {
        run(1);
        const Stick &l = jobs[0].st[0];
        float hx, hz;
        ref_at(l.x, l.z, stick_yaw(l, jobs[0].st[1]), JOINT + BOGIE, &hx, &hz);
        s_heap[0] = hx, s_heap[1] = hz, s_heap[2] = 5;
        Run r = run(0);
        s_heap[2] = 0;
        printf("soil where it loads: %s, %.1f m off\n", r.ok ? "loads there" : "does NOT load", r.off);
        assert(r.ok && r.off < 12);
    }
    // the unload stick turned 45 degrees from the network's line; then driven onto forward; then the load stick so too
    Stick &un = jobs[0].st[1], &lo = jobs[0].st[0];
    un.yaw = wrap(stick_yaw(un, lo) + 0.8f);
    for (int v2 = 0; v2 < 3; v2++) {
        if (v2 == 1) un.back = 0, un.yaw = NAN;
        if (v2 == 2) lo.back = 0, lo.yaw = NAN;
        for (int w = 1; w >= 0; w--) {
            Run r = run(w);
            printf("variant %d to the %s stick: %s, %.2f m and %.1f deg off, %d gear changes (%d planned), %.1f m off the "
                   "plan at most (at %.0f %.0f)\n", v2, w ? "unload" : "load", r.ok ? "there" : "NOT there", r.off,
                   r.yaw_off * 180 / M_PI, r.changes, r.planned, r.miss, r.mx, r.mz);
            // backed into a stick it stands within 3 degrees of its line; driven onto forward, within 4
            float yaw_max = jobs[0].st[w].back ? 0.055f : 0.07f;
            assert(r.ok && r.off < 0.5f && r.yaw_off < yaw_max && r.changes == r.planned && r.miss < 1.5f);
        }
    }
    // a straight road, its last stretch to be backed up only, the unload stick backed onto at its end: it turns round
    // before that stretch, not at the end, and on the side asked for
    nn = nl = 0;
    for (int k = 0; k < 6; k++) nodes[nn++] = {50, 0, 10 + 15.0f * k, 0, 0};
    for (int k = 0; k < 5; k++) join(k, k + 1);
    links[4].g[0] = 2;   // 4 to 5: backed up only
    jobs[0].st[0] = {50, 0, 4, 1, 0, 0, 0}, jobs[0].st[1] = {50, 0, 92, 1, 1, NAN, 0};
    for (int side = 0; side < 3; side++) {
        nodes[4].turn = side;
        static Drive pd;
        float rx, rz;
        ref_at(50, 4, 0, JOINT + BOGIE, &rx, &rz);
        assert(plan(pd, rx, rz, 0, jobs[0].st[1], stick_yaw(jobs[0].st[1], jobs[0].st[0]), JOINT + BOGIE));
        float far = 0, fwd_z = 0;
        for (int q = 0; q < pd.np; q++) {
            if (fabsf(pd.path[q].x - 50) > fabsf(far)) far = pd.path[q].x - 50;
            if (!pd.path[q].rev) fwd_z = fmaxf(fwd_z, pd.path[q].z);
        }
        printf("backed last stretch, side %d: forward to z %.1f at most (the stretch from 70), out to x %+.1f\n", side, fwd_z, far);
        assert(fwd_z < 78 && changes(pd) == 1);
        if (side) assert((far > 0 ? 1 : 2) == side);
    }
    nodes[4].turn = 0;
    S = {50, 14, 0, 0, 0};
    {
        Run r = run(1);
        printf("driven: %s, %.2f m and %.1f deg off, %d gear changes (%d planned)\n", r.ok ? "there" : "NOT there", r.off,
               r.yaw_off * 180 / M_PI, r.changes, r.planned);
        assert(r.ok && r.off < 0.5f && r.yaw_off < 0.035f && r.changes == r.planned);
    }
    // something on the road on the way: it stops, says it is blocked, tries again; gone, it drives on
    {
        S = {50, 14, 0, 0, 0};
        static Drive d;
        memset(&d, 0, sizeof d);
        d.m = (uintptr_t)s_mach, d.job = 0;
        leg(d, TO_UNLOAD);
        s_heap[0] = 50, s_heap[1] = 40, s_heap[2] = 2;
        int seen = 0;
        for (int t = 0; t < 60 * 20; t++) {
            uint8_t in[IN_SIZE] = {0};
            drive(d, in);
            sim(in, 1.0 / 60);
            seen |= d.blocked;
        }
        printf("an obstacle on the road: %s\n", seen == 1 ? "blocked" : "NOT blocked");
        assert(seen == 1 && d.phase == TO_UNLOAD);
        s_heap[2] = 0;
        for (int t = 0; t < 60 * 120 && d.phase == TO_UNLOAD; t++) {
            uint8_t in[IN_SIZE] = {0};
            drive(d, in);
            sim(in, 1.0 / 60);
        }
        printf("the obstacle gone: %s\n", d.phase == TIPPING && !d.blocked ? "on and there" : "NOT on");
        assert(d.phase == TIPPING && !d.blocked);
    }
    // a machine standing on the road: it stops in good time well short of it, after a while plans round it, gets there
    {
        S = {50, 14, 0, 0, 0};
        static Drive d;
        memset(&d, 0, sizeof d);
        d.m = (uintptr_t)s_mach, d.job = 0;
        leg(d, TO_UNLOAD);
        s_nother = 1, s_other[0] = {50, 45, 0};
        float nearest = 1e9f;
        for (int t = 0; t < 60 * 7; t++) {
            uint8_t in[IN_SIZE] = {0};
            drive(d, in);
            sim(in, 1.0 / 60);
            nearest = fminf(nearest, dxz((float)S.x, (float)S.z, 50, 45));
        }
        int stood = fabs(S.v) < 0.3 && !strncmp(d.status, "waiting", 7);
        printf("a machine on the road: %s, its front's middle %.1f m from it at the nearest\n", stood ? "stands" : "does NOT stand", nearest);
        assert(stood && nearest > 8);
        for (int t = 0; t < 60 * 150 && d.phase == TO_UNLOAD; t++) {
            uint8_t in[IN_SIZE] = {0};
            drive(d, in);
            sim(in, 1.0 / 60);
            nearest = fminf(nearest, dxz((float)S.x, (float)S.z, 50, 45));
        }
        printf("round it: %s, %.1f m from it at the nearest\n", d.phase == TIPPING ? "there" : "NOT there", nearest);
        assert(d.phase == TIPPING && nearest > 5);
        s_nother = 0;
    }
    // Valley's road: north, a bend west at stick 17, the last stretch to 18 backed up only, the unload stick beyond 18.
    // It keeps to the road (no cutting across from far back), turns round at 17, to the side asked for.
    nn = nl = 0;
    static const float V[5][2] = {{358.21f, 167.45f}, {362.46f, 182.62f}, {362.89f, 196.04f}, {358.85f, 203.37f}, {329.23f, 204.69f}};
    for (auto &v : V) nodes[nn++] = {v[0], 0, v[1], 0, 0};
    for (int k = 0; k < 4; k++) join(k, k + 1);
    links[3].g[0] = 2;
    s_map = 1e9f;
    jobs[0].st[1] = {311.15f, 0, 205.01f, 1, 1, 1.6174f, 0};
    for (int side = 0; side < 3; side++) {
        nodes[3].turn = side;
        static Drive pd;
        assert(plan(pd, 358.2f, 167.4f, 0.27f, jobs[0].st[1], 1.6174f, JOINT + BOGIE));   // from stick 14
        float off = 0, mx = 0;
        int nf = 0;
        for (int q = 0; q < pd.np; q++) {
            float m = 1e9f;
            for (int k = 0; k < 4; k++) {
                float dx = V[k + 1][0] - V[k][0], dz = V[k + 1][1] - V[k][1];
                float u = clampf(((pd.path[q].x - V[k][0]) * dx + (pd.path[q].z - V[k][1]) * dz) / (dx * dx + dz * dz), 0, 1);
                m = fminf(m, dxz(pd.path[q].x, pd.path[q].z, V[k][0] + dx * u, V[k][1] + dz * u));
            }
            if (pd.path[q].x > 331) off = fmaxf(off, m);   // not the 18 m on from stick 18 to the unload stick
            if (!pd.path[q].rev && pd.path[q].z > 197) mx += pd.path[q].x, nf++;
        }
        mx /= fmaxf(nf, 1);
        printf("Valley, side %d: %.1f m off the road at most, turning out at x %.1f, %d gear changes\n", side, off, mx, changes(pd));
        assert(off < 8 && changes(pd) == 1);
        if (side) assert(side == 1 ? mx > 359 : mx < 359);   // north-west bound, left is east
    }
    autopath_check();
    {   // a corner of a way rounded: the corner's point is off it by what the turn planned leaves, the straights stay
        static Drive c;
        c.np = 0, s_hill = 0, s_map = 1e9f;
        add_way(c, 0, 0, 0), add_way(c, 0, 40, 0), add_way(c, 40, 40, 0);
        ar_live = 0, smooth(c);
        float near = off_way(c, 0, 40);
        printf("a corner rounded: %d points, the corner %.2f m off the way\n", c.np, near);
        assert(c.np > 15 && fabsf(near - s_turn_r * 0.4142f) < 0.2f && off_way(c, 0, 20) < 0.01f && off_way(c, 20, 40) < 0.01f);
        // a wheel loader's way: straight over level ground, round a hill it could tip on
        static Way p[64];
        float cost;
        int n = level_way(0, 60, 100, 140, 100, 2, p, 64, &cost);
        assert(n == 2 && fabsf(cost - 80) < 3);
        s_hill = t_hill;
        n = level_way(0, 60, 100, 140, 100, 2, p, 64, &cost);
        float top = 0;
        for (int q = 1; q < n; q++)
            for (float u = 0; u <= 1; u += 0.05f) top = fmaxf(top, t_hill(p[q - 1].x + (p[q].x - p[q - 1].x) * u, p[q - 1].z + (p[q].z - p[q - 1].z) * u));
        printf("a loader's way round a hill: %d points, %.0f m, %.1f m up it at most\n", n, cost, top);
        assert(n >= 3 && top < 2.5f && cost > 85);
        s_hill = 0;
    }
    assert(down_speed(0) > 100 && down_speed(-0.1f) < s_max_kmh / 3.6f && down_speed(-0.3f) < 4);

    // ---- a load job: its area, the spots it digs, the level; the arm; saved; an excavator on it ----
    nn = nl = nd = 0, nj = 2, s_map = 1e9f;
    jobs[0].paused = RUNNING;
    Job &LJ = jobs[1];
    memset(&LJ, 0, sizeof LJ);
    snprintf(LJ.name, sizeof LJ.name, "Load 2");
    LJ.type = LOAD, LJ.target = 0, LJ.garea = 3;
    static const float A[4][2] = {{8, 8}, {16, 8}, {16, 16}, {8, 16}};
    auto fill = [&]() {
        LJ.na = 0;
        for (auto &a : A) { float *q = LJ.area[LJ.na++]; q[0] = a[0], q[1] = -0.5f, q[2] = a[1], q[3] = 0; }
        fit_plane(LJ);
    };
    fill();
    assert(in_area(LJ, 12, 12) && !in_area(LJ, 7, 12) && !in_area(LJ, 12, 17));
    assert(fabsf(level_at(LJ, 12, 12) + 0.5f) < 1e-5f && fabsf(level_at(LJ, 30, -4) + 0.5f) < 1e-4f);
    {   // marks on a slope: the plane through them, exact through 3 and through 4 on it; in a line: level
        Job c;
        memset(&c, 0, sizeof c);
        static const float P[4][3] = {{0, 1, 0}, {10, 2, 0}, {10, 0, 10}, {0, -1, 10}};   // y = 1 + 0.1 x - 0.2 z
        for (int n = 3; n <= 4; n++) {
            c.na = 0;
            for (int i = 0; i < n; i++) c.area[c.na][0] = P[i][0], c.area[c.na][1] = P[i][1], c.area[c.na++][2] = P[i][2];
            fit_plane(c);
            assert(fabsf(level_at(c, 5, 5) - 0.5f) < 1e-4f && fabsf(level_at(c, 20, -3) - 3.6f) < 1e-3f);
        }
        static const float Q[3][3] = {{0, 1, 0}, {5, 2, 5}, {10, 3, 10}};
        c.na = 0;
        for (auto &q : Q) c.area[c.na][0] = q[0], c.area[c.na][1] = q[1], c.area[c.na++][2] = q[2];
        fit_plane(c);
        assert(fabsf(level_at(c, 0, 10) - 2) < 1e-4f);
    }
    {   // an L: its notch is not in it
        Job c;
        memset(&c, 0, sizeof c);
        static const float C[6][2] = {{8, 8}, {16, 8}, {16, 12}, {12, 12}, {12, 16}, {8, 16}};
        for (auto &a : C) c.area[c.na][0] = a[0], c.area[c.na++][2] = a[1];
        assert(in_area(c, 10, 14) && !in_area(c, 14, 14) && in_area(c, 14, 10));
    }
    {   // the excavator's strokes. Ground 0.5 m over the level: a long one straight into the area (a far end the arm
        // cannot drag from does not end that bearing), the bucket inside the area all along it; out of reach none,
        // but ground left; at the level none left
        static Dig g;
        assert(dig_pick(LJ, 18, 0, 12, -(float)M_PI / 2, g) && g.r0 - g.r1 >= 2 && fabsf(wrap(g.yaw + (float)M_PI / 2)) < 0.3f);
        for (float r = g.r1; r <= g.r0; r += 0.25f) assert(in_area(LJ, 18 + sinf(g.yaw) * r, 12 + cosf(g.yaw) * r));
        assert(!dig_pick(LJ, 40, 0, 12, 0, g) && dig_left(LJ) == 64);
        s_hill = [](float, float) { return -0.45f; };
        assert(!dig_pick(LJ, 18, -0.45f, 12, 0, g) && dig_left(LJ) == 0);
        s_hill = 0;
    }
    {   // a bed: the first bucket shows what a grain weighs; full when most of the next would not fit, or when the
        // last one mostly fell off again
        Bed b = {};
        nd = 0;
        assert(!bed_full(0, 0, 5000, &b) && !bed_full(0, 4.0f, 3000, &b) && fabsf(b.kg - 0.0008f) < 1e-6f);
        assert(!bed_full(0, 5.6f, 3000, &b) && bed_full(0, 8.0f, 3000, &b));
        b = {};
        assert(!bed_full(0, 0, 1000, &b) && !bed_full(0, 0.9f, 1000, &b) && bed_full(0, 1.1f, 1000, &b));
    }
    {   // the wheel loader's heap: the nearest ground above the level; none on level ground
        float ax = 0, az = 0;
        s_hill = [](float x, float z) { return x > 10 && x < 12 && z > 10 && z < 14 ? 1.5f : -0.5f; };
        assert(wl_pick(LJ, 30, 12, -(float)M_PI / 2, &ax, &az) && ax > 11 && ax < 12 && fabsf(az - 12) < 1);
        s_hill = [](float, float) { return -0.5f; };
        assert(!wl_pick(LJ, 30, 12, -(float)M_PI / 2, &ax, &az));
        s_hill = 0;
    }
    snprintf(g_site_name, sizeof g_site_name, "apcheck");
    save();
    ::load();
    assert(nj == 2 && jobs[0].type == HAUL && jobs[1].type == LOAD && jobs[1].target == 0 && jobs[1].garea == 3);
    remove(fp);
    fill();   // as the step reads them from the game
    jobs[0].paused = jobs[1].paused = RUNNING;
    {   // an excavator by the load stick takes it from no hauler
        static uint8_t exc[0x2000];
        Drive h;
        memset(&h, 0, sizeof h);
        h.m = (uintptr_t)s_mach;
        nd = 1, memset(&drives[0], 0, sizeof drives[0]), drives[0].m = (uintptr_t)exc, drives[0].job = 1;
        Stick here = {(float)S.x, 0, (float)S.z, 1, 0, NAN};
        assert(!taken(here, h));
        drives[0].job = 0;
        assert(taken(here, h));
        nd = 0;
    }
    // ---- a grade job: the game's sticks read, the target and the passes from them, a dozer pushing a heightfield ----
    {   // the sticks as the game keeps them: out of order in the vector, read in the order placed (id)
        static GStick gs[3] = {{60, 80, 0.4f, 0, 20, 3}, {60, 20, 0, 0, 0, 1}, {60, 50, 0, 0, 0, 2}};
        memset(s_site + SITE_GRADE, 0, 0x100);
        uint8_t *a2 = s_site + SITE_GRADE + 0x20 * 2;
        a2[0] = 1;
        *(GStick **)(a2 + 8) = gs, *(GStick **)(a2 + 16) = gs + 3;
        read_grade((uintptr_t)s_site);
        assert(g_ga[2].road && g_ga[2].n == 3 && g_ga[2].z[0] == 20 && g_ga[2].z[2] == 80 && g_ga[2].y[2] == 0.4f && !g_ga[0].n);
    }
    static Surf sf;
    assert(surf(g_ga[2], 2, sf) && sf.hw == LANE_W);
    assert(fabsf(surf_y(sf, 62, 65) - 0.2f) < 1e-4f && isnan(surf_y(sf, 64, 65)) && isnan(surf_y(sf, 60, 19)) && surf_y(sf, 60, 35) == 0);
    assert(strips(sf, g_strip) == 2 && g_strip[0].n == 61 && fabsf(fabsf(g_strip[0].x[0] - 60) - LANE_W / 2) < 1e-4f);
    assert(surf(g_ga[2], 3, sf) && strips(sf, g_strip) == 3);
    GArea pad;
    memset(&pad, 0, sizeof pad);
    static const float PD[5][2] = {{20, 20}, {36, 20}, {28, 26}, {36, 32}, {20, 32}};   // one inside the hull
    for (auto &q : PD) pad.x[pad.n] = q[0], pad.z[pad.n] = q[1], pad.y[pad.n++] = 0.5f + 0.02f * (q[0] - 20);
    assert(surf(pad, 2, sf) && sf.nh == 4 && fabsf(sf.b - 0.02f) < 1e-4f && fabsf(sf.c) < 1e-4f);
    assert(fabsf(surf_y(sf, 30, 25) - 0.7f) < 1e-4f && isnan(surf_y(sf, 19, 25)) && isnan(surf_y(sf, 30, 33)));
    assert(strips(sf, g_strip) == 4 && g_strip[0].n >= 16);
    pad.y[2] = 5;   // a stick off the plane: the best fit, not through it
    assert(surf(pad, 2, sf) && surf_y(sf, 28, 26) < 5);
    pad.y[2] = 0.5f + 0.02f * 8;

    // the dozer: tracks 2 m/s at full, 0.8 rad/s turning (steer > 0 turns the yaw down at tsg 1), its blade's edge
    // 3.5 m ahead, 4 m wide, lifting 0.4 m/s; what the edge passes under higher than it is cut and carried, carried
    // fills what it passes over lower; raised with spoil on it, the spoil falls ahead
    nd = 0;
    static float hf[240][240];
    s_hill = [](float x, float z) {
        int i = (int)(x / 0.5f), k = (int)(z / 0.5f);
        return i >= 0 && k >= 0 && i < 240 && k < 240 ? hf[i][k] : 0.0f;
    };
    static struct { float bh, carried, fsg, tsg; } D;
    auto sim_dozer = [&](const uint8_t *in) {
        float tl, tr, lift, dt = 1.0f / 60;
        memcpy(&tl, in + IN_TRACK_L, 4), memcpy(&tr, in + IN_TRACK_R, 4), memcpy(&lift, in + IN_LIFT, 4);
        float v = D.fsg * (tl + tr) / 2 * 2.0f, w = -D.tsg * (tr - tl) / 2 * 0.8f;
        S.yaw = wrap((float)S.yaw + w * dt), S.x += v * sin(S.yaw) * dt, S.z += v * cos(S.yaw) * dt;
        float sy = sinf((float)S.yaw), cy = cosf((float)S.yaw), ex = (float)S.x + 3.5f * sy, ez = (float)S.z + 3.5f * cy;
        float gy = s_hill(ex, ez);
        D.bh = clampf(D.bh + clampf(lift, -1, 1) * 0.4f * dt, gy - 0.8f, gy + 1.5f);
        s_edge[0] = ex, s_edge[1] = D.bh, s_edge[2] = ez;
        for (float o = -2; o <= 2; o += 0.5f) {
            int i = (int)((ex + cy * o) / 0.5f), k = (int)((ez - sy * o) / 0.5f);
            if (i < 0 || k < 0 || i >= 240 || k >= 240) continue;
            float &h = hf[i][k];
            if (h > D.bh) D.carried += (h - D.bh) * 0.25f, h = D.bh;
            else if (D.carried > 0) {
                float a = fminf((D.bh - h) * 0.25f, D.carried);
                h += a / 0.25f, D.carried -= a;
            }
        }
        if (D.carried > 0 && D.bh > gy + 0.3f) {   // raised: it falls ahead, 4 m by 2
            for (float o = -2; o < 2; o += 0.5f)
                for (float f = 0.5f; f < 2.5f; f += 0.5f) {
                    int i = (int)((ex + cy * o + sy * f) / 0.5f), k = (int)((ez - sy * o + cy * f) / 0.5f);
                    if (i >= 0 && k >= 0 && i < 240 && k < 240) hf[i][k] += D.carried / 8;
                }
            D.carried = 0;
        }
    };
    static uint8_t doz[0x2000];
    auto grade_run = [&](int job, float hours) {
        static Drive g;
        memset(&g, 0, sizeof g);
        g.m = (uintptr_t)doz, g.job = job, g.phase = GRADING;
        D.bh = s_hill((float)S.x + 3.5f * sinf((float)S.yaw), (float)S.z + 3.5f * cosf((float)S.yaw)) + 0.4f, D.carried = 0;
        int t = 0, pushes = 0;
        for (; t < hours * 216000 && !g.gr.done; t++) {
            uint8_t in[IN_SIZE] = {0};
            grade(g, in);
            sim_dozer(in);
            if (g.gr.step == G_RUN && g.gr.need) {
                grade_plan(g, jobs[job]), pushes++;
                if (getenv("AP_TRACE")) {
                    printf("  t %6.0f s at %.1f %.1f yaw %.2f: %s\n", t / 60.0, S.x, S.z, S.yaw, g.status);
                    for (int q = 0; q < g.gr.nleg; q++) {
                        const GLeg &L = g.gr.legs[q];
                        printf("    leg %d%s%s: %d pts %.1f,%.1f -> %.1f,%.1f bt", q, L.rev ? " R" : "", L.blade ? " B" : "", L.n, L.x[0], L.z[0],
                               L.x[L.n - 1], L.z[L.n - 1]);
                        for (int k = 0; k < L.n && L.blade && k < 30; k++) printf(" %.2f", L.bt[k]);
                        printf("\n");
                    }
                }
            }
        }
        printf("dozer: %s after %.0f min, %d pushes, %d piles; tracks %s, steer %s\n", g.status, t / 3600.0, pushes, g.gr.npile,
               g.gr.fsg > 0 ? "ahead" : "reversed", g.gr.tsg > 0 ? "as a hauler's" : "the other way");
        return g.gr;
    };
    // how far from the target each strip's stations are now, at worst above (and below), and the m³ of fill missing
    auto worst = [&](const GArea &ga, int lanes, float *above, float *below) {
        static Surf s2;
        surf(ga, lanes, s2);
        int n = strips(s2, g_strip);
        float missing = 0;
        *above = *below = 0;
        for (int si = 0; si < n; si++) {
            sample(g_strip[si]);
            for (int k = 0; k < g_strip[si].n; k++) {
                missing += fill_at(k, g_strip[si].t[k]);
                *above = fmaxf(*above, hi_at(k) - g_strip[si].t[k]), *below = fmaxf(*below, g_strip[si].t[k] - lo_at(k));
                if (getenv("AP_TRACE") && fmaxf(hi_at(k) - g_strip[si].t[k], g_strip[si].t[k] - lo_at(k)) > 0.09f)
                    printf("  off: strip %d at %.1f %.1f: %.2f %.2f %.2f, target %.2f\n", si, g_strip[si].x[k], g_strip[si].z[k],
                           g_gs[k][0], g_gs[k][1], g_gs[k][2], g_strip[si].t[k]);
            }
        }
        return missing;
    };
    nj = 3;
    Job &GJ = jobs[2];
    memset(&GJ, 0, sizeof GJ);
    snprintf(GJ.name, sizeof GJ.name, "Grade 3");
    GJ.type = GRADE, GJ.garea = 2, GJ.lanes = 2, GJ.depth = 0.1f, GJ.paused = RUNNING;
    {   // a road over a hump a metre high and up a rise of 0.4 m: cut 10 cm a pass, spoil carried up the rise, the
        // rest beside the road; no cut below the target
        for (int i = 0; i < 240; i++)
            for (int k = 0; k < 240; k++) hf[i][k] = i * 0.5f >= 54 && i * 0.5f < 66 && k * 0.5f >= 30 && k * 0.5f < 42 ? 1.0f : 0.0f;
        static float orig[240][240];
        memcpy(orig, hf, sizeof hf);
        float a0, b0, fill0 = worst(g_ga[2], 2, &a0, &b0);
        S = {60, 10, 0, 0, 0};
        D.fsg = D.tsg = 1;
        {   // the first push: never deeper than a pass, never below the target
            static Drive g;
            memset(&g, 0, sizeof g);
            g.m = (uintptr_t)doz, g.job = 2, g.phase = GRADING, g.gr.step = G_RUN, g.gr.need = 1;
            s_edge[0] = 60, s_edge[2] = 13.5f;
            grade_plan(g, GJ);
            assert(g.gr.nleg >= 2 && g.gr.legs[1].blade && g.gr.legs[1].n > 10);
            const GLeg &L = g.gr.legs[1];
            float deepest = 0;
            static Surf rs;
            surf(g_ga[2], 2, rs);
            for (int q = 0; q < L.n; q++)
                if (isfinite(L.bt[q])) {   // where it cuts, not below the target
                    float t = surf_y(rs, L.x[q], L.z[q]), gq = s_hill(L.x[q], L.z[q]);
                    assert(L.bt[q] >= gq - 1e-4f || isnan(t) || L.bt[q] >= t - 1e-4f);
                    deepest = fmaxf(deepest, gq - L.bt[q]);
                }
            assert(deepest <= GJ.depth + 1e-4f);
        }
        Grade r = grade_run(2, 4);
        float above, below;
        if (getenv("AP_TRACE")) {
            double sum = 0, sum0 = 0;
            for (int i = 0; i < 240; i++) for (int k = 0; k < 240; k++) sum += hf[i][k] * 0.25, sum0 += orig[i][k] * 0.25;
            printf("  soil %.1f m³, was %.1f, on the blade %.1f\n", sum, sum0, D.carried);
            for (int p = 0; p < r.npile; p++) printf("  pile %.1f %.1f base %.2f: %.1f m³\n", r.pile[p].x, r.pile[p].z, r.pile[p].base, pile_vol(r.pile[p]));
        }
        float fill1 = worst(g_ga[2], 2, &above, &below);
        printf("road: at worst %.2f m above the target; fill missing %.1f of %.1f m³\n", above, fill1, fill0);
        // ponytail: the fill is good to a few m³ at the road's ends and edges, where the blade runs off it
        assert(r.done && above < GRADE_TOL + 0.04f && fill1 < 0.2f * fill0);
        static Surf rs;
        surf(g_ga[2], 2, rs);
        float gouge = 0;
        for (int i = 0; i < 240; i++)
            for (int k = 0; k < 240; k++) {
                float t = surf_y(rs, i * 0.5f + 0.25f, k * 0.5f + 0.25f);
                if (isfinite(t) && orig[i][k] >= t) gouge = fmaxf(gouge, t - hf[i][k]);
            }
        printf("road: cut at most %.2f m below the target\n", gouge);
        assert(gouge < 0.12f);
        for (int p = 0; p < r.npile; p++) assert(isnan(surf_y(rs, r.pile[p].x, r.pile[p].z)));   // piles off the road
    }
    {   // a pad, sloping 2 %, on ground 0.8 m high: cut down to it, the spoil off its ends; the tracks wired the other way
        memcpy(g_ga[3].x, pad.x, sizeof pad.x), memcpy(g_ga[3].z, pad.z, sizeof pad.z), memcpy(g_ga[3].y, pad.y, sizeof pad.y);
        g_ga[3].n = pad.n, g_ga[3].road = 0, GJ.garea = 3, GJ.depth = 0.15f;
        for (int i = 0; i < 240; i++)
            for (int k = 0; k < 240; k++) hf[i][k] = 0.8f;
        S = {28, 10, 0, 0, 0};
        D.fsg = D.tsg = -1;
        Grade r = grade_run(2, 4);
        float above, below;
        worst(g_ga[3], 2, &above, &below);
        printf("pad: at worst %.2f m above, %.2f m below the target\n", above, below);
        assert(r.done && r.fsg < 0 && r.tsg < 0 && above < GRADE_TOL + 0.04f && below < GRADE_TOL + 0.04f && r.npile > 0);
    }
    snprintf(g_site_name, sizeof g_site_name, "apcheck");   // saved and read again
    save();
    ::load();
    assert(nj == 3 && jobs[2].type == GRADE && jobs[2].garea == 3 && jobs[2].lanes == 2 && fabsf(jobs[2].depth - 0.15f) < 1e-3f &&
           jobs[1].type == LOAD);
    remove(fp);
    s_hill = 0;
    puts("autopilot self-check ok");
}
#endif
