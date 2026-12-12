// The macOS mod loader's API for code mods.
//
// A code mod is a .dylib in the loader's mods folder: mods/<name>/<name>.dylib (examples/shovel shows one, built by
// build.sh). At the game's start the loader opens it and calls its
//     void ml_mod_start(const char *dir);   // dir: the mod's folder, for its own files and settings
// From there the mod uses the functions below; link it with -undefined dynamic_lookup, they live in the loader.
//
// Addresses of the game are those of its disassembly (unslid); add ml_slide(). They are for one build of the game:
// check the code's bytes before you patch or hook (ml_hook does), so a mod does nothing on another build.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#pragma GCC visibility push(default)

#define ML_VERSION "0.8.0"

// A mod's start function: ML_MOD_START(const char *dir) { ... }
#define ML_MOD_START __attribute__((visibility("default"))) void ml_mod_start
// Optional: told when the player switches the mod off and on again in the game (MAC MODS). While it is off the
// loader skips its site step and frame functions; anything else it set going (a hook, an event monitor) it stops
// here. ML_MOD_SWITCHED(int on) { ... }
#define ML_MOD_SWITCHED __attribute__((visibility("default"))) void ml_mod_switched

// Writes a line to macloader.log.
void ml_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// A file of the game's own data.pack (as the game ships it, without overrides), e.g. "machines/dozer.mesh": malloc'd,
// its size in *n; NULL when it is not there. Free it.
void *ml_pack_read(const char *name, size_t *n);
// Load address slide of the game executable.
uintptr_t ml_slide(void);
// Writes bytes over the game's code. 0 on success.
int ml_write_code(uintptr_t at, const void *bytes, size_t n);
// Hooks the game function at target (slid) whose first 16 bytes must equal expect; *original gets a function that
// runs the original. 0 on success.
int ml_hook(uintptr_t target, const uint8_t expect[16], void *replacement, void **original);
// Points the game's imports of the C function name (e.g. "IOHIDManagerCopyDevices") at replacement; *original gets
// the real function. For calls into system libraries and libsteam_api. Returns the number of slots rebound.
int ml_rebind(const char *name, void *replacement, void **original);
// fn runs after each step of the running site (the level being played, or the menu's); site is the game's Site*.
// Site steps stop while the game's window is in the background.
void ml_on_site_step(void (*fn)(uintptr_t site));
// fn runs at the end of each of the game's frames, inside its Dear ImGui frame: Dear ImGui calls work there as in
// the game's own UI. The game is built with Dear ImGui 1.92.9 (docking): build against third_party/imgui.
void ml_on_frame(void (*fn)(void));

// Machines of the running site (walkers too): the game's vector and its length; the one the local player controls (on
// foot: their walker), 0 if none; a machine's position (x, y up, z) and yaw (ahead is sin, cos in x, z); whether it is
// a walker. A machine's name is a std::string at +8.
uintptr_t *ml_machines(uintptr_t site, size_t *n);
uintptr_t ml_controlled(uintptr_t site);
void ml_pose(uintptr_t machine, double out[3]);
float ml_yaw(uintptr_t machine);
int ml_is_walker(uintptr_t machine);

// A world point (x, y up, z) on the screen, in ImGui's display coordinates, with the game's camera of this frame;
// 0 when it is behind the camera or no camera was built yet.
int ml_to_screen(const double world[3], float out[2]);

#pragma GCC visibility pop
#ifdef __cplusplus
}
#endif
