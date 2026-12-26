// Data overrides: builds a copy of data.pack with the mods' override files in it.
//
// data.pack: "DIGP", then masked { u32 version, u64 index_off, u64 index_len } at offset 4.
// Index (masked): u32 count, then per file { u16 name_len, name, u8 deflated, u64 off, u64 raw, u64 stored }.
// The mask is a 32 byte key XORed by absolute file offset.
//
// The copy is an APFS clone (instant, shares blocks), the override files and a new index are
// appended at its end and the header points at the new index. The game is given the copy's path.
#include "loader.h"
#include <copyfile.h>
#include <errno.h>
#include <fts.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ctype.h>
#include <zlib.h>

static const uint8_t KEY[32] = {
    0x13, 0xd2, 0x7a, 0x8a, 0xdf, 0x02, 0x2f, 0x76, 0xca, 0xc1, 0x0a, 0x0a, 0x53, 0xbe, 0xc4, 0x44,
    0xb6, 0xd5, 0x16, 0x5d, 0x27, 0xbf, 0xf9, 0x68, 0x5e, 0xe5, 0x5d, 0x3f, 0xec, 0xd6, 0xf7, 0x5a};

static void mask(uint8_t *b, size_t n, uint64_t off) {
    for (size_t i = 0; i < n; i++) b[i] ^= KEY[(off + i) % 32];
}

typedef struct {
    char *name;     // as stored in the index
    uint8_t packed;
    uint64_t off, raw, stored;
    char *src;      // override file on disk, or NULL
} Entry;

typedef struct {
    Entry *e;
    size_t n, cap;
} Index;

static void clear_index(Index *ix) {
    for (size_t i = 0; i < ix->n; i++) { free(ix->e[i].name); free(ix->e[i].src); }
    free(ix->e);
}

static Entry *find(Index *ix, const char *rel) {
    for (size_t i = 0; i < ix->n; i++)
        if (strcasecmp(ix->e[i].name, rel) == 0) return &ix->e[i];
    return NULL;
}

static Entry *add(Index *ix) {
    if (ix->n == ix->cap) {
        ix->cap = ix->cap ? ix->cap * 2 : 1024;
        ix->e = realloc(ix->e, ix->cap * sizeof(Entry));
    }
    memset(&ix->e[ix->n], 0, sizeof(Entry));
    return &ix->e[ix->n++];
}

static int read_index(FILE *f, Index *ix, uint64_t *index_off) {
    uint8_t h[24];
    if (fseeko(f, 0, SEEK_SET) || fread(h, 1, 24, f) != 24 || memcmp(h, "DIGP", 4)) return -1;
    mask(h + 4, 20, 4);
    uint32_t ver;
    uint64_t off, len;
    memcpy(&ver, h + 4, 4);
    memcpy(&off, h + 8, 8);
    memcpy(&len, h + 16, 8);
    if (ver != 1) { ml_log("data.pack version %u, this loader knows 1: overrides off", ver); return -1; }
    uint8_t *b = malloc(len);
    if (!b || fseeko(f, (off_t)off, SEEK_SET) || fread(b, 1, len, f) != len) { free(b); return -1; }
    mask(b, len, off);
    uint32_t count;
    size_t q = 4;
    memcpy(&count, b, 4);
    for (uint32_t i = 0; i < count && q + 2 <= len; i++) {
        uint16_t nl;
        memcpy(&nl, b + q, 2); q += 2;
        Entry *e = add(ix);
        e->name = strndup((char *)b + q, nl); q += nl;
        e->packed = b[q++];
        memcpy(&e->off, b + q, 8); memcpy(&e->raw, b + q + 8, 8); memcpy(&e->stored, b + q + 16, 8);
        q += 24;
    }
    free(b);
    *index_off = off;
    return 0;
}

static int by_name(const FTSENT **a, const FTSENT **b) { return strcmp((*a)->fts_name, (*b)->fts_name); }

// Collects every file under <mods>/<mod>/override/. Later mods (by name) win, like the Windows loader.
static int collect(const char *mods, Index *ix, FILE *stamp) {
    char *roots[] = {(char *)mods, NULL};
    FTS *fts = fts_open(roots, FTS_PHYSICAL | FTS_NOCHDIR, by_name);
    if (!fts) return 0;
    int found = 0;
    FTSENT *ent;
    while ((ent = fts_read(fts))) {
        if (ent->fts_info != FTS_F) continue;
        // <mods>/<mod>/override/<rel>
        const char *p = ent->fts_path + strlen(mods);
        while (*p == '/') p++;
        const char *ov = strstr(p, "/override/");
        if (!ov || p[0] == '_' || p[0] == '.') continue;
        if (memchr(p, '/', (size_t)(ov - p))) continue;   // only <mod>/override, not deeper
        const char *rel = ov + strlen("/override/");
        if (!*rel || strstr(rel, "/.") || rel[0] == '.') continue;
        Entry *e = find(ix, rel);
        if (e && e->src) ml_log("CONFLICT %s: %s wins over %s", rel, ent->fts_path, e->src);
        if (!e) { e = add(ix); e->name = strdup(rel); ml_log("override adds %s", rel); }
        else ml_log("override %s <- %s", rel, ent->fts_path);
        free(e->src);
        e->src = strdup(ent->fts_path);
        found++;
        fprintf(stamp, "%s %lld %ld.%09ld\n", ent->fts_path, (long long)ent->fts_statp->st_size,
                (long)ent->fts_statp->st_mtimespec.tv_sec, ent->fts_statp->st_mtimespec.tv_nsec);
    }
    fts_close(fts);
    return found;
}

static int write_at(FILE *f, uint64_t off, const void *src, size_t n) {
    uint8_t *b = malloc(n ? n : 1);
    memcpy(b, src, n);
    mask(b, n, off);
    int ok = fseeko(f, (off_t)off, SEEK_SET) == 0 && fwrite(b, 1, n, f) == n;
    free(b);
    return ok ? 0 : -1;
}

static char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseeko(f, 0, SEEK_END);
    *n = (size_t)ftello(f);
    fseeko(f, 0, SEEK_SET);
    char *b = malloc(*n ? *n : 1);
    if (fread(b, 1, *n, f) != *n) { free(b); b = NULL; }
    fclose(f);
    return b;
}

static char g_game_pack[1024];   // the game's own data.pack, for ml_pack_read

void *ml_pack_read(const char *name, size_t *n) {
    FILE *f = fopen(g_game_pack, "rb");
    if (!f) return NULL;
    Index ix = {0};
    uint64_t index_off;
    Entry *e = read_index(f, &ix, &index_off) ? NULL : find(&ix, name);
    uint8_t *raw = NULL, *b = e ? malloc(e->stored ? e->stored : 1) : NULL;
    if (b && fseeko(f, (off_t)e->off, SEEK_SET) == 0 && fread(b, 1, e->stored, f) == e->stored) {
        mask(b, e->stored, e->off);
        if (!e->packed) { raw = b; b = NULL; }
        else {
            raw = malloc(e->raw ? e->raw : 1);
            z_stream z = {.next_in = b, .avail_in = (uInt)e->stored, .next_out = raw, .avail_out = (uInt)e->raw};
            int ok = inflateInit2(&z, -15) == Z_OK && inflate(&z, Z_FINISH) == Z_STREAM_END;
            inflateEnd(&z);
            if (!ok) { free(raw); raw = NULL; }
        }
        if (raw) *n = e->raw;
    }
    free(b);
    fclose(f);
    clear_index(&ix);
    if (!raw) ml_log("data.pack has no readable %s", name);
    return raw;
}

int ml_build_pack(const char *pack, const char *mods, const char *cache_dir, char *out, size_t out_n) {
    snprintf(g_game_pack, sizeof g_game_pack, "%s", pack);
    struct stat ps;
    if (stat(pack, &ps)) return -1;
    FILE *f = fopen(pack, "rb");
    if (!f) return -1;
    Index ix = {0};
    uint64_t index_off = 0;
    int bad = read_index(f, &ix, &index_off);
    fclose(f);
    if (bad) { ml_log("cannot read %s's index: overrides off", pack); return -1; }

    // An imported ZIP may have thousands of entries. Grow the cache key
    // with the file list. Native Mac overrides take precedence.
    char *stamp = NULL;
    size_t stamp_n = 0;
    FILE *keys = open_memstream(&stamp, &stamp_n);
    if (!keys) { clear_index(&ix); return -1; }
    fprintf(keys, "%s %lld %ld.%09ld\n", pack, (long long)ps.st_size,
            (long)ps.st_mtimespec.tv_sec, ps.st_mtimespec.tv_nsec);
    const char *windows = getenv("DT_WINDOWS_DATA");
    int found = windows && *windows ? collect(windows, &ix, keys) : 0;
    found += collect(mods, &ix, keys);
    int failed = ferror(keys);
    int result = -1;
    if (fclose(keys) || failed) goto done;
    if (!found) { result = 0; goto done; }

    char copy[1024], stamp_path[1024];
    snprintf(copy, sizeof copy, "%s/data.pack", cache_dir);
    snprintf(stamp_path, sizeof stamp_path, "%s/data.pack.stamp", cache_dir);
    snprintf(out, out_n, "%s", copy);

    size_t old_n = 0;
    char *old = slurp(stamp_path, &old_n);
    int same = old && old_n == stamp_n && memcmp(old, stamp, old_n) == 0;
    free(old);
    if (same && access(copy, R_OK) == 0) {
        ml_log("overrides unchanged, using %s", copy);
        result = found;
        goto done;
    }

    mkdir(cache_dir, 0755);
    unlink(copy);
    unlink(stamp_path);
    if (copyfile(pack, copy, NULL, COPYFILE_CLONE | COPYFILE_DATA)) {
        ml_log("cannot copy data.pack (%s): overrides off", strerror(errno));
        goto done;
    }
    FILE *w = fopen(copy, "r+b");
    if (!w) goto done;
    // New data goes where the old index was: everything after it is unused.
    uint64_t end = index_off;
    for (size_t i = 0; i < ix.n; i++) {
        Entry *e = &ix.e[i];
        if (!e->src) continue;
        size_t n;
        char *b = slurp(e->src, &n);
        if (!b) { ml_log("cannot read %s, the game's copy stays", e->src); continue; }
        if (write_at(w, end, b, n)) { free(b); fclose(w); ml_log("write failed: overrides off"); unlink(copy); goto done; }
        free(b);
        e->packed = 0; e->off = end; e->raw = e->stored = n;
        end += n;
    }
    // Index
    size_t len = 4;
    for (size_t i = 0; i < ix.n; i++) len += 2 + strlen(ix.e[i].name) + 1 + 24;
    uint8_t *b = malloc(len), *q = b;
    uint32_t count = (uint32_t)ix.n;
    memcpy(q, &count, 4); q += 4;
    for (size_t i = 0; i < ix.n; i++) {
        Entry *e = &ix.e[i];
        uint16_t nl = (uint16_t)strlen(e->name);
        memcpy(q, &nl, 2); q += 2;
        memcpy(q, e->name, nl); q += nl;
        *q++ = e->packed;
        memcpy(q, &e->off, 8); memcpy(q + 8, &e->raw, 8); memcpy(q + 16, &e->stored, 8); q += 24;
    }
    uint64_t new_index = end, new_len = len;
    int err = write_at(w, new_index, b, len);
    free(b);
    uint8_t h[20];
    uint32_t ver = 1;
    memcpy(h, &ver, 4); memcpy(h + 4, &new_index, 8); memcpy(h + 12, &new_len, 8);
    err |= write_at(w, 4, h, 20);
    err |= ftruncate(fileno(w), (off_t)(new_index + new_len));
    err |= fclose(w);
    if (err) { ml_log("write failed: overrides off"); unlink(copy); goto done; }
    FILE *s = fopen(stamp_path, "wb");
    if (s) { fwrite(stamp, 1, stamp_n, s); fclose(s); }
    ml_log("built %s with %d override file(s)", copy, found);
    result = found;
done:
    free(stamp);
    clear_index(&ix);
    return result;
}
