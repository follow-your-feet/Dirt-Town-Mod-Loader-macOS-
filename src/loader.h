// The loader's own parts; the API for mods is include/macloader.h.
#pragma once
#include "../include/macloader.h"

// Builds <cache_dir>/data.pack = pack + the override files under <mods>/<mod>/override/.
// Returns the number of override files (path of the copy in out), 0 when there are none, -1 on error.
int ml_build_pack(const char *pack, const char *mods, const char *cache_dir, char *out, size_t out_n);
// Opens the code mods in <mods>/<name>/<name>.dylib and starts them (src/mods.c).
void ml_load_mods(const char *mods);
extern int ml_starting;                        // the mod being started, -1 outside its start
int ml_mod_on(int mod);                        // a mod's functions run (-1: the loader's own)
int ml_switch_mod(const char *name, int on);   // 1 when its code is switched now (0: none, or not startable)
void ml_restart(void);                         // quits the game and starts it again with the loader
// Identify the main executable before installing any game hooks (src/game.c).
struct mach_header_64;
uint32_t ml_identify_game(const struct mach_header_64 *h);
int ml_game_init(void);
// Hooks the site's step (src/site.c): runs the mods' ml_on_site_step functions, the dev commands, and attaches to
// the game's Dear ImGui once it is up.
int ml_site_init(void);
void ml_camera_init(void);
extern uintptr_t ml_site_now;
extern int ml_site_age;
extern float ml_disp_w, ml_disp_h;
// Dear ImGui in the game's frame (src/ui.cpp): attach once the game's context is up, 1 when attached.
int ml_ui_attach(void);
void ml_ui_dump_windows(void);
// The tool belt (src/belt.cpp): measured before the mods' frame functions, their slots drawn after them.
void ml_belt_begin(void);
void ml_belt_end(void);
// The loader's page in the game's main menu (src/menu.cpp): its mods, switched on and off.
void ml_menu_init(const char *mods, int german);
void ml_menu_frame(void);   // logs the game's windows shown in the next frame
// Development commands from <root>/cmd.txt (src/devcmd.c), run on each site step.
void ml_devcmd_init(const char *root);
void ml_devcmd_tick(uintptr_t site);
