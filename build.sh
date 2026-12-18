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
clang++ -arch arm64 -dynamiclib -o build/libdtmodloader.dylib build/obj/*.o build/imgui/*.o -lobjc -lz \
    -framework CoreFoundation -framework CoreGraphics -framework ImageIO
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
    clang++ -arch arm64 -dynamiclib -undefined dynamic_lookup -o "$out/$name.dylib" "$out"/*.o -lobjc -lz \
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
        rm -f "$mods/$name"/*.dylib   # a new file, not new bytes in one a running game has mapped (its signature breaks)
        cp -R "$m" "$mods/$name/"   # keeps the mod's settings (shovel.toml ...)
        echo "installed $mods/$name"
    done
fi

# The app: "./build.sh app" makes build/Dirt Town Mod Loader.app and build/DirtTownModLoader-macOS.zip, for a
# GitHub release. It holds the loader and the example mods; app/launcher.sh is its executable.
if [ "$1" = app ]; then
    app="build/Dirt Town Mod Loader.app"
    version=$(sed -n 's/.*ML_VERSION "\(.*\)"/\1/p' include/macloader.h)
    c=$app/Contents
    rm -rf "$app" && mkdir -p "$c/MacOS" "$c/Frameworks" "$c/Resources/mods"
    sed "s/VERSION/$version/g" app/Info.plist > "$c/Info.plist"
    clang -arch arm64 -O2 -Wall -mmacosx-version-min=13.0 -o "$c/MacOS/launcher" app/launcher.c
    cp app/launcher.sh tools/windows_data.sh tools/windows_data.py "$c/Resources/"
    # code in Frameworks (signed with the app), the mods' other files in Resources/mods
    cp build/libdtmodloader.dylib "$c/Frameworks/"
    for m in build/mods/*/; do
        name=$(basename "$m")
        mkdir -p "$c/Resources/mods/$name"
        cp "$m$name.dylib" "$c/Frameworks/"
        [ -d "${m}assets" ] && cp -R "${m}assets" "$c/Resources/mods/$name/"
    done
    icons=build/AppIcon.iconset && mkdir -p $icons
    swift app/icon.swift examples/shovel/assets/shovel_full.png build/icon.png
    for s in 16 32 128 256 512; do
        sips -z $s $s build/icon.png --out $icons/icon_${s}x${s}.png >/dev/null
        sips -z $((s * 2)) $((s * 2)) build/icon.png --out $icons/icon_${s}x${s}@2x.png >/dev/null
    done
    iconutil -c icns $icons -o "$c/Resources/AppIcon.icns"
    # ad hoc, with the hardened runtime that notarization asks for (the export keeps it)
    for lib in "$c"/Frameworks/*.dylib; do codesign -s - -o runtime -f "$lib"; done
    codesign -s - -o runtime -f "$app"
    zip=build/DirtTownModLoader-macOS.zip
    if [ -n "$TEAM" ]; then
        # A release: like any Xcode app, through an archive that Xcode exports with the team's Developer ID
        # (the Apple account signed in to Xcode, no passwords here) and sends to Apple's notary service.
        archive=build/release/app.xcarchive
        rm -rf build/release && mkdir -p "$archive/Products/Applications"
        cp -R "$app" "$archive/Products/Applications/"
        cat > "$archive/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>ArchiveVersion</key><integer>2</integer>
<key>CreationDate</key><date>$(date -u +%Y-%m-%dT%H:%M:%SZ)</date>
<key>Name</key><string>Dirt Town Mod Loader</string>
<key>SchemeName</key><string>Dirt Town Mod Loader</string>
<key>ApplicationProperties</key><dict>
<key>ApplicationPath</key><string>Applications/Dirt Town Mod Loader.app</string>
<key>CFBundleIdentifier</key><string>com.follow-your-feet.dirttown-modloader</string>
<key>CFBundleShortVersionString</key><string>$version</string>
<key>CFBundleVersion</key><string>$version</string>
<key>Team</key><string>$TEAM</string>
</dict>
</dict></plist>
PLIST
        cat > build/release/options.plist <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>method</key><string>developer-id</string>
<key>destination</key><string>upload</string>
<key>teamID</key><string>$TEAM</string>
<key>signingStyle</key><string>automatic</string>
</dict></plist>
PLIST
        xcodebuild -exportArchive -archivePath "$archive" -exportOptionsPlist build/release/options.plist \
            -exportPath build/release/export -allowProvisioningUpdates
        echo "Waiting for notarization..."
        for _ in $(seq 360); do   # up to 3 hours
            xcodebuild -exportNotarizedApp -archivePath "$archive" -exportPath build/release/notarized >/dev/null 2>&1 && break
            sleep 30
        done
        app="build/release/notarized/Dirt Town Mod Loader.app"
        xcrun stapler validate "$app"
        spctl --assess --type execute --verbose "$app"
    fi
    rm -f $zip
    ditto -c -k --keepParent "$app" $zip
    echo "built $app ($version), $zip"
fi
