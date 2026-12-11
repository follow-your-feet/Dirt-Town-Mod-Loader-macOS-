#!/bin/sh
# Builds build/libdtmodloader.dylib and the example code mods, build/mods/<name>/ (arm64, ad hoc signed).
#   ./build.sh            build
#   ./build.sh install    build, then copy the example mods into the loader's mods folder
#   ./build.sh dev        build build/libdtdev.dylib from dev/
set -e
cd "$(dirname "$0")"
mkdir -p build/obj build/imgui
if [ "$1" = dev ]; then
    clang -arch arm64 -dynamiclib -O2 -Wall -undefined dynamic_lookup -o build/libdtdev.dylib dev/*.c
    codesign -s - -f build/libdtdev.dylib
    exit
fi
# Dear ImGui: built once, and exported, so code mods use the loader's copy (on the game's context). It must stay the
# version the game is built with (third_party/imgui/IMGUI_VERSION.txt).
for f in third_party/imgui/*.cpp; do
    o=build/imgui/$(basename "$f").o
    [ "$o" -nt "$f" ] && [ "$o" -nt build.sh ] || clang++ -arch arm64 -std=c++17 -O2 -DNDEBUG -c "$f" -o "$o"
done
rm -f build/obj/*.o
for f in src/*.c; do clang -arch arm64 -O2 -Wall -Wextra -c "$f" -o build/obj/$(basename "$f").o; done
for f in src/*.cpp; do
    clang++ -arch arm64 -std=c++17 -O2 -Wall -Wextra -DNDEBUG -fvisibility=hidden -Ithird_party/imgui -c "$f" \
        -o build/obj/$(basename "$f").o
done
clang++ -arch arm64 -dynamiclib -o build/libdtmodloader.dylib build/obj/*.o build/imgui/*.o -lobjc \
    -framework CoreFoundation
codesign -s - -f build/libdtmodloader.dylib

# Code mods: examples/<name>/*.c *.cpp -> build/mods/<name>/<name>.dylib, with its assets/. The loader's API and
# Dear ImGui come from the loader at run time.
for dir in examples/*/; do
    name=$(basename "$dir")
    out=build/mods/$name
    rm -rf "$out" && mkdir -p "$out"
    flags="-arch arm64 -O2 -Wall -Wextra -DNDEBUG -fvisibility=hidden -Iinclude -Ithird_party/imgui"
    for f in "$dir"*.c; do [ -f "$f" ] && clang $flags -c "$f" -o "$out/$(basename "$f").o"; done
    for f in "$dir"*.cpp; do [ -f "$f" ] && clang++ $flags -std=c++17 -c "$f" -o "$out/$(basename "$f").o"; done
    clang++ -arch arm64 -dynamiclib -undefined dynamic_lookup -o "$out/$name.dylib" "$out"/*.o -lobjc \
        -framework CoreFoundation -framework CoreGraphics -framework ImageIO
    rm "$out"/*.o
    codesign -s - -f "$out/$name.dylib"
    [ -d "$dir/assets" ] && cp -R "$dir/assets" "$out/"
done

if [ "$1" = install ]; then
    mods="$HOME/Library/Application Support/Dirt Town/macloader/mods"
    mkdir -p "$mods"
    for m in build/mods/*/; do
        name=$(basename "$m")
        [ -d "$mods/_$name" ] && name="_$name"   # switched off in the game: stays off
        mkdir -p "$mods/$name"
        cp -R "$m" "$mods/$name/"   # keeps the mod's settings (shovel.toml ...)
        echo "installed $mods/$name"
    done
fi

# The app: "./build.sh app" makes build/Dirt Town Mod Loader.app and build/DirtTownModLoader-macOS.zip, for a
# GitHub release. It holds the loader and the example mods; app/launcher.sh is its executable.
if [ "$1" = app ]; then
    app="build/Dirt Town Mod Loader.app"
    version=$(sed -n 's/.*ML_VERSION "\(.*\)"/\1/p' include/macloader.h)
    rm -rf "$app" && mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources/mods"
    sed "s/VERSION/$version/" app/Info.plist > "$app/Contents/Info.plist"
    cp app/launcher.sh "$app/Contents/MacOS/launcher" && chmod +x "$app/Contents/MacOS/launcher"
    cp build/libdtmodloader.dylib "$app/Contents/Resources/"
    cp -R build/mods/ "$app/Contents/Resources/mods/"
    icons=build/AppIcon.iconset && mkdir -p $icons
    swift app/icon.swift examples/shovel/assets/shovel_full.png build/icon.png
    for s in 16 32 128 256 512; do
        sips -z $s $s build/icon.png --out $icons/icon_${s}x${s}.png >/dev/null
        sips -z $((s * 2)) $((s * 2)) build/icon.png --out $icons/icon_${s}x${s}@2x.png >/dev/null
    done
    iconutil -c icns $icons -o "$app/Contents/Resources/AppIcon.icns"
    # Signed ad hoc, or for a release: SIGN_ID="Developer ID Application: <team>" (hardened runtime, timestamp),
    # and with NOTARY_PROFILE=<a notarytool keychain profile> notarized and stapled, so macOS opens it at once.
    id="${SIGN_ID:--}"
    opts=""
    [ "$id" != - ] && opts="--options runtime --timestamp"
    for lib in "$app"/Contents/Resources/*.dylib "$app"/Contents/Resources/mods/*/*.dylib; do
        codesign -s "$id" $opts -f "$lib"
    done
    codesign -s "$id" $opts -f "$app"
    zip=build/DirtTownModLoader-macOS.zip
    rm -f $zip
    ditto -c -k --keepParent "$app" $zip
    if [ -n "$NOTARY_PROFILE" ]; then
        xcrun notarytool submit $zip --keychain-profile "$NOTARY_PROFILE" --wait
        xcrun stapler staple "$app"
        rm -f $zip && ditto -c -k --keepParent "$app" $zip
    fi
    echo "built $app ($version, signed: $id), $zip"
fi
