#!/bin/sh
# The Mac Mod Loader window's "Remove felled trees" in the test copy: three of eight pines felled, then cleared at the
# site's 600th step (AP_CLEAR_WOOD). The game's dump before and after ("trees .. standing .. logs ..", "roots"); the
# log's "felled wood cleared" line.
#   tests/headless/trees.sh
set -e
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/destruction"; mkdir -p "$out"
cat >"$out/trees.tk" <<TK
wait 900
dump $out/trees_before.dump
wait 900
dump $out/trees_after.dump
TK
AP_CLEAR_WOOD=600 TK_SITES=tests/headless/sites-trees TK_MODS=autopilot tests/headless/go.sh "$out/trees.tk"
