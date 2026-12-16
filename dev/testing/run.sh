#!/bin/sh
# Use only with a disposable game copy configured for local saves.
set -eu
cd "$(dirname "$0")/../.."
: "${DIRT_TOWN:?Set DIRT_TOWN to an absolute path to a disposable game copy}"
case "$DIRT_TOWN" in
    /*) ;;
    *) echo 'Expected an absolute DIRT_TOWN path' >&2; exit 1 ;;
esac
if ! grep -qx 5275590 "$DIRT_TOWN/steam_appid.txt"; then
    echo 'Expected a separate test copy with steam_appid.txt' >&2
    exit 1
fi
if ! xcrun dwarfdump --uuid "$DIRT_TOWN/Dirt Town" | grep -qi 'D2C66119-9835-3851-8EDE-4BCA9354C1C6'; then
    echo 'This driver was tested with the D2C66119 game build only.' >&2
    exit 1
fi
dev/testing/build.sh
export HOME="$PWD/build/testing/home"
mod="$HOME/Library/Application Support/Dirt Town/macloader/mods/testing"
mkdir -p "$mod"
cp build/testing/testing.dylib "$mod/testing.new"
mv "$mod/testing.new" "$mod/testing.dylib"
DT_TEST_DIR=$(mktemp -d /tmp/dt.XXXXXX)
export DT_TEST_DIR
printf 'Start the stdio server from this checkout with\nDT_TEST_DIR=%s uv run dev/testing/server.py\n' "$DT_TEST_DIR"
exec ./run.sh
