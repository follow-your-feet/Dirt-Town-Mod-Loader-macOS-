#!/bin/sh
# The shovel in the test copy, no clicks (examples/shovel/shovel.c's SHOVEL_FAKE): on a site of 1 m dirt over rock,
# with a rock buried ahead of the player, the left (dig) or right (lay) button held for a second with a 1 m disc, then
# a 4 m one; none: no button. hide: the ground hidden from the start (SHOVEL_HIDE). Pictures before and after; the
# log's "shovel:" lines give the ground when a button is pressed and let go, and the m3 moved.
#   tests/headless/shovel.sh [dig|lay|none] [hide]
set -e
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/shovel"; mkdir -p "$out"
printf 'wait 60\ncam 66 33 22 60 29 28.5\nwait 30\nshot %s/before.png\nwait 600\nshot %s/after.png\ndump %s/after.dump\n' "$out" "$out" "$out" >"$out/shovel.tk"
[ "$2" = hide ] && export SHOVEL_HIDE=1
SHOVEL_FAKE=${1:-dig} TK_SITES=tests/headless/sites-shovel TK_MODS=shovel tests/headless/go.sh "$out/shovel.tk"
echo "pictures in $out"
