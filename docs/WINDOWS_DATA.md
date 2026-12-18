# Windows loader data mods on Mac

You can load data packages that follow the
[Windows loader format](https://github.com/veilednet/DirtTownModLoader/blob/ad38333/docs/MOD_FORMAT.md).
This optional importer needs Python 3.11 or newer. It runs before the game starts, only if you have
created the following folder.

```text
~/Library/Application Support/Dirt Town/macloader/windows_mods/
```

Put a folder or ZIP for each mod there and start the Mac app or `./run.sh`. Quit and relaunch after
changes. Prefix the folder or ZIP with an underscore to turn it off. Read `windows-data.log` next
to this folder for load order, conflicts and skipped edits. Keep native Mac plugins in `mods/`.
The game still handles its own format 2 vehicles.

For example, save the following as `windows_mods/test/mod.toml` on staging3 to add a harmless
comment to the cached dozer file. Look for `edit test: machines/dozer.toml` in the log.

```toml
name = "Test"
loader = "4.0"
game = ["a6b08be93651"]

[[site_edit]]
file = "machines/dozer.toml"
find = "engine_min_rpm = 800"
replace = "engine_min_rpm = 800 # imported"
```

## What loads

- A ZIP may contain `mods/<id>/mod.toml`, `<id>/mod.toml`, or a root manifest with the ZIP stem as ID.
  A loose folder wins over an archive with the same ID. Names and dependencies are case-insensitive.
- The importer checks `enabled`, `loader` through 4.0.5, `game`, `needs` and `requires`.
  Packages with a `game` restriction need a known build ID. The importer recognizes the December 14
  beta (`D2C66119`) and staging3 (`C490278E`). Other builds, including `35805539`, still load packages
  without a `game` restriction.
- The replacement root is `override/` when present, otherwise the folder containing `mod.toml`.
  A legacy folder with only `override/` also works. Packages are processed in ID order, deferring
  dependents. Missing or circular dependencies are skipped. Later replacements win.
- `[[site_edit]]` runs after replacements on the winning Windows file or the game's original text.
  `find` must occur exactly once. Omit `replace` to delete a match. `append` adds a new block.
  Native Mac overrides have final priority over all imported data.
- `[[setting]]` defaults are added to `mod_configs/<id>.ini` without overwriting existing values.
  Plugins that interpret those settings still need a Mac port.
- Only data is imported. No Windows DLLs, events, executable patches, extended Luau, site installation
  or `official/` installers. Only use trusted game data. Symlinks, encrypted archives and packages
  larger than 256 MiB unpacked or 8192 files are skipped. Text edits are limited to 16 MiB per input.

Generated trees live in `cache/windows/` under the Mac loader. You can delete this cache with the game
closed. It is separate from the source ZIPs, native plugin folders and Steam game files.

## Developer checks

```sh
mkdir -p build
clang -Wall -Wextra -o build/pack_test tests/pack_test.c src/pack.c -lz
DIRT_TOWN="/path/to/Dirt Town" python3 -m unittest discover -s tests -v
```

Without `DIRT_TOWN` the tests skip the actual game pack round trip.
