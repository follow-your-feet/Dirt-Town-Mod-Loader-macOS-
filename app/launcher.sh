#!/bin/zsh
# Run by the app's executable (launcher.c): installs the bundled mods, finds the game and starts it with the loader.
res="${0:A:h}"                 # Contents/Resources: the mods' own files
code="${0:A:h:h}/Frameworks"   # Contents/Frameworks: the loader and the mods' code, signed with the app
root="$HOME/Library/Application Support/Dirt Town/macloader"
mods="$root/mods"
mkdir -p "$mods"
de=0; [[ "$(defaults read -g AppleLanguages 2>/dev/null | sed -n 2p)" == *de* ]] && de=1
say() { osascript -e "display alert \"Dirt Town Mod Loader\" message \"$1\"" >/dev/null; }

# The loader and the bundled mods, copied out of the app (installed or updated; a mod the player switched off,
# _name, stays off). They are this app's own files: the quarantine flag of the download goes with the app.
rm -f "$root/libdtmodloader.dylib"   # a new file: overwriting one a running game has mapped breaks its signature
cp "$code/libdtmodloader.dylib" "$root/"
xattr -d com.apple.quarantine "$root/libdtmodloader.dylib" 2>/dev/null
for m in "$res"/mods/*(N/); do
    n=${m:t}
    [[ -d "$mods/_$n" ]] && continue
    mkdir -p "$mods/$n" && cp -R "$m/" "$mods/$n/"
    [[ -f "$code/$n.dylib" ]] && rm -f "$mods/$n/$n.dylib" && cp "$code/$n.dylib" "$mods/$n/"
    xattr -dr com.apple.quarantine "$mods/$n" 2>/dev/null
done

# The game: the folder remembered, else Steam's default library, else ask.
saved="$root/game_folder.txt"
game="$(cat "$saved" 2>/dev/null)"
[[ -x "$game/Dirt Town" ]] || game="$HOME/Library/Application Support/Steam/steamapps/common/Dirt Town"
if [[ ! -x "$game/Dirt Town" ]]; then
    prompt="Where is Dirt Town? Pick the folder steamapps/common/Dirt Town of your Steam library."
    (( de )) && prompt="Wo ist Dirt Town? Wähle den Ordner steamapps/common/Dirt Town deiner Steam-Bibliothek."
    game="$(osascript -e "POSIX path of (choose folder with prompt \"$prompt\")" 2>/dev/null)" || exit 0
    game="${game%/}"
fi
if [[ ! -x "$game/Dirt Town" ]]; then
    (( de )) && say "In $game liegt kein Dirt Town." || say "There is no Dirt Town in $game."
    exit 1
fi
print -r -- "$game" > "$saved"

# Steam has to run: the game signs in through it.
if ! pgrep -xq steam_osx; then
    open -g -a Steam || { (( de )) && say "Steam fehlt." || say "Steam is missing."; exit 1; }
    for i in {1..90}; do pgrep -xq steam_osx && break; sleep 1; done
    sleep 8
fi

tools="$res"
. "$tools/windows_data.sh"
cd "$game"
export SteamAppId=5275590 SteamGameId=5275590 DYLD_INSERT_LIBRARIES="$root/libdtmodloader.dylib"
export DT_MODLOADER_APP="${0:A:h:h:h}"   # the loader starts the game again through the app
exec "$game/Dirt Town"
