// The same hook prologue can survive a change in the layout of the site.
// Choose the layout by the main executable's complete LC_UUID before starting any code mod.
#include "loader.h"
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <string.h>
#include <uuid/uuid.h>

static uint32_t game;

uint32_t ml_game_build(void) { return game; }

uint32_t ml_identify_game(const struct mach_header_64 *h) {
    if (!h || h->magic != MH_MAGIC_64 || h->filetype != MH_EXECUTE || h->cputype != CPU_TYPE_ARM64) return 0;
    const struct load_command *cmd = (const void *)(h + 1);
    size_t left = h->sizeofcmds;
    for (uint32_t i = 0; i < h->ncmds; ++i) {
        if (left < sizeof *cmd || cmd->cmdsize < sizeof *cmd || cmd->cmdsize > left || cmd->cmdsize % 8) return 0;
        if (cmd->cmd == LC_UUID && cmd->cmdsize == sizeof(struct uuid_command)) {
            char uuid[37];
            uuid_unparse_upper(((const struct uuid_command *)cmd)->uuid, uuid);
            if (!strcmp(uuid, "D2C66119-9835-3851-8EDE-4BCA9354C1C6")) return ML_GAME_D2C66119;
            if (!strcmp(uuid, "C490278E-6B10-378E-8A72-D769FB52AEDB")) return ML_GAME_C490278E;
            if (!strcmp(uuid, "35805539-00F6-3969-8289-D8FCDB79C175")) return ML_GAME_35805539;
            if (!strcmp(uuid, "CF5E3BC2-DA54-39D5-801C-3FD6C06C0FCB")) return ML_GAME_CF5E3BC2;
            return 0;
        }
        left -= cmd->cmdsize;
        cmd = (const void *)((const char *)cmd + cmd->cmdsize);
    }
    return 0;
}

int ml_game_init(void) {
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const struct mach_header *h = _dyld_get_image_header(i);
        if (h && h->filetype == MH_EXECUTE) {
            game = ml_identify_game((const struct mach_header_64 *)h);
            break;
        }
    }
    if (game) ml_log("game: %08X", game);
    else ml_log("game: unsupported executable, code mods stay off");
    return game != 0;
}
