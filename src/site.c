// The site's step: the game's function that advances the running site by one tick. The loader hooks it once and
// runs what the mods asked for there.
#include "loader.h"

#define SITE_STEP ML_GAME_VALUE(0x100a44264, 0x100aa2b24, 0x100aaeb00, 0x100a73cb0)   // void step(Site*)
static const uint8_t STEP_PROLOGUE[16] = {0xef, 0x3b, 0xb6, 0x6d, 0xed, 0x33, 0x01, 0x6d,
                                          0xeb, 0x2b, 0x02, 0x6d, 0xe9, 0x23, 0x03, 0x6d};

static void (*g_step)(uintptr_t site);
static void (*g_fns[16])(uintptr_t site);
static int g_owner[16], g_n;

void ml_on_site_step(void (*fn)(uintptr_t site)) {
    if (g_n < 16) g_owner[g_n] = ml_starting, g_fns[g_n++] = fn;
}

static void step(uintptr_t site) {
    static int ui;
    g_step(site);
    ml_site_now = site, ml_site_age = 0;
    if (!ui) ui = ml_ui_attach();
    for (int i = 0; i < g_n; i++)
        if (ml_mod_on(g_owner[i])) g_fns[i](site);
    ml_devcmd_tick(site);
}

int ml_site_init(void) {
    if (ml_hook(SITE_STEP + ml_slide(), STEP_PROLOGUE, (void *)step, (void **)&g_step)) {
        ml_log("site: not this game build, code mods stay off");
        return 0;
    }
    return 1;
}
