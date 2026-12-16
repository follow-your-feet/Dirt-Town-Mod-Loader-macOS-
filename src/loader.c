// Dirt Town mod loader for macOS.
// Injected with DYLD_INSERT_LIBRARIES. Everything it keeps lives in
// ~/Library/Application Support/Dirt Town/macloader/: mods/, cache/, macloader.log. Data mods: mods/<mod>/override/,
// code mods: mods/<mod>/<mod>.dylib (include/macloader.h).
#include "loader.h"
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <mach-o/dyld.h>

#define DYLD_INTERPOSE(_new, _old) \
    __attribute__((used)) static struct { const void *n; const void *o; } _interpose_##_old \
    __attribute__((section("__DATA,__interpose"))) = { (const void *)&_new, (const void *)&_old };

static FILE *g_log;
static int g_trace;              // DT_LOADER_TRACE=1: log every file the game opens
static char g_pack[1024];        // the game's data.pack
static char g_pack_copy[1024];   // ours, with overrides; empty when none

void ml_log(const char *fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

#include <CoreFoundation/CoreFoundation.h>
static int system_german(void) {
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    char lang[16] = "";
    if (langs && CFArrayGetCount(langs) > 0)
        CFStringGetCString((CFStringRef)CFArrayGetValueAtIndex(langs, 0), lang, sizeof lang, kCFStringEncodingUTF8);
    if (langs) CFRelease(langs);
    return strncmp(lang, "de", 2) == 0;
}

__attribute__((constructor)) static void start(void) {
    const char *home = getenv("HOME");
    char root[1024], path[1024], mods[1024], cache[1024];
    snprintf(root, sizeof root, "%s/Library/Application Support/Dirt Town/macloader", home ? home : "/tmp");
    if (getenv("ML_ROOT")) snprintf(root, sizeof root, "%s", getenv("ML_ROOT"));   // a test copy keeps its own mods
    snprintf(mods, sizeof mods, "%s/mods", root);
    snprintf(cache, sizeof cache, "%s/cache", root);
    mkdir(root, 0755);
    mkdir(mods, 0755);
    const char *log = getenv("ML_LOG");   // a second copy of the game (splitscreen) logs apart
    snprintf(path, sizeof path, "%s/%s", root, log ? log : "macloader.log");
    g_log = fopen(path, "w");
    g_trace = getenv("DT_LOADER_TRACE") != NULL;

    char exe[1024];
    uint32_t n = sizeof exe;
    if (_NSGetExecutablePath(exe, &n) != 0) strcpy(exe, "?");
    time_t t = time(NULL);
    char when[32];
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&t));
    ml_log("macloader %s, %s, pid %d, %s", ML_VERSION, when, getpid(), exe);

    // data.pack sits next to the executable
    snprintf(g_pack, sizeof g_pack, "%s", exe);
    char *slash = strrchr(g_pack, '/');
    if (slash) snprintf(slash + 1, sizeof g_pack - (size_t)(slash + 1 - g_pack), "data.pack");
    int r = ml_build_pack(g_pack, mods, cache, g_pack_copy, sizeof g_pack_copy);
    if (r <= 0) g_pack_copy[0] = 0;
    ml_log(r > 0 ? "data overrides on: %d file(s)" : r == 0 ? "no data overrides" : "data overrides off", r);
    if (!ml_game_init() || !ml_site_init()) return;
    ml_devcmd_init(root);
    ml_camera_init();
    ml_load_mods(mods);
    ml_menu_init(mods, system_german());   // ponytail: the game's own language setting would be better
}

static FILE *my_fopen(const char *p, const char *m) {
    const char *real = p;
    if (g_pack_copy[0] && p && strcmp(p, g_pack) == 0) real = g_pack_copy;
    FILE *f = fopen(real, m);
    if (g_trace && p) ml_log("fopen %s%s -> %s", p, real != p ? " (ours)" : "", f ? "ok" : "fail");
    return f;
}
DYLD_INTERPOSE(my_fopen, fopen)
