#!/bin/sh
# Builds build/libdtmodloader.dylib (arm64, ad hoc signed).
set -e
cd "$(dirname "$0")"
mkdir -p build
clang -arch arm64 -dynamiclib -O2 -Wall -Wextra -o build/libdtmodloader.dylib src/*.c
codesign -s - -f build/libdtmodloader.dylib
