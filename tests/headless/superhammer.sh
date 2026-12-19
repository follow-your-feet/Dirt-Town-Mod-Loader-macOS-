#!/bin/sh
# The superhammer in the test copy: an excavator with the breaker, one rock where its chisel comes down (or beside
# it), the breaker started and the chisel let down onto the rock. Pictures before and after, the log's lines.
#   [SUPERHAMMER=1] tests/headless/superhammer.sh HALF [X Z [SLEW]]
# HALF: the rock's half size in m; X Z: where (39.8 46.4 under the point); SLEW: once down, the house turned at
# this lever for 60 ticks (a chisel let down beside the rock swung into it).
set -e
cd "$(dirname "$0")/../.."
half=${1:-0.4}; x=${2:-39.8}; z=${3:-46.4}; slew=${4:-0}; down=${DOWN:-400}   # DOWN: ticks of letting the boom down
cx=$(echo "$x + 6" | bc -l); cz=$(echo "$z + 3" | bc -l); fz=$(echo "$z + 6" | bc -l); sx=$(echo "$x + 6" | bc -l)
out="${TMPDIR:-/tmp}/superhammer"; mkdir -p "$out"
site=build/sites-superhammer/aptest; mkdir -p "$site"
y=$(echo "30 + $half * 0.8" | bc -l)
sed "s/^  { tool = \"rock\".*/  { tool = \"rock\", x = $x, z = $z, half = [$half, $half, $half], y = $y, rot = [0, 0, 0, 1], variant = 2, moss = 0 },/" \
    tests/headless/sites-superhammer/aptest/aptest.toml >"$site/aptest.toml"
cat >"$out/run.tk" <<TK
wait 200
seat 0
wait 60
cam $cx 32 $cz $x 30.4 $z
trace 0 20
puppet 0 60 lift=1
puppet 0 150 reach=-1
puppet 0 60 tilt=1
wait 30
shot $out/before.png
cam $x 31.2 $fz $x 30.6 $z
wait 10
shot $out/front.png
cam $sx 31.2 $z $x 30.6 $z
wait 10
shot $out/side.png
cam $cx 32 $cz $x 30.4 $z
puppet 0 6 grip=1
wait 20
puppet 0 $down lift=-0.4
shot $out/down.png
puppet 0 60 slew=$slew
wait 60
shot $out/after.png
dump $out/after.dump
trace 0 0
TK
TK_SITES=build/sites-superhammer TK_MODS=superhammer SUPERHAMMER_DEBUG=1 tests/headless/go.sh "$out/run.tk"
