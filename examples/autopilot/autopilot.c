// Autopilot, a code mod: records a route while the player drives a machine, then drives a machine along it, also
// when nobody sits in it, round and round (a circuit) or there and back (forward, turning at the ends). Keys
// (autopilot_ui.cpp): F4 records, F5 sends the machine along the route (or on from a stop), F6 stops, shift F6 shows the
// route; at the point under the crosshair F12 sets a stop (load, unload, none), shift F12 removes it, shift F5 the loop.
//
// Dirt Town 0.2.x beta, macOS arm64; docs/REVERSE_ENGINEERING.md, "Machines", says how it was found. Every machine
// class has a vtable; slot 0x18 is step(machine, ctx, const Input *, dt), one tick with the driver's input record.
// Positions and yaw come from the loader (ml_pose, ml_yaw). The autopilot puts its own step in each vtable's slot 0x18:
// for the machine it drives it changes the input record before the class's own step reads it. The record's fields are
// those the game's input log prints ("input throttle %.3f steer %.3f lift ..."), 0xe4 bytes.
#include "macloader.h"
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define TICK 0x15bd4         // site: u32 (0.2.0: 0x16274)
#define SLOT_STEP 3
#define IN_SIZE 0xe4
#define IN_THROTTLE 0x00     // -1..1, forward > 0
#define IN_STEER 0x04        // -1..1, left > 0 (the pad's steer is -LS x)
#define IN_LIFT 0x08         // the bed's tip on a hauler
#define IN_BRAKE 0x10
#define IN_HANDBRAKE 0x14
#define IN_TRACK_L 0x30      // crawlers: each track -1..1
#define IN_TRACK_R 0x34
#define CLOSED 15.0f         // metres: a route whose ends are this close is a circuit

#define MAX_PTS 4096
#define REC_STEP 2.0f        // metres between recorded points
#define LOOKAHEAD 8.0f       // metres, more with speed; above the turning radius, or it circles a point

typedef uint64_t (*StepFn)(void *, void *, void *, double);
typedef struct { float x, y, z, v; int stop; } Pt;   // stop: 0 none, 1 load (wait), 2 unload (tip)

static char g_dir[1024];
Pt g_route[MAX_PTS];
int g_n;
static Pt g_rec[MAX_PTS];
static int g_rn;
static uintptr_t g_site;
static double g_dt = 1.0 / 60;
volatile int ap_recording, ap_driving, ap_show = 1, ap_loop = 1;
volatile int ap_cmd;           // from the UI: 1 record on/off, 2 drive (or on from a stop), 3 stop, 4 stop type, 5 remove
volatile int ap_sel = -1;      // the route point under the crosshair
char ap_status[256];

static uintptr_t g_target, g_last;   // the machine driven; the last one the player sat in
static int g_i, g_way = 1;          // route point being approached, and the way along the route
static int g_wait;                   // ticks left at a stop; -1: until F5
static float g_px, g_pz;              // the driven machine's position a tick ago
static float g_travel;
static int g_turn;

// One original step per vtable seen: machine classes, a few dozen.
static struct { void **vt; StepFn orig; } g_vts[64];
static int g_nvt;

static void **vt(uintptr_t m) { return *(void ***)m; }
typedef struct { double x, y, z; } Pose;
static Pose pose(uintptr_t m) { double p[3]; ml_pose(m, p); return (Pose){p[0], p[1], p[2]}; }
#define yaw ml_yaw
#define is_walker ml_is_walker
static float wrap(float a) { while (a > M_PI) a -= 2 * M_PI; while (a < -M_PI) a += 2 * M_PI; return a; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int alive(uintptr_t m) {
    if (!g_site || !m) return 0;
    size_t n;
    uintptr_t *b = ml_machines(g_site, &n);
    for (size_t i = 0; i < n; i++) if (b[i] == m) return 1;
    return 0;
}

static void save_route(void) {
    char p[1100];
    snprintf(p, sizeof p, "%s/route.txt", g_dir);   // ponytail: one route; several, per site, once the menu picks them
    FILE *f = fopen(p, "w");
    for (int i = 0; f && i < g_n; i++)
        fprintf(f, "%.2f %.2f %.2f %.2f %d\n", g_route[i].x, g_route[i].y, g_route[i].z, g_route[i].v, g_route[i].stop);
    if (f) fclose(f);
}

static void load_route(void) {
    char p[1100];
    snprintf(p, sizeof p, "%s/route.txt", g_dir);
    FILE *f = fopen(p, "r");
    g_n = 0;
    Pt *r = g_route;
    while (f && g_n < MAX_PTS && fscanf(f, "%f %f %f %f %d", &r[g_n].x, &r[g_n].y, &r[g_n].z, &r[g_n].v, &r[g_n].stop) == 5)
        g_n++;
    if (f) fclose(f);
}

static int closed(void) {
    return g_n > 4 && hypotf(g_route[0].x - g_route[g_n - 1].x, g_route[0].z - g_route[g_n - 1].z) < CLOSED;
}

// The next point along the route, or -1 at an end: a circuit goes round; an open route, with the loop on, turns back
// (the machine drives a forward U-turn to the point behind it).
static int next(int i) {
    int j = i + g_way;
    if (j >= 0 && j < g_n) return j;
    if (!ap_loop) return -1;
    if (closed()) return (j + g_n) % g_n;
    g_way = -g_way;
    return i + g_way;
}

// Pure pursuit: steer at the route point LOOKAHEAD ahead, hold the recorded speed, stop where a point says.
static void drive(uintptr_t m, uint8_t *in) {
    Pose p = pose(m);
    float x = (float)p.x, z = (float)p.z, y = yaw(m);
    float v = hypotf(x - g_px, z - g_pz) / (float)g_dt;
    g_px = x, g_pz = z;
    float throttle = 0, steer = 0, brake = 0, lift = 0;

    if (g_wait) {   // at a stop: hold still; unload: tip for half the time, lower for the other half
        brake = 1;
        if (g_wait > 0) {
            g_wait--;
            if (g_route[g_i].stop == 2) lift = g_wait > 300 ? 1 : -1;
        }
        snprintf(ap_status, sizeof ap_status, "%s at point %d%s", g_route[g_i].stop == 2 ? "unloading" : "loading",
                 g_i, g_wait < 0 ? ": F5 drives on" : "");
        if (!g_wait) {
            int j = next(g_i);
            if (j >= 0) g_i = j;
        }
    } else {
        float look = LOOKAHEAD + 0.8f * v;
        int end = 0;
        // On to the next point while this one is near, or close beside or behind (passed, or inside the turning circle).
        while (hypotf(g_route[g_i].x - x, g_route[g_i].z - z) < look ||
               (hypotf(g_route[g_i].x - x, g_route[g_i].z - z) < 2 * look &&
                fabsf(wrap(atan2f(g_route[g_i].x - x, g_route[g_i].z - z) - y)) > 1.4f && !g_route[g_i].stop)) {
            if (g_route[g_i].stop && hypotf(g_route[g_i].x - x, g_route[g_i].z - z) < 2.0f) {
                g_wait = g_route[g_i].stop == 2 ? 600 : -1;   // ponytail: unload 10 s, load until F5; the bed's weight next
                break;
            }
            if (g_route[g_i].stop) break;   // drive up to it first
            int j = next(g_i);
            if (j < 0) { end = 1; break; }
            g_i = j;
        }
        Pt t = g_route[g_i];
        float err = wrap(atan2f(t.x - x, t.z - z) - y);
        // Steering left (> 0) turns the yaw down (yaw = atan2(x, z)): steer against the error. A point well off to the side or behind: one full turn, its way kept
        // until the point is ahead, so a U-turn does not flip between left and right.
        if (fabsf(err) > 1.6f) {
            if (!g_turn) g_turn = err > 0 ? 1 : -1;
            steer = (float)-g_turn;
        } else {
            g_turn = 0;
            steer = clampf(-1.5f * err, -1, 1);
        }

        float near_stop = t.stop ? hypotf(t.x - x, t.z - z) : 1e9f;
        float want = end ? 0 : fmaxf(t.v, 1.0f) * (fabsf(err) > 0.6f ? 0.4f : 1);
        if (near_stop < 12) want = fminf(want, 0.5f + near_stop * 0.25f);
        g_travel = clampf(g_travel + 0.4f * (want - v) * (float)g_dt, 0, 1);
        brake = end || v > want + 1.5f ? 1 : 0;
        if (brake || g_wait) g_travel = 0;
        throttle = g_travel;
        snprintf(ap_status, sizeof ap_status, "%s %d/%d  %.1f m/s (%.1f)  steer %+.2f  gas %.2f  %.0f m  %+.0f deg  yaw %.0f",
                 end ? "end" : "point", g_i, g_n, v, want, steer, throttle, hypotf(t.x - x, t.z - z), err * 57.3f,
                 y * 57.3f);
        if (end && v < 0.2f) {
            ap_driving = 0;
            snprintf(ap_status, sizeof ap_status, "arrived");
            ml_log("autopilot: arrived");
        }
    }
    float tl = clampf(throttle - steer, -1, 1), tr = clampf(throttle + steer, -1, 1), hb = brake;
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
    if (ap_driving && (uintptr_t)m == g_target && input) {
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

static void record(uintptr_t m) {
    Pose p = pose(m);
    float x = (float)p.x, z = (float)p.z;
    static float lx, lz;
    static uint32_t lt;
    uint32_t tick = *(uint32_t *)(g_site + TICK);
    if (g_rn > 0 && hypotf(x - lx, z - lz) < REC_STEP) return;
    float v = g_rn ? hypotf(x - lx, z - lz) / (float)((tick - lt) * g_dt) : 0;
    if (g_rn < MAX_PTS) g_rec[g_rn++] = (Pt){x, (float)p.y, z, v, 0};
    lx = x, lz = z, lt = tick;
    snprintf(ap_status, sizeof ap_status, "recording: %d points, %.1f m/s", g_rn, v);
}

static void step(uintptr_t site) {
    g_site = site;
    size_t n;
    uintptr_t *b = ml_machines(site, &n);
    for (size_t i = 0; i < n; i++) if (b[i]) hook_vtable(vt(b[i]));
    uintptr_t cur = ml_controlled(site);
    if (cur && !is_walker(cur)) g_last = cur;

    int cmd = ap_cmd;
    ap_cmd = 0;
    if (cmd == 1 && !ap_recording) {
        if (!cur || is_walker(cur)) snprintf(ap_status, sizeof ap_status, "get into a machine to record");
        else ap_recording = 1, g_rn = 0;
    } else if (cmd == 1) {
        ap_recording = 0;
        if (g_rn > 1) {
            memcpy(g_route, g_rec, sizeof(Pt) * g_rn);
            g_route[0].v = g_rec[1].v;
            g_n = g_rn;
            save_route();
        }
        snprintf(ap_status, sizeof ap_status, "route saved: %d points", g_n);
        ml_log("autopilot: route saved, %d points", g_n);
    } else if (cmd == 2 && ap_driving && g_wait) {
        g_wait = 0;   // drive on from a stop
        int j = next(g_i);
        if (j >= 0) g_i = j;
    } else if (cmd == 2) {
        g_target = cur && !is_walker(cur) ? cur : g_last;
        if (!alive(g_target) && cur) {   // on foot: the nearest machine within 30 m
            Pose me = pose(cur);
            float best = 30;
            for (size_t i = 0; i < n; i++) {
                if (!b[i] || is_walker(b[i])) continue;
                Pose q = pose(b[i]);
                float d = hypotf((float)(q.x - me.x), (float)(q.z - me.z));
                if (d < best) best = d, g_target = b[i];
            }
        }
        if (!g_n) snprintf(ap_status, sizeof ap_status, "no route: record one (F4)");
        else if (!alive(g_target)) snprintf(ap_status, sizeof ap_status, "sit in a machine, or leave one, first");
        else {
            // The nearest point the machine faces along the route's way: a machine may start halfway, or where the
            // route crosses itself.
            Pose p = pose(g_target);
            float y = yaw(g_target), fx = sinf(y), fz = cosf(y), best = 1e30f;
            g_i = 0, g_way = 1;
            for (int i = 0; i < g_n; i++)
                for (int d = -1; d <= 1; d += 2) {
                    int j = i + d;
                    if (j < 0 || j >= g_n) continue;
                    float dx = g_route[i].x - (float)p.x, dz = g_route[i].z - (float)p.z;
                    float tx = g_route[j].x - g_route[i].x, tz = g_route[j].z - g_route[i].z;
                    float cost = hypotf(dx, dz) + (tx * fx + tz * fz < 0 ? 30 : 0) + (dx * fx + dz * fz < 0 ? 10 : 0);
                    if (cost < best) best = cost, g_i = i, g_way = d;
                }
            g_wait = 0;
            g_px = (float)p.x, g_pz = (float)p.z;
            g_travel = 0, g_turn = 0;
            ap_driving = 1;
            ml_log("autopilot: driving %s from point %d of %d", (char *)g_target + 8, g_i, g_n);
        }
    } else if (cmd == 4 && ap_sel >= 0 && ap_sel < g_n) {   // the stop at the selected point: none, load, unload
        g_route[ap_sel].stop = (g_route[ap_sel].stop + 1) % 3;
        save_route();
    } else if (cmd == 5 && ap_sel >= 0 && ap_sel < g_n && !ap_driving) {   // remove the selected point
        memmove(g_route + ap_sel, g_route + ap_sel + 1, sizeof(Pt) * (g_n - ap_sel - 1));
        g_n--;
        save_route();
    } else if (cmd == 3) {
        ap_driving = ap_recording = 0;
        snprintf(ap_status, sizeof ap_status, "stopped");
    }
    if (ap_recording) {
        if (cur && !is_walker(cur)) record(cur);
        else ap_recording = 0;
    }
    if (ap_driving && !alive(g_target)) ap_driving = 0;
}

void autopilot_ui_frame(void);

ML_MOD_SWITCHED(int on) {
    if (!on) ap_driving = ap_recording = 0;
}

ML_MOD_START(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    load_route();
    ml_log("autopilot: F4 records, F5 drives, F6 stops, shift F6 shows the route, F12 sets a stop; %d route points", g_n);
    ml_on_site_step(step);
    ml_on_frame(autopilot_ui_frame);
}
