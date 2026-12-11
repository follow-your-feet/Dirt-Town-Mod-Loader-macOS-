#pragma once
#include <stddef.h>
#include <stdint.h>

#define ML_VERSION "0.2.0"

void ml_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Builds <cache_dir>/data.pack = pack + the override files under <mods>/<mod>/override/.
// Returns the number of override files (path of the copy in out), 0 when there are none, -1 on error.
int ml_build_pack(const char *pack, const char *mods, const char *cache_dir, char *out, size_t out_n);

// Load address slide of the game executable (add to an address from the disassembly).
uintptr_t ml_slide(void);
// Writes bytes over the game's code. 0 on success.
int ml_write_code(uintptr_t at, const void *bytes, size_t n);
// Hooks the game function at target (slid address) whose first 16 bytes must equal expect.
// *original gets a function that runs the original. 0 on success.
int ml_hook(uintptr_t target, const uint8_t expect[16], void *replacement, void **original);
// The shovel (src/shovel.c): hooks the site's step.
void ml_shovel_init(void);
// Development commands from <root>/cmd.txt (src/devcmd.c), run on each site step.
void ml_devcmd_init(const char *root);
void ml_devcmd_tick(uintptr_t site);
