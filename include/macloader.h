// The macOS mod loader's API for code mods.
//
// A code mod is a .dylib in the loader's mods folder: mods/<name>/<name>.dylib (examples/shovel shows one, built by
// build.sh). At the game's start the loader opens it and calls its
//     void ml_mod_start(const char *dir);   // dir: the mod's folder, for its own files and settings
// From there the mod uses the functions below; link it with -undefined dynamic_lookup, they live in the loader.
//
// Addresses of the game are those of its disassembly (unslid); add ml_slide(). Select addresses and field offsets
// for the running build. Check the code bytes before patching or hooking (ml_hook does this).
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#pragma GCC visibility push(default)

#define ML_VERSION "0.12.0"

#ifdef __cplusplus
#define ML_EXTERN_C extern "C"
#else
#define ML_EXTERN_C
#endif
// A mod's start function: ML_MOD_START(const char *dir) { ... }
#define ML_MOD_START ML_EXTERN_C __attribute__((visibility("default"))) void ml_mod_start
// Optional: told when the player switches the mod off and on again in the game (MAC MODS). While it is off the
// loader skips its site step and frame functions; anything else it set going (a hook, an event monitor) it stops
// here. ML_MOD_SWITCHED(int on) { ... }
#define ML_MOD_SWITCHED ML_EXTERN_C __attribute__((visibility("default"))) void ml_mod_switched

// Writes a line to macloader.log.
void ml_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// A file of the game's own data.pack (as the game ships it, without overrides), e.g. "machines/dozer.mesh": malloc'd,
// its size in *n; NULL when it is not there. Free it.
void *ml_pack_read(const char *name, size_t *n);
// Load address slide of the game executable.
uintptr_t ml_slide(void);
// The UUID prefix of a supported game, or 0. The loader checks the whole UUID before starting code mods.
#define ML_GAME_D2C66119 0xD2C66119u
#define ML_GAME_C490278E 0xC490278Eu
#define ML_GAME_35805539 0x35805539u
#define ML_GAME_CF5E3BC2 0xCF5E3BC2u
uint32_t ml_game_build(void);
// For the known builds, in release order. Only use after game identification.
#define ML_GAME_VALUE(beta, staging3, b358, cf5e)                                               \
    (ml_game_build() == ML_GAME_CF5E3BC2   ? (cf5e)                                            \
     : ml_game_build() == ML_GAME_35805539 ? (b358)                                            \
     : ml_game_build() == ML_GAME_C490278E ? (staging3)                                        \
                                           : (beta))
// The game's lists at v: std::vector {begin, end, capacity} up to 35805539, since CF5E3BC2 its own {begin, count,
// capacity}. Their count of elements of size bytes; ml_vec_set writes a begin and count back the same way.
static inline size_t ml_vec_n(uintptr_t v, size_t size) {
    uintptr_t b = *(const uintptr_t *)v, e = *(const uintptr_t *)(v + 8);
    if (ml_game_build() == ML_GAME_CF5E3BC2) return b ? (size_t)e : 0;
    return b && e > b ? (e - b) / size : 0;
}
static inline void ml_vec_set(uintptr_t v, void *b, size_t n, size_t cap, size_t size) {
    *(void **)v = b;
    *(uintptr_t *)(v + 8) = ml_game_build() == ML_GAME_CF5E3BC2 ? n : (uintptr_t)b + n * size;
    *(uintptr_t *)(v + 16) = ml_game_build() == ML_GAME_CF5E3BC2 ? cap : (uintptr_t)b + cap * size;
}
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
// The way a machine faces, a unit vector, world (a carried bucket: along its floor, so with its tilt).
void ml_forward(uintptr_t machine, float out[3]);
int ml_is_walker(uintptr_t machine);

// A world point (x, y up, z) on the screen, in ImGui's display coordinates, with the game's camera of this frame;
// 0 when it is behind the camera or no camera was built yet.
int ml_to_screen(const double world[3], float out[2]);
// The other way: the ray from the camera through a screen point (ImGui's display coordinates), origin and unit
// direction; 0 when no camera was built yet.
int ml_screen_ray(const float screen[2], double origin[3], double dir[3]);
// The height of the ground at x, z, what the game stands a machine on (with soil put down or dug away); NAN when it
// is not this game build.
float ml_ground(uintptr_t site, float x, float z);
// Puts a machine of the site on the ground at x, z, facing yaw (as ml_yaw), as the game's summon and station do.
// 0 on success; -1 when it is not this build, not a machine of the site, or the local player sits in it.
int ml_place(uintptr_t site, uintptr_t machine, float x, float z, float yaw);
// The game's tool belt in this frame (no belt: 0; in a machine, a menu): its band from x0, y0 to x1, y1 (in ImGui's
// display coordinates, x1 past the mods' slots), its height u, and its colour (an ImU32), for HUDs in its style.
typedef struct { float x0, y0, x1, y1, u; uint32_t color; } MlBelt;
int ml_belt(MlBelt *out);
// A slot of one's own on the belt, after the game's: call it each frame from an ml_on_frame function with the key
// that takes the tool up ("9"), its icon (ml_icon) and whether it is in hand (then drawn chosen, and the game's own
// slot as not). The loader draws the mods' slots in their keys' order, 1 to 9, 0.
void ml_belt_slot(const char *key, void *icon, int chosen);
// A PNG (white on clear, as the game's icons) as a Dear ImGui texture (an ImTextureData *); NULL if unreadable.
void *ml_icon(const char *png_path);
// A row of the controls card (the box of a tool's keys at the bottom right): call it each frame from an ml_on_frame
// function while a mod's tool is in hand. The loader shows the rows in the game's style in place of the game's card,
// while the belt shows; F1 minimizes it as the game's. key as the game writes them: "LMB", "Tab", "F".
void ml_hint(const char *label, const char *key);
// The game's own text for one of its English texts ("Place a stick", "Remove a stick (hold)"), in the language the
// player chose; en itself when the game has none.
const char *ml_tr(const char *en);
// Presses the game's "no tool" key (1), so the game puts its tool away when a mod's tool is taken up. The mod sees
// that 1 pressed too.
void ml_tool_away(void);
// Call it from an ml_on_frame function: the game gives the mouse pointer free for the next frame, as while one
// types into a text field (no looking around, no clicks into the world; Dear ImGui gets the mouse). Each frame
// the pointer is to stay free.
void ml_free_mouse(void);

#pragma GCC visibility pop
#ifdef __cplusplus
}
#endif
