// Exercise the build check without a copy of the game.
#include "../src/loader.h"
#include <assert.h>
#include <mach-o/loader.h>
#include <stdio.h>
#include <uuid/uuid.h>

void ml_log(const char *fmt, ...) { (void)fmt; }

int main(void) {
    struct {
        struct mach_header_64 h;
        struct load_command other;
        struct uuid_command id;
    } image = {
        .h = {.magic = MH_MAGIC_64, .cputype = CPU_TYPE_ARM64, .filetype = MH_EXECUTE,
              .ncmds = 2, .sizeofcmds = sizeof image.other + sizeof image.id},
        .other = {.cmdsize = sizeof image.other},
        .id = {.cmd = LC_UUID, .cmdsize = sizeof image.id},
    };
    assert(!ml_game_init() && ml_game_build() == 0);
    assert(!ml_identify_game(NULL));
    assert(!ml_identify_game(&image.h));
    assert(!uuid_parse("D2C66119-9835-3851-8EDE-4BCA9354C1C6", image.id.uuid));
    assert(ml_identify_game(&image.h) == ML_GAME_D2C66119);
    assert(!uuid_parse("C490278E-6B10-378E-8A72-D769FB52AEDB", image.id.uuid));
    assert(ml_identify_game(&image.h) == ML_GAME_C490278E);
    assert(!uuid_parse("35805539-00F6-3969-8289-D8FCDB79C175", image.id.uuid));
    assert(ml_identify_game(&image.h) == ML_GAME_35805539);

    image.id.uuid[15] ^= 1;   // matching prefix only
    assert(!ml_identify_game(&image.h));
    image.id.uuid[15] ^= 1;
    image.h.filetype = MH_DYLIB;
    assert(!ml_identify_game(&image.h));
    image.h.filetype = MH_EXECUTE;
    image.h.cputype = CPU_TYPE_X86_64;
    assert(!ml_identify_game(&image.h));
    image.h.cputype = CPU_TYPE_ARM64;
    image.h.ncmds = 1;
    assert(!ml_identify_game(&image.h));
    image.h.ncmds = 2;
    image.h.sizeofcmds--;
    assert(!ml_identify_game(&image.h));
    image.h.sizeofcmds++;
    image.other.cmdsize = 0;
    assert(!ml_identify_game(&image.h));
    puts("game build check ok");
}
