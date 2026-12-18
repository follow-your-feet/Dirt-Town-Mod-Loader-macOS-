// Code mods: mods/<name>/<name>.dylib, started with ml_mod_start(<its folder>). A folder starting with _ is off.
// A code mod is switched on and off while the game runs: its site step and frame functions are skipped while it is
// off, and its ml_mod_switched(int on), if it has one, is told. A mod off at the game's start is started when it is
// first switched on. Data mods (override/) count from the next start: the game reads data.pack's index once.
#include "loader.h"
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static struct {
    char name[256];
    int on;
    void (*switched)(int on);
    unsigned (*station_limits)(void);
} g_mods[64];
static int g_n;
static char g_dir[1024];
int ml_starting = -1;   // the mod whose ml_mod_start runs: what it registers is its own

int ml_mod_on(int mod) { return mod < 0 || g_mods[mod].on; }

unsigned ml_station_limits(void) {
    unsigned flags = 0;
    for (int i = 0; i < g_n; ++i)
        if (g_mods[i].on && g_mods[i].station_limits)
            flags |= g_mods[i].station_limits();
    return flags;
}

static int start(const char *name) {
    char dir[1024], lib[1300];
    snprintf(dir, sizeof dir, "%s/%s", g_dir, name);
    snprintf(lib, sizeof lib, "%s/%s.dylib", dir, name);
    if (access(lib, R_OK) || g_n == 64) return -1;
    void *h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    void (*fn)(const char *) = h ? (void (*)(const char *))dlsym(h, "ml_mod_start") : NULL;
    if (!fn) {
        ml_log("mod %s: cannot start: %s", name, h ? "no ml_mod_start" : dlerror());
        return -1;
    }
    int i = g_n++;
    snprintf(g_mods[i].name, sizeof g_mods[i].name, "%s", name);
    g_mods[i].on = 1;
    g_mods[i].switched = (void (*)(int))dlsym(h, "ml_mod_switched");
    g_mods[i].station_limits = (unsigned (*)(void))dlsym(h, "ml_mod_station_limits");
    ml_log("mod %s: started", name);
    ml_starting = i;
    fn(dir);
    ml_starting = -1;
    return i;
}

void ml_load_mods(const char *mods) {
    snprintf(g_dir, sizeof g_dir, "%s", mods);
    DIR *d = opendir(mods);
    struct dirent *e;
    while (d && (e = readdir(d)))
        if (e->d_name[0] != '.' && e->d_name[0] != '_') start(e->d_name);
    if (d) closedir(d);
}

int ml_switch_mod(const char *name, int on) {
    for (int i = 0; i < g_n; i++)
        if (strcmp(g_mods[i].name, name) == 0) {
            g_mods[i].on = on;
            if (g_mods[i].switched) g_mods[i].switched(on);
            ml_log("mod %s: switched %s", name, on ? "on" : "off");
            return 1;
        }
    return on && start(name) >= 0;
}
