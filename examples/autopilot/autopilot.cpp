// Autopilot, a code mod: road networks of sticks, and haul jobs that machines work on their own over them.
//
// Key 0 opens its window, with the mouse pointer free (hold the right button to look around). There:
// - Road networks, each in its colour: pick one to edit it in the world. A click on the ground sets a stick, joined to
//   the selected one; a click on a stick selects it, or joins it to the selected one; shift click on the ground moves
//   the selected stick there; holding the button on a stick or a stretch removes it.
// - Jobs. "Haul material": a load stick and an unload stick, striped in the job's colour, each driven up to forward
//   or backing up; the machines; the load in tonnes a hauler waits for. Started, each machine is put at the load stick
//   and shuttles: loads, drives over the networks to the unload stick, tips, drives back.
// Each site has its own networks and jobs (autopilot-<site>.txt); the site's name comes from the game's own log.
//
// Dirt Town 0.2.x beta, macOS arm64; docs/REVERSE_ENGINEERING.md, "Machines", says how it was found. Every machine
// class has a vtable; slot 0x18 is step(machine, ctx, const Input *, dt), one tick with the driver's input record.
// The autopilot puts its own step there: for the machines it drives it changes the record before the class's step
// reads it.
#include "macloader.h"
#include "imgui.h"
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
#define HAULER_PAYLOAD 0x13ac   // hauler: float, kg in the bed (the game's "hauler tip .. payload_kg" debug line)

#define DEC 2.0f             // m/s²: how hard it plans to slow down before a bend or a stop
#define REV_MAX 2.5f         // m/s backing up
#define ENTRY_MAX 80.0f      // m: a stick or machine farther than this from every network stick drives straight
#define TURN_ROOM 10.0f      // m: beyond the network stick a machine turns on before it backs up to a job's stick
#define CLEAR 8.0f           // m: another of the jobs' machines this close to a load stick has it taken
#define POLE 2.2f            // m: a stick's height
#define MAX_NETS 16
#define MAX_NODES 2048
#define MAX_LINKS 4096
#define MAX_JOBS 32
#define MAX_DRIVES 32
#define MAX_PATH 512
#define TIP_TICKS 780        // tipping: bed up 4 s, roll ahead with it up 4 s (the rest slides off), down 5 s

typedef uint64_t (*StepFn)(void *, void *, void *, double);
struct Net { char name[32]; float col[3]; };
struct Node { float x, y, z; int net; };
struct Link { int a, b; unsigned char g[2]; };   // g[0] a to b, g[1] b to a: 0 no, 1 forward, 2 backed up
struct Stick { float x, y, z; int set, back; };   // a job's stick; back: driven up to backing up
struct Job { char name[32]; float col[3]; int paused; float fill_t; Stick st[2]; };   // st[0] load, st[1] unload
struct Way { float x, z; int rev; };              // a planned point; rev: the stretch to it is backed up
enum { SPAWN, TO_LOAD, LOADING, TO_UNLOAD, TIPPING };
struct Drive {                                    // a machine working a job
    uintptr_t m;
    int idx, job, phase, go, replan;              // idx: its place in the site's machines, to find it again
    Way path[MAX_PATH];
    int np, i, prv, wait, turn, full;             // path point approached and the one before; ticks at a stick
    float px, pz, travel, ix, iz;                 // last position, throttle integral, sideways correction
    char status[96];
};

static Net nets[MAX_NETS];
static Node nodes[MAX_NODES];
static Link links[MAX_LINKS];
static Job jobs[MAX_JOBS];
static Drive drives[MAX_DRIVES];
static int nnet, nn, nl, nj, nd;

static char g_dir[1024], g_site_name[64];   // g_site_name: "" until the game's log names the site
static uintptr_t g_site, g_cur;             // g_cur: the machine the player controls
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
    for (; i < 15 && s[i] > ' ' && s[i] < 127; i++) out[i] = s[i];
    out[i] = 0;
}

// Tonnes in a hauler's bed, -1 for other machines.
static float payload_t(uintptr_t m) {
    char c[16];
    kind(m, c);
    if (strcmp(c, "hauler")) return -1;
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

// ---- the site's networks and jobs: autopilot-<site>.txt ----

static void save(void) {
    char p[1200];
    if (!g_site_name[0]) return;
    snprintf(p, sizeof p, "%s/autopilot-%s.txt", g_dir, g_site_name);
    FILE *f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < nnet; i++)
        fprintf(f, "net %.3f %.3f %.3f %s\n", nets[i].col[0], nets[i].col[1], nets[i].col[2], nets[i].name);
    for (int i = 0; i < nn; i++) fprintf(f, "n %d %.2f %.2f %.2f\n", nodes[i].net, nodes[i].x, nodes[i].y, nodes[i].z);
    for (int i = 0; i < nl; i++) fprintf(f, "l %d %d %d %d\n", links[i].a, links[i].b, links[i].g[0], links[i].g[1]);
    for (int i = 0; i < nj; i++) {
        const Job &j = jobs[i];
        fprintf(f, "job %.3f %.3f %.3f %d %.1f", j.col[0], j.col[1], j.col[2], j.paused, j.fill_t);
        for (int s = 0; s < 2; s++)
            fprintf(f, " %.2f %.2f %.2f %d %d", j.st[s].x, j.st[s].y, j.st[s].z, j.st[s].set, j.st[s].back);
        fprintf(f, " %s\n", j.name);
    }
    // ponytail: a machine is found again by its place in the site's machines; by more if that turns out to move
    for (int i = 0; i < nd; i++) fprintf(f, "m %d %d\n", drives[i].job, drives[i].m ? machine_index(drives[i].m) : drives[i].idx);
    fclose(f);
}

static int add_net(void) {
    if (nnet == MAX_NETS) return -1;
    Net &n = nets[nnet];
    snprintf(n.name, sizeof n.name, "Network %d", nnet + 1);
    memcpy(n.col, PALETTE[nnet % 8], sizeof n.col);
    return nnet++;
}

static int add_job(void) {
    if (nj == MAX_JOBS) return -1;
    Job &j = jobs[nj];
    memset(&j, 0, sizeof j);
    snprintf(j.name, sizeof j.name, "Haul %d", nj + 1);
    memcpy(j.col, PALETTE[(nj + 4) % 8], sizeof j.col);
    j.paused = 1, j.fill_t = 20;
    return nj++;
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
        if (old && nn < MAX_NODES && sscanf(line, "n %f %f %f %d", &v.x, &v.y, &v.z, &t) == 4) v.net = 0, nodes[nn++] = v;
        else if (!old && nn < MAX_NODES && sscanf(line, "n %d %f %f %f", &v.net, &v.x, &v.y, &v.z) == 4 && v.net >= 0 &&
                 v.net < nnet)
            nodes[nn++] = v;
        else if (nl < MAX_LINKS && sscanf(line, "l %d %d %d %d", &a, &b, &g0, &g1) == 4 && a >= 0 && b >= 0 &&
                 a < nn && b < nn && a != b)
            links[nl++] = {a, b, {(unsigned char)g0, (unsigned char)g1}};
        else if (nnet < MAX_NETS && sscanf(line, "net %f %f %f %31[^\n]", &n.col[0], &n.col[1], &n.col[2], n.name) == 4)
            nets[nnet++] = n;
        else if (nj < MAX_JOBS &&
                 sscanf(line, "job %f %f %f %d %f %f %f %f %d %d %f %f %f %d %d %31[^\n]", &j.col[0], &j.col[1],
                        &j.col[2], &j.paused, &j.fill_t, &j.st[0].x, &j.st[0].y, &j.st[0].z, &j.st[0].set,
                        &j.st[0].back, &j.st[1].x, &j.st[1].y, &j.st[1].z, &j.st[1].set, &j.st[1].back, j.name) == 16)
            jobs[nj++] = j;
        else if (nd < MAX_DRIVES && sscanf(line, "m %d %d", &a, &b) == 2 && a >= 0 && a < nj && b >= 0) {
            memset(&drives[nd], 0, sizeof drives[nd]);
            drives[nd].job = a, drives[nd].idx = b, drives[nd].replan = 1;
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
}

// ---- planning: Dijkstra over every network's stretches ----

static float g_dist[MAX_NODES];
static int g_from[MAX_NODES], g_from_rev[MAX_NODES];

static void dijkstra(int start) {
    static char done[MAX_NODES];
    for (int i = 0; i < nn; i++) g_dist[i] = 1e30f, g_from[i] = -1, g_from_rev[i] = 0, done[i] = 0;
    g_dist[start] = 0;
    for (;;) {   // ponytail: O(n²), fine for a few hundred sticks; a heap past that
        int u = -1;
        for (int i = 0; i < nn; i++) if (!done[i] && g_dist[i] < 1e29f && (u < 0 || g_dist[i] < g_dist[u])) u = i;
        if (u < 0) return;
        done[u] = 1;
        for (int i = 0; i < nl; i++) {
            const Link &l = links[i];
            int dir = l.a == u ? 0 : l.b == u ? 1 : -1;
            if (dir < 0 || !l.g[dir]) continue;
            int v = dir ? l.a : l.b, rev = l.g[dir] == 2;
            float c = dxz(nodes[u].x, nodes[u].z, nodes[v].x, nodes[v].z) * (rev ? 3 : 1);
            if (g_from[u] >= 0 && g_from_rev[u] != rev) c += 20;   // a change of gear: a stop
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

static void add_way(Drive &d, float x, float z, int rev) {
    if (d.np && dxz(x, z, d.path[d.np - 1].x, d.path[d.np - 1].z) < 0.5f) return;
    if (d.np < MAX_PATH) d.path[d.np++] = {x, z, rev};
}

// The way from x, z to a job's stick: off the stick it stands at (from; 0 when it stands elsewhere) to the network,
// over it, and onto the stick: forward, or past the network stick nearest it and back up from there. Straight where
// there is no network near. 0 when the networks do not join the two.
static int plan(Drive &d, float x, float z, float yaw, const Stick *from, const Stick &to) {
    d.np = 0;
    add_way(d, x, z, 0);
    int a = from ? nearest_node(from->x, from->z, ENTRY_MAX) : entry_node(x, z, yaw);
    int b = nearest_node(to.x, to.z, ENTRY_MAX);
    if (a >= 0) add_way(d, nodes[a].x, nodes[a].z, from && !from->back);   // off a stick driven onto forward: back out
    if (a >= 0 && b >= 0) {
        dijkstra(a);
        if (b != a && g_from[b] < 0) return 0;
        static int seq[MAX_NODES];
        int n = 0;
        for (int k = b; k != a && n < MAX_NODES; k = g_from[k]) seq[n++] = k;
        while (n--) add_way(d, nodes[seq[n]].x, nodes[seq[n]].z, g_from_rev[seq[n]]);
    }
    if (to.back) {   // turn beyond the stick before it (the network's, else one 12 m short), then back up
        Way last = d.path[d.np - 1];
        float bx = b >= 0 ? nodes[b].x : last.x, bz = b >= 0 ? nodes[b].z : last.z;
        float ux = bx - to.x, uz = bz - to.z, l = hypotf(ux, uz);
        if (l < 1) ux = 0, uz = 1, l = 1;
        if (b < 0) bx = to.x + ux / l * 12, bz = to.z + uz / l * 12;
        add_way(d, bx, bz, 0);
        add_way(d, bx + ux / l * TURN_ROOM, bz + uz / l * TURN_ROOM, 0);
        add_way(d, bx, bz, 1);
        add_way(d, to.x, to.z, 1);
    } else add_way(d, to.x, to.z, 0);
    d.i = d.np > 1 ? 1 : 0, d.prv = 0, d.wait = 0, d.travel = 0, d.turn = 0, d.ix = d.iz = 0, d.px = x, d.pz = z;
    return 1;
}

// Where a machine stands at a stick: on it, facing the way it drove up (away from the network stick nearest, or the
// other stick of the job, when driven up forward).
static float stick_yaw(const Stick &s, const Stick &other) {
    int b = nearest_node(s.x, s.z, ENTRY_MAX);
    float fx = b >= 0 ? nodes[b].x : other.x, fz = b >= 0 ? nodes[b].z : other.z;
    float yaw = atan2f(s.x - fx, s.z - fz);
    return s.back ? wrap(yaw + (float)M_PI) : yaw;
}

// ---- driving ----

// How fast it may be at path point k: 0 at the end and where the gear changes, else what the bend there allows.
static float point_speed(const Drive &d, int k) {
    if (k >= d.np - 1 || d.path[k + 1].rev != d.path[k].rev) return 0;
    if (k == 0) return 1e9f;
    Way p = d.path[k - 1], q = d.path[k], r = d.path[k + 1];
    float ab = dxz(p.x, p.z, q.x, q.z), bc = dxz(q.x, q.z, r.x, r.z), ca = dxz(r.x, r.z, p.x, p.z);
    float cross = fabsf((q.x - p.x) * (r.z - p.z) - (q.z - p.z) * (r.x - p.x));
    float kap = ab * bc * ca > 1e-3f ? 2 * cross / (ab * bc * ca) : 0;   // 1 / radius
    return kap > 1e-4f ? sqrtf(2.5f * s_curve / kap) : 1e9f;   // 2.5 m/s² sideways at curve_speed 1
}

static int taken(const Stick &s, const Drive &self) {
    for (int i = 0; i < nd; i++) {
        if (!drives[i].m || drives[i].m == self.m) continue;
        Pose p = pose(drives[i].m);
        if (dxz((float)p.x, (float)p.z, s.x, s.z) < CLEAR) return 1;
    }
    return 0;
}

static void leg(Drive &d, int phase) {   // on from the stick it stands at to the job's other stick
    const Job &j = jobs[d.job];
    Pose p = pose(d.m);
    const Stick &from = j.st[phase == TO_UNLOAD ? 0 : 1], &to = j.st[phase == TO_UNLOAD ? 1 : 0];
    d.phase = phase;
    if (!plan(d, (float)p.x, (float)p.z, ml_yaw(d.m), &from, to)) {
        snprintf(d.status, sizeof d.status, "no road between the sticks");
        d.np = 0, d.replan = 1;
    }
}

static void arrived(Drive &d) {
    d.np = 0;
    if (d.phase == TO_LOAD) d.phase = LOADING, d.full = 0, d.go = 0;
    else if (d.phase == TO_UNLOAD) d.phase = TIPPING, d.wait = TIP_TICKS;
}

// One tick of a machine at work: follows the planned path stretch by stretch: steers at a point a few metres along
// the path ahead of where the machine is level with it (pure pursuit), plus a slow correction for any steady offset
// beside the path; picks the speed from the bends, gear changes and the end ahead, braking DEC for them in time.
// Loading and tipping at the sticks; brakes while paused or waiting.
static void drive(Drive &d, uint8_t *in) {
    const Job &j = jobs[d.job];
    Pose p = pose(d.m);
    float x = (float)p.x, z = (float)p.z, y = ml_yaw(d.m), dt = (float)g_dt;
    float v = dxz(x, z, d.px, d.pz) / dt;
    d.px = x, d.pz = z;
    float throttle = 0, steer = 0, brake = 1, lift = 0;
    int hold = 1;   // standing: handbrake on

    if (j.paused || d.phase == SPAWN || !j.st[0].set || !j.st[1].set) {
    } else if (d.phase == LOADING) {   // until the bed holds the load asked for (2 s on end), or Drive on
        float t = payload_t(d.m);
        d.full = j.fill_t > 0 && t >= j.fill_t ? d.full + 1 : 0;
        if (t >= 0 && j.fill_t > 0) snprintf(d.status, sizeof d.status, "loading %.1f of %.0f t", t, j.fill_t);
        else if (t >= 0) snprintf(d.status, sizeof d.status, "loading %.1f t, until Drive on", t);
        else snprintf(d.status, sizeof d.status, "at the load stick, until Drive on");
        if (d.full > 120 || d.go) d.go = 0, leg(d, TO_UNLOAD);
    } else if (d.phase == TIPPING) {
        lift = d.wait > 300 ? 1 : -1;
        if (d.wait <= TIP_TICKS - 240 && d.wait > 300) brake = 0, hold = 0, throttle = v < 1 ? 0.35f : 0;
        snprintf(d.status, sizeof d.status, "tipping");
        if (--d.wait <= 0) leg(d, TO_LOAD);
    } else if (d.np > 1) {
        float s = 0;
        for (int guard = 0; guard < 64 && d.np; guard++) {
            Way b = d.path[d.i];
            int last = d.i == d.np - 1, change = !last && d.path[d.i + 1].rev != b.rev;
            float near = dxz(x, z, b.x, b.z), tol = last || change ? 1.5f : 1;
            Way a = d.path[d.prv];
            float dx = b.x - a.x, dz = b.z - a.z, l2 = dx * dx + dz * dz;
            s = l2 > 1e-4f ? ((x - a.x) * dx + (z - a.z) * dz) / l2 : 1;
            if ((s < 1 || ((last || change) && v > 0.6f)) && near > tol) break;
            if (last) { arrived(d); break; }
            if (change) d.ix = d.iz = 0, d.turn = 0;
            d.prv = d.i++, s = 0;
        }
        const Stick &ls = j.st[0];
        if (d.np && d.phase == TO_LOAD && dxz(x, z, ls.x, ls.z) < 30 && taken(ls, d)) {
            snprintf(d.status, sizeof d.status, "waiting: the load stick is taken");
        } else if (d.np) {
            hold = 0;
            int rev = d.path[d.i].rev;
            float hy = rev ? wrap(y + (float)M_PI) : y;   // the way it moves
            float look = 4 + 0.35f * v;
            Way a = d.path[d.prv];
            float tx, tz, sc = clampf(s, 0, 1), cx = a.x + (d.path[d.i].x - a.x) * sc, cz = a.z + (d.path[d.i].z - a.z) * sc;
            float left = look;
            // A steady offset beside the path (the machine steers other than the gain assumes): aim that much further
            // out, slowly, and let it fade on straights.
            d.ix += (cx - x) * 0.3f * dt, d.iz += (cz - z) * 0.3f * dt;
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
            else tx = d.path[k].x, tz = d.path[k].z;
            tx += d.ix, tz += d.iz;
            float dist = fmaxf(dxz(x, z, tx, tz), 1.0f);
            float err = wrap(atan2f(tx - x, tz - z) - hy);
            if (!rev && fabsf(err) > 1.6f) {   // well off to the side or behind: one full turn, its way kept
                if (!d.turn) d.turn = err > 0 ? 1 : -1;
                steer = (float)-d.turn;
            } else {
                d.turn = 0;
                // pure pursuit: curvature 2 sin(err) / distance; backing up, the same steering turns the other way
                steer = clampf((rev ? 1 : -1) * s_steer * 2 * sinf(err) / dist, -1, 1);
            }
            float want = rev ? REV_MAX : s_max_kmh / 3.6f;
            float ahead = dxz(x, z, d.path[d.i].x, d.path[d.i].z);
            for (int q = d.i; q < d.np && ahead < v * v / (2 * DEC) + 20; q++) {
                float ps = point_speed(d, q);
                want = fminf(want, sqrtf(ps * ps + 2 * DEC * ahead));
                if (ps == 0) break;
                if (q + 1 < d.np) ahead += dxz(d.path[q].x, d.path[q].z, d.path[q + 1].x, d.path[q + 1].z);
            }
            if (fabsf(err) > 0.6f) want = fminf(want, 2.5f);   // well off the line or turning round: slowly
            d.travel = clampf(d.travel + 0.3f * (want - v) * dt, 0, 1);
            throttle = clampf(d.travel + 0.25f * (want - v), 0, 1);
            brake = clampf(0.4f * (v - want - 0.3f), 0, 1);
            if (brake > 0.3f) d.travel = 0, throttle = 0;
            if (rev) throttle = -throttle;
            snprintf(d.status, sizeof d.status, "%s %s  %.0f km/h", rev ? "backing to" : "to",
                     d.phase == TO_LOAD ? "load" : "unload", v * 3.6f);
        }
    } else if (!d.replan && (d.phase == TO_LOAD || d.phase == TO_UNLOAD)) arrived(d);   // planned where it stands
    float tl = clampf(throttle - steer, -1, 1), tr = clampf(throttle + steer, -1, 1), hb = hold ? 1.0f : 0.0f;
    memcpy(in + IN_THROTTLE, &throttle, 4);
    memcpy(in + IN_STEER, &steer, 4);
    memcpy(in + IN_LIFT, &lift, 4);
    memcpy(in + IN_BRAKE, &brake, 4);
    memcpy(in + IN_HANDBRAKE, &hb, 4);
    memcpy(in + IN_TRACK_L, &tl, 4);
    memcpy(in + IN_TRACK_R, &tr, 4);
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
            drive(drives[i], in);
            return orig(m, ctx, in, dt);
        }
    return orig(m, ctx, input, dt);
}

static void hook_vtable(void **v) {
    for (int i = 0; i < g_nvt; i++) if (g_vts[i].vt == v) return;
    if (g_nvt == 64) return;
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
    if (at < 0) d.m = d.idx >= 0 && (size_t)d.idx < n && b[d.idx] && !ml_is_walker(b[d.idx]) ? b[d.idx] : 0;
    else d.idx = at;
    if (!d.m) { snprintf(d.status, sizeof d.status, "machine not found"); return; }
    if (d.m == g_cur) { snprintf(d.status, sizeof d.status, "you sit in it"); d.replan = 1; return; }
    if (!j.st[0].set || !j.st[1].set) { snprintf(d.status, sizeof d.status, "place the load and unload sticks"); return; }
    if (j.paused) { snprintf(d.status, sizeof d.status, "paused"); d.replan = 1; return; }
    if (d.phase == SPAWN) {
        if (taken(j.st[0], d)) { snprintf(d.status, sizeof d.status, "waiting: the load stick is taken"); return; }
        float yaw = stick_yaw(j.st[0], j.st[1]);
        if (ml_place(g_site, d.m, j.st[0].x, j.st[0].z, yaw)) { snprintf(d.status, sizeof d.status, "cannot be put there"); return; }
        ml_log("autopilot: %s put at the load stick, yaw %.2f asked, %.2f got", j.name, yaw, ml_yaw(d.m));
        d.phase = LOADING, d.full = 0, d.go = 0, d.replan = 0;
    } else if (d.replan && (d.phase == TO_LOAD || d.phase == TO_UNLOAD)) {
        static int wait;
        if (wait-- > 0) return;
        wait = 60;
        Pose p = pose(d.m);
        if (plan(d, (float)p.x, (float)p.z, ml_yaw(d.m), 0, j.st[d.phase == TO_LOAD ? 0 : 1])) d.replan = 0;
        else snprintf(d.status, sizeof d.status, "no road to the %s stick", d.phase == TO_LOAD ? "load" : "unload");
    } else d.replan = 0;
}

// ---- the site: its name from the game's own log, run.<time>.<pid>.log, "site '<name>' loaded in ..." ----

static int g_tool, g_net = -1, g_sel = -1, g_job_tool = -1, g_job_stick;   // tool 1: editing network g_net; 2: a stick

static void switch_site(const char *name) {
    if (!strcmp(name, g_site_name)) return;
    snprintf(g_site_name, sizeof g_site_name, "%s", name);
    load();
    g_tool = 0, g_sel = -1;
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
        if (sscanf(line, "site '%63[^']' loaded", name) == 1) switch_site(name);
    }
}

static void step(uintptr_t site) {
    g_site = site;
    static int poll;
    if (poll++ % 60 == 0) poll_site();
    size_t n;
    uintptr_t *b = ml_machines(site, &n);
    for (size_t i = 0; i < n; i++) if (b[i]) hook_vtable(*(void ***)b[i]);
    g_cur = ml_controlled(site);
    for (int i = 0; i < nd; i++) work(drives[i]);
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
              "steer_gain = 6       # how hard it steers onto the line: lower if it weaves, higher if it runs wide\n", f);
        fclose(f);
        return;
    }
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " %63[a-z_] = %f", key, &val) == 2) {
            if (!strcmp(key, "max_speed_kmh")) s_max_kmh = clampf(val, 3, 80);
            if (!strcmp(key, "curve_speed")) s_curve = clampf(val, 0.2f, 3);
            if (!strcmp(key, "steer_gain")) s_steer = clampf(val, 1, 20);
        }
    if (f) fclose(f);
}

#ifndef AP_SELFTEST
// ---- the window and the sticks over the world, in Dear ImGui at the end of each of the game's frames ----

extern "C" bool CGEventSourceButtonState(int32_t state, uint32_t button);   // CoreGraphics
static int g_open, g_show = 1, g_gear = -1;
static int g_press = -1, g_press_k, g_press_done;   // what the left button went down on: 0 ground, 1 stick, 2 stretch

static ImU32 col(const float c[3], float a) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], a)); }

static bool screen(float x, float y, float z, ImVec2 &out) {
    double w[3] = {x, y, z};
    float s[2];
    if (!ml_to_screen(w, s)) return false;
    out = ImVec2(s[0], s[1]);
    return true;
}

// The ground under the mouse pointer: along the camera's ray through it to where it first goes below the ground.
static bool pick(ImVec2 mouse, float out[3]) {
    double o[3], d[3];
    float s[2] = {mouse.x, mouse.y};
    if (!g_site || !ml_screen_ray(s, o, d)) return false;
    double lo = 0;
    for (double t = 0.5; t < 800; t += 0.25 + t * 0.01) {
        double x = o[0] + d[0] * t, y = o[1] + d[1] * t, z = o[2] + d[2] * t;
        if (y > ground((float)x, (float)z, -1e9f)) { lo = t; continue; }
        for (int k = 0; k < 12; k++) {   // between lo above and t below
            double m = (lo + t) / 2;
            if (o[1] + d[1] * m > ground((float)(o[0] + d[0] * m), (float)(o[2] + d[2] * m), -1e9f)) lo = m;
            else t = m;
        }
        out[0] = (float)(o[0] + d[0] * t), out[2] = (float)(o[2] + d[2] * t);
        out[1] = ground(out[0], out[2], (float)(o[1] + d[1] * t));
        return true;
    }
    return false;
}

static ImU32 shade(const float c[3], float f, float a) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(fminf(c[0] * f, 1), fminf(c[1] * f, 1), fminf(c[2] * f, 1), a));
}

// A stake as a grade stick stands: 7 cm of wood POLE tall, sized by the camera's perspective, lit from the left, its
// shadow on the ground, marking tape in its colour round the top with a tail of it. Striped (a job's stick): bands
// of the colour and white all the way up. ponytail: drawn over the picture, so a hill does not hide it; in the world
// would mean the game's renderer. Returns its half width on screen, 0 when it is not in view.
static float stake(ImDrawList *dl, float x, float y, float z, const float c[3], bool striped, float a, ImVec2 *base,
                   ImVec2 *top) {
    static const float WOOD[3] = {0.80f, 0.64f, 0.43f}, WHITE[3] = {0.96f, 0.96f, 0.94f};
    ImVec2 b0, t0;
    if (!screen(x, y, z, b0) || !screen(x, y + POLE, z, t0)) return 0;
    float h = fmaxf(hypotf(t0.x - b0.x, t0.y - b0.y), 1);
    float w = clampf(h / POLE * 0.035f, 1.2f, 12);
    ImVec2 u((t0.x - b0.x) / h, (t0.y - b0.y) / h), ax(-u.y * w, u.x * w);   // up the stake; across it, half its width
    auto at = [&](float t) { return ImVec2(b0.x + (t0.x - b0.x) * t, b0.y + (t0.y - b0.y) * t); };
    dl->AddEllipseFilled(b0, ImVec2(w * 3, w * 1.1f), IM_COL32(0, 0, 0, (int)(80 * a)));
    const int bands = striped ? 8 : 1;
    for (int i = 0; i < bands + 1; i++) {   // the wood (or the stripes), then the tape round the top
        float t0_ = striped ? (float)i / bands : i ? 0.78f : 0, t1 = striped ? (float)(i + 1) / bands : i ? 0.94f : 1;
        if (striped && i == bands) break;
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
    if (base) *base = b0;
    if (top) *top = t0;
    return w;
}

static float seg_dist2(ImVec2 p, ImVec2 a, ImVec2 b) {
    float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    float t = l2 > 0 ? clampf(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0, 1) : 0;
    float ex = a.x + dx * t - p.x, ey = a.y + dy * t - p.y;
    return ex * ex + ey * ey;
}

static void draw(ImDrawList *dl, int *hover_kind, int *hover_k) {
    ImVec2 mouse = ImGui::GetIO().MousePos, a, b;
    float best = 14 * 14;
    for (int i = 0; i < nn; i++) nodes[i].y = ground(nodes[i].x, nodes[i].z, nodes[i].y);
    for (int i = 0; i < nl; i++) {   // stretches on the ground; an arrow the way one is backed up
        const Link &l = links[i];
        const Node &na = nodes[l.a], &nb = nodes[l.b];
        if (!screen(na.x, na.y + 0.3f, na.z, a) || !screen(nb.x, nb.y + 0.3f, nb.z, b)) continue;
        ImU32 c = col(nets[na.net].col, 0.85f);
        dl->AddLine(a, b, c, 3);
        ImVec2 m((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        if (l.g[0] == 2 || l.g[1] == 2) {
            ImVec2 d = l.g[0] == 2 ? ImVec2(b.x - a.x, b.y - a.y) : ImVec2(a.x - b.x, a.y - b.y);
            float len = sqrtf(d.x * d.x + d.y * d.y);
            if (len > 20) {
                d = ImVec2(d.x / len * 8, d.y / len * 8);
                dl->AddTriangleFilled(ImVec2(m.x + d.x, m.y + d.y), ImVec2(m.x - d.x - d.y * 0.7f, m.y - d.y + d.x * 0.7f),
                                      ImVec2(m.x - d.x + d.y * 0.7f, m.y - d.y - d.x * 0.7f), c);
            }
        }
        float dx = m.x - mouse.x, dy = m.y - mouse.y;
        if (g_tool == 1 && na.net == g_net && dx * dx + dy * dy < best) best = dx * dx + dy * dy, *hover_kind = 2, *hover_k = i;
    }
    float best_stick = 1e9f;   // a stick before a stretch: within 14 px of it (more for a near, wide one)
    for (int i = 0; i < nn; i++) {
        const Node &n = nodes[i];
        float w = stake(dl, n.x, n.y, n.z, nets[n.net].col, false, 1, &a, &b);
        if (!w || g_tool != 1 || n.net != g_net) continue;
        float d2 = seg_dist2(mouse, a, b), r = w + 14;
        if (d2 < r * r && d2 < best_stick) best_stick = d2, *hover_kind = 1, *hover_k = i;
    }
    for (int i = 0; i < nj; i++)
        for (int s = 0; s < 2; s++) {
            Stick &st = jobs[i].st[s];
            if (!st.set) continue;
            st.y = ground(st.x, st.z, st.y);
            stake(dl, st.x, st.y, st.z, jobs[i].col, true, 1, 0, 0);
            if (screen(st.x, st.y + POLE, st.z, b)) {
                char t[64];
                snprintf(t, sizeof t, "%s %s%s", jobs[i].name, s ? "UNLOAD" : "LOAD", st.back ? " (backing up)" : "");
                dl->AddText(ImVec2(b.x + 8, b.y - 8), col(jobs[i].col, 1), t);
            }
        }
    if (g_open)   // the planned ways
        for (int i = 0; i < nd; i++)
            for (int k = 1; k < drives[i].np; k++) {
                const Way &p = drives[i].path[k - 1], &q = drives[i].path[k];
                if (screen(p.x, ground(p.x, p.z, 0) + 0.5f, p.z, a) && screen(q.x, ground(q.x, q.z, 0) + 0.5f, q.z, b))
                    dl->AddLine(a, b, col(jobs[drives[i].job].col, q.rev ? 0.9f : 0.5f), q.rev ? 4 : 2);
            }
    if (g_tool == 1 && g_sel >= 0 && g_sel < nn && screen(nodes[g_sel].x, nodes[g_sel].y + POLE * 0.5f, nodes[g_sel].z, b) &&
        screen(nodes[g_sel].x, nodes[g_sel].y, nodes[g_sel].z, a))
        dl->AddCircle(b, fabsf(b.y - a.y) + 8, IM_COL32(255, 255, 255, 230), 0, 3);   // the selected stick ringed
    if (*hover_kind == 1 && screen(nodes[*hover_k].x, nodes[*hover_k].y + POLE * 0.5f, nodes[*hover_k].z, b) &&
        screen(nodes[*hover_k].x, nodes[*hover_k].y, nodes[*hover_k].z, a))
        dl->AddCircle(b, fabsf(b.y - a.y) + 4, IM_COL32(255, 255, 255, 140), 0, 2);
    if (*hover_kind == 2) {
        const Node &na = nodes[links[*hover_k].a], &nb = nodes[links[*hover_k].b];
        if (screen((na.x + nb.x) / 2, (na.y + nb.y) / 2 + 0.3f, (na.z + nb.z) / 2, b))
            dl->AddCircle(b, 9, IM_COL32(255, 255, 255, 160), 0, 2);
    }
}

// The left button in the world, with a tool out: a click sets, selects or joins; held on a stick or stretch, removes.
static void world_mouse(int hover_kind, int hover_k, const float at[3], bool have_at) {
    ImGuiIO &io = ImGui::GetIO();
    if (ImGui::IsMouseClicked(0)) g_press = hover_kind, g_press_k = hover_k, g_press_done = 0;
    if (g_press < 0) return;
    if (g_tool == 1 && g_press > 0 && !g_press_done && ImGui::IsMouseDown(0) && io.MouseDownDuration[0] > 0.6f) {
        if (g_press == 1) {
            if (g_sel == g_press_k) g_sel = -1;
            else if (g_sel > g_press_k) g_sel--;
            del_node(g_press_k);
        } else del_link(g_press_k);
        g_press_done = 1;
        save();
    }
    if (!ImGui::IsMouseReleased(0)) return;
    int kind_ = g_press;
    g_press = -1;
    if (g_press_done) return;
    if (g_tool == 2 && kind_ == 0 && have_at) {
        Stick &s = jobs[g_job_tool].st[g_job_stick];
        s.x = at[0], s.y = at[1], s.z = at[2], s.set = 1;
        g_tool = 0;
        save();
    } else if (g_tool == 1 && kind_ == 1) {
        if (g_sel == g_press_k) g_sel = -1;
        else join(g_sel, g_press_k), g_sel = g_press_k;
        save();
    } else if (g_tool == 1 && kind_ == 0 && have_at) {
        if (io.KeyShift && g_sel >= 0) nodes[g_sel].x = at[0], nodes[g_sel].y = at[1], nodes[g_sel].z = at[2];
        else if (nn < MAX_NODES) {
            nodes[nn] = {at[0], at[1], at[2], g_net};
            join(g_sel, nn);
            g_sel = nn++;
        }
        save();
    }
}

static void machine_label(uintptr_t m, int idx, char *out, size_t n) {
    char k[16];
    kind(m, k);
    snprintf(out, n, "%s %d", k, idx);
}

static void job_settings(int ji) {
    Job &j = jobs[ji];
    ImGui::Indent();
    ImGui::SetNextItemWidth(200);
    ImGui::InputText("Name", j.name, sizeof j.name);
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    for (int s = 0; s < 2; s++) {
        ImGui::PushID(s);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s", s ? "Unload stick" : "Load stick  ");
        ImGui::SameLine();
        bool placing = g_tool == 2 && g_job_tool == ji && g_job_stick == s;
        if (ImGui::Button(placing ? "Click the ground..." : j.st[s].set ? "Move" : "Place")) {
            if (placing) g_tool = 0;
            else g_tool = 2, g_job_tool = ji, g_job_stick = s;
        }
        ImGui::SameLine();
        if (ImGui::RadioButton("forward", !j.st[s].back)) j.st[s].back = 0, save();
        ImGui::SameLine();
        if (ImGui::RadioButton("backing up", j.st[s].back)) j.st[s].back = 1, save();
        ImGui::PopID();
    }
    ImGui::SetNextItemWidth(200);
    ImGui::SliderFloat("Load", &j.fill_t, 0, 60, j.fill_t > 0 ? "%.0f t" : "until Drive on");
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    // ponytail: tonnes only; the game's bed has no capacity figure (its load lies at repose over the bed's shape)
    ImGui::TextDisabled("Machines");
    size_t n;
    uintptr_t *b = g_site ? ml_machines(g_site, &n) : 0;
    for (size_t i = 0; b && i < n; i++) {
        if (!b[i] || ml_is_walker(b[i])) continue;
        int mine = -1, other = -1;
        for (int k = 0; k < nd; k++)
            if (drives[k].m == b[i]) (drives[k].job == ji ? mine : other) = k;
        char label[64];
        machine_label(b[i], (int)i, label, sizeof label);
        if (other >= 0) snprintf(label + strlen(label), sizeof label - strlen(label), " (%s)", jobs[drives[other].job].name);
        bool on = mine >= 0;
        ImGui::PushID((int)i);
        if (ImGui::Checkbox(label, &on)) {
            if (!on) del_drive(mine);
            else if (other >= 0) drives[other].job = ji, drives[other].phase = SPAWN, drives[other].np = 0;
            else if (nd < MAX_DRIVES) {
                memset(&drives[nd], 0, sizeof drives[nd]);
                drives[nd].m = b[i], drives[nd].idx = (int)i, drives[nd].job = ji;
                nd++;
            }
            save();
        }
        ImGui::PopID();
    }
    ImGui::Unindent();
}

static void window(void) {
    ImGui::SetNextWindowPos(ImVec2(40, 120), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(440, 0), ImGuiCond_FirstUseEver);
    bool open = true;
    if (!ImGui::Begin("Autopilot", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    if (!open) g_open = 0, g_tool = 0;
    if (!g_site_name[0]) {
        ImGui::TextDisabled("Waiting for the game to name the site...");
        ImGui::End();
        return;
    }
    ImGui::SeparatorText("Road networks");
    for (int k = 0; k < nnet; k++) {
        ImGui::PushID(k);
        if (ImGui::ColorEdit3("##col", nets[k].col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) save();
        ImGui::SameLine();
        int sticks = 0;
        for (int i = 0; i < nn; i++) sticks += nodes[i].net == k;
        bool editing = g_tool == 1 && g_net == k;
        char label[64];
        snprintf(label, sizeof label, "%s  (%d sticks)", nets[k].name, sticks);
        if (ImGui::Selectable(label, editing, 0, ImVec2(280, 0))) {
            if (editing) g_tool = 0;
            else g_tool = 1, g_net = k, g_sel = -1;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Delete")) ImGui::OpenPopup("delete");
        if (ImGui::BeginPopup("delete")) {
            ImGui::Text("Delete %s and its %d sticks?", nets[k].name, sticks);
            if (ImGui::Button("Delete")) {
                del_net(k);
                if (g_tool == 1) g_tool = 0;
                save();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Keep")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (ImGui::Button("+ Network")) {
        int k = add_net();
        if (k >= 0) g_tool = 1, g_net = k, g_sel = -1, save();
    }
    if (g_tool == 1 && g_net < nnet) {
        ImGui::SetNextItemWidth(200);
        ImGui::InputText("Name##net", nets[g_net].name, sizeof nets[g_net].name);
        if (ImGui::IsItemDeactivatedAfterEdit()) save();
        ImGui::PushTextWrapPos(420);
        ImGui::TextDisabled("Click the ground: a stick, joined to the selected one. Click a stick: select it, or join it "
                            "to the selected one (the selected one again: none). Shift click the ground: move the "
                            "selected stick there. Hold on a stick or a stretch: remove it.");
        ImGui::PopTextWrapPos();
    }

    ImGui::SeparatorText("Jobs");
    for (int k = 0; k < nj; k++) {
        Job &j = jobs[k];
        ImGui::PushID(1000 + k);
        if (ImGui::ColorEdit3("##col", j.col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) save();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s", j.name);
        ImGui::SameLine(250);
        if (ImGui::SmallButton(j.paused ? "Start" : "Pause")) {
            j.paused = !j.paused;
            save();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(g_gear == k ? "Close" : "Settings")) g_gear = g_gear == k ? -1 : k;
        ImGui::SameLine();
        if (ImGui::SmallButton("Delete")) ImGui::OpenPopup("delete");
        bool gone = false;
        if (ImGui::BeginPopup("delete")) {
            ImGui::Text("Delete %s?", j.name);
            if (ImGui::Button("Delete")) {
                del_job(k);
                g_gear = -1;
                if (g_tool == 2) g_tool = 0;
                save();
                gone = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Keep")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (gone) {   // the list changed under the loop
            ImGui::PopID();
            break;
        }
        for (int i = 0; i < nd; i++) {
            if (drives[i].job != k) continue;
            char label[48];
            ImGui::PushID(i);
            if (drives[i].m) machine_label(drives[i].m, drives[i].idx, label, sizeof label);
            else snprintf(label, sizeof label, "machine %d", drives[i].idx);
            ImGui::BulletText("%s: %s", label, drives[i].status);
            if (drives[i].phase == LOADING && !j.paused) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Drive on")) drives[i].go = 1;
            }
            ImGui::PopID();
        }
        if (g_gear == k) job_settings(k);
        ImGui::PopID();
    }
    if (ImGui::Button("+ Haul material")) {
        int k = add_job();
        if (k >= 0) g_gear = k, save();
    }
    ImGui::Separator();
    bool show = g_show;
    if (ImGui::Checkbox("Sticks shown with the window closed", &show)) g_show = show;
    ImGui::TextDisabled("0: close   hold the right mouse button: look around");
    ImGui::End();
}

static void frame(void) {
    ImGuiIO &io = ImGui::GetIO();
    // 0 opens and closes; not while the game's own text field has the keys
    if (ImGui::IsKeyPressed(ImGuiKey_0, false) && !ImGui::IsAnyItemActive() && (g_open || !io.WantTextInput))
        g_open = !g_open, g_tool = 0, g_press = -1;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    int hover_kind = 0, hover_k = -1;
    if (g_open || g_show) draw(dl, &hover_kind, &hover_k);
    if (!g_open) return;
    if (!CGEventSourceButtonState(0, 1)) ml_free_mouse();   // the right button held: the game has the mouse, to look
    window();
    if (g_tool == 1 && g_net >= nnet) g_tool = 0;
    if (g_tool == 2 && g_job_tool >= nj) g_tool = 0;
    if (!g_tool || io.WantCaptureMouse) {
        if (!ImGui::IsMouseDown(0)) g_press = -1;
        return;
    }
    float at[3];
    bool have = pick(io.MousePos, at);
    if (have) {   // the stick a click sets, half seen; the stretch it joins with
        const float *c = g_tool == 1 ? nets[g_net].col : jobs[g_job_tool].col;
        bool moving = g_tool == 1 && io.KeyShift && g_sel >= 0;
        if (hover_kind == 0 || g_tool == 2)
            stake(dl, at[0], at[1], at[2], c, g_tool == 2, 0.45f, 0, 0);
        ImVec2 a, b;
        if (g_tool == 1 && !moving && g_sel >= 0 && hover_kind == 0 && screen(nodes[g_sel].x, nodes[g_sel].y + 0.3f, nodes[g_sel].z, a) &&
            screen(at[0], at[1] + 0.3f, at[2], b))
            dl->AddLine(a, b, col(c, 0.45f), 3);
    }
    world_mouse(hover_kind, hover_k, at, have);
}

ML_MOD_SWITCHED(int on) {
    g_off = !on;
    if (!on) g_open = 0;
    for (int i = 0; i < nd; i++) drives[i].replan = 1;
}

ML_MOD_START(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    load_settings();
    ml_log("autopilot: 0 opens its window");
    ml_on_site_step(step);
    ml_on_frame(frame);
}

#else
// ---- self-check: c++ -std=c++17 -DAP_SELFTEST -Iinclude -Ithird_party/imgui examples/autopilot/autopilot.cpp ----
#include <assert.h>
extern "C" {
void ml_log(const char *, ...) {}
uintptr_t *ml_machines(uintptr_t, size_t *n) { *n = 0; return 0; }
uintptr_t ml_controlled(uintptr_t) { return 0; }
void ml_pose(uintptr_t, double o[3]) { o[0] = o[1] = o[2] = 0; }
float ml_yaw(uintptr_t) { return 0; }
int ml_is_walker(uintptr_t) { return 0; }
float ml_ground(uintptr_t, float, float) { return 0; }
int ml_place(uintptr_t, uintptr_t, float, float, float) { return 0; }
}

int main() {
    // a road along z from 0 to 40, sticks every 10 m; load 5 m to the side of its start, unload beside its end
    nnet = 1;
    for (int i = 0; i < 5; i++) nodes[nn++] = {0, 0, 10.0f * i, 0};
    for (int i = 0; i < 4; i++) join(i, i + 1);
    Stick load = {5, 0, 0, 1, 0}, unload = {6, 0, 40, 1, 1};
    static Drive d;
    assert(plan(d, 5, 0, 0, &load, unload));
    // backs off the load stick to the road, drives it, turns beyond the last road stick, backs up to the unload one
    assert(d.np == 9);
    assert(d.path[1].x == 0 && d.path[1].z == 0 && d.path[1].rev == 1);
    assert(d.path[5].z == 40 && d.path[5].rev == 0);
    assert(d.path[6].x < -9 && d.path[6].rev == 0);       // the turn: 10 m beyond, away from the stick
    assert(d.path[7].x == 0 && d.path[7].rev == 1);
    assert(d.path[8].x == 6 && d.path[8].z == 40 && d.path[8].rev == 1);
    assert(point_speed(d, 5) > 0 && point_speed(d, 6) == 0);   // a stop where it changes to backing up
    // back: off the unload stick it backed onto, forward to the road and onto the load stick
    assert(plan(d, 6, 40, 0, &unload, load) && d.path[1].rev == 0 && d.path[d.np - 1].x == 5 && !d.path[d.np - 1].rev);
    // no network near: straight
    Stick far1 = {500, 0, 500, 1, 0}, far2 = {600, 0, 500, 1, 0};
    assert(plan(d, 500, 500, 0, &far1, far2) && d.np == 2);
    // two networks that do not join: no way
    nodes[nn++] = {300, 0, 0, 0};
    Stick near3 = {305, 0, 0, 1, 0};
    assert(!plan(d, 5, 0, 0, &load, near3));
    // the load stick faces away from the road when driven onto forward
    assert(fabsf(stick_yaw(load, unload) - (float)M_PI / 2) < 1e-3f);
    puts("autopilot self-check ok");
}
#endif
