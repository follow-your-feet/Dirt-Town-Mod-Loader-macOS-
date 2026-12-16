#!/bin/sh
# Starts the test copy (run.sh), enters the site "aptest" and runs the test kit commands given (a file), all in the
# background. The loader's log is $root/macloader.log.
#   tests/headless/go.sh tests/headless/load.tk
set -e
cd "$(dirname "$0")/../.."
root="$HOME/Library/Application Support/Dirt Town/macloader-test"
tests/headless/run.sh >/dev/null
i=0; while [ $i -lt 100 ] && ! grep -q "tk: .* frames" "$root/macloader.log"; do sleep 0.3; i=$((i+1)); done
sleep 2
{ printf 'click 500 278\nwait 20\npress play\n'; cat "${1:-/dev/null}"; } >"$root/tk.tmp"
mv "$root/tk.tmp" "$root/tk.txt"
i=0; while [ $i -lt 100 ] && ! grep -q "autopilot: site aptest" "$root/macloader.log"; do sleep 0.3; i=$((i+1)); done
grep -q "autopilot: site aptest" "$root/macloader.log" && echo "in the site, pid $(cat "$root/pid")" || { echo "did not get into the site"; exit 1; }
