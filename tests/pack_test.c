// Builds a pack with overrides from a real data.pack: pack_test <data.pack> <mods dir> <cache dir>
#include "../src/loader.h"
#include <stdarg.h>
#include <stdio.h>

void ml_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    char out[1024];
    int r = ml_build_pack(argv[1], argv[2], argv[3], out, sizeof out);
    printf("result %d %s\n", r, r > 0 ? out : "");
    return r > 0 ? 0 : 1;
}
