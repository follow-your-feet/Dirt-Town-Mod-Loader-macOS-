// Commands for finding things in the running game: write lines to macloader/cmd.txt, the next site step runs
// them and deletes the file. Output goes to macloader.log.
//   ui             the game's ImGui windows shown in the next frame
//   dump ADDR N    hex dump of N bytes at ADDR (hex), or +OFF from the site
//   dev ARGS       copy build/libdtdev.dylib, load it and call its ml_dev(site, ARGS, ml_log, slide): experiments
//                  in C without restarting the game (dev/dev.c, ./build.sh dev)
#include "loader.h"
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char g_cmd[1024], g_dir[1024];

// Reads memory without crashing on a bad pointer.
static int peek(uintptr_t at, void *out, size_t n) {
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), at, n, (mach_vm_address_t)out, &got) == KERN_SUCCESS && got == n ? 0 : -1;
}

static void dump(uintptr_t site, const char *arg) {
    unsigned long a = 0, n = 0;
    if (*arg == '+') { sscanf(arg + 1, "%lx %lu", &a, &n); a += site; }
    else sscanf(arg, "%lx %lu", &a, &n);
    uint8_t b[4096];
    if (n > sizeof b) n = sizeof b;
    if (peek(a, b, n)) { ml_log("dump %lx: unreadable", a); return; }
    for (unsigned long i = 0; i < n; i += 16) {
        char hex[49] = {0}, asc[17] = {0};
        for (unsigned long j = 0; j < 16 && i + j < n; j++) {
            snprintf(hex + j * 3, 4, "%02x ", b[i + j]);
            asc[j] = b[i + j] >= 32 && b[i + j] < 127 ? (char)b[i + j] : '.';
        }
        ml_log("%lx +%04lx  %-48s %s", a + i, i, hex, asc);
    }
}

static void dev(uintptr_t site, const char *args) {
    static int n;
    char lib[1100], copy[1100], b[65536];
    snprintf(lib, sizeof lib, "%s/libdtdev.dylib", g_dir);
    snprintf(copy, sizeof copy, "/tmp/dtdev-%d-%d.dylib", getpid(), n++);   // a new name: dlopen would reuse the last one
    FILE *in = fopen(lib, "rb"), *out = fopen(copy, "wb");
    size_t got;
    while (in && out && (got = fread(b, 1, sizeof b, in)) > 0) fwrite(b, 1, got, out);
    if (in) fclose(in);
    if (out) fclose(out);
    void *h = dlopen(copy, RTLD_NOW | RTLD_LOCAL);
    void (*fn)(uintptr_t, const char *, void (*)(const char *, ...), uintptr_t) = h ? dlsym(h, "ml_dev") : NULL;
    if (fn) fn(site, args, ml_log, ml_slide());
    else ml_log("dev: cannot load %s: %s", lib, dlerror());
    if (h) dlclose(h);
    unlink(copy);
}

void ml_devcmd_tick(uintptr_t site) {
    if (!*g_cmd || access(g_cmd, R_OK)) return;
    FILE *f = fopen(g_cmd, "r");
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "dump ", 5) == 0) dump(site, line + 5);
        else if (strcmp(line, "ui") == 0) ml_ui_dump_windows();
        else if (strncmp(line, "dev", 3) == 0) dev(site, line[3] ? line + 4 : "");
        else if (*line) ml_log("cmd: unknown '%s'", line);
    }
    if (f) fclose(f);
    unlink(g_cmd);
}

void ml_devcmd_init(const char *root) {
    Dl_info info;
    if (dladdr((void *)ml_devcmd_init, &info) && info.dli_fname) {
        snprintf(g_dir, sizeof g_dir, "%s", info.dli_fname);
        char *slash = strrchr(g_dir, '/');
        if (slash) *slash = 0;
    }
    snprintf(g_cmd, sizeof g_cmd, "%s/cmd.txt", root);
    unlink(g_cmd);
}
