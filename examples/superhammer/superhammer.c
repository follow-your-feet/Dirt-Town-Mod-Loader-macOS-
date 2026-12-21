// Destruction mode (the mod is still called superhammer): while it is switched on, the excavator's breaker turns any
// rock it touches, of any size, into gravel at once, a touch with the side of its chisel counting as well as one with
// its point, and bites a rock face (a wall too) at the first blow; dozers (the big mod ones too), rollers and
// excavators crumble the rocks they touch or drive over.
// Switched on and off in the Mac Mod Loader window (0, the autopilot mod draws it) through superhammer_on;
// SUPERHAMMER=1 starts it on.
//
// How (build 35805539, docs/REVERSE_ENGINEERING.md "The breaker"): the hammer's tick 0x1008f9290 asks 0x1008f9dac
// for the rock at the chisel's point. A rock breaks once the chisel has worked on it max(split_min_s, split_s x its
// volume) seconds, fragmented as a blast does into pieces of piece_volume; pieces under rock.toml's [blast]
// min_volume are gravel. Switched on, the breaker's [hammer] values (shared by every breaker, the class's parsed
// toml) get no split time and pieces of 0.003 m3, and the hook hands the tick any rock within reach of the chisel's
// point or its side as the one it works on. Switched off, the values are the breaker's own again.
// Dozers and rollers: after each site step (not inside it: there machines step alongside, and reading a dozer
// from the breakers' step crashed on a big site), a rock (its body's place) near points
// on a dozer's blade or under a machine is fragmented by 0x1008fb79c, the hammer's own break, as gravel. Rocks lying
// still are not in the physics world's broadphase, so 0x1008f9dac does not find them: the site's rock list is walked.
#include "macloader.h"
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SEARCH ML_GAME_VALUE(0, 0, 0x1008f9dac, 0x1008cd684)      // (site, x8: Found *, const double p[4], const float *hammer): the rock at p
#define TOOL ML_GAME_VALUE(0, 0, 0x10021ac30, 0x10022cd30)        // (machine): the machine's tool, its class's values at +0x1040
#define SITE_EXCAVATORS ML_GAME_VALUE(0, 0, 0x10f68, 0x11248) // site: its excavators, a std::vector<Machine *> behind a pointer
#define CLASS_TOOL ML_GAME_VALUE(0, 0, 0x1040, 0x1060)       // tool: its class's values (parsed toml); the tool's frame below
#define TOOL_AXES ML_GAME_VALUE(0, 0, 0x10a0, 0x10c0)        // tool: float[3][4], its x, y, z axes (z along the chisel)
#define TOOL_AT ML_GAME_VALUE(0, 0, 0x10e0, 0x1100)          // tool: double[4], its origin
#define LIP 0x138c              // class: float, the chisel's point along z
#define HAMMER 0x11e0           // class: the [hammer] values, what SEARCH gets
#define REACH 0x11ec            //   reach
#define BLOCK 0xa0              //   all of them, 0x11e0 to 0x1280
#define BLAST ML_GAME_VALUE(0, 0, 0x1008fb79c, 0x1008cf014)       // (site, const double p[4], const uint8_t *options, float radius): rocks at p broken
#define BLADE_EDGE ML_GAME_VALUE(0, 0, 0x1002027e0, 0x1002150f8)  // (dozer): its blade's lowest point, world doubles, returned through x8
#define SITE_DOZERS ML_GAME_VALUE(0, 0, 0x10f38, 0x11218)     // site: its dozers, as SITE_EXCAVATORS
#define SITE_ROCKS ML_GAME_VALUE(0, 0, 0x10d60, 0x11040)      // site: its rocks, begin and end, 0x480 each: u32 body id, +0x20 volume (double)
#define ROCK_SIZE 0x480
#define WORLD ML_GAME_VALUE(0, 0, 0x4820, 0x47c0)            // site: the physics world, BODY's first argument
#define BODY ML_GAME_VALUE(0, 0, 0x100343024, 0x100353150)        // (world, u32 id): a body's axes and place, returned through x8

// Where along the breaker a rock touches, behind the point: m back, and how far from the axis counts. The chisel is
// 0.08 m thick and 0.58 m long (breaker.toml's shell), then the housing 0.3 m: a rock beside the chisel meets the
// housing's lower edge first, so that edge counts too.
static const struct { float back, side; } TOUCH[] = {{0, 0.18f}, {0.15f, 0.18f}, {0.3f, 0.18f}, {0.45f, 0.18f}, {0.62f, 0.38f}};

static const uint8_t SEARCH_CODE[16] = {0xeb, 0x2b, 0xb8, 0x6d, 0xe9, 0x23, 0x01, 0x6d,
                                        0xfc, 0x6f, 0x02, 0xa9, 0xfa, 0x67, 0x03, 0xa9};
static const uint8_t BLAST_CODE[16] = {0xef, 0x3b, 0xb6, 0x6d, 0xed, 0x33, 0x01, 0x6d,
                                       0xeb, 0x2b, 0x02, 0x6d, 0xe9, 0x23, 0x03, 0x6d};
#define KIND ML_GAME_VALUE(0, 0, 0x1008f8e54, 0x1008cc74c)     // the hammer's: the ground's material at a point
#define HARD_MASK ML_GAME_VALUE(0, 0, 0x10049d11c, 0x10049ea14)   // the materials the hammer bites as hard, a bit each
#define ROCK_MASK ML_GAME_VALUE(0, 0, 0x10049c99c, 0x10049e2f4)   // and those it bites as rock
#define MATERIALS ML_GAME_VALUE(0, 0, 0x2fd8, 0x2f78)        // site + : the materials' vector
static const uint8_t KIND_CODE[16] = {0xe9, 0x23, 0xba, 0x6d, 0xfa, 0x67, 0x01, 0xa9, 0xf8, 0x5f, 0x02, 0xa9, 0xf6, 0x57, 0x03, 0xa9};
static const uint8_t HARD_CF5E[16] = {0x0a, 0x04, 0x40, 0xf9, 0x08, 0x04, 0x80, 0x52, 0x5f, 0x81, 0x00, 0xf1, 0x48, 0x31, 0x88, 0x9a};
static const uint8_t HARD_CODE[16] = {0x09, 0x20, 0x40, 0xa9, 0x08, 0x01, 0x09, 0xeb, 0xe0, 0x01, 0x00, 0x54, 0x08, 0xfd, 0x43, 0x93};
static const uint8_t ROCK_CF5E[16] = {0x09, 0x04, 0x40, 0xf9, 0x08, 0x04, 0x80, 0x52, 0x3f, 0x81, 0x00, 0xf1, 0x28, 0x31, 0x88, 0x9a};
static const uint8_t ROCK_CODE[16] = {0x0a, 0x20, 0x40, 0xa9, 0x08, 0x01, 0x0a, 0xeb, 0xe0, 0x01, 0x00, 0x54, 0x08, 0xfd, 0x43, 0x93};
static const uint8_t BODY_CODE[16] = {0xff, 0x83, 0x00, 0xd1, 0xfd, 0x7b, 0x01, 0xa9,
                                      0xfd, 0x43, 0x00, 0x91, 0xa1, 0xc3, 0x1f, 0xb8};
static const uint8_t EDGE_CF5E[16] = {0x00, 0xf8, 0xc6, 0x3d, 0x01, 0xfc, 0xc6, 0x3d, 0x00, 0x05, 0x00, 0xad, 0x0a, 0xac, 0x4d, 0xf9};
static const uint8_t EDGE_CODE[16] = {0x00, 0xf0, 0xc6, 0x3d, 0x01, 0xf4, 0xc6, 0x3d,
                                      0x00, 0x05, 0x00, 0xad, 0x09, 0x98, 0x4d, 0xf9};

__attribute__((visibility("default"))) int superhammer_on;    // the switch, set by the window
__attribute__((visibility("default"))) int superhammer_live;  // the mod is loaded, hooked and not switched off

typedef struct { uintptr_t big, small; float d_big, d_small; } Found;   // 24 bytes: returned through x8
static Found (*real_search)(uintptr_t site, const double *p, const float *hammer);
static int g_off, g_debug;

// What the superhammer sets in the breaker's [hammer]: no time to split, every rock too small to split (so it
// crumbles), and pieces of a crumble too small to stay rocks.
static struct { int off; float v; } g_super[] = {
    {0x11f8, 0},      // split_s
    {0x11fc, 0},      // split_min_s
    {0x1220, 1000},   // split_piece_min, m
    {0x1204, 0.003f}, // piece_volume, m3: below rock.toml [blast] min_volume, each piece is gravel
    {0x11f0, 0},      // bite_s: hard ground (a rock face) bitten at the first blow
    {0x11f4, 1.0f},   // bite_radius, m (0.6)
    {0x1214, 1e9f},   // bite_height: no "too much rock above" refusal, so walls bite too (4 m)
};

// The classes changed, with their own values to put back.
static struct { uintptr_t cls; uint8_t own[BLOCK]; } g_kept[4];
static int g_nkept;

static void tune(uintptr_t cls, int on) {
    int i = 0;
    while (i < g_nkept && g_kept[i].cls != cls) i++;
    uint8_t *block = (uint8_t *)(cls + HAMMER);
    if (on && i == g_nkept && i < 4) memcpy(g_kept[i].own, block, BLOCK), g_kept[i].cls = cls, g_nkept++, ml_log("superhammer: on");
    if (on && i < g_nkept)
        for (size_t k = 0; k < sizeof g_super / sizeof *g_super; k++) *(float *)(cls + g_super[k].off) = g_super[k].v;
    if (!on && i < g_nkept) {
        memcpy(block, g_kept[i].own, BLOCK);
        g_kept[i] = g_kept[--g_nkept];
        ml_log("superhammer: off, the breaker's own values back");
    }
}

// The chisel's axis of the excavator whose breaker point (moved out by reach) is p: its point and unit direction.
static int chisel(uintptr_t site, uintptr_t cls, const double *p, double tip[3], float dir[3]) {
    uintptr_t v = *(uintptr_t *)(site + SITE_EXCAVATORS), *m0 = v ? *(uintptr_t **)v : 0;
    float reach = *(float *)(cls + REACH), best = 1;   // within 1 m: the call is for this one
    int found = 0;
    for (uintptr_t *m = m0; m && m < m0 + ml_vec_n(v, sizeof *m); m++) {
        if (!*m) continue;   // a slot the game left empty: it skips those too
        uintptr_t t = ((uintptr_t (*)(uintptr_t))(TOOL + ml_slide()))(*m);
        if (!t || *(uintptr_t *)(t + CLASS_TOOL) != cls) continue;
        const float *z = (const float *)(t + TOOL_AXES + 32);
        const double *o = (const double *)(t + TOOL_AT);
        float n = sqrtf(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]), lip = *(float *)(cls + LIP);
        if (n < 1e-6f) continue;
        double q[3];
        for (int k = 0; k < 3; k++) q[k] = o[k] + z[k] * lip;
        float d = 0;
        for (int k = 0; k < 3; k++) d += (float)((q[k] + z[k] / n * reach - p[k]) * (q[k] + z[k] / n * reach - p[k]));
        if (sqrtf(d) >= best) continue;
        best = sqrtf(d), found = 1;
        for (int k = 0; k < 3; k++) tip[k] = q[k], dir[k] = z[k] / n;
    }
    return found;
}

// Of what the game found, the rock nearest (either kind), its distance in *d.
static uintptr_t nearest(const Found *f, float *d) {
    if (f->big && (!f->small || f->d_big <= f->d_small)) return *d = f->d_big, f->big;
    if (f->small) return *d = f->d_small, f->small;
    return 0;
}

static Found my_search(uintptr_t site, const double *p, const float *hammer) {
    uintptr_t cls = (uintptr_t)hammer - HAMMER;
    int on = superhammer_on && !g_off;
    tune(cls, on);
    Found f = real_search(site, p, hammer);
    if (!on) return f;
    float d = 0;
    uintptr_t rock = nearest(&f, &d);
    double tip[3];
    float dir[3];
    if (!rock && chisel(site, cls, p, tip, dir)) {
        // along the chisel, its side: the search's reach as the distance from the axis that counts
        float h[0x60 / 4];
        memcpy(h, hammer, sizeof h);
        for (size_t k = 0; k < sizeof TOUCH / sizeof *TOUCH && !rock; k++) {
            float b = TOUCH[k].back;
            double q[4] = {tip[0] - dir[0] * b, tip[1] - dir[1] * b, tip[2] - dir[2] * b, 0};
            h[(REACH - HAMMER) / 4] = TOUCH[k].side;
            Found s = real_search(site, q, h);
            rock = nearest(&s, &d);
            if (rock && g_debug) ml_log("superhammer: side touch %.2f m behind the point", b);
        }
        d = d > 0 ? 0 : d;   // a touch, as the point's: the tick works on it now
    }
    if (rock && g_debug)
        ml_log("superhammer: %.3f s rock %u, %.3f m3, %.3f m off", clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1e9,
               *(uint32_t *)rock, *(double *)(rock + 0x20), d);
    f.big = rock, f.small = 0, f.d_big = d, f.d_small = 1e9f;
    return f;
}

// Dozers, rollers and excavators. Where a machine touches: points m to its right, ahead (from its pose) and above the
// ground under them, each with the distance from it that counts as a touch (reaching a little past the machine).
typedef struct { float right, ahead, up, reach; } Touch;
#define N(t) (sizeof t / sizeof *t)
// Dozers: their whole body and blade, as boxes in the machine's own frame (ahead along its facing, tilted with it, up
// from its pose) filled with points 0.8 m apart, each a touch within 0.5 m: wherever a dozer meets a rock or rock
// ground, whatever its blade's angle. From, to ahead; half its width; from, to up.
typedef struct { float a0, a1, half, u0, u1; } Box;
// The game's dozer (dozer.toml): tracks 1.08 m out, 0.84 m wide, 3.6 m long, its pose 0.98 m over their bottom, its
// cab 2.2 m up; the blade, from its lowest point, 4.08 m wide, 1.26 m high, angled up to 24 degrees.
static const Box DOZER_BODY = {-2.2f, 2.0f, 1.5f, -0.6f, 1.6f}, DOZER_BLADE = {-1.0f, 0.8f, 2.4f, 0.15f, 1.4f};
// The big mod dozers (Bulldozer D11, Dozer XL: format 2, so none of the game's dozers; dozer_d11.toml, dozer_xl.toml):
// tracks 2.7 m wide and 5.4 m long, the pose 1.47 m over them; the blade 6.12 m wide, 1.8 m high, 4.26 m ahead.
static const Box BIG_BODY = {-3.0f, 3.0f, 1.6f, -1.05f, 2.0f}, BIG_BLADE = {3.4f, 6.0f, 3.5f, -1.3f, 1.0f};
// A roller's pose is its rear frame's: its drum is ahead, its front at about 4.5 m.
static const Touch BODY_ROLLER[] = {{-0.6f, -1.4f, 0.5f, 0.6f}, {0.6f, -1.4f, 0.5f, 0.6f}, {-0.6f, -0.4f, 0.5f, 0.6f}, {0.6f, -0.4f, 0.5f, 0.6f},
                                    {-0.6f, 0.6f, 0.5f, 0.6f}, {0.6f, 0.6f, 0.5f, 0.6f}, {-0.6f, 1.6f, 0.5f, 0.6f}, {0.6f, 1.6f, 0.5f, 0.6f},
                                    {-0.6f, 2.6f, 0.5f, 0.6f}, {0.6f, 2.6f, 0.5f, 0.6f}, {-0.6f, 3.6f, 0.5f, 0.6f}, {0.6f, 3.6f, 0.5f, 0.6f},
                                    {-0.6f, 4.5f, 0.5f, 0.6f}, {0.6f, 4.5f, 0.5f, 0.6f}};
// An excavator's tracks (excavator.toml: at 1.27 m each side, 0.93 m wide, about 5 m long), a square of points: its
// facing may be the house's, slewed.
static const Touch BODY_EXCAVATOR[] = {{-1.4f, -1.6f, 0.5f, 0.9f}, {0, -1.6f, 0.5f, 0.9f}, {1.4f, -1.6f, 0.5f, 0.9f},
                                       {-1.4f, 0, 0.5f, 0.9f},     {0, 0, 0.5f, 0.9f},     {1.4f, 0, 0.5f, 0.9f},
                                       {-1.4f, 1.6f, 0.5f, 0.9f},  {0, 1.6f, 0.5f, 0.9f},  {1.4f, 1.6f, 0.5f, 0.9f}};

typedef struct { double x, y, z; uint64_t w; } Edge;   // returned through x8, as the game's
static void (*blast)(uintptr_t site, const double *p, const uint8_t *options, float radius);
static Edge (*blade_edge)(uintptr_t dozer);

static int listed(uintptr_t site, size_t list, uintptr_t m) {
    uintptr_t v = *(uintptr_t *)(site + list);
    for (size_t i = 0, n = v ? ml_vec_n(v, sizeof m) : 0; i < n; i++)
        if ((*(uintptr_t **)v)[i] == m) return 1;
    return 0;
}

static const char *name_of(uintptr_t m) {   // a std::string at +8, libc++'s alternate layout
    const uint8_t *s = (const uint8_t *)(m + 8);
    const char *name = s[23] & 0x80 ? *(const char **)s : (const char *)s;
    return name ? name : "";
}

// This step's points where machines touch, world, each with its reach; and the dozers' points that bite rock ground.
typedef struct { double at[3]; float reach; uintptr_t m; } Point;
#define MAXPTS 2048
static Point g_pts[MAXPTS];
static int g_npts;
typedef struct { double at[3]; } Face;
static Face g_faces[MAXPTS];
static int g_nfaces;
static double g_centers[32][3];   // the machines touching, for a first look at each rock
static int g_ncenters;

static void points(uintptr_t site, uintptr_t m, const float f[3], const double at[3], int on_ground, const Touch *t, size_t n) {
    float k = sqrtf(f[0] * f[0] + f[2] * f[2]);
    if (k < 1e-3f) return;
    float fx = f[0] / k, fz = f[2] / k;   // ahead; to the right is (-fz, fx)
    for (size_t i = 0; i < n && g_npts < MAXPTS; i++) {
        Point *q = &g_pts[g_npts++];
        q->at[0] = at[0] - fz * t[i].right + fx * t[i].ahead;
        q->at[2] = at[2] + fx * t[i].right + fz * t[i].ahead;
        q->at[1] = (on_ground ? ml_ground(site, (float)q->at[0], (float)q->at[2]) : at[1]) + t[i].up;
        q->reach = t[i].reach, q->m = m;
    }
}

static int steps(float from, float to, float most) { return (int)ceilf((to - from) / most - 1e-3f) + 1; }

// Ground is bitten only over `floor` (a little over the tracks' bottom): a dozer goes through a wall, never down.
static void box(uintptr_t m, const float f[3], const double at[3], const Box *b, int biting, double floor) {
    float k = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]), h = sqrtf(f[0] * f[0] + f[2] * f[2]);
    if (k < 1e-3f || h < 1e-3f) return;
    float A[3] = {f[0] / k, f[1] / k, f[2] / k}, R[3] = {-f[2] / h, 0, f[0] / h};
    float U[3] = {R[1] * A[2] - R[2] * A[1], R[2] * A[0] - R[0] * A[2], R[0] * A[1] - R[1] * A[0]};
    if (U[1] < 0) U[0] = -U[0], U[1] = -U[1], U[2] = -U[2];
    int na = steps(b->a0, b->a1, 0.8f), nr = steps(-b->half, b->half, 0.8f), nu = steps(b->u0, b->u1, 0.6f);
    for (int i = 0; i < na; i++)
        for (int j = 0; j < nr; j++)
            for (int l = 0; l < nu && g_npts < MAXPTS; l++) {
                float a = b->a0 + (b->a1 - b->a0) * i / (na - 1), r = -b->half + 2 * b->half * j / (nr - 1);
                float u = b->u0 + (b->u1 - b->u0) * l / (nu - 1);
                Point *q = &g_pts[g_npts++];
                for (int c = 0; c < 3; c++) q->at[c] = at[c] + a * A[c] + r * R[c] + u * U[c];
                q->reach = 0.5f, q->m = m;
                if (biting && q->at[1] > floor) memcpy(g_faces[g_nfaces++].at, q->at, sizeof q->at);
            }
}

static int (*kind_at)(uintptr_t site, const double p[4], double out[4]);
static uint32_t (*hard_mask)(uintptr_t materials), (*rock_mask)(uintptr_t materials);

static int hard(uintptr_t site, const double at[3]) {   // as the hammer's tick classes it: hard or rock
    double p[4] = {at[0], at[1], at[2], 0}, out[4];
    int k = kind_at(site, p, out);
    if (k < 0 || k > 31) return 0;
    return ((hard_mask(site + MATERIALS) | rock_mask(site + MATERIALS)) >> k) & 1;
}

// The ground within 1 m of `at` breaks to gravel: the hammer's bite of hard ground (its tick's options, its wall check
// off).
static void bite(uintptr_t site, const double at[3]) {
    uint8_t o[0x420] = {0};
    *(float *)(o + 0x08) = g_super[3].v;   // piece_volume: gravel; nothing thrown
    o[0x24] = 1;                           // the ground
    o[0x35] = 1;                           // hard
    *(float *)(o + 0x38) = 1e9f;           // the smallest piece, as the hammer's split_piece_min^3: all gravel
    double q[4] = {at[0], at[1], at[2], 0};
    blast(site, q, o, 1.0f);
}

// A rock's body in the physics world: its axes, then its place (doubles at +0x40). Returned through x8.
typedef struct { float axes[4][4]; double at[4]; uint8_t more[0x40]; } Body;
static Body (*body_of)(uintptr_t world, uint32_t id);

// The rock at `at` crumbles to gravel: the hammer's own break, rocks only (no ground bitten).
static void crumble(uintptr_t site, const double at[3]) {
    uint8_t o[0x420] = {0};
    *(float *)(o + 0x00) = 0.05f;          // throw_share
    *(float *)(o + 0x08) = g_super[3].v;   // piece_volume: gravel
    o[0x34] = 1, o[0x35] = 1;              // rocks, as the hammer's break of one
    double q[4] = {at[0], at[1], at[2], 0};
    blast(site, q, o, 0.01f);
}

// A machine that faults while read (a crash on a player's big site that the test copy did not show) is left out from
// then on, logged, instead of taking the game down: SIGSEGV and SIGBUS are caught on this thread while machines are read.
static sigjmp_buf g_jump;
static pthread_t g_thread;
static volatile int g_guarded;
static struct sigaction g_old_segv, g_old_bus;
static uintptr_t g_bad[32];
static int g_nbad;

static void on_fault(int sig, siginfo_t *si, void *ctx) {
    if (g_guarded && pthread_equal(pthread_self(), g_thread)) siglongjmp(g_jump, 1);
    struct sigaction *o = sig == SIGBUS ? &g_old_bus : &g_old_segv;   // not ours: the game's own handler
    if (o->sa_flags & SA_SIGINFO) o->sa_sigaction(sig, si, ctx);
    else if (o->sa_handler != SIG_DFL && o->sa_handler != SIG_IGN) o->sa_handler(sig);
    else signal(sig, SIG_DFL), raise(sig);
}

static int bad(uintptr_t m) {
    for (int i = 0; i < g_nbad; i++)
        if (g_bad[i] == m) return 1;
    return 0;
}

static volatile int g_stage;   // what was being read when a machine faulted, for the log
static void step(uintptr_t site) {
    if (!superhammer_on || g_off || !blast || !body_of) return;
    size_t n0;
    uintptr_t *volatile ms = ml_machines(site, &n0);
    volatile size_t n = n0;
    g_npts = 0, g_nfaces = 0, g_ncenters = 0;
    static unsigned tick;
    int biting = kind_at && hard_mask && rock_mask && tick++ % 3 == 0;   // ponytail: 20 a second at most
    struct sigaction sa = {0};
    sa.sa_sigaction = on_fault, sa.sa_flags = SA_SIGINFO, sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &g_old_segv), sigaction(SIGBUS, &sa, &g_old_bus);
    g_thread = pthread_self();
    volatile size_t i = 0;
    if (sigsetjmp(g_jump, 1)) {   // machine i faulted
        g_guarded = 0;
        if (g_nbad < 32) g_bad[g_nbad++] = ms[i];
        ml_log("superhammer: machine %zu (%p, at %d) could not be read, left out of destruction mode", (size_t)i, (void *)ms[i], g_stage);
        i++;
    }
    for (; i < n; i++) {
        uintptr_t m = ms[i];
        if (!m || bad(m)) continue;
        g_guarded = 1;
        double p[3];
        g_stage = 0;
        const char *name = name_of(m);
        int dozer = listed(site, SITE_DOZERS, m), excavator = listed(site, SITE_EXCAVATORS, m);
        int big = strstr(name, "dozer_d11") || strstr(name, "dozer_xl");
        int roller = strstr(name, "compactor") || strstr(name, "roller");
        if (!dozer && !excavator && !big && !roller) continue;
        float f[3];
        g_stage = 1, ml_pose(m, p);
        g_stage = 2, ml_forward(m, f);
        g_stage = 3;
        if (g_ncenters < 32) memcpy(g_centers[g_ncenters++], p, sizeof p);
        if (dozer) {
            double floor = p[1] - 0.98 + 0.3;
            box(m, f, p, &DOZER_BODY, biting, floor);
            Edge e = blade_edge ? blade_edge(m) : (Edge){NAN, NAN, NAN, 0};
            double at[3] = {e.x, e.y, e.z};
            if (isfinite(e.x) && isfinite(e.y) && isfinite(e.z) && fabs(e.x - p[0]) + fabs(e.z - p[2]) < 10)
                box(m, f, at, &DOZER_BLADE, biting, floor);
        } else if (big) {
            double floor = p[1] - 1.47 + 0.3;
            box(m, f, p, &BIG_BODY, biting, floor);
            box(m, f, p, &BIG_BLADE, biting, floor);
        }
        else if (excavator)
            points(site, m, f, p, 1, BODY_EXCAVATOR, N(BODY_EXCAVATOR));
        else
            points(site, m, f, p, 1, BODY_ROLLER, N(BODY_ROLLER));
    }
    g_guarded = 0;
    sigaction(SIGSEGV, &g_old_segv, 0), sigaction(SIGBUS, &g_old_bus, 0);
    int nb = 0, nc = 0;   // bites, and grounds classed (a dozer in a dirt cut: many points in ground, none hard)
    for (int j = 0; j < g_nfaces && nb < 4 && nc < 32; j++) {
        const double *q = g_faces[j].at;
        if (ml_ground(site, (float)q[0], (float)q[2]) <= q[1]) continue;
        if (nc++, !hard(site, q)) continue;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        bite(site, q), nb++;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (g_debug)
            ml_log("superhammer: a dozer bites the ground at %.2f %.2f %.2f (%.0f ms)", q[0], q[1], q[2],
                   (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
    }
    if (!g_npts) return;
    // ponytail: every rock each step while a dozer or roller is about; a grid of them if big sites stutter
    double hit[16][3];
    int nh = 0;
    uintptr_t b = *(uintptr_t *)(site + SITE_ROCKS), e = b + ml_vec_n(site + SITE_ROCKS, ROCK_SIZE) * ROCK_SIZE;
    for (uintptr_t r = b; r && r < e && nh < 16; r += ROCK_SIZE) {
        Body body = body_of(site + WORLD, *(uint32_t *)r);
        float size = 0.6f * cbrtf((float)*(double *)(r + 0x20));   // about its half size
        int near = 0;
        for (int c = 0; c < g_ncenters && !near; c++) {
            double dx = body.at[0] - g_centers[c][0], dz = body.at[2] - g_centers[c][2];
            near = dx * dx + dz * dz < (8 + size) * (8 + size);
        }
        if (!near) continue;
        for (int j = 0; j < g_npts; j++) {
            double dx = body.at[0] - g_pts[j].at[0], dy = body.at[1] - g_pts[j].at[1], dz = body.at[2] - g_pts[j].at[2];
            float t = g_pts[j].reach + size;
            if (dx * dx + dy * dy + dz * dz > t * t) continue;
            if (g_debug)
                ml_log("superhammer: %.15s touches rock %u (%.3f m3) at %.2f %.2f %.2f", (const char *)g_pts[j].m + 8,
                       *(uint32_t *)r, *(double *)(r + 0x20), body.at[0], body.at[1], body.at[2]);
            memcpy(hit[nh++], body.at, sizeof hit[0]);
            break;
        }
    }
    for (int i = 0; i < nh; i++) crumble(site, hit[i]);   // after the walk: a break changes the rocks' vector
}

ML_MOD_SWITCHED(int on) {
    g_off = !on;
    superhammer_live = on && real_search;
    for (int i = g_nkept; i-- > 0;) tune(g_kept[i].cls, 0);
}

ML_MOD_START(const char *dir) {
    (void)dir;
    g_debug = getenv("SUPERHAMMER_DEBUG") != 0;
    superhammer_on = getenv("SUPERHAMMER") != 0;
    if (getenv("SUPERHAMMER_PIECE")) g_super[3].v = strtof(getenv("SUPERHAMMER_PIECE"), 0);   // tests
    if (ml_game_build() != ML_GAME_35805539 && ml_game_build() != ML_GAME_CF5E3BC2) {
        ml_log("superhammer: not this game build, off");
        return;
    }
    if (ml_hook(SEARCH + ml_slide(), SEARCH_CODE, (void *)my_search, (void **)&real_search)) {
        ml_log("superhammer: no hook, off");
        return;
    }
    superhammer_live = 1;
    if (!memcmp((const void *)(BLAST + ml_slide()), BLAST_CODE, 16)) {
        blast = (void (*)(uintptr_t, const double *, const uint8_t *, float))(BLAST + ml_slide());
        if (!memcmp((const void *)(BODY + ml_slide()), BODY_CODE, 16)) body_of = (Body (*)(uintptr_t, uint32_t))(BODY + ml_slide());
        if (!memcmp((const void *)(BLADE_EDGE + ml_slide()), ML_GAME_VALUE(EDGE_CODE, EDGE_CODE, EDGE_CODE, EDGE_CF5E), 16)) blade_edge = (Edge (*)(uintptr_t))(BLADE_EDGE + ml_slide());
        if (!memcmp((const void *)(KIND + ml_slide()), KIND_CODE, 16) && !memcmp((const void *)(HARD_MASK + ml_slide()), ML_GAME_VALUE(HARD_CODE, HARD_CODE, HARD_CODE, HARD_CF5E), 16) &&
            !memcmp((const void *)(ROCK_MASK + ml_slide()), ML_GAME_VALUE(ROCK_CODE, ROCK_CODE, ROCK_CODE, ROCK_CF5E), 16)) {
            kind_at = (int (*)(uintptr_t, const double *, double *))(KIND + ml_slide());
            hard_mask = (uint32_t (*)(uintptr_t))(HARD_MASK + ml_slide());
            rock_mask = (uint32_t (*)(uintptr_t))(ROCK_MASK + ml_slide());
        }
        ml_on_site_step(step);   // after the site's step, on its thread: nothing else moves machines or rocks then
    } else
        ml_log("superhammer: the rock break is not where it was: dozers and rollers stay as they are");
    ml_log("superhammer: ready (switch it in the Mac Mod Loader window, key 0)");
}
