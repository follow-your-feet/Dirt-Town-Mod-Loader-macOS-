#!/bin/sh
# Destruction mode's dozer blade against a rock wall in the test copy: the dozer, in a pit, driven 900 ticks into its
# 30 m rock face (tests/headless/sites-wall). The log's "bites the ground" lines; the dozer's place after.
#   [SUPERHAMMER=1] tests/headless/wall.sh
set -e
cd "$(dirname "$0")/../.."
out="${TMPDIR:-/tmp}/destruction"; mkdir -p "$out"
cat >"$out/wall.tk" <<TK
wait 300
seat 0
puppet 0 900 left=1 right=1
machines
TK
TK_SITES=tests/headless/sites-wall TK_MODS=superhammer SUPERHAMMER_DEBUG=1 tests/headless/go.sh "$out/wall.tk"
