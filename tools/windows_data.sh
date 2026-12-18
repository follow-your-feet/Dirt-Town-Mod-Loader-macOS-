# Sourced by run.sh and the app launcher before the loader is injected.
# Both callers provide the absolute paths in root, game and tools.
unset DT_WINDOWS_DATA
if [ -d "$root/windows_mods" ]; then
    for interpreter in /opt/homebrew/bin/python3 /usr/local/bin/python3 python3; do
        if "$interpreter" -I -c 'import tomllib' >/dev/null 2>&1; then break; fi
    done
    if prepared=$("$interpreter" -I "$tools/windows_data.py" "$root" "$game" 2>"$root/windows-data.log"); then
        if [ -n "$prepared" ]; then export DT_WINDOWS_DATA="$prepared"; fi
    else
        echo "Windows data mods skipped. Check $root/windows-data.log (Python 3.11+ required)." >&2
    fi
fi
