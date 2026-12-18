#!/bin/sh
# Starts Dirt Town with the mod loader. Steam must be running.
# Usage: ./run.sh            (game in the default Steam library)
#        DIRT_TOWN="/path/to/Dirt Town" ./run.sh
set -e
here="$(cd "$(dirname "$0")" && pwd)"
game="${DIRT_TOWN:-$HOME/Library/Application Support/Steam/steamapps/common/Dirt Town}"
lib="$here/build/libdtmodloader.dylib"
[ -f "$lib" ] || "$here/build.sh"
root="$HOME/Library/Application Support/Dirt Town/macloader"
tools="$here/tools"
. "$tools/windows_data.sh"
cd "$game"
export SteamAppId=5275590 SteamGameId=5275590
DYLD_INSERT_LIBRARIES="$lib" exec "$game/Dirt Town"
