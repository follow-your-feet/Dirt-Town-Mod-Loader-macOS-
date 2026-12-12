// Dozer XL: the game's crawler dozer, 1.5 times as big, as an official (format 2) mod item beside the game's own.
//
// The item's own files (assets/game: mod.toml, dozer_xl.toml, the step script) ship with this mod. The model, rig,
// station picture and sounds are the game's: at each start this code takes them from the player's own data.pack,
// scales the model and rig, and writes the whole mod into the game's mods folder of every Steam account
// (~/Library/Application Support/Dirt Town/<account>/mods/dozer_xl), where the game loads it as any official mod.
// Switched off in MAC MODS, that folder goes again; both count from the game's next start (the page says so: it
// counts assets/game as data).
#include "macloader.h"
#include <dirent.h>
#include <removefile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define S 1.5f   // size

static char g_dir[1024];

static int put(const char *dir, const char *name, const void *b, size_t n) {
    char p[1400];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    int ok = f && fwrite(b, 1, n, f) == n;
    if (f) fclose(f);
    if (!ok) ml_log("dozer_xl: cannot write %s", p);
    return ok;
}

static char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc(*n + 1);
    if (fread(b, 1, *n, f) != *n) { free(b); b = NULL; }
    else b[*n] = 0;
    fclose(f);
    return b;
}

// DIGM: header <4sIIIII> (magic, version, parts, ranges, vertices, indices); a part is a 32 byte name, its parent,
// pivot xyz and rotation xyzw; a range 20 bytes; a vertex position xyz, normal xyz, rgba. Pivots and positions scale.
static int scale_mesh(uint8_t *d, size_t n) {
    uint32_t h[6];
    if (n < 24) return 0;
    memcpy(h, d, 24);
    if (memcmp(d, "DIGM", 4)) return 0;
    size_t parts = 24, verts = parts + 64 * (size_t)h[2] + 20 * (size_t)h[3];
    if (verts + 28 * (size_t)h[4] > n) return 0;
    for (uint32_t i = 0; i < h[2]; i++)
        for (int k = 0; k < 3; k++) ((float *)(d + parts + 64 * i + 36))[k] *= S;
    for (uint32_t i = 0; i < h[4]; i++)
        for (int k = 0; k < 3; k++) ((float *)(d + verts + 28 * i))[k] *= S;
    return 1;
}

// The rig's lengths scale: every number of the length keys, and of the 4x4 bind matrices only the translation.
static char *scale_rig(const char *src) {
    static const char *lengths[] = {"points", "phase_m", "length", "radius_m", "barrel_length_m", "weight_min",
                                    "weight_max", "radius", NULL};
    size_t cap = strlen(src) * 2 + 64, o = 0;
    char *out = malloc(cap);
    for (const char *line = src; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        char key[64] = "";
        sscanf(line, " %63[a-z_0-9]", key);
        const char *eq = memchr(line, '=', len);
        int all = 0, matrix = !strcmp(key, "inverse0") || !strcmp(key, "inverse1");
        for (int i = 0; lengths[i]; i++) all |= !strcmp(key, lengths[i]);
        if (!eq || !(all || matrix)) {
            memcpy(out + o, line, len);
            o += len;
        } else {
            size_t head = (size_t)(eq + 1 - line);
            memcpy(out + o, line, head);
            o += head;
            int idx = 0;
            for (const char *p = eq + 1; p < line + len;) {
                char *after = (char *)p;
                double x = (*p == '-' || (*p >= '0' && *p <= '9')) ? strtod(p, &after) : 0;
                if (after == p) { out[o++] = *p++; continue; }
                if (all || (idx >= 12 && idx <= 14)) x *= S;
                o += (size_t)snprintf(out + o, cap - o, "%.9g", x);
                idx++;
                p = after;
            }
        }
        if (end) out[o++] = '\n';
        line = end ? end + 1 : line + len;
        if (o + 4096 > cap) out = realloc(out, cap *= 2);
    }
    out[o] = 0;
    return out;
}

static int copy_from_pack(const char *dir, const char *from, const char *to) {
    size_t n;
    void *b = ml_pack_read(from, &n);
    int ok = b && put(dir, to, b, n);
    free(b);
    return ok;
}

static void build(const char *dir) {
    mkdir(dir, 0755);
    int ok = 1;
    // the item's own files
    static const char *own[] = {"mod.toml", "dozer_xl.toml", "dozer_xl_step.luau"};
    char *item = NULL;
    for (int i = 0; i < 3; i++) {
        char p[1400];
        size_t n;
        snprintf(p, sizeof p, "%s/assets/game/%s", g_dir, own[i]);
        char *b = slurp(p, &n);
        ok &= b && put(dir, own[i], b, n);
        if (i == 1) item = b;
        else free(b);
    }
    // the game's: model and rig scaled, picture and the sounds the item names
    size_t n;
    uint8_t *mesh = ml_pack_read("machines/dozer.mesh", &n);
    ok &= mesh && scale_mesh(mesh, n) && put(dir, "dozer_xl.mesh", mesh, n);
    free(mesh);
    char *rig = ml_pack_read("machines/dozer_rig.toml", &n);
    if (rig) rig = realloc(rig, n + 1), rig[n] = 0;
    char *scaled = rig ? scale_rig(rig) : NULL;
    ok &= scaled && put(dir, "dozer_xl_rig.toml", scaled, strlen(scaled));
    free(rig);
    free(scaled);
    ok &= copy_from_pack(dir, "ui/machines/dozer.jpg", "dozer_xl.jpg");
    for (char *q = item; q && (q = strstr(q, ".wav\""));) {   // "name.wav"
        char *a = q;
        while (a > item && a[-1] != '"') a--;
        char wav[128], from[160];
        snprintf(wav, sizeof wav, "%.*s.wav", (int)(q - a), a);
        snprintf(from, sizeof from, "sounds/%s", wav);
        ok &= copy_from_pack(dir, from, wav);
        q += 5;
    }
    free(item);
    ml_log("dozer_xl: %s %s", ok ? "built" : "built with errors (see above)", dir);
}

// fn(<account>/mods/dozer_xl) for every Steam account folder of the game
static void each_account(void (*fn)(const char *dir)) {
    const char *home = getenv("HOME");
    char root[1024];
    snprintf(root, sizeof root, "%s/Library/Application Support/Dirt Town", home ? home : "");
    DIR *d = opendir(root);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9' || e->d_name[strspn(e->d_name, "0123456789")]) continue;
        char mods[1400], dir[1500];
        snprintf(mods, sizeof mods, "%s/%s/mods", root, e->d_name);
        struct stat st;
        if (!lstat(mods, &st) && S_ISLNK(st.st_mode)) continue;   // splitscreen's player 2 shares player 1's mods
        mkdir(mods, 0755);
        snprintf(dir, sizeof dir, "%s/dozer_xl", mods);
        fn(dir);
    }
    if (d) closedir(d);
}

static void drop(const char *dir) {
    removefile(dir, NULL, REMOVEFILE_RECURSIVE);
    ml_log("dozer_xl: removed %s", dir);
}

ML_MOD_START(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    each_account(build);   // ponytail: rebuilt every start (well under a second), no staleness to track
}

ML_MOD_SWITCHED(int on) {
    each_account(on ? build : drop);
}
