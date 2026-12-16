#!/bin/sh
# Developer tool only. Keep this out of the examples packaged in the app.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build/testing
xcrun clang++ -arch arm64 -std=c++17 -Wall -Wextra -Werror -fobjc-arc -fvisibility=hidden \
    -O2 -DNDEBUG -Iinclude -Ithird_party/imgui -dynamiclib -undefined dynamic_lookup \
    -framework AppKit dev/testing/bridge.mm -o build/testing/testing.dylib
codesign -s - -f build/testing/testing.dylib
