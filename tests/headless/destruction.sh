#!/bin/sh
# Destruction mode's dozers and rollers in the test copy: the dozer, then the roller, driven 400 ticks straight over
# rocks lying ahead of them (tests/headless/sites-destruction). The log's "touches rock" lines, pictures before and
# after (gravel trails where the rocks were).
#   [SUPERHAMMER=1] tests/headless/destruction.sh
set -e
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/destruction"; mkdir -p "$out"
cat >"$out/run.tk" <<TK
wait 200
cam 78 36 22 78 30 38
wait 20
shot $out/before.png
seat 1
puppet 1 400 left=1 right=1
seat 2
puppet 2 400 throttle=1
cam 78 36 22 78 30 42
wait 20
shot $out/after.png
machines
TK
TK_SITES=tests/headless/sites-destruction TK_MODS=superhammer SUPERHAMMER_DEBUG=1 tests/headless/go.sh "$out/run.tk"
