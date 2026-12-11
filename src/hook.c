// Inline hooks on the game's own functions (arm64).
//
// The first 16 bytes of the target become "ldr x16, #8; br x16; .quad replacement". The four instructions they
// held go to a trampoline that runs them and jumps back to target + 16, so the replacement can call the original
// through it. The four instructions must not be PC relative: the caller passes the bytes it expects there, and
// nothing is written when they differ (another game build).
#include "loader.h"
#include <string.h>
#include <sys/mman.h>
#include <libkern/OSCacheControl.h>

#define LDR_X16_8 0x58000050u   // ldr x16, #8
#define BR_X16 0xd61f0200u      // br x16

int ml_hook(uintptr_t target, const uint8_t expect[16], void *replacement, void **original) {
    if (memcmp((void *)target, expect, 16) != 0) {
        ml_log("hook %lx: unexpected code there, another game build? not hooked", (unsigned long)target);
        return -1;
    }
    uint8_t *tramp = mmap(NULL, 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (tramp == MAP_FAILED) return -1;
    uint32_t back[2] = {LDR_X16_8, BR_X16};
    uint64_t back_to = target + 16;
    memcpy(tramp, expect, 16);
    memcpy(tramp + 16, back, 8);
    memcpy(tramp + 24, &back_to, 8);
    if (mprotect(tramp, 32, PROT_READ | PROT_EXEC)) { ml_log("hook %lx: trampoline not executable", (unsigned long)target); return -1; }
    sys_icache_invalidate(tramp, 32);

    uint8_t jump[16];
    uint64_t to = (uint64_t)replacement;
    memcpy(jump, back, 8);
    memcpy(jump + 8, &to, 8);
    if (original) *original = tramp;
    if (ml_write_code(target, jump, 16)) return -1;
    return 0;
}
