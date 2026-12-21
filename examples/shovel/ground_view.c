// Hiding the ground: the Mac Mod Loader window's "Hide the ground" switch (shovel_hide_ground, key 0) lets the player
// see what lies in the ground: rocks, machines, buried things.
//
// The game draws through SDL GPU, linked into it, and draws its ground with the shaders terrain_* (the surface, its
// overhang sheets, its shadow) and clod_* (the crumbs on it). Hooks note those shaders as the game loads them by
// name, the pipelines built from them, and skip every draw made while one of those pipelines is bound. Build CF5E3BC2
// only. The game records passes on several threads, so what is bound is noted per thread.
#include "shovel.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LOAD_SHADER ML_GAME_VALUE(0, 0, 0, 0x100d049cc)   // the game's: SDL_GPUShader *load(device, const char *name, ...)
#define CREATE_PIPE ML_GAME_VALUE(0, 0, 0, 0x100d7b6f4)   // SDL_CreateGPUGraphicsPipeline_REAL(device, const info*)
#define BIND ML_GAME_VALUE(0, 0, 0, 0x100d7cbbc)          // SDL_BindGPUGraphicsPipeline_REAL(pass, pipeline)
// the draws: SDL's, each calls the backend's (the device's table +0x128 .. +0x140)
#define DRAW ML_GAME_VALUE(0, 0, 0, 0x100d7cf0c)          // SDL_DrawGPUPrimitives_REAL
#define DRAW_IDX ML_GAME_VALUE(0, 0, 0, 0x100d7fe6c)      // SDL_DrawGPUIndexedPrimitives_REAL
#define DRAW_IND ML_GAME_VALUE(0, 0, 0, 0x100d8027c)      // SDL_DrawGPUPrimitivesIndirect_REAL
#define DRAW_IDX_IND ML_GAME_VALUE(0, 0, 0, 0x100d803bc)  // SDL_DrawGPUIndexedPrimitivesIndirect_REAL

static const uint8_t LOAD_SHADER_CODE[16] = {0xff, 0x03, 0x03, 0xd1, 0xf8, 0x5f, 0x08, 0xa9, 0xf6, 0x57, 0x09, 0xa9, 0xf4, 0x4f, 0x0a, 0xa9};
static const uint8_t CREATE_PIPE_CODE[16] = {0xff, 0x03, 0x02, 0xd1, 0xf6, 0x57, 0x05, 0xa9, 0xf4, 0x4f, 0x06, 0xa9, 0xfd, 0x7b, 0x07, 0xa9};
static const uint8_t BIND_CODE[16] = {0xff, 0xc3, 0x00, 0xd1, 0xf4, 0x4f, 0x01, 0xa9, 0xfd, 0x7b, 0x02, 0xa9, 0xfd, 0x83, 0x00, 0x91};
static const uint8_t DRAW_CODE[16] = {0xff, 0x43, 0x01, 0xd1, 0xf8, 0x5f, 0x01, 0xa9, 0xf6, 0x57, 0x02, 0xa9, 0xf4, 0x4f, 0x03, 0xa9};   // and the indexed draw
static const uint8_t DRAW_IND_CODE[16] = {0xff, 0x03, 0x01, 0xd1, 0xf6, 0x57, 0x01, 0xa9, 0xf4, 0x4f, 0x02, 0xa9, 0xfd, 0x7b, 0x03, 0xa9};   // both indirect ones

__attribute__((visibility("default"))) int shovel_hide_ground;   // the switch, set by the window
__attribute__((visibility("default"))) int shovel_ground_live;   // hooked and the mod switched on: the window shows the switch

typedef uint64_t (*Fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
static Fn real_load, real_create, real_bind, real_draw[4];
// The ground's shaders and pipelines. The game loads them again for each site. ponytail: rings, an entry
// overwritten is long freed
#define NS 32
#define NP 64
static uint64_t g_shader[NS], g_pipe[NP];
static unsigned g_nshader, g_npipe;
static int g_hooked;
static __thread int g_skip;   // the pipeline this thread bound last is the ground's

static int listed(const uint64_t *list, unsigned n, unsigned cap, uint64_t p) {
    for (unsigned i = 0; i < n && i < cap; i++)
        if (list[i] == p) return 1;
    return 0;
}

static uint64_t my_load(uint64_t a, uint64_t name, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    uint64_t s = real_load(a, name, c, d, e, f, g, h);
    const char *n = (const char *)name;
    if (s && n && (!strncmp(n, "terrain_", 8) || !strncmp(n, "clod_", 5))) g_shader[g_nshader++ % NS] = s;
    return s;
}

static uint64_t my_create(uint64_t dev, uint64_t info, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    uint64_t p = real_create(dev, info, c, d, e, f, g, h);
    const uint64_t *sh = (const uint64_t *)info;   // vertex shader, fragment shader
    if (p && sh && (listed(g_shader, g_nshader, NS, sh[0]) || listed(g_shader, g_nshader, NS, sh[1]))) g_pipe[g_npipe++ % NP] = p;
    return p;
}

static uint64_t my_bind(uint64_t pass, uint64_t pipe, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    g_skip = shovel_hide_ground && listed(g_pipe, g_npipe, NP, pipe);
    return real_bind(pass, pipe, c, d, e, f, g, h);
}

#define DRAWN(i)                                                                                                       \
    static uint64_t my_draw##i(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g,   \
                               uint64_t h) {                                                                           \
        return g_skip ? 0 : real_draw[i](a, b, c, d, e, f, g, h);                                                      \
    }
DRAWN(0)
DRAWN(1)
DRAWN(2)
DRAWN(3)

void shovel_ground_start(void) {
    uintptr_t s = ml_slide();
    if (!LOAD_SHADER) return;   // not this game build
    // all or none: a pipeline bound unseen must not leave draws skipped
    if (memcmp((void *)(LOAD_SHADER + s), LOAD_SHADER_CODE, 16) || memcmp((void *)(CREATE_PIPE + s), CREATE_PIPE_CODE, 16) ||
        memcmp((void *)(BIND + s), BIND_CODE, 16) || memcmp((void *)(DRAW + s), DRAW_CODE, 16) ||
        memcmp((void *)(DRAW_IDX + s), DRAW_CODE, 16) || memcmp((void *)(DRAW_IND + s), DRAW_IND_CODE, 16) ||
        memcmp((void *)(DRAW_IDX_IND + s), DRAW_IND_CODE, 16)) {
        ml_log("shovel: the game's drawing is not where it was: the ground cannot be hidden");
        return;
    }
    // the bind last: until it is hooked nothing is skipped
    if (ml_hook(LOAD_SHADER + s, LOAD_SHADER_CODE, (void *)my_load, (void **)&real_load) ||
        ml_hook(CREATE_PIPE + s, CREATE_PIPE_CODE, (void *)my_create, (void **)&real_create) ||
        ml_hook(DRAW + s, DRAW_CODE, (void *)my_draw0, (void **)&real_draw[0]) ||
        ml_hook(DRAW_IDX + s, DRAW_CODE, (void *)my_draw1, (void **)&real_draw[1]) ||
        ml_hook(DRAW_IND + s, DRAW_IND_CODE, (void *)my_draw2, (void **)&real_draw[2]) ||
        ml_hook(DRAW_IDX_IND + s, DRAW_IND_CODE, (void *)my_draw3, (void **)&real_draw[3]) ||
        ml_hook(BIND + s, BIND_CODE, (void *)my_bind, (void **)&real_bind))
        return;
    g_hooked = shovel_ground_live = 1;
    shovel_hide_ground = getenv("SHOVEL_HIDE") != 0;   // tests/headless/shovel.sh
}

void shovel_ground_switched(int on) {
    shovel_ground_live = g_hooked && on;
    if (!on) shovel_hide_ground = 0;
}
