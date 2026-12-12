// Autopilot, a code mod: a road network of stakes that machines drive on their own, also when nobody sits in them.
//
// Stakes are set while driving (F4 records: a stake every few metres, the stretch between two stakes driven forward or
// backed up as you drove it; shift F4 records stretches only machines of this kind may use, a hauler's reverse spur to
// its tipping place, say) or on foot with the network tool (key 0): a click sets a stake joined to the last one, or
// joins the stake aimed at; F12 on a stake makes it a load or tip stake or road again, on a stretch turns which way it
// is backed up; shift F12 removes either. In a machine F12 picks the job (shuttle between the nearest load and tip
// stakes, or to one load or tip stake) and shift F12 the load a hauler waits for; F5 starts it. On foot, with the
// tool, F5 sends the last machine to the stake aimed at. At a load stake F5 sends it on. F6 stops. Each site has its
// own network (network-<site>.txt); the site's name comes from the game's own log.
//
// Dirt Town 0.2.x beta, macOS arm64; docs/REVERSE_ENGINEERING.md, "Machines", says how it was found. Every machine
// class has a vtable; slot 0x18 is step(machine, ctx, const Input *, dt), one tick with the driver's input record.
// The autopilot puts its own step there: for the machine it drives it changes the record before the class's step
// reads it.
#include "macloader.h"
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define AIM 0x9a0            // site: double x, y, z, the ground point the player aims at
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
#define STAKE_STEP 8.0f      // metres between recorded stakes on a straight
#define SNAP_END 8.0f        // metres: a recording starts and ends on a stake this close (closes loops, joins roads)
#define SNAP_MID 2.5f        // ... and passes through one this close (so a road driven again is not doubled)
#define MAX_NODES 2048
#define MAX_LINKS 4096
#define MAX_PATH 1024
#define TIP_TICKS 780        // tipping: bed up 4 s, roll ahead with it up 4 s (the rest slides off), down 5 s

typedef uint64_t (*StepFn)(void *, void *, void *, double);
typedef struct { float x, y, z; int type; } Node;               // type: 0 road, 1 load, 2 tip
typedef struct { int a, b; uint8_t g[2]; char owner[16]; } Link;   // g[0] a to b, g[1] b to a: 0 no, 1 forward, 2 backed up
typedef struct { float x, z; int node, rev; } Way;               // a planned point; rev: the stretch to it is backed up

Node ap_nodes[MAX_NODES];
int ap_nn;
Link ap_links[MAX_LINKS];
int ap_nl;
Way ap_path[MAX_PATH];
int ap_np;
volatile int ap_recording, ap_driving, ap_show = 1, ap_tool, ap_foot, ap_cmd;
volatile int ap_sel_node = -1, ap_sel_link = -1, ap_chain = -1;   // aimed at (UI); the tool's last stake
volatile int ap_choice;   // the job F5 starts in a machine: 0 shuttle, else 1 + the stake to drive to
char ap_status[256];

static char g_dir[1024];
static uintptr_t g_site;
static double g_dt = 1.0 / 60;
static float s_max_kmh = 40, s_curve = 1.0f, s_steer = 6.0f, s_load_t;
static char g_site_name[64];         // "" until the game's log names the site

static uintptr_t g_target, g_last;   // the machine driven; the last one the player sat in
static int g_job;                    // 1: to one stake, 2: shuttle between load and tip stakes
static int g_i, g_prv = -1;          // path point being approached and the one before (-1: driving onto the network)
static int g_wait;                   // ticks left at a stake; -1: until F5
static float g_px, g_pz, g_travel, g_ix, g_iz;   // last position, throttle integral, sideways correction
static int g_turn, g_full;

static struct { void **vt; StepFn orig; } g_vts[64];   // one original step per machine class seen
static int g_nvt;

static void **vt(uintptr_t m) { return *(void ***)m; }
typedef struct { double x, y, z; } Pose;
static Pose pose(uintptr_t m) { double p[3]; ml_pose(m, p); return (Pose){p[0], p[1], p[2]}; }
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

static int alive(uintptr_t m) {
    if (!g_site || !m) return 0;
    size_t n;
    uintptr_t *b = ml_machines(g_site, &n);
    for (size_t i = 0; i < n; i++) if (b[i] == m) return 1;
    return 0;
}

// ---- the network: network-<site>.txt, "n x y z type" and "l a b g_ab g_ba owner" lines ----

static void save_net(void) {
    char p[1200];
    if (!g_site_name[0]) return;
    snprintf(p, sizeof p, "%s/network-%s.txt", g_dir, g_site_name);
    FILE *f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < ap_nn; i++)
        fprintf(f, "n %.2f %.2f %.2f %d\n", ap_nodes[i].x, ap_nodes[i].y, ap_nodes[i].z, ap_nodes[i].type);
    for (int i = 0; i < ap_nl; i++) {
        Link *l = &ap_links[i];
        fprintf(f, "l %d %d %d %d %s\n", l->a, l->b, l->g[0], l->g[1], l->owner[0] ? l->owner : "-");
    }
    fclose(f);
}

static void load_net(void) {
    char p[1200], line[256];
    snprintf(p, sizeof p, "%s/network-%s.txt", g_dir, g_site_name);
    FILE *f = g_site_name[0] ? fopen(p, "r") : 0;
    ap_nn = ap_nl = 0;
    while (f && fgets(line, sizeof line, f)) {
        Node n;
        Link l = {0};
        int g0, g1;
        if (ap_nn < MAX_NODES && sscanf(line, "n %f %f %f %d", &n.x, &n.y, &n.z, &n.type) == 4) ap_nodes[ap_nn++] = n;
        else if (ap_nl < MAX_LINKS && sscanf(line, "l %d %d %d %d %15s", &l.a, &l.b, &g0, &g1, l.owner) == 5 &&
                 l.a >= 0 && l.b >= 0 && l.a < ap_nn && l.b < ap_nn) {
            l.g[0] = (uint8_t)g0, l.g[1] = (uint8_t)g1;
            if (!strcmp(l.owner, "-")) l.owner[0] = 0;
            ap_links[ap_nl++] = l;
        }
    }
    if (f) fclose(f);
}

static int nearest_node(float x, float z, float max, int except) {
    int best = -1;
    for (int i = 0; i < ap_nn; i++) {
        float d = dxz(ap_nodes[i].x, ap_nodes[i].z, x, z);
        if (i != except && d < max) max = d, best = i;
    }
    return best;
}

static int add_node(float x, float y, float z) {
    if (ap_nn == MAX_NODES) return -1;
    ap_nodes[ap_nn] = (Node){x, y, z, 0};
    return ap_nn++;
}

static int find_link(int a, int b) {
    for (int i = 0; i < ap_nl; i++)
        if ((ap_links[i].a == a && ap_links[i].b == b) || (ap_links[i].a == b && ap_links[i].b == a)) return i;
    return -1;
}

// The stretch a to b may be driven that way in this gear; new stretches may be driven back forward.
static void set_link(int a, int b, int gear, const char *owner) {
    if (a < 0 || b < 0 || a == b) return;
    int i = find_link(a, b);
    if (i < 0) {
        if (ap_nl == MAX_LINKS) return;
        i = ap_nl++;
        ap_links[i] = (Link){a, b, {1, 1}, ""};
        snprintf(ap_links[i].owner, sizeof ap_links[i].owner, "%s", owner);
    }
    ap_links[i].g[ap_links[i].a == a ? 0 : 1] = (uint8_t)gear;
}

static void del_link(int i) {
    ap_links[i] = ap_links[--ap_nl];
}

static void del_node(int k) {
    for (int i = ap_nl - 1; i >= 0; i--)
        if (ap_links[i].a == k || ap_links[i].b == k) del_link(i);
    for (int i = 0; i < ap_nl; i++) {
        if (ap_links[i].a > k) ap_links[i].a--;
        if (ap_links[i].b > k) ap_links[i].b--;
    }
    memmove(ap_nodes + k, ap_nodes + k + 1, sizeof(Node) * (ap_nn - k - 1));
    ap_nn--;
}

// ---- planning: Dijkstra over the stretches this kind of machine may drive ----

static float g_dist[MAX_NODES];
static int g_from[MAX_NODES], g_from_rev[MAX_NODES];

static void dijkstra(int start, const char *cls) {
    static char done[MAX_NODES];
    for (int i = 0; i < ap_nn; i++) g_dist[i] = 1e30f, g_from[i] = -1, g_from_rev[i] = 0, done[i] = 0;
    g_dist[start] = 0;
    for (;;) {   // ponytail: O(n²), fine for a few hundred stakes; a heap past that
        int u = -1;
        for (int i = 0; i < ap_nn; i++) if (!done[i] && g_dist[i] < 1e29f && (u < 0 || g_dist[i] < g_dist[u])) u = i;
        if (u < 0) return;
        done[u] = 1;
        for (int i = 0; i < ap_nl; i++) {
            Link *l = &ap_links[i];
            if (l->owner[0] && strcmp(l->owner, cls)) continue;
            int dir = l->a == u ? 0 : l->b == u ? 1 : -1;
            if (dir < 0 || !l->g[dir]) continue;
            int v = dir ? l->a : l->b, rev = l->g[dir] == 2;
            float c = dxz(ap_nodes[u].x, ap_nodes[u].z, ap_nodes[v].x, ap_nodes[v].z) * (rev ? 3 : 1);
            if (g_from[u] >= 0 && g_from_rev[u] != rev) c += 20;   // a change of gear: a stop
            if (g_dist[u] + c < g_dist[v]) g_dist[v] = g_dist[u] + c, g_from[v] = u, g_from_rev[v] = rev;
        }
    }
}

// ap_path from the start stake to the goal, after dijkstra(start). 0 if the goal cannot be reached.
static int make_path(int start, int goal) {
    if (goal < 0 || (goal != start && g_from[goal] < 0)) return 0;
    int n = 1;
    for (int k = goal; k != start && n < MAX_PATH; k = g_from[k]) n++;
    ap_np = n;
    for (int k = goal; n > 0; k = g_from[k]) {
        n--;
        ap_path[n] = (Way){ap_nodes[k].x, ap_nodes[k].z, k, k == start ? 0 : g_from_rev[k]};
        if (k == start) break;
    }
    return 1;
}

// The nearest stake of a type by road from the start (-1: none): for shuttling.
static int nearest_of_type(int start, int type) {
    int best = -1;
    for (int i = 0; i < ap_nn; i++)
        if (ap_nodes[i].type == type && i != start && g_dist[i] < 1e29f && (best < 0 || g_dist[i] < g_dist[best])) best = i;
    return best;
}

// The stake a machine joins the network at: the nearest, ahead of it if one is about as near.
static int entry_node(uintptr_t m) {
    Pose p = pose(m);
    float y = ml_yaw(m), fx = sinf(y), fz = cosf(y), best = 80;
    int k = -1;
    for (int i = 0; i < ap_nn; i++) {
        float dx = ap_nodes[i].x - (float)p.x, dz = ap_nodes[i].z - (float)p.z;
        float c = hypotf(dx, dz) + (dx * fx + dz * fz < 0 ? 10 : 0);
        if (c < best) best = c, k = i;
    }
    return k;
}

// A leg of the job: to the goal, or (goal -1) to the nearest load stake (after_type 2) or tip stake (after_type 1).
// It starts at the stake the last leg ended on, or where the machine joins the network.
static int start_leg(int goal, int after_type, int from) {
    char cls[16];
    kind(g_target, cls);
    int s = from >= 0 ? from : entry_node(g_target);
    if (s < 0) {
        snprintf(ap_status, sizeof ap_status, "no stake within 80 m");
        return 0;
    }
    dijkstra(s, cls);
    if (goal < 0) goal = nearest_of_type(s, after_type == 1 ? 2 : 1);
    if (!make_path(s, goal)) {
        snprintf(ap_status, sizeof ap_status, goal < 0 ? "no %s stake on the network" : "no road to that stake",
                 after_type == 1 ? "tip" : "load");
        ap_np = 0;
        return 0;
    }
    Pose p = pose(g_target);
    g_i = 0, g_prv = from >= 0 ? 0 : -1, g_wait = 0, g_travel = 0, g_turn = 0, g_ix = g_iz = 0;
    if (from >= 0 && ap_np > 1) g_i = 1;
    g_px = (float)p.x, g_pz = (float)p.z;
    ap_driving = 1;
    ml_log("autopilot: %s from stake %d to %d, %d stakes", cls, s, goal, ap_np);
    return 1;
}

// ---- driving ----

// How fast it may be at path point k: 0 at the end and where the gear changes, else what the bend there allows.
static float point_speed(int k) {
    if (k >= ap_np - 1 || ap_path[k + 1].rev != ap_path[k].rev) return 0;
    if (k == 0) return 1e9f;
    Way p = ap_path[k - 1], q = ap_path[k], r = ap_path[k + 1];
    float ab = dxz(p.x, p.z, q.x, q.z), bc = dxz(q.x, q.z, r.x, r.z), ca = dxz(r.x, r.z, p.x, p.z);
    float cross = fabsf((q.x - p.x) * (r.z - p.z) - (q.z - p.z) * (r.x - p.x));
    float kap = ab * bc * ca > 1e-3f ? 2 * cross / (ab * bc * ca) : 0;   // 1 / radius
    return kap > 1e-4f ? sqrtf(2.5f * s_curve / kap) : 1e9f;   // 2.5 m/s² sideways at curve_speed 1
}

static void next_leg(void) {
    int end = ap_path[ap_np - 1].node;
    if (g_job == 2 && start_leg(-1, ap_nodes[end].type, end)) return;
    ap_driving = 0;
    if (g_job != 2) snprintf(ap_status, sizeof ap_status, "arrived");
}

static void arrived(void) {
    int type = ap_nodes[ap_path[ap_np - 1].node].type;
    g_wait = type == 1 ? -1 : type == 2 ? TIP_TICKS : 0;
    g_full = 0;
    if (!g_wait) next_leg();
}

// Follows the planned path stretch by stretch: steers at a point a few metres along the path ahead of where the
// machine is level with it (pure pursuit), plus a slow correction for any steady offset beside the path; picks the
// speed from the bends, gear changes and the end ahead, braking DEC for them in time.
static void drive(uintptr_t m, uint8_t *in) {
    Pose p = pose(m);
    float x = (float)p.x, z = (float)p.z, y = ml_yaw(m), dt = (float)g_dt;
    float v = dxz(x, z, g_px, g_pz) / dt;
    g_px = x, g_pz = z;
    float throttle = 0, steer = 0, brake = 1, lift = 0;

    if (g_wait < 0) {   // loading: until the bed holds the load asked for (2 s on end), or F5
        float t = payload_t(m);
        g_full = s_load_t > 0 && t >= s_load_t ? g_full + 1 : 0;
        if (t >= 0)
            snprintf(ap_status, sizeof ap_status, "loading %.1f t%s%.0f t: F5 drives on", t, s_load_t > 0 ? " of " : "",
                     s_load_t > 0 ? s_load_t : 0.0f);
        else snprintf(ap_status, sizeof ap_status, "loading: F5 drives on");
        if (g_full > 120) g_wait = 0, g_full = 0, next_leg();
    } else if (g_wait > 0) {   // tipping
        lift = g_wait > 300 ? 1 : -1;
        if (g_wait <= TIP_TICKS - 240 && g_wait > 300) brake = 0, throttle = v < 1 ? 0.35f : 0;
        snprintf(ap_status, sizeof ap_status, "tipping");
        if (--g_wait == 0) next_leg();
    } else {
        float s = 0;
        for (int guard = 0; guard < 64 && ap_driving && !g_wait; guard++) {
            Way b = ap_path[g_i];
            int last = g_i == ap_np - 1, change = !last && ap_path[g_i + 1].rev != b.rev;
            float near = dxz(x, z, b.x, b.z), tol = last || change ? 1.5f : 1;
            if (g_prv < 0) {
                if (near > (last || change ? 1.5f : 3)) break;
            } else {
                Way a = ap_path[g_prv];
                float dx = b.x - a.x, dz = b.z - a.z, l2 = dx * dx + dz * dz;
                s = l2 > 1e-4f ? ((x - a.x) * dx + (z - a.z) * dz) / l2 : 1;
                if ((s < 1 || ((last || change) && v > 0.6f)) && near > tol) break;
            }
            if (last) { arrived(); break; }
            if (change) g_ix = g_iz = 0, g_turn = 0;
            g_prv = g_i++, s = 0;
        }
        if (ap_driving && !g_wait) {
            int rev = ap_path[g_i].rev && g_prv >= 0;
            float hy = rev ? wrap(y + (float)M_PI) : y;   // the way it moves
            float look = 4 + 0.35f * v;
            float tx = ap_path[g_i].x, tz = ap_path[g_i].z;
            if (g_prv >= 0) {
                Way a = ap_path[g_prv];
                float sc = clampf(s, 0, 1), cx = a.x + (tx - a.x) * sc, cz = a.z + (tz - a.z) * sc, left = look;
                // A steady offset beside the path (the machine steers other than the gain assumes): aim that much
                // further out, slowly, and let it fade on straights.
                g_ix += (cx - x) * 0.3f * dt, g_iz += (cz - z) * 0.3f * dt;
                g_ix *= 1 - 0.1f * dt, g_iz *= 1 - 0.1f * dt;
                float il = hypotf(g_ix, g_iz);
                if (il > 3) g_ix *= 3 / il, g_iz *= 3 / il;
                int k = g_i;
                while (k < ap_np - 1 && ap_path[k + 1].rev == ap_path[k].rev &&
                       left > dxz(cx, cz, ap_path[k].x, ap_path[k].z)) {
                    left -= dxz(cx, cz, ap_path[k].x, ap_path[k].z);
                    cx = ap_path[k].x, cz = ap_path[k].z;
                    k++;
                }
                float d = dxz(cx, cz, ap_path[k].x, ap_path[k].z);
                if (left < d && d > 1e-3f)
                    tx = cx + (ap_path[k].x - cx) * left / d, tz = cz + (ap_path[k].z - cz) * left / d;
                else tx = ap_path[k].x, tz = ap_path[k].z;
                tx += g_ix, tz += g_iz;
            }
            float dist = fmaxf(dxz(x, z, tx, tz), 1.0f);
            float err = wrap(atan2f(tx - x, tz - z) - hy);
            if (!rev && fabsf(err) > 1.6f) {   // well off to the side or behind: one full turn, its way kept
                if (!g_turn) g_turn = err > 0 ? 1 : -1;
                steer = (float)-g_turn;
            } else {
                g_turn = 0;
                // pure pursuit: curvature 2 sin(err) / distance; backing up, the same steering turns the other way
                steer = clampf((rev ? 1 : -1) * s_steer * 2 * sinf(err) / dist, -1, 1);
            }

            float want = rev ? REV_MAX : s_max_kmh / 3.6f;
            float ahead = dxz(x, z, ap_path[g_i].x, ap_path[g_i].z);
            for (int k = g_i; k < ap_np && ahead < v * v / (2 * DEC) + 20; k++) {
                float ps = point_speed(k);
                want = fminf(want, sqrtf(ps * ps + 2 * DEC * ahead));
                if (ps == 0) break;
                if (k + 1 < ap_np) ahead += dxz(ap_path[k].x, ap_path[k].z, ap_path[k + 1].x, ap_path[k + 1].z);
            }
            if (fabsf(err) > 0.6f) want = fminf(want, 2.5f);   // well off the line or turning round: slowly
            g_travel = clampf(g_travel + 0.3f * (want - v) * dt, 0, 1);
            throttle = clampf(g_travel + 0.25f * (want - v), 0, 1);
            brake = clampf(0.4f * (v - want - 0.3f), 0, 1);
            if (brake > 0.3f) g_travel = 0, throttle = 0;
            if (rev) throttle = -throttle;
            snprintf(ap_status, sizeof ap_status, "%s stake %d/%d  %.1f m/s (%.1f)  steer %+.2f  gas %+.2f  brake %.2f",
                     rev ? "backing to" : "to", g_i + 1, ap_np, v, want, steer, throttle, brake);
        }
    }
    float tl = clampf(throttle - steer, -1, 1), tr = clampf(throttle + steer, -1, 1);
    float hb = brake >= 1 && (g_wait || !ap_driving) ? 1 : 0;
    memcpy(in + IN_THROTTLE, &throttle, 4);
    memcpy(in + IN_STEER, &steer, 4);
    memcpy(in + IN_LIFT, &lift, 4);
    memcpy(in + IN_BRAKE, &brake, 4);
    memcpy(in + IN_HANDBRAKE, &hb, 4);
    memcpy(in + IN_TRACK_L, &tl, 4);
    memcpy(in + IN_TRACK_R, &tr, 4);
}

static uint64_t step_hook(void *m, void *ctx, void *input, double dt) {
    void **v = vt((uintptr_t)m);
    StepFn orig = 0;
    for (int i = 0; i < g_nvt; i++) if (g_vts[i].vt == v) orig = g_vts[i].orig;
    if (!orig) return 0;   // cannot be: only patched vtables call here
    float f;   // dt comes in d0, as a double or as a float in its low half: whichever reads as a tick
    memcpy(&f, &dt, 4);
    if (dt > 0.001 && dt < 0.1) g_dt = dt;
    else if (f > 0.001f && f < 0.1f) g_dt = f;
    if (ap_driving && (uintptr_t)m == g_target && input && ap_np) {
        uint8_t in[IN_SIZE];
        memcpy(in, input, IN_SIZE);
        drive((uintptr_t)m, in);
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

// ---- recording: a stake every STAKE_STEP metres, sooner in bends and where the gear changes ----

static int r_last = -1, r_gear;
static float r_px, r_pz, r_hx, r_hz;
static char r_owner[16];

static int stake_here(float x, float y, float z, float snap) {
    int k = nearest_node(x, z, snap, r_last);
    return k >= 0 ? k : add_node(x, y, z);
}

static void record(uintptr_t m) {
    Pose p = pose(m);
    float x = (float)p.x, z = (float)p.z, dx = x - r_px, dz = z - r_pz, len = hypotf(dx, dz);
    if (len < 0.3f) return;
    float yw = ml_yaw(m);
    int gear = dx * sinf(yw) + dz * cosf(yw) >= 0 ? 1 : 2;
    r_px = x, r_pz = z;
    if (!r_gear) r_gear = gear;
    Node *l = &ap_nodes[r_last];
    float d = dxz(x, z, l->x, l->z), mx = dx / len, mz = dz / len;
    float turn = r_hx || r_hz ? acosf(clampf(mx * r_hx + mz * r_hz, -1, 1)) : 0;
    if (d >= STAKE_STEP || (d >= 3 && turn > 0.2f) || (gear != r_gear && d >= 1.5f)) {
        int k = stake_here(x, (float)p.y, z, SNAP_MID);
        set_link(r_last, k, r_gear, r_owner);
        if (k >= 0) r_last = k;
        r_hx = mx, r_hz = mz;
    }
    r_gear = gear;
    snprintf(ap_status, sizeof ap_status, "recording%s%s: %d stakes, %s", r_owner[0] ? " for " : "", r_owner, ap_nn,
             gear == 2 ? "backing up" : "forward");
}

static void record_start(uintptr_t m, int own) {
    Pose p = pose(m);
    r_last = -1;
    r_last = stake_here((float)p.x, (float)p.y, (float)p.z, SNAP_END);
    if (r_last < 0) return;
    r_px = (float)p.x, r_pz = (float)p.z, r_hx = r_hz = 0, r_gear = 0;
    r_owner[0] = 0;
    if (own) kind(m, r_owner);
    ap_recording = 1;
}

static void record_end(uintptr_t m) {
    ap_recording = 0;
    if (m) {
        Pose p = pose(m);
        Node *l = &ap_nodes[r_last];
        if (dxz((float)p.x, (float)p.z, l->x, l->z) >= 1.5f)
            set_link(r_last, stake_here((float)p.x, (float)p.y, (float)p.z, SNAP_END), r_gear ? r_gear : 1, r_owner);
    }
    save_net();
    snprintf(ap_status, sizeof ap_status, "network saved: %d stakes, %d stretches", ap_nn, ap_nl);
    ml_log("autopilot: network saved, %d stakes, %d stretches", ap_nn, ap_nl);
}

// ---- the network tool's clicks: from the game's event queue (as the shovel's), swallowed while the tool is out ----

static volatile int g_click, g_click_shift;
extern int CGCursorIsVisible(void);   // hidden while the game has the mouse (looking around)

static void watch_clicks(void) {
    id (^handler)(id) = ^id(id ev) {
        if (ap_tool && ap_foot && !CGCursorIsVisible()) {
            unsigned long flags = ((unsigned long (*)(id, SEL))objc_msgSend)(ev, sel_registerName("modifierFlags"));
            g_click_shift = (flags & (1ul << 17)) != 0;
            g_click = 1;
            return (id)0;
        }
        return ev;
    };
    id mon = ((id (*)(Class, SEL, unsigned long long, id))objc_msgSend)(
        objc_getClass("NSEvent"), sel_registerName("addLocalMonitorForEventsMatchingMask:handler:"), 1ull << 1, (id)handler);
    if (!mon) ml_log("autopilot: no event monitor, no clicks");
}

// A click with the tool: on a stake, join it to the last one (or pick it to go on from); elsewhere, a new stake
// where the player aims, joined to the last one. Shift: start a new chain there. On the last stake: end the chain.
static void click(uintptr_t site, uintptr_t walker) {
    int k = ap_sel_node;
    if (k < 0) {
        double *aim = (double *)(site + AIM), p[3];
        ml_pose(walker, p);
        float ax = (float)aim[0], ay = (float)aim[1], az = (float)aim[2];
        if (dxz(ax, az, (float)p[0], (float)p[2]) > 40) ax = (float)p[0], ay = (float)p[1], az = (float)p[2];   // no aim: at the feet
        k = add_node(ax, ay, az);
    }
    if (k < 0) return;
    if (ap_chain >= 0 && !g_click_shift) set_link(ap_chain, k, 1, "");
    ap_chain = k == ap_chain ? -1 : k;
    save_net();
}

// ---- the site: its name from the game's own log, run.<time>.<pid>.log, "site '<name>' loaded in ..." ----

static void switch_site(const char *name) {
    if (!strcmp(name, g_site_name)) return;
    if (ap_recording) record_end(0);
    ap_driving = 0, ap_tool = 0, ap_chain = -1, ap_choice = 0, ap_np = 0;
    snprintf(g_site_name, sizeof g_site_name, "%s", name);
    load_net();
    ml_log("autopilot: site %s, %d stakes", g_site_name, ap_nn);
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
        ml_log("autopilot: reads the site's name from %s", strrchr(pat, '/') + 1);
    }
    char line[512], name[64];
    fseek(log, pos, SEEK_SET);
    while (fgets(line, sizeof line, log)) {
        if (!strchr(line, '\n') && feof(log)) break;   // a line still being written: read it next time
        pos = ftell(log);   // (a line longer than the buffer comes in pieces)
        if (sscanf(line, "site '%63[^']' loaded", name) == 1) switch_site(name);
    }
}

// ---- the game step ----

static void step(uintptr_t site) {
    static int watching;
    if (!watching) watching = 1, watch_clicks();   // here: AppKit is not up when the mod starts
    g_site = site;
    static int poll;
    if (poll++ % 60 == 0) poll_site();
    size_t n;
    uintptr_t *b = ml_machines(site, &n);
    for (size_t i = 0; i < n; i++) if (b[i]) hook_vtable(vt(b[i]));
    uintptr_t cur = ml_controlled(site);
    int foot = cur && ml_is_walker(cur);
    ap_foot = foot;
    if (cur && !foot) g_last = cur;
    if (!foot) ap_tool = 0;

    if (g_click) {
        g_click = 0;
        if (foot && ap_tool) click(site, cur);
    }
    int cmd = ap_cmd;
    ap_cmd = 0;
    if (cmd == 1 || cmd == 6) {   // record (6: for this kind of machine only)
        if (ap_recording) record_end(cur && !foot ? cur : 0);
        else if (!cur || foot) snprintf(ap_status, sizeof ap_status, "get into a machine to record");
        else record_start(cur, cmd == 6);
    } else if (cmd == 2 && ap_driving && g_wait < 0) {
        g_wait = 0;   // drive on from a load stake
        next_leg();
    } else if (cmd == 2) {
        int to = foot && ap_tool ? ap_sel_node : -1;
        g_target = cur && !foot ? cur : g_last;
        if (foot && to < 0 && cur) {   // on foot, no stake aimed at: the nearest machine within 30 m
            Pose me = pose(cur);
            float best = 30;
            g_target = 0;
            for (size_t i = 0; i < n; i++) {
                if (!b[i] || ml_is_walker(b[i])) continue;
                Pose q = pose(b[i]);
                float d = dxz((float)q.x, (float)q.z, (float)me.x, (float)me.z);
                if (d < best) best = d, g_target = b[i];
            }
        }
        ap_np = 0, ap_driving = 0;
        if (!foot && ap_choice > 0 && ap_choice <= ap_nn) to = ap_choice - 1;
        if (!alive(g_target)) snprintf(ap_status, sizeof ap_status, "sit in a machine, or stand by one, first");
        else if (!g_site_name[0]) snprintf(ap_status, sizeof ap_status, "the site's name is not known yet");
        else if (to >= 0) g_job = 1, start_leg(to, 0, -1);
        else g_job = 2, start_leg(-1, 2, -1);   // shuttle: a load stake first
    } else if (cmd == 7) {   // F12 in a machine: the next job, shuttle or to each load and tip stake in turn
        int c = ap_choice;
        do c = (c + 1) % (ap_nn + 1);
        while (c && ap_nodes[c - 1].type == 0);
        ap_choice = c;
        if (c) snprintf(ap_status, sizeof ap_status, "job: to %s stake %d (F5 starts, F12 next)", ap_nodes[c - 1].type == 1 ? "load" : "tip", c - 1);
        else snprintf(ap_status, sizeof ap_status, "job: shuttle between load and tip stakes (F5 starts, F12 next)");
    } else if (cmd == 8) {   // shift F12 in a machine: the load a hauler waits for
        static const float loads[] = {0, 10, 15, 20, 25, 30, 40};
        int i = 0;
        while (i < 6 && loads[i] <= s_load_t) i++;
        s_load_t = loads[i < 7 && loads[i] > s_load_t ? i : 0];
        if (s_load_t > 0) snprintf(ap_status, sizeof ap_status, "a hauler loads until %.0f t (shift F12 more)", s_load_t);
        else snprintf(ap_status, sizeof ap_status, "loading waits for F5 (shift F12: a load in tonnes)");
    } else if (cmd == 3) {
        ap_driving = 0;
        snprintf(ap_status, sizeof ap_status, "stopped");
    } else if (cmd == 4 && ap_tool) {   // F12: a stake's type, or which way a stretch is backed up
        if (ap_sel_node >= 0) ap_nodes[ap_sel_node].type = (ap_nodes[ap_sel_node].type + 1) % 3;
        else if (ap_sel_link >= 0) {
            Link *l = &ap_links[ap_sel_link];
            int st = l->g[0] == 2 ? 1 : l->g[1] == 2 ? 2 : 0;   // 0 forward both ways, 1 backed up a to b, 2 b to a
            st = (st + 1) % 3;
            l->g[0] = st == 1 ? 2 : 1, l->g[1] = st == 2 ? 2 : 1;
        }
        save_net();
    } else if (cmd == 5 && ap_tool && !ap_driving) {   // shift F12: remove the stake or stretch aimed at
        if (ap_sel_node >= 0) {
            if (ap_chain == ap_sel_node) ap_chain = -1;
            else if (ap_chain > ap_sel_node) ap_chain--;
            del_node(ap_sel_node);
        } else if (ap_sel_link >= 0) del_link(ap_sel_link);
        ap_sel_node = ap_sel_link = -1;
        save_net();
    }
    if (ap_recording) {
        if (cur && !foot) record(cur);
        else record_end(0);
    }
    if (ap_driving && !alive(g_target)) ap_driving = 0;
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
              "load_t = 0           # a hauler at a load stake drives on with this many tonnes; 0: on F5\n", f);
        fclose(f);
        return;
    }
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " %63[a-z_] = %f", key, &val) == 2) {
            if (!strcmp(key, "max_speed_kmh")) s_max_kmh = clampf(val, 3, 80);
            if (!strcmp(key, "curve_speed")) s_curve = clampf(val, 0.2f, 3);
            if (!strcmp(key, "steer_gain")) s_steer = clampf(val, 1, 20);
            if (!strcmp(key, "load_t")) s_load_t = clampf(val, 0, 100);
        }
    if (f) fclose(f);
}

void autopilot_ui_frame(void);

ML_MOD_SWITCHED(int on) {
    if (!on) ap_driving = ap_recording = ap_tool = 0;
}

ML_MOD_START(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    load_settings();
    ml_log("autopilot: F4 records stakes, 0 on foot takes the network tool, F5 drives, F6 stops; %d stakes", ap_nn);
    ml_on_site_step(step);
    ml_on_frame(autopilot_ui_frame);
}
