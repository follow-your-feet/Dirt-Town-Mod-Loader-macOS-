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
//   job's colour beside the stretches while the tool is in hand.
// Each site has its own networks and jobs (autopilot-<site>.txt); the site's name comes from the game's own log.
//
// Dirt Town 0.2.x beta, macOS arm64; docs/REVERSE_ENGINEERING.md, "Machines", says how it was found. Every machine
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
#define HAULER_PAYLOAD 0x13ac   // hauler: float, kg in the bed (the game's "hauler tip .. payload_kg" debug line)
#define STEER_STATE 0x1780   // hauler: -> its steering, the angle now at +0x28 (rad) (0x100234fa8)
#define STEER_CFG 0x1158     // hauler: -> its settings, steer_max_deg at +0x804
#define MODE 0xca4       // machine: byte 0..2, saved with the site; a hauler takes its steering only at 2 (0x100234fe8)
#define SITE_HAULERS 0x10ca8    // site: the site's haulers, a pointer to {machine **begin, **end} (0x1008895ac)

#define DEC 2.0f             // m/s²: how hard it plans to slow down before a bend or a stop
#define REV_MAX 2.5f         // m/s backing up
#define ENTRY_MAX 80.0f      // m: a stick or machine farther than this from every network stick drives straight
#define TURN_ROOM 10.0f      // m: beyond the network stick a machine turns on before it backs up to a job's stick
#define TURN_R 10.0f         // m: the radius of a three-point turn's quarter round
#define TURN_AHEAD 25.0f     // m: along the way short of a stick it backs straight into, it turns round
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
struct Link { int a, b; unsigned char g[2]; };   // g[0] a to b, g[1] b to a: 0 no, 1 forward, 2 backed up, 3 either
struct Stick { float x, y, z; int set, back; };   // a job's stick; back: driven up to backing up
enum { RUNNING, PAUSED, STOPPED };   // a job: paused, its machines stand and go on; stopped, they start at the load stick
struct Job { char name[32]; float col[3]; int paused; float fill_t; Stick st[2]; };   // st[0] load, st[1] unload
struct Way { float x, z; int rev; };              // a planned point; rev: the stretch to it is backed up
enum { SPAWN, TO_LOAD, LOADING, TO_UNLOAD, TIPPING };
struct Drive {                                    // a machine working a job
    uintptr_t m;
    int idx, job, phase, go, replan, fell;        // idx: its place in the site's machines, to find it again
    char kind[16];                                // its class: only one of that kind is taken for it
    Way path[MAX_PATH];
    int np, i, prv, wait, turn, full;             // path point approached and the one before; ticks at a stick
    float px, pz, travel, ix, iz, sx, sz, st;     // last position, throttle integral, sideways correction; a shunt's
                                                  // start and seconds
    char status[96];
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
#define AIM 0x9a0       // site: double x, y, z, the ground point the player aims at (docs, "The aim")
#define AIM_MAX 12.0f   // m: an aim further from the player is stale; the stick goes 2 m ahead of them then
struct Mach { uintptr_t m; char kind[16]; };   // m only compared, never read, in the frame
static Mach g_mach[256];
static int g_nmach, g_foot, g_aim_ok;   // g_foot: the player walks
static float g_aim[3];

static const char *kind_of(uintptr_t m) {
    static char c[16];
    kind(m, c);
    return c[0] ? c : "machine";
}

// Tonnes in a hauler's bed, -1 for other machines: a hauler is one in the site's list of them, as the game's own
// debug dump checks.
static float payload_t(uintptr_t m) {
    uintptr_t *v = g_site ? *(uintptr_t **)(g_site + SITE_HAULERS) : 0;
    int hauler = 0;
    for (uintptr_t *p = v ? (uintptr_t *)v[0] : 0; p && p < (uintptr_t *)v[1]; p++) hauler |= *p == m;
    if (!hauler) return -1;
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

static int add_job(void) {
    if (nj == MAX_JOBS) return -1;
    Job &j = jobs[nj];
    memset(&j, 0, sizeof j);
    snprintf(j.name, sizeof j.name, "Haul %d", nj + 1);
    memcpy(j.col, PALETTE[(nj + 4) % 8], sizeof j.col);
    j.paused = STOPPED, j.fill_t = 20;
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
    *max = *(float *)(cfg + 0x804) * (float)M_PI / 180;
    return *(float *)(st + 0x28);
}

static void add_way(Drive &d, float x, float z, int rev) {
    if (d.np && dxz(x, z, d.path[d.np - 1].x, d.path[d.np - 1].z) < 0.5f) return;
    if (d.np < MAX_PATH) d.path[d.np++] = {x, z, rev};
}

// The way from x, z to a job's stick: off the stick it stands at (from; 0 when it stands elsewhere) to the network,
// over it, and onto the stick: forward, or backing up. Off a stick it drove onto forward it backs out, on past the
// network stick so that it then faces its way on. Onto a stick it backs up to it drives past the network stick and
// backs in from there; a stick straight ahead it turns 10 m short of. Where the network's own stretches bring it
// there backing up, it backs on in. Straight where there is no network near. 0 when the networks do not join.
static int plan(Drive &d, float x, float z, float yaw, const Stick *from, const Stick &to) {
    d.np = 0;
    add_way(d, x, z, 0);
    int a = from ? nearest_node(from->x, from->z, ENTRY_MAX) : entry_node(x, z, yaw);
    int b = nearest_node(to.x, to.z, ENTRY_MAX), out_rev = from && !from->back, n = 0;
    static int seq[MAX_NODES];
    if (a >= 0 && b >= 0) {
        dijkstra(a, out_rev);
        if (b != a && g_from[b] < 0) return 0;
        for (int k = b; k != a && n < MAX_NODES; k = g_from[k]) seq[n++] = k;
    }
    if (a >= 0) {
        const Node &na = nodes[a];
        add_way(d, na.x, na.z, out_rev);
        if (out_rev && n && !g_from_rev[seq[n - 1]]) {   // backed out, on forward: first back on past a
            const Node &nx = nodes[seq[n - 1]];
            float nxx = nx.x - na.x, nxz = nx.z - na.z, l = hypotf(nxx, nxz);
            float sx = from->x - na.x, sz = from->z - na.z, ls = hypotf(sx, sz);
            float faces = l > 0.1f && ls > 0.1f ? (sx * nxx + sz * nxz) / (l * ls) : 1;   // already facing on
            if (faces < 0.7f && faces > -0.3f) {
                add_way(d, na.x - nxx / l * TURN_ROOM, na.z - nxz / l * TURN_ROOM, 1);
                add_way(d, na.x, na.z, 0);
            }
        }
    }
    while (n--) add_way(d, nodes[seq[n]].x, nodes[seq[n]].z, g_from_rev[seq[n]]);
    Way last = d.path[d.np - 1];
    if (to.back && d.np > 1 && last.rev) add_way(d, to.x, to.z, 1);   // backing already: on in
    else if (to.back) {
        float bx = b >= 0 ? nodes[b].x : last.x, bz = b >= 0 ? nodes[b].z : last.z;
        float ux = bx - to.x, uz = bz - to.z, l = hypotf(ux, uz);   // from the stick out to the network
        if (l < 1) ux = 0, uz = 1, l = 1;
        if (b < 0) bx = to.x + ux / l * 12, bz = to.z + uz / l * 12;
        ux /= l, uz /= l;
        Way prev = d.np > 1 ? d.path[d.np - 2] : Way{last.x - sinf(yaw), last.z - cosf(yaw), 0};
        float hx = last.x - prev.x, hz = last.z - prev.z, lh = hypotf(hx, hz);   // the way it comes
        if (lh > 0.1f) hx /= lh, hz /= lh;
        add_way(d, bx, bz, 0);
        if (lh > 0.1f && hx * ux + hz * uz > -0.3f) {   // the stick beside or behind: past it, then back in
            add_way(d, bx + hx * TURN_ROOM, bz + hz * TURN_ROOM, 0);
            add_way(d, bx, bz, 1);
        } else {   // straight ahead: TURN_AHEAD short of it along the way, forward a quarter round off to the
            // side, back onto the way and along it into the stick: it stands on the way's line (a K-turn)
            Way back[MAX_PATH];
            int nb = 0;
            float px = to.x, pz = to.z, left = TURN_AHEAD;
            while (d.np > 1) {
                Way w = d.path[d.np - 1];
                float seg = dxz(px, pz, w.x, w.z);
                if (seg >= left) {   // the turn's point on this stretch
                    px += (w.x - px) * left / seg, pz += (w.z - pz) * left / seg;
                    break;
                }
                left -= seg, px = w.x, pz = w.z, back[nb++] = w, d.np--;
            }
            if (d.np == 1) px = d.path[0].x, pz = d.path[0].z;   // short of room: from where it starts
            float fx = (nb ? back[nb - 1].x : to.x) - px, fz = (nb ? back[nb - 1].z : to.z) - pz, lf = hypotf(fx, fz);
            if (lf < 0.1f) fx = -ux, fz = -uz, lf = 1;
            fx /= lf, fz /= lf;
            add_way(d, px, pz, 0);
            float sx = fz, sz = -fx;   // the right; the left where only it has ground
            if (!on_map(px + (fx + sx) * TURN_R * 1.5f, pz + (fz + sz) * TURN_R * 1.5f)) sx = -sx, sz = -sz;
            add_way(d, px + (fx + sx) * TURN_R, pz + (fz + sz) * TURN_R, 0);
            while (nb--) add_way(d, back[nb].x, back[nb].z, 1);
        }
        add_way(d, to.x, to.z, 1);
    } else add_way(d, to.x, to.z, 0);
    d.i = d.np > 1 ? 1 : 0, d.prv = 0, d.wait = 0, d.travel = 0, d.turn = 0, d.st = 0, d.ix = d.iz = 0, d.px = x, d.pz = z;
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
            if (plan(d, from.x, from.z, stick_yaw(from, to), &from, to)) {
                memcpy(g_prev[j][k], d.path, sizeof(Way) * d.np);
                for (int q = 0; q < d.np; q++) g_prev_y[j][k][q] = ground(d.path[q].x, d.path[q].z, from.y);
                g_nprev[j][k] = d.np;
            }
        }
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
    float lock, art = steer_now(d.m, &lock);
    // the yaw is the front's: an articulated hauler swings it as it steers, even standing; half the articulation back
    // is the line of the whole machine
    float x = (float)p.x, z = (float)p.z, y = wrap(ml_yaw(d.m) + art / 2), dt = (float)g_dt;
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
            if ((s < 1 || (change && v > 0.6f) || (last && v > 0.6f && near > 6)) && near > tol) break;   // the last:
            // level with it is there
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
            float look = (rev ? 5 : 4) + 0.35f * v;
            Way a = d.path[d.prv];
            float tx, tz, sc = clampf(s, 0, 1), cx = a.x + (d.path[d.i].x - a.x) * sc, cz = a.z + (d.path[d.i].z - a.z) * sc;
            float left = look;
            // A steady offset beside the path (the machine steers other than the gain assumes): aim that much further
            // out, slowly, and let it fade on straights.
            d.ix += (cx - x) * 0.3f * dt, d.iz += (cz - z) * 0.3f * dt;
            if (rev) d.ix = d.iz = 0;   // backing it swings the machine off: none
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
            int shunt = 0;
            // The point too far round to reach (and 2 m on since the last shunt): a few metres the other way on the
            // other lock, which turns it the same way, then on again. A turn on the spot, not a wide circle.
            if (d.turn || (fabsf(err) > (rev ? 1.3f : 1.6f) && (d.st == 0 || dxz(x, z, d.sx, d.sz) > 2))) {
                if (!d.turn) d.turn = err > 0 ? 1 : -1, d.sx = x, d.sz = z, d.st = 0;
                steer = (float)(rev ? -d.turn : d.turn), shunt = 1, d.st += dt;
                if (fabsf(err) < (rev ? 0.4f : 0.6f) || dxz(x, z, d.sx, d.sz) > 5 || d.st > 10)
                    d.turn = 0, d.sx = x, d.sz = z, d.st = 1e-3f;   // from here 2 m on before another
            } else {
                d.turn = 0;
                // pure pursuit: curvature 2 sin(err) / distance; backing up, the same steering turns the other way
                steer = clampf((rev ? 0.75f : -1) * s_steer * 2 * sinf(err) / dist, -1, 1);   // backing: gently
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
            if (shunt) throttle = (v < 1.5f ? clampf(0.4f + 0.2f * d.st, 0, 1) : 0) * (rev ? 1 : -1), brake = 0;   // more
            else if (rev) throttle = -throttle;                                                                    // standing
            if (v < 1.0f && lock > 0 && fabsf(steer * lock - art) > 0.15f) throttle = 0, brake = 1, d.travel = 0;   // steer first
            snprintf(d.status, sizeof d.status, "%s %s  %.0f km/h", shunt ? "shunting at" : rev ? "backing to" : "to",
                     d.phase == TO_LOAD ? "load" : "unload", v * 3.6f);
            static int tick;   // ponytail: a line every 2 s while the network driving is new; drop once it is proven
            if (tick++ % 120 == 0)
                ml_log("autopilot: %s at %.1f %.1f yaw %.2f, point %d of %d (%.1f %.1f%s), aim %.1f %.1f, err %.2f, "
                       "steer %.2f, throttle %.2f, %.1f m/s", j.name, x, z, y, d.i, d.np, d.path[d.i].x, d.path[d.i].z,
                       rev ? " R" : "", tx, tz, err, steer, throttle, v);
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
            uint8_t *mode = (uint8_t *)m + MODE, was = *mode;
            *mode = 2;   // steering taken (docs: a hauler's steering)
            uint64_t r = orig(m, ctx, in, dt);
            if (*mode == 2) *mode = was;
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
        }
    } else d.idx = at;
    if (!d.m) { snprintf(d.status, sizeof d.status, "%s not found", d.kind[0] ? d.kind : "machine"); return; }
    if (d.m == g_cur) { snprintf(d.status, sizeof d.status, "you sit in it"); d.replan = 1; return; }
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
        Pose p = pose(d.m);
        if (plan(d, (float)p.x, (float)p.z, ml_yaw(d.m), 0, j.st[d.phase == TO_LOAD ? 0 : 1])) d.replan = 0;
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
    load();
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

static void step(uintptr_t site) {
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
            if (b[i]) k += snprintf(line + k, sizeof line - k, " %zu %s%s", i, kind_of(b[i]), payload_t(b[i]) >= 0 ? " (hauler)" : "");
        if (k) ml_log("autopilot: machines:%s", line), snprintf(logged, sizeof logged, "%s", g_site_name);
    }
    static int poll;
    if (poll++ % 60 == 0) poll_site();
    size_t n;
    uintptr_t *b = ml_machines(site, &n);
    for (size_t i = 0; i < n; i++) if (b[i]) hook_vtable(*(void ***)b[i], b[i]);
    g_cur = ml_controlled(site);
    for (int i = 0; g_named && i < nd; i++) work(drives[i]);
    // for the frame
    g_nmach = 0;
    for (size_t i = 0; i < n && g_nmach < 256; i++) {
        g_mach[g_nmach].m = b[i];
        if (b[i]) kind(b[i], g_mach[g_nmach].kind);
        else g_mach[g_nmach].kind[0] = 0;
        g_nmach++;
    }
    g_foot = g_cur && ml_is_walker(g_cur);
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
// ---- the tool: slot 0 of the belt, its controls card, its window, the sticks over the world ----
// Dear ImGui at the end of each of the game's frames. Taken up with 0 on foot, it works as the game's grade sticks:
// the player walks and looks as ever, a stick goes where they aim, a left click sets it. The window shows beside
// that; Alt held gives it the mouse pointer.
#include <CoreFoundation/CoreFoundation.h>
#include <objc/message.h>
#include <objc/runtime.h>

extern "C" int CGCursorIsVisible(void);   // CoreGraphics, deprecated but there: hidden while the game has the mouse
#define HOVER 1.2f      // m: a stick this near the aim is the one aimed at; a stretch within 1 m
#define HOLD 0.6f       // s: F held this long removes
#define KEY_F 3         // macOS key codes
#define KEY_TAB 48

static int g_on, g_show = 1, g_view;   // g_on: in hand; g_view: 0 the lists, 1 network g_net, 2 job g_job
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
            nodes[nn] = {at[0], at[1], at[2], g_net};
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
    // and back run side by side; off it (to a stick, a turn) on the ground's line. Backing up: dashed, with arrows.
    if (g_on)
        for (int j = 0; j < nj; j++)
            for (int k = 0; k < 2; k++)
                for (int q = 1; q < g_nprev[j][k]; q++) {
                    const Way &p = g_prev[j][k][q - 1], &r = g_prev[j][k][q];
                    float dx = r.x - p.x, dz = r.z - p.z, l = hypotf(dx, dz);
                    if (l < 0.1f) continue;
                    int on_net = nearest_node(p.x, p.z, 0.05f) >= 0 && nearest_node(r.x, r.z, 0.05f) >= 0;
                    float ox = on_net ? -dz / l * 0.9f : 0, oz = on_net ? dx / l * 0.9f : 0;
                    ImU32 c = col(jobs[j].col, r.rev ? 1 : 0.75f);
                    int parts = r.rev ? (int)fmaxf(2, l / 1.5f) : 1;   // backing: dashes 0.75 m long
                    for (int t = 0; t < parts; t += r.rev ? 2 : 1) {
                        float f0 = (float)t / parts, f1 = (float)(t + 1) / parts;
                        float x0 = p.x + dx * f0 + ox, z0 = p.z + dz * f0 + oz, x1 = p.x + dx * f1 + ox, z1 = p.z + dz * f1 + oz;
                        float py = g_prev_y[j][k][q - 1], ry = g_prev_y[j][k][q];
                        float y0 = py + (ry - py) * f0 + 0.35f, y1 = py + (ry - py) * f1 + 0.35f;
                        if (screen(x0, y0, z0, a) && screen(x1, y1, z1, b))
                            dl->AddLine(a, b, c, r.rev ? 3 : 2);
                    }
                    float mx = p.x + dx * 0.45f + ox, mz = p.z + dz * 0.45f + oz, nx = p.x + dx * 0.55f + ox, nz = p.z + dz * 0.55f + oz;
                    float my = (g_prev_y[j][k][q - 1] + g_prev_y[j][k][q]) / 2 + 0.35f;
                    if (screen(mx, my, mz, a) && screen(nx, my, nz, b))
                        arrow(dl, a, b, 0.5f, col(jobs[j].col, 1), r.rev);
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
            if (!stake(dl, st.x, st.y, st.z, jobs[i].col, true, 1, &b)) continue;
            char t[64];
            snprintf(t, sizeof t, "%s %s%s", jobs[i].name, s ? tr("UNLOAD", "ABLADEN") : tr("LOAD", "LADEN"),
                     st.back ? tr(" (backing up)", " (rückwärts)") : "");
            dl->AddText(ImVec2(b.x + 8, b.y - 8), col(jobs[i].col, 1), t);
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
        ImGui::PopID();
    }
    if (ImGui::Button(tr("+ Haul material", "+ Material fahren"))) {
        int k = add_job();
        if (k >= 0) g_job = k, g_view = 2, g_place = 0, save();
    }
    ImGui::Separator();
    bool show = g_show;
    if (ImGui::Checkbox(tr("Sticks shown with the tool put away", "Pflöcke auch ohne Werkzeug zeigen"), &show)) g_show = show;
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
    for (int s = 0; s < 2; s++) {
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
        if (st.set) {
            int b = nearest_node(st.x, st.z, ENTRY_MAX);
            if (b >= 0) ImGui::TextDisabled("%s %d, %s %.0f m", tr("joins at stick", "an Pflock"), ordinal(b), nets[nodes[b].net].name,
                                            dxz(st.x, st.z, nodes[b].x, nodes[b].z));
            else ImGui::TextDisabled("%s", tr("no network within 80 m: driven straight", "kein Netz in 80 m: fährt gerade"));
        }
        ImGui::PopID();
    }
    ImGui::SeparatorText(tr("Load", "Ladung"));
    if (j.st[0].set && j.st[1].set && (!g_nprev[g_job][0] || !g_nprev[g_job][1]))
        ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", tr("The networks do not join the two sticks.", "Die Netze verbinden die zwei Pflöcke nicht."));
    ImGui::SetNextItemWidth(200);
    ImGui::SliderFloat("##fill", &j.fill_t, 0, 60, j.fill_t > 0 ? "%.0f t" : tr("until Drive on", "bis Weiterfahren"));
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    // ponytail: tonnes only; the game's bed has no capacity figure (its load lies at repose over the bed's shape)
    ImGui::SeparatorText(tr("Machines", "Maschinen"));
    for (int i = 0; i < g_nmach; i++) {
        const Mach &mc = g_mach[i];
        if (!mc.m || !strncmp(mc.kind, "walker", 6)) continue;
        int mine = -1, other = -1;
        for (int k = 0; k < nd; k++)
            if (drives[k].m == mc.m) (drives[k].job == g_job ? mine : other) = k;
        char label[64];
        snprintf(label, sizeof label, "%s %d", mc.kind[0] ? mc.kind : "machine", i);
        if (other >= 0) snprintf(label + strlen(label), sizeof label - strlen(label), " (%s)", jobs[drives[other].job].name);
        bool on = mine >= 0;
        ImGui::PushID((int)i);
        if (ImGui::Checkbox(label, &on)) {
            if (!on) del_drive(mine);
            else if (other >= 0) drives[other].job = g_job, drives[other].phase = SPAWN, drives[other].np = 0;
            else if (nd < MAX_DRIVES) {
                memset(&drives[nd], 0, sizeof drives[nd]);
                drives[nd].m = mc.m, drives[nd].idx = i, drives[nd].job = g_job;
                snprintf(drives[nd].kind, sizeof drives[nd].kind, "%s", mc.kind);
                nd++;
            }
            save();
        }
        if (on && mine >= 0) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", drives[mine].status);
            if (drives[mine].phase == LOADING && !j.paused) {
                ImGui::SameLine();
                if (ImGui::SmallButton(tr("Drive on", "Weiterfahren"))) drives[mine].go = 1;
            }
        }
        ImGui::PopID();
    }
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
    ImGui::Begin("Autopilot", 0, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize);
    if (!g_site_name[0]) ImGui::TextDisabled("%s", tr("Waiting for the game to name the site...", "Warte auf den Namen der Baustelle..."));
    else if (g_view == 1 && g_net < nnet) net_view();
    else if (g_view == 2 && g_job >= 0 && g_job < nj) job_view();
    else g_view = 0, lists();
    ImGui::Separator();
    ImGui::TextDisabled("%s", g_free ? tr("Alt: back to looking around.", "Alt: zurück zum Umschauen.")
                                     : tr("Alt: use the window.", "Alt: Fenster bedienen."));
    ImGui::End();
    ImGui::PopStyleColor(7);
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
    if (!g_typing && (g_on || !io.WantTextInput)) {
        if (ImGui::IsKeyPressed(ImGuiKey_0, false)) {
            if (g_on) put_away();
            else {
                g_on = 1;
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
    // backs off the load stick onto the road and on past its start, so it faces up the road; drives it, past the
    // last road stick, and backs up from there to the unload stick beside it
    assert(d.np == 11);
    assert(d.path[1].x == 0 && d.path[1].z == 0 && d.path[1].rev == 1);
    assert(d.path[2].z == -10 && d.path[2].rev == 1 && d.path[3].z == 0 && !d.path[3].rev);
    assert(d.path[7].z == 40 && d.path[7].rev == 0);
    assert(d.path[8].x == 0 && d.path[8].z == 50 && d.path[8].rev == 0);   // past it
    assert(d.path[9].z == 40 && d.path[9].rev == 1);
    assert(d.path[10].x == 6 && d.path[10].z == 40 && d.path[10].rev == 1);
    assert(point_speed(d, 7) > 0 && point_speed(d, 8) == 0);   // a stop where it changes to backing up
    // back: off the unload stick it backed onto, forward to the road and onto the load stick
    assert(plan(d, 6, 40, 0, &unload, load) && d.path[1].rev == 0 && d.path[d.np - 1].x == 5 && !d.path[d.np - 1].rev);
    // no network near: straight
    Stick far1 = {500, 0, 500, 1, 0}, far2 = {600, 0, 500, 1, 0};
    assert(plan(d, 500, 500, 0, &far1, far2) && d.np == 2);
    // two networks that do not join: no way
    nodes[nn++] = {300, 0, 0, 0};
    Stick near3 = {305, 0, 0, 1, 0};
    assert(!plan(d, 5, 0, 0, &load, near3));
    // the road's last stretch set to be backed up: no turn, backed on onto the stick
    links[3].g[0] = 2;
    assert(plan(d, 5, 0, 0, &load, unload) && d.np == 9 && d.path[7].rev && d.path[8].x == 6 && d.path[8].rev);
    // a stick straight beyond the road's end: 25 m short of it along the road a quarter round forward off to the right,
    // then back onto the road and along it into the stick
    Stick end = {0, 0, 52, 1, 1};
    links[3].g[0] = links[2].g[0] = 1;   // the road's end forward only: else it backs up it and needs no turn
    assert(plan(d, 5, 0, 0, &load, end));
    assert(d.path[d.np - 5].z == 27 && !d.path[d.np - 5].rev);
    assert(d.path[d.np - 4].x == 10 && d.path[d.np - 4].z == 37 && !d.path[d.np - 4].rev);
    assert(d.path[d.np - 3].z == 30 && d.path[d.np - 3].rev && d.path[d.np - 2].z == 40 && d.path[d.np - 2].rev);
    assert(d.path[d.np - 1].z == 52 && d.path[d.np - 1].rev);
    // far beyond the road's end: the turn 25 m short of it
    Stick far_end = {0, 0, 80, 1, 1};
    assert(plan(d, 5, 0, 0, &load, far_end) && d.path[d.np - 3].z == 55 && d.path[d.np - 2].z == 65);
    links[3].g[0] = 1;
    // the load stick faces away from the road when driven onto forward
    assert(fabsf(stick_yaw(load, unload) - (float)M_PI / 2) < 1e-3f);
    puts("autopilot self-check ok");
}
#endif
