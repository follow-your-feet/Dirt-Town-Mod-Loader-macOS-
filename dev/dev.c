// Experiments run inside the game without a restart: ./build.sh dev, then write "dev ARGS" to
// macloader/cmd.txt. What was used to map the site (docs/REVERSE_ENGINEERING.md); Dirt Town 0.2.0 addresses.
//   isnap FILE / snap FILE      small ints / floats of the site's first 0x30000 bytes, for diffing
//   vecs                        the site's vectors of game objects
//   osnap OFF FILE              floats and doubles of each object of the vector at site + OFF
//   pos                         the walker's position and yaw (machine 4 on the test map)
//   surf X Z / col X Z / hmap X Z   surface height, column, height cache at X Z
//   lay X Z MATERIAL THICKNESS  the game's lay function on one cell
//   dig X Z R D / drop X Z R MATERIAL M3   what the shovel does, with any size
//   crat X Z CHARGE B4 B24 B34 B35         the game's crater with option bytes
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

typedef void (*LogFn)(const char *, ...);

static int peek(uint64_t a, void *out, size_t n) {
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), a, n, (mach_vm_address_t)out, &got) != KERN_SUCCESS || got != n;
}

typedef struct { uint64_t id; uint32_t slot; } ColRef;
typedef struct { float f[8]; } Col;   // [0] bottom, [2] low 16 bits: looseness?, [3] one material byte per layer, [4..7] layer thickness

static uintptr_t S, SL;
static ColRef col_find(float x, float z, int *ok) {
    float cs = *(float *)(S + 0x379c);
    int w = *(int *)(S + 0x378c), h = *(int *)(S + 0x3790);
    int cx = (int)floorf(x / cs) - *(int *)(S + 0x37ac), cz = (int)floorf(z / cs) - *(int *)(S + 0x37b0);
    *ok = cx >= 0 && cz >= 0 && cx < w && cz < h;
    ColRef (*find)(uintptr_t, unsigned, float) = (void *)(0x1005bb868 + SL);
    return *ok ? find(S + 0x3700, (unsigned)(cx + w * cz), 1e30f) : (ColRef){0, 0};
}
static Col col_get(ColRef r) {
    if ((int64_t)r.id < 0) return *((Col *(*)(uintptr_t, uint64_t))(0x1005af098 + SL))(S + 0x3700, r.id);
    uint32_t lo = (uint32_t)r.id, W = *(uint32_t *)(S + 0x378c);
    uint32_t q = lo / W, idx = (q >> 5) * *(uint32_t *)(S + 0x3794) + ((lo - q * W) >> 5);
    uint64_t tab = *(uint64_t *)(*(uint64_t *)(S + 0x38f0) + idx * 24);
    uint32_t page = *(uint32_t *)(tab + (r.id >> 32) * 4);
    return *(Col *)(*(uint64_t *)(S + 0x3928) + ((uint64_t)page << 15) + (uint64_t)r.slot * 32);
}
static void col_set(ColRef r, Col *c) {
    ((void (*)(uintptr_t, uint64_t, uint64_t, Col *))(0x1005bba88 + SL))(S + 0x3700, r.id, r.slot, c);
}
static int top_layer(const Col *c) { for (int i = 3; i >= 0; i--) if (c->f[4 + i] > 0) return i; return -1; }

// isnap FILE: small ints of the site's first 0x30000 bytes
// snap FILE: floats of the site's first 0x30000 bytes, one "offset value" per line
void ml_dev(uintptr_t site, const char *args, LogFn log, uintptr_t slide) {
    char path[512] = {0};
    if (sscanf(args, "isnap %511s", path) == 1) {
        static uint8_t ib[0x30000];
        if (peek(site, ib, sizeof ib)) return;
        FILE *f = fopen(path, "w");
        for (size_t o = 0; o + 4 <= sizeof ib; o += 4) {
            int32_t v;
            memcpy(&v, ib + o, 4);
            if (v >= -1 && v < 64) fprintf(f, "%zx %d\n", o, v);
        }
        fclose(f);
        log("dev: isnap to %s", path);
        return;
    }
    if (sscanf(args, "snap %511s", path) == 1) {
        static uint8_t buf[0x30000];
        if (peek(site, buf, sizeof buf)) { log("dev: cannot read site"); return; }
        FILE *f = fopen(path, "w");
        for (size_t o = 0; o + 4 <= sizeof buf; o += 4) {
            float v;
            memcpy(&v, buf + o, 4);
            if (v == v && v > -5000 && v < 5000 && (v > 0.001f || v < -0.001f)) fprintf(f, "%zx %.4f\n", o, v);
        }
        fclose(f);
        log("dev: snap to %s", path);
        return;
    }
    if (strcmp(args, "vecs") == 0) {   // vectors of pointers to objects with a vtable in the game image
        static uint8_t buf[0x30000];
        if (peek(site, buf, sizeof buf)) return;
        uint64_t lo = 0x100000000ull + slide, hi = lo + 0x1800000;
        for (size_t o = 0; o + 24 <= sizeof buf; o += 8) {
            uint64_t b, e;
            memcpy(&b, buf + o, 8); memcpy(&e, buf + o + 8, 8);
            if (b < 0x100000000ull || e <= b || (e - b) % 8 || (e - b) / 8 > 4096) continue;
            uint64_t n = (e - b) / 8, ok = 0, vt0 = 0, nvt = 0;
            for (uint64_t i = 0; i < n; i++) {
                uint64_t m, vt;
                if (peek(b + 8 * i, &m, 8) || peek(m, &vt, 8) || vt < lo || vt >= hi) continue;
                ok++;
                if (vt != vt0) { nvt++; vt0 = vt; }
            }
            if (ok * 2 >= n && ok >= 2) log("vecs: +%zx n=%llu ok %llu vtable changes %llu, last vt %llx", o, n, ok, nvt, vt0 - slide);
        }
        return;
    }
    unsigned long off;
    if (sscanf(args, "osnap %lx %511s", &off, path) == 2) {   // every object of the vector at site+off: floats, doubles
        uint64_t v[2];
        static uint8_t buf[0x6000];
        if (peek(site + off, v, 16)) return;
        FILE *f = fopen(path, "w");
        for (uint64_t i = 0; i < (v[1] - v[0]) / 8 && i < 4096; i++) {
            uint64_t m;
            if (peek(v[0] + 8 * i, &m, 8)) continue;
            memset(buf, 0, sizeof buf);
            for (size_t c = 0; c < sizeof buf; c += 0x1000) peek(m + c, buf + c, 0x1000);
            for (size_t o = 0; o + 8 <= sizeof buf; o += 4) {
                float fl; double d;
                memcpy(&fl, buf + o, 4);
                if (fl == fl && fl > -5000 && fl < 5000 && (fl > 0.001f || fl < -0.001f)) fprintf(f, "%llu f%zx %.4f\n", i, o, fl);
                memcpy(&d, buf + o, 8);
                if (o % 8 == 0 && d == d && d > -5000 && d < 5000 && (d > 0.001 || d < -0.001)) fprintf(f, "%llu d%zx %.4f\n", i, o, d);
            }
        }
        fclose(f);
        log("dev: osnap +%lx to %s", off, path);
        return;
    }
    S = site; SL = slide;
    float x, z, c; unsigned b4, b24, b34, b35;
    float rad, d;
    if (sscanf(args, "dig %f %f %f %f", &x, &z, &rad, &d) == 4) {   // lower the top layer by up to d in a disc, cone shaped
        float cs = *(float *)(site + 0x379c), vol = 0;
        int mat = -1, n = 0;
        for (float dz = -rad; dz <= rad; dz += cs)
            for (float dx = -rad; dx <= rad; dx += cs) {
                float r2 = sqrtf(dx * dx + dz * dz);
                if (r2 > rad) continue;
                int ok;
                ColRef r = col_find(x + dx, z + dz, &ok);
                if (!ok) continue;
                Col col = col_get(r);
                int t = top_layer(&col);
                if (t < 0) continue;
                float take = d * (1 - r2 / rad), have = col.f[4 + t];
                if (take > have - 0.05f) take = have - 0.05f;   // ponytail: one layer per cell, never digs through to the next one
                if (take <= 0) continue;
                col.f[4 + t] -= take;
                col_set(r, &col);
                vol += take * cs * cs;
                if (mat < 0) mat = (((uint32_t *)col.f)[3] >> (8 * t)) & 0x1f;
                n++;
            }
        log("dev: dug %.4f m3 of material %d from %d cells", vol, mat, n);
        return;
    }
    unsigned m2; float v;
    if (sscanf(args, "drop %f %f %f %u %f", &x, &z, &rad, &m2, &v) == 5) {   // lay v m3 of material m2 as a cone of radius rad
        float cs = *(float *)(site + 0x379c), wsum = 0;
        for (int pass = 0; pass < 2; pass++)
            for (float dz = -rad; dz <= rad; dz += cs)
                for (float dx = -rad; dx <= rad; dx += cs) {
                    float r2 = sqrtf(dx * dx + dz * dz);
                    if (r2 > rad) continue;
                    float wgt = 1 - r2 / rad;
                    if (pass == 0) { wsum += wgt; continue; }
                    int ok;
                    ColRef r = col_find(x + dx, z + dz, &ok);
                    if (!ok) continue;
                    float cap = 1e30f;
                    void (*lay)(uintptr_t, float, float, unsigned, unsigned long) = (void *)(0x1008547e8 + slide);
                    lay(site, cap, v * wgt / wsum / (cs * cs), (unsigned)(uint32_t)r.id, m2);
                }
        log("dev: dropped %.4f m3 of material %u", v, m2);
        return;
    }
    if (sscanf(args, "crat %f %f %f %u %u %u %u", &x, &z, &c, &b4, &b24, &b34, &b35) == 7) {
        float y = ((float (*)(uintptr_t, float, float))(0x1008477fc + slide))(site, x, z);
        double spot[4] = {x, y, z, z};
        uint8_t opt[0x80] = {0};
        float one = 1.0f;
        memcpy(opt, &one, 4);
        opt[4] = b4; opt[0x24] = b24; opt[0x34] = b34; opt[0x35] = b35;
        log("dev: crat %.2f %.2f %.2f c %.2f opts %u %u %u %u", x, y, z, c, b4, b24, b34, b35);
        ((void (*)(uintptr_t, const double *, const uint8_t *, float))(0x10085cad0 + slide))(site, spot, opt, c);
        log("dev: height after %.3f", ((float (*)(uintptr_t, float, float))(0x1008477fc + slide))(site, x, z));
        return;
    }
    unsigned mat; float t;
    if (sscanf(args, "lay %f %f %u %f", &x, &z, &mat, &t) == 4 || sscanf(args, "surf %f %f", &x, &z) == 2) {
        float cs = *(float *)(site + 0x379c);
        int cx = (int)floorf(x / cs) - *(int *)(site + 0x37ac), cz = (int)floorf(z / cs) - *(int *)(site + 0x37b0);
        int w = *(int *)(site + 0x378c), h = *(int *)(site + 0x3790);
        float (*surf)(uintptr_t, float, float, float) = (void *)(0x100847864 + slide);
        log("dev: cell size %.3f, grid %d x %d, cell %d %d, surface %.3f", cs, w, h, cx, cz, surf(site, x, z, 1e30f));
        if (args[0] == 'l' && cx >= 0 && cz >= 0 && cx < w && cz < h) {
            ((void (*)(uintptr_t, float, float, unsigned, unsigned long))(0x1008547e8 + slide))(site, 1e30f, t, (unsigned)(cx + w * cz), mat);
            log("dev: laid %.3f of material %u, surface now %.3f", t, mat, surf(site, x, z, 1e30f));
        }
        return;
    }
    if (sscanf(args, "col %f %f", &x, &z) == 2) {
        float cs = *(float *)(site + 0x379c);
        int w = *(int *)(site + 0x378c);
        unsigned cell = (unsigned)((int)floorf(x / cs) - *(int *)(site + 0x37ac) + w * ((int)floorf(z / cs) - *(int *)(site + 0x37b0)));
        struct R { uint64_t id; uint32_t slot; } (*find)(uintptr_t, unsigned, float) = (void *)(0x1005bb868 + slide);
        struct R r = find(site + 0x3700, cell, 1e30f);
        if ((int64_t)r.id < 0) {
            float *c = ((float *(*)(uintptr_t, uint64_t))(0x1005af098 + slide))(site + 0x3700, r.id);
            uint32_t *u = (uint32_t *)c;
            log("dev: col %u dense (slot %u): %.3f %.3f %08x %08x | %.3f %.3f %.3f %.3f", cell, r.slot, c[0], c[1], u[2], u[3], c[4], c[5], c[6], c[7]);
            return;
        }
        uint32_t lo = (uint32_t)r.id, W = *(uint32_t *)(site + 0x378c);
        uint32_t q = lo / W, idx = (q >> 5) * *(uint32_t *)(site + 0x3794) + ((lo - q * W) >> 5);
        uint64_t tab = *(uint64_t *)(*(uint64_t *)(site + 0x38f0) + idx * 24);
        uint32_t page = *(uint32_t *)(tab + (r.id >> 32) * 4);
        float *c = (float *)(*(uint64_t *)(site + 0x3928) + ((uint64_t)page << 15) + (uint64_t)r.slot * 32);
        uint32_t *u = (uint32_t *)c;
        log("dev: col %u id %llx slot %u: %.3f %.3f %08x %08x | %.3f %.3f %.3f %.3f", cell, r.id, r.slot, c[0], c[1], u[2], u[3], c[4], c[5], c[6], c[7]);
        return;
    }
    if (sscanf(args, "hmap %f %f", &x, &z) == 2) {
        float cs = *(float *)(site + 0x379c);
        int w = *(int *)(site + 0x378c);
        unsigned cell = (unsigned)((int)floorf(x / cs) - *(int *)(site + 0x37ac) + w * ((int)floorf(z / cs) - *(int *)(site + 0x37b0)));
        float *hm = *(float **)(site + 0x3808);
        log("dev: hmap %f %f cell %u at %p = %.3f", x, z, cell, (void *)(hm + cell), hm[cell]);
        return;
    }
    if (strcmp(args, "pos") == 0) {
        uint64_t v[2], m; double pd[3]; float yaw; uint8_t flag;
        if (peek(site + 0x147c0, v, 16) || peek(v[0] + 8 * 4, &m, 8) || peek(m + 0x1480, pd, 24) || peek(m + 0x10f0, &yaw, 4)) return;
        peek(site + 0x15212, &flag, 1);
        log("dev: walker %llx at %.2f %.2f %.2f yaw %.3f, flag %u", m, pd[0], pd[1], pd[2], yaw, flag);
        return;
    }
    if (strcmp(args, "near") == 0) {   // float and double triples near the walker at ground height, in walker and site
        uint64_t v[2], m; double p[3];
        int ci; peek(site + 0x14b74, &ci, 4);
        if (peek(site + 0x147c0, v, 16) || peek(v[0] + 8 * ci, &m, 8) || peek(m + 0x1480, p, 24)) return;
        static uint8_t buf[0x30000];
        uint64_t bases[2] = {m, site}; size_t lens[2] = {0x6000, 0x30000};
        for (int b = 0; b < 2; b++) {
            memset(buf, 0, sizeof buf);
            for (size_t c = 0; c < lens[b]; c += 0x1000) peek(bases[b] + c, buf + c, 0x1000);
            for (size_t o = 0; o + 24 <= lens[b]; o += 4) {
                float f[3]; double d[3];
                memcpy(f, buf + o, 12);
                if (fabsf(f[0] - (float)p[0]) < 6 && fabsf(f[2] - (float)p[2]) < 6 && fabsf(f[1] - (float)p[1]) < 3)
                    log("near: %s f+%zx %.3f %.3f %.3f", b ? "site" : "walker", o, f[0], f[1], f[2]);
                memcpy(d, buf + o, 24);
                if (o % 8 == 0 && fabs(d[0] - p[0]) < 6 && fabs(d[2] - p[2]) < 6 && fabs(d[1] - p[1]) < 3)
                    log("near: %s d+%zx %.3f %.3f %.3f", b ? "site" : "walker", o, d[0], d[1], d[2]);
            }
        }
        log("near: walker at %.3f %.3f %.3f", p[0], p[1], p[2]);
        return;
    }
    if (strcmp(args, "view") == 0) {   // the main loop's view, if the site lives in the main loop's frame
        uint8_t b[0x40];
        if (peek(site - 0xed80, b, sizeof b)) { log("view: unreadable"); return; }
        double *d = (double *)b;
        float *f = (float *)(b + 0x20);
        log("view: site %lx pos %.2f %.2f %.2f yaw %.3f pitch %.3f fov %.2f roll %.3f", (unsigned long)site, d[0], d[1], d[2],
            f[0], f[1], f[2], f[3]);
        return;
    }
    if (strcmp(args, "mlist") == 0) {   // every machine: index, name, the walker's position and yaw fields
        uint64_t v[2]; int ci = -1;
        peek(site + 0x14b74, &ci, 4);
        if (peek(site + 0x147c0, v, 16)) return;
        for (int i = 0; i < (int)((v[1] - v[0]) / 8); i++) {
            uint64_t m; double p[3]; float yaw; char name[64] = {0}; uint64_t s[3];
            if (peek(v[0] + 8 * i, &m, 8) || peek(m + 8, s, 24)) continue;
            if (((uint8_t *)s)[23] & 0x80) peek(s[0], name, s[1] < 63 ? s[1] : 63); else memcpy(name, s, 23);
            peek(m + 0x1480, p, 24); peek(m + 0x10f0, &yaw, 4);
            log("mlist: %d%s %llx %s at %.2f %.2f %.2f yaw %.3f", i, i == ci ? "*" : "", m, name, p[0], p[1], p[2], yaw);
        }
        return;
    }
    int mi;
    if (sscanf(args, "msnap %d %511s", &mi, path) == 2) {   // machine mi's first 0x8000 bytes: floats, small ints
        uint64_t v[2], m;
        if (peek(site + 0x147c0, v, 16) || peek(v[0] + 8 * mi, &m, 8)) return;
        static uint8_t b[0x8000];
        memset(b, 0, sizeof b);
        for (size_t c = 0; c < sizeof b; c += 0x1000) peek(m + c, b + c, 0x1000);
        FILE *f = fopen(path, "w");
        for (size_t o = 0; o + 4 <= sizeof b; o += 4) {
            float x; int32_t n; memcpy(&x, b + o, 4); memcpy(&n, b + o, 4);
            if (n >= -1 && n < 256) fprintf(f, "%zx i %d\n", o, n);
            else if (x == x && fabsf(x) < 1e5f && fabsf(x) > 1e-4f) fprintf(f, "%zx f %.4f\n", o, x);
        }
        fclose(f);
        log("dev: msnap %d %llx to %s", mi, m, path);
        return;
    }
    log("dev: site %lx slide %lx args '%s'", (unsigned long)site, (unsigned long)slide, args);
}
