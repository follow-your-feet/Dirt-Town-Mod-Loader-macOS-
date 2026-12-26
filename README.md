# Dirt Town Mod Loader for macOS

A small mod loader for [Dirt Town](https://store.steampowered.com/app/5275590/) on macOS (Apple Silicon).
It is one `.dylib` that the game loads at start. It never changes the game's files: stop using it and the game
is back to normal.

The game's own mods (the `mods` folder of your profile, format 2) keep working as before. This loader adds what
they cannot do yet.

> Tested on Apple Silicon with the 14 December 2026 beta (`D2C66119`), staging3 (Steam build 27427751,
> `C490278E`) and the 18 December 2026 update (`35805539`). The loader checks the full executable UUID at startup. On an unknown build it logs the mismatch
> and skips code mods. Data overrides still work.

## What it does

- **[Windows loader data mods](docs/WINDOWS_DATA.md)** (optional, Python 3.11+). Put folders or ZIPs in
  `macloader/windows_mods/` for file overrides, text edits, dependency order and settings defaults.
  Native Windows plugins cannot run on macOS.
- **Data overrides:** replace or add any file of the game's data (`data.pack`): settings, texts, machine
  files, sounds. Put the file in `mods/<your_mod>/override/<path in the game data>`.
- **Code mods:** a `.dylib` per mod, `mods/<name>/<name>.dylib`, with an API to hook the game's code, run on
  each game step and draw with the game's own Dear ImGui: [include/macloader.h](include/macloader.h).
- **Example mod, the shovel** ([examples/shovel](examples/shovel)): on foot, press **9** to take it up (slot 9
  on the tool belt), then **hold the left button** where you aim: soil vanishes, 1 m a second, down to the
  first rock layer (rock, quartz, concrete, asphalt and ice stay, so do rocks lying in the ground). **Hold the
  right button** to lay soil. The **mouse wheel** sizes the disc (0.2 to 4 m); the circle in the middle of the
  screen grows with it. Press 1 to 8 to put it away. Its key can be changed in the game's controls settings, in
  the header next to "Shown". **Hide the ground** in the Mac Mod Loader window (**0**) stops the game drawing
  the ground, so you see what lies in it.
- **Example mod, Dozer XL** ([examples/dozer_xl](examples/dozer_xl)): the game's crawler dozer 1.5 times as
  big and much stronger, as an extra machine in the station, with the dozer's speed ranges, blade functions,
  Float and Hold grade. It is an official (format 2) mod item: at each start the loader writes it into the
  game's own mods folder, built from your game's `data.pack` (model, sounds and picture are the game's, so none
  of them ship here). Its keys start as the dozer's defaults and are set in the game's controls settings.
- **Example mod, drone** ([examples/drone](examples/drone)): a small quadcopter at the station. In its seat the
  left stick (W/A/S/D) flies it ahead, back and aside, the way the camera looks; the right trigger (left mouse button) climbs,
  the left trigger (right mouse button) sinks; the right stick or the mouse looks around as on foot, and the drone
  turns to where it flies without taking the camera along. With
  nobody in the seat it drops to its skids. An official (format 2) item the loader writes into the game's mods
  folder; the flying is the loader's, so without it the drone only stands.
- **Example mod, autopilot** ([examples/autopilot](examples/autopilot)): road networks of sticks and haul jobs that
  machines work on their own, with nobody in the seat. **0** takes up its tool (slot 0 of the belt); it works as the
  game's grade sticks: walk and look as ever, a stick shows where you aim, a **left click** sets it, joined to the
  selected stick (on a stick: selects it or joins it), **F** on a stick shows its settings in the window (on a job's
  stick: its job), **F held** on a stick or a stretch removes it, **Tab** goes to the next network, **1** or any
  other tool puts it away. Its window (the Mac Mod Loader window's **Autopilot >**) shows beside that; **Alt** gives it the mouse pointer and takes it back.
  **Road networks**, each in its own colour: for a stick, each stretch to its neighbours is driven forward only,
  backing up only, either, or not at all, each way (arrows in the world). **Jobs**: "+ Haul material" adds one,
  with a load stick and an unload stick (striped in the job's colour), each driven up to forward or backing up, its
  machines, and the tonnes a hauler waits for at the load stick (or **Drive on**). The two ways, turns included,
  show in the job's colour, beside the stretches along the network, dashed where backing up. **Start**: a machine
  within 60 m of the load stick drives there, one further away is put there; it loads, drives over the networks
  to the unload stick, tips, and comes back, waiting while another of the job's machines stands at the load stick.
  To back up to a stick it drives past the network stick nearest and backs in; off a stick it drove onto it backs
  out so it faces its way on. **Pause** leaves it where it stands, **Stop** ends the job. Without a network (or
  where cheaper) it finds its own way over the ground: firm ground and roads preferred, topsoil and loose soil
  avoided, steep slopes and heaps never (`auto_route = 0` turns that off). It stops and says so when something
  blocks it or a slope is too steep. "+ Load material" adds a **load job**: an excavator digs the area of one colour of the
  game's own grade sticks (belt slot 5) down to the sticks' marks and tips each bucket into the hauler waiting at
  the load stick of the haul job it names. "+ Grade" adds a **grade job**: a dozer cuts and fills a road (with its
  lanes) or a plane to one colour of grade sticks, a set depth per pass, pushing spoil to low spots or a pile. Each
  job lists only machines that fit it. Each site has its own networks and jobs. Speeds: `autopilot.toml` in the
  mod's folder. Load and grade jobs are new and barely tested: a wheel loader does not dig yet. Its Mac Mod Loader
  window (**0**) also has **Remove felled trees**: every felled tree and log on the site goes, with its root wad
  and the twigs of their crowns (standing trees stay).
- **Example mod, superhammer: Destruction Mode** ([examples/superhammer](examples/superhammer)): the excavator's
  hydraulic breaker turns any rock it touches, whatever its size, into gravel at the first blow, the side of its
  chisel included, and bites a rock face (a wall too) at the first blow; dozers (the Bulldozer D11 and Dozer XL mods too), rollers
  and excavators turn the rocks they touch or drive over into gravel; a dozer anywhere on its body and blade
  (whatever the blade's angle), and it bites a rock wall it pushes against as the breaker does. Switched on and off with **Destruction Mode** in the Mac Mod Loader window (**0**, the window's first
  level; its **Autopilot >** opens the autopilot); off, the machines are the game's own again. The breaker still has
  to run.
- **Example mod, splitscreen** ([examples/splitscreen](examples/splitscreen)): two players on one Mac, each with
  a controller. Connect two controllers, pick a site and click **2 PLAYERS** on its card (German: 2 SPIELER, next to
  the host buttons; there when two controllers were connected at the game's start): the game's window takes the left
  half of the screen and a second copy of the game opens on the right half and joins it, through the game's own
  co-op over the Mac itself (no second Steam account, no internet). Player 1 plays with the first controller,
  player 2 with the second (both connected before the game starts). Each copy reads its controller
  directly, past Steam Input. The machine camera zooms out to 3 times its distance instead of 1.25, as a half
  screen shows less. Quitting player 1 closes player 2 and puts player 1's window size back. Player 2
  has its own settings and keys (copied from player 1's the first time) and shares player 1's mods. **HOST**
  stays the game's own online hosting. With two controllers connected, player 1 reads only the first of them,
  online too: switch the mod off in MAC MODS to play with the other one.
- Writes a log, `macloader.log` (splitscreen's player 2: `macloader.player2.log`).
- How the game's code was mapped: [docs/REVERSE_ENGINEERING.md](docs/REVERSE_ENGINEERING.md).

## Install

1. Download `DirtTownModLoader-macOS.zip` from the
   [latest release](https://github.com/follow-your-feet/Dirt-Town-Mod-Loader-macOS-/releases/latest) and open it.
2. Move **Dirt Town Mod Loader** into your Applications folder.
3. Open it. It is signed and notarized, so macOS only asks once whether to open a downloaded app.
4. From then on, start the game with **Dirt Town Mod Loader** instead of Steam's Play button (Steam must be
   installed; the app starts it if it is not running). If your game is not in Steam's default library, the app
   asks for its folder once.

The app comes with the example mods (the shovel, Dozer XL, splitscreen). In the game's main menu, **MAC MODS** (next to Quit) lists the
loader's mods and opens the mods folder. Code mods switch on and off at once; data mods count from the next start,
and the page offers to restart the game for them. Starting the game from Steam runs it without
the loader, as always.

### Build it yourself

You need Xcode or the Command Line Tools (`xcode-select --install`).

```sh
git clone https://github.com/follow-your-feet/Dirt-Town-Mod-Loader-macOS-.git
cd Dirt-Town-Mod-Loader-macOS-
./build.sh app           # build/Dirt Town Mod Loader.app, and the zip for a release
```

A release is signed with the Developer ID of Follow Your Feet OÜ and notarized, so macOS opens it without asking.
Xcode does both with the Apple account signed in to it (no passwords in this repo):

```sh
TEAM=586D6GYT6B ./build.sh app   # build/release/notarized/…app and the zip, stapled
```

Or without the app: `./build.sh install` builds the loader and copies the example mods into the mods folder, and
`./run.sh` starts the game with it (Steam must be running; `DIRT_TOWN="/path/to/Dirt Town" ./run.sh` for another
library).

## Folders

Everything the loader keeps is in `~/Library/Application Support/Dirt Town/macloader/`:

```
macloader/
  macloader.log                    written at every start
  game_folder.txt                  where the app found the game
  libdtmodloader.dylib             the loader, copied there by the app
  mods/
    my_mod/
      override/
        lang/de.toml               replaces data/lang/de.toml
        machines/truck.toml        replaces data/machines/truck.toml
    shovel/
      shovel.dylib                 a code mod: mods/<name>/<name>.dylib
      assets/                      its own files
      shovel.toml                  its settings (the key)
    _parked_mod/                   a name starting with _ is ignored
  cache/
    data.pack                      the game's data with the overrides in (made by the loader)
```

If two mods give the same file, the mod whose folder name sorts last wins, and the log says `CONFLICT`.

## Making an override

To start from the game's own file, copy it out of `data.pack` with `dt_files.py` from
[veilednet/DirtTownModLoader](https://github.com/veilednet/DirtTownModLoader/tree/main/tools) (Python 3, read
only):

```sh
python3 dt_files.py list machines/
python3 dt_files.py get lang/de.toml --game "$HOME/Library/Application Support/Steam/steamapps/common/Dirt Town"
```

Edit the copy, put it under `override/` with the same path, start the game with `./run.sh`. Ship only the files
your mod changes, never the whole game data.

## Making a code mod

Copy `examples/shovel` to `examples/<your_mod>`; `./build.sh install` builds every folder in `examples/` into
`build/mods/<name>/<name>.dylib` and installs it. A mod starts in its `ML_MOD_START(const char *dir)` and uses
the functions of [include/macloader.h](include/macloader.h): `ml_on_site_step`, `ml_on_frame` (Dear ImGui calls
work there, on the game's own UI), `ml_hook`, `ml_write_code`, `ml_log`, and `ml_pack_read` for a file of the
game's own `data.pack` (examples/dozer_xl builds an official mod out of the game's files with it). A tool of one's own goes on the belt with `ml_belt_slot` (icon from `ml_icon`), its keys into a controls card in the game's style with `ml_hint`, and `ml_tool_away` puts the game's tool away. When the player switches the mod off,
the loader skips its step and frame functions and calls its `ML_MOD_SWITCHED(int on)`, if it has one, to stop
the rest.

Prefer the loader's machine and camera functions. When a mod needs game addresses or field offsets, select
them with `ML_GAME_VALUE(beta, staging3, b358)` or check `ml_game_build()` and return early on builds the mod
doesn't support. Check the code bytes before patching or hooking (`ml_hook` does this). Update the bundled
mods along with the loader. Older mods that use their own offsets may still assume the December 14 layout.

## How it works

- The app (`app/launcher.sh`) or `run.sh` starts the game with `DYLD_INSERT_LIBRARIES`. The game is not built with the hardened runtime, so
  macOS lets it load the library.
- The loader intercepts `fopen` for data overrides. On a supported build it also verifies the site step's
  first 16 bytes before installing the hook and starting code mods. It attaches to the game's Dear ImGui
  1.92.9 context. Code mods use the loader's copy in `third_party/imgui`.
- For data overrides: at start it makes an APFS clone of `data.pack` (instant, takes no extra disk
  space), appends the override files and a new index, and gives the game that copy when it opens `data.pack`.
  The copy is rebuilt only when an override file changes.

## Uninstall

Start the game from Steam as usual. Delete `~/Library/Application Support/Dirt Town/macloader/` to remove the
mods and the cache.

## Development

For local game tests, see the [optional MCP driver](dev/testing/README.md).
It runs separately from the app release and requires a disposable game copy.

```sh
./build.sh                                     # build/libdtmodloader.dylib, build/mods/
./build.sh app                                 # the app and its release zip
DT_LOADER_UI_TRACE=1 ./run.sh                  # logs the game's Dear ImGui windows whenever they change
clang -Wall -Wextra tests/game_test.c src/game.c -o build/game_test && build/game_test
clang++ -std=c++17 -DAP_SELFTEST -Iinclude -Ithird_party/imgui examples/autopilot/autopilot.cpp -o build/aptest
(cd build && ./aptest && AP_STAGING3=1 ./aptest)
clang -O2 -Wall -o build/pack_test tests/pack_test.c src/pack.c -lz
build/pack_test "<game>/data.pack" <mods dir> <cache dir>   # builds a pack with overrides, without the game
DT_LOADER_TRACE=1 ./run.sh                     # logs every file the game opens
```

`DT_SPLIT_ALWAYS=1` starts splitscreen without two controllers.

`re/xref.py` finds which functions of the game use a given text, the starting point for code mods.

While the game runs, lines written to `~/Library/Application Support/Dirt Town/macloader/cmd.txt` are run on
the next game step (`src/devcmd.c`): `dump +OFF N` dumps the site, `ui` logs the game's Dear ImGui windows,
`dev ARGS` reloads `build/libdtdev.dylib`
(built from `dev/dev.c` by `./build.sh dev`) and calls it, for experiments without restarting the game.

## Thanks

- [veilednet/DirtTownModLoader](https://github.com/veilednet/DirtTownModLoader), the Windows loader, for its
  documentation of the game's formats and its tools.
- [Dear ImGui](https://github.com/ocornut/imgui) (MIT), in `third_party/imgui`.

## License

MIT, see [LICENSE](LICENSE). Dirt Town and its data belong to their makers; this repository holds none of it.
