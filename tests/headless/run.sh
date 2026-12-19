#!/bin/sh
# Starts a second copy of the game for tests, in the background: its own loader folder (macloader-test), its own
# account folder (4000000001), the test kit and the autopilot as built here. Steam must be running.
#   tests/headless/run.sh          build, install into the test folder, start
#   tests/headless/run.sh stop     stop the copy this started
set -e
cd "$(dirname "$0")/../.."
dt="$HOME/Library/Application Support/Dirt Town"
root="$dt/macloader-test"
acct=4000000001
game="${DIRT_TOWN:-$HOME/Library/Application Support/Steam/steamapps/common/Dirt Town}"
pidf="$root/pid"
if [ -f "$pidf" ] && kill -0 "$(cat "$pidf")" 2>/dev/null; then
    kill "$(cat "$pidf")"; sleep 1; kill -9 "$(cat "$pidf")" 2>/dev/null || true
fi
rm -f "$pidf"
[ "$1" = stop ] && exit 0
./build.sh >/dev/null
mkdir -p "$root/mods/testkit" "$root/mods/autopilot" "$dt/$acct/player"
flags="-arch arm64 -O2 -Wall -Wextra -Iinclude"
rm -f "$root/mods/testkit/testkit.dylib" "$root/mods/autopilot/autopilot.dylib" "$root/libdtmodloader.dylib"
clang $flags -c tests/headless/testkit.c -o build/obj/testkit.o
clang++ $flags -std=c++17 -Ithird_party/imgui -c tests/headless/tk_ui.cpp -o build/obj/tk_ui.o
clang++ -arch arm64 -dynamiclib -undefined dynamic_lookup -framework CoreFoundation -framework CoreGraphics \
    -framework ImageIO -lobjc -o "$root/mods/testkit/testkit.dylib" build/obj/testkit.o build/obj/tk_ui.o
rm build/obj/testkit.o build/obj/tk_ui.o
codesign -s - -f "$root/mods/testkit/testkit.dylib" 2>/dev/null
cp -R build/mods/autopilot/ "$root/mods/autopilot/"
for m in $TK_MODS; do rm -rf "$root/mods/$m"; cp -R "build/mods/$m" "$root/mods/"; done   # other example mods to test
cp build/libdtmodloader.dylib "$root/"
cp tests/headless/autopilot-*.txt "$root/mods/autopilot/"   # the test sites' jobs, as authored
[ -n "$TK_JOBS" ] && cp "$TK_JOBS" "$root/mods/autopilot/autopilot-aptest.txt"   # other jobs for the site
rm -f "$dt/$acct"/saves/*.save   # each run from the site as authored
[ -f build/libdtdev.dylib ] && cp build/libdtdev.dylib "$root/"
# the account: the player's bindings, a small window, no sound
[ -f "$dt/$acct/player/bindings.toml" ] || cp "$dt"/149115168/player/bindings.toml "$dt/$acct/player/" 2>/dev/null || true
[ -e "$dt/$acct/mods" ] || mkdir -p "$dt/$acct/mods"
cp tests/headless/settings.machine.toml "$dt/$acct/settings.machine.toml"
mkdir -p "$dt/$acct/sites"
cp -R "${TK_SITES:-tests/headless/sites}/" "$dt/$acct/sites/" 2>/dev/null || true
cd "$game"
rm -f "$root/macloader.log"
SteamAppId=5275590 SteamGameId=5275590 ML_ROOT="$root" TK_ACCOUNT=$acct TK_FOCUS=${TK_FOCUS-1} \
    SDL_MAC_BACKGROUND_APP=${TK_BACKGROUND-1} DYLD_INSERT_LIBRARIES="$root/libdtmodloader.dylib" \
    "$game/Dirt Town" >"$root/stdout.log" 2>&1 &
echo $! >"$pidf"
# without the loader it would run as the player's own game: stopped at once then
i=0; while [ $i -lt 60 ] && ! grep -q "tk: test kit" "$root/macloader.log" 2>/dev/null; do sleep 0.3; i=$((i+1)); done
if ! grep -q "tk: test kit, account $acct" "$root/macloader.log" 2>/dev/null; then
    kill -9 "$(cat "$pidf")"; rm -f "$pidf"; echo "the loader or the test kit did not start: stopped"; exit 1
fi
echo "started pid $(cat "$pidf"), log $root/macloader.log"
