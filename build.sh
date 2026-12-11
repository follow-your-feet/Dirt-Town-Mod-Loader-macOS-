#!/bin/sh
# Builds build/libdtmodloader.dylib (arm64, ad hoc signed). "./build.sh dev" builds build/libdtdev.dylib from dev/.
set -e
cd "$(dirname "$0")"
mkdir -p build
if [ "$1" = dev ]; then
    clang -arch arm64 -dynamiclib -O2 -Wall -undefined dynamic_lookup -o build/libdtdev.dylib dev/*.c
    codesign -s - -f build/libdtdev.dylib
    exit
fi
clang -arch arm64 -dynamiclib -O2 -Wall -Wextra -o build/libdtmodloader.dylib src/*.c -lobjc
codesign -s - -f build/libdtmodloader.dylib
