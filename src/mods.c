// Code mods: mods/<name>/<name>.dylib, started with ml_mod_start(<its folder>). A folder starting with _ is skipped.
#include "loader.h"
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>

void ml_load_mods(const char *mods) {
    DIR *d = opendir(mods);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.' || e->d_name[0] == '_') continue;
        char dir[1024], lib[1300];
        snprintf(dir, sizeof dir, "%s/%s", mods, e->d_name);
        snprintf(lib, sizeof lib, "%s/%s.dylib", dir, e->d_name);
        if (access(lib, R_OK)) continue;
        void *h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
        void (*start)(const char *) = h ? (void (*)(const char *))dlsym(h, "ml_mod_start") : NULL;
        if (!start) {
            ml_log("mod %s: cannot start: %s", e->d_name, h ? "no ml_mod_start" : dlerror());
            continue;
        }
        ml_log("mod %s: started", e->d_name);
        start(dir);
    }
    if (d) closedir(d);
}
