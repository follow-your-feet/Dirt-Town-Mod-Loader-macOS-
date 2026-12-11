#pragma once
#include <stddef.h>
#include <stdint.h>

#define ML_VERSION "0.1.0"

void ml_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Builds <cache_dir>/data.pack = pack + the override files under <mods>/<mod>/override/.
// Returns the number of override files (path of the copy in out), 0 when there are none, -1 on error.
int ml_build_pack(const char *pack, const char *mods, const char *cache_dir, char *out, size_t out_n);

// Load address slide of the game executable (add to an address from the disassembly).
uintptr_t ml_slide(void);
// Writes bytes over the game's code. 0 on success.
int ml_write_code(uintptr_t at, const void *bytes, size_t n);
