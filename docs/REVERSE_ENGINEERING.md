# Reverse engineering notes

Addresses are for the **Dirt Town 0.2.x beta of 2026-12-14 (executable UUID D2C66119-9835-3851-8EDE-4BCA9354C1C6)**,
macOS arm64, unslid (as `objdump` shows them); where a section says 0.2.0 (5c25db8fe242) or D1551B69, its addresses
are an older build's. The
executable is stripped: functions have no names, they are found by the texts they use. At run time add
`ml_slide()`.

## staging3 (Steam build 27427751)

The macOS arm64 executable has UUID `C490278E-6B10-378E-8A72-D769FB52AEDB`. In the loader and examples,
`ML_GAME_VALUE` takes the December 14 value first and the staging3 value second. The site step moved from
`0x100a44264` to `0x100aa2b24` with identical first 16 bytes. Those bytes alone cannot verify the data layout.
`src/game.c` checks the full UUID before the site hook or any code mod starts.

The machine vector and controlled index moved to `+0x143b0` and `+0x14774`. The position and forward vtable
slots are now `0xf0` and `0x130`. Check the vehicle type lists separately from the general vector. The map,
cell dimensions and page vectors moved by different amounts (see `examples/terrain.h`). The material records
grew from `0x160` to `0x168`. The camera view is still `0xed80` below the site and Dear ImGui is still 1.92.9.

Ported with `re/port.py` and instruction diffs of the matched functions: `wake` `0x10093dd68` (resting bytes at
`site + 0x23530`, input records `site + 0x14578`, still 0xe4 bytes, the machine vector + 0x1c8 as before), the
debug dump `0x100bba100`, grains `site + 0x4d30`, carried machines `site + 0x10dd0`, carrier `machine + 0xff0`.
Excavator: house up `+0x1750` (+0x580 like the joints), but the bucket's lip moved differently: the constructor's
block of lip, point and pointer (`0x1960`..`0x19a8`) is at `0x1b20`..`0x1b68` now; the autopilot's trace keeps the
lip a constant 2.53 m from the pin. Unchanged: wheel loader joints `0x1354`/`0x1358`, the grade sticks `0x14c8`,
their colours `0x124c`, the aim `0x9a0`, the step's vtable slot 3. SDL's jump table slots for
`SDL_GetWindowFlags` and `SDL_SetWindowRelativeMouseMode` are `0x1013c8170` and `0x1013c8c60` (the test kit).

## The 18 December update (35805539)

UUID `35805539-00F6-3969-8289-D8FCDB79C175`, ported from staging3 with `re/port.py` and aligned instruction diffs
of the matched functions (`ML_GAME_VALUE`'s third value). The site grew: its terrain fields, materials and grains
moved +0x40 (map `0x3760`, materials `0x2fd8`, grains `0x4d70`), the aim and grade sticks +0x20 (`0x9c0`, `0x14e8`,
colours `0x126c`), the machine lists +0x60 (haulers `0x10f50`, excavators `0x10f68`, loaders `0x10e20`, dozers
`0x10f38`, carried `0x10e30`), the machine vector `0x14480` (controlled +0x3c4, input records +0x1c8 as before),
resting bytes `0x23610`. Machines: mode `0xcd4`, grade hold `0x5e4`, carrier `0x1030`, hauler payload `0x13ec`,
steering `0x1820`, settings `0x1198` (steer_max_deg now at `+0x814`), excavator fields all +0x40 (joints
`0x1844`, lip `0x1b60`), loader joints `0x1394`. Unchanged: the input record, material records (0x168), the
vtable layout, the camera view `0xed80` below the site (found live), the column functions' map internals.
Ground (`0x1008e85c8`) and the blade edge (`0x1002027e0`) have new first bytes; the other checked prologues match.

## The 20 December update (CF5E3BC2)

UUID `CF5E3BC2-DA54-39D5-801C-3FD6C06C0FCB` (Steam build 27535554), `ML_GAME_VALUE`'s fourth value. `re/port.py`
found little this time; `re/fmatch.py` matches the functions themselves (by their unique strings and bodies, then
along the call graph: 13447 of 17533) and votes the old immediates to new ones over the matched pairs.

- **The game's own vector**: many lists are now {begin, count, capacity} instead of std::vector's {begin, end,
  capacity}: the machines, the machine lists of a kind, carried tools, grains, rocks, materials, trees, toppled trees,
  grade sticks, menu entries. `ml_vec_n` / `ml_vec_set` (macloader.h) read and write either.
- The site: below ~0x5800 -0x60 (materials `0x2f78`, physics `0x47c0`, grains `0x4d10`), the map fields -0x58 (map
  `0x3708`, cell `0x37a4`, pages `0x3970`), the aim +0x20 (`0x9e0`), the middle +0x2e0 (wood `0xfe88`: trees `0xffc0`, crowns `0x100d0`,
  toppled `0x10170`; rocks `0x11040`; haulers `0x11230`, excavators `0x11248`, loaders `0x11100`, dozers `0x11218`,
  carried `0x11110`; machines `0x14760`, controlled `0x14b24`, input records `0x14928`), peer `0x162fc`, resting
  `0x23c70`; grade sticks `0x1508`, colours `0x128c`. Unchanged: the view `0xed80` below the site.
- Machines +0x20 (carrier `0x1050`, payload `0x140c`, steering `0x1840`, settings `0x11b8`, excavator joints
  `0x1864`, lip `0x1b80`, tool class `0x1060`); mode `0xcd4`, grade hold `0x5e4` and the breaker class unchanged;
  the drone rig's records `0x1d80`.
- New first bytes: ground, the blade edge, the wake, the material masks, the toppled tree's drop, the menu push.
  The blast's options are laid out as before (the hammer's tick fills the same offsets).

## A new build of the game

`re/port.py` finds old addresses in the new build's disassembly by matching the code around them. From 0.2.0 to the
0.2.x beta: the site step `0x1009fe8f0` became `0x100a441c0`, `GImGui` `0x101329d10` became `0x101381e50`, the
site's machines `+0x147c0` became `+0x14140`, its controlled machine `+0x14b74` became `+0x144e4`, its tick
`+0x16274` became `+0x15bd4`; the map's fields moved by 0x18 (cell size `+0x379c` to `+0x37b4`); machine vtables
gained slots (position `0xb8` to `0xe0`, forward `0xf8` to `0x120`). The input record did not change.

From D1551B69 to D2C66119 (the update of 2026-12-14) only code moved, by 0xa4 around 0x1006-0x100a and 0x8ac
around 0x100c6; no offset changed (site, main loop frame, map, machine, input). The site step became `0x100a44264`,
the camera build `0x10065dd84`, `GImGui` `0x101381e70`; the shovel's `0x1005fe500`, `0x1005f1a10`, `0x1005fe720`,
`0x100899070`, `0x10088c0cc` became `0x1005fe504`, `0x1005f1a14`, `0x1005fe724`, `0x100899114`, `0x10088c170`;
splitscreen's `0x1006352cc`, `0x10077c9a0`, `0x100c63728`, `0x100c62cfc`, `0x100ca056c` became `0x100635358`,
`0x10077ca44`, `0x100c63fd4`, `0x100c635a8`, `0x100ca1068`. Steam replaces the executable, so keep the old
build's disassembly: port.py needs only that.

## Tools

```sh
objdump -d --no-show-raw-insn "<game>/Dirt Town" > dis.txt
python3 re/xref.py "<game>/Dirt Town" dis.txt index
python3 re/xref.py "<game>/Dirt Town" dis.txt find crater
```

## Patching code works

The game is ad hoc signed without the hardened runtime. `ml_write_code` (src/patch.c) makes a code page a
private writable copy (`VM_PROT_COPY`), writes and makes it executable again. Tested: the game runs a page
written this way. So inline hooks on the game's own functions are possible.

## The tool belt

The belt is in the code, no data file describes a tool. Keys from `bindings.toml`:

| key | binding | tool |
|---|---|---|
| 1 | `player.belt_none` | no tool |
| 2 | `player.belt_chain` | chain |
| 3 | `player.belt_drill` | drill |
| 4 | `player.belt_dynamite` | dynamite |
| 5 | `player.belt_sticks` | stakes |
| 6 | `player.belt_spray` | spray paint |
| 7 | `player.belt_flags` | flags |
| 8 | `player.belt_camera` | camera |
| 9 | free | |

Functions using these names: `0x10073b880` (none, chain, drill), `0x1009b62d0` (dynamite), `0x1005ea68c`
(camera), `0x1008ef2d0` (`belt_tool`).

## Finding things at run time

The site object (`Site*`, the running level) is the first argument of the site step `0x1009fe8f0`, which the
loader hooks. `src/devcmd.c` runs commands from `macloader/cmd.txt` on each step; `dev ARGS` loads
`build/libdtdev.dylib` afresh and calls its `ml_dev`, so experiments in C (`dev/dev.c`) need no restart.
Fields were found by snapshotting memory, doing one thing in the game, snapshotting again and diffing.
`lldb -p <pid>` attaches to the game too: a watchpoint on a value plus `bt` shows who writes it.

The game simulates only while its window has the focus; commands wait until then.

## The site

| offset | what |
|---|---|
| `+0x147c0` | `std::vector<Machine*>`: every machine and walker. A machine's name is a `std::string` at `+8` (`walker`, `delivered_truck_raptor`, ...) |
| `+0x14b74` | int, index of the machine the local player controls; on foot it is their walker |
| `+0x16274` | u32, the tick |
| `+0x3700` | the map: the ground's columns (below) |
| `+0x5888` | `rock.toml` `[blast]` |

Walker (machine named `walker`): `+0x1480` position, `double x, y, z`; `+0x10f0` yaw, `float` radians, ahead
is `(sin yaw, cos yaw)` in x, z.

## The ground

A grid of square cells, `site + 0x379c` metres each (0.25), `site + 0x378c` by `site + 0x3790` cells
(512 x 512 on a 128 m map), the first cell at `site + 0x37ac`, `site + 0x37b0`. Cell index:
`(floor(x / size) - x0) + w * (floor(z / size) - z0)`.

Each cell has a column, 32 bytes:

| offset | what |
|---|---|
| `+0x00` | float, bottom |
| `+0x08` | u32, low 16 bits: looseness? (0xffff untouched, lower where a blast stirred it) |
| `+0x0c` | u32, one material byte per layer (5 bits used) |
| `+0x10` | float[4], layer thicknesses, bottom layer first |

Untouched ground is one layer: on the empty map 30 m of material 12. Soil put down comes as more layers.
Cells can hold stacked columns (overhangs) in pages; the ground's own column is used when there is none.
`site + 0x3808` caches the surface height of each cell (bottom + layers).

- `0x1005bb868(map, u32 cell, s0 below)` finds a stacked column: returns `{x0 id, w1 slot}`; `id < 0`: none,
  use the ground's own.
- `0x1005af098(map, u64 id)` returns the ground's own column of a cell.
- `0x1005bba88(map, u64 id, u64 slot, const Col*)` sets a column. Queued: `0x1008298ec` applies the queue on
  the site's next step, updates the height cache, redraws, and lets steep soil slump.
- `0x1008547e8(site, s0 below, s1 thickness, w1 cell, x2 material)` lays a layer on a column (what a crater's
  apron uses). There is no counterpart that takes soil away: thin the layer and set the column.
- `0x100847864(site, s0 x, s1 z, s2 below)` returns the surface height; `0x1008477fc(site, x, z)` only the
  height cache.

Edits made this way are saved with the site.

## Blasts

`data/rock.toml` `[blast]` sets a dynamite blast.

- `0x100454fc0(toml, blast*, belt*, rock*)` reads `rock.toml`: `site + 0x5888` = `[blast]`, `+0x5900` =
  `[belt]`, `+0x10d04` = `[rock]`.
- `0x10085cad0(site, spot*, options*, s0 charge)` makes a crater. Returns at once if `charge <= 0` or
  `site + 0x15212` bit 0 is set. It does not write the ground itself: it queues column edits.
- `0x1009fec44`: each tick the site runs its queued blasts, a vector at `site + 0x7400`, 0x18 bytes each:
  `u32 tick`, `f32 x`, `f32 z`, `f32 y`, `f32 charge` (<= 0: the `[blast]` default), `u8 has_y`. The spot is
  `{double x, double y, double z, double z}`; options as set up at `0x1009fec6c`.

## The game's UI

The game draws its UI with Dear ImGui 1.92.9 (docking branch, SDL3 + SDL_GPU backends); its `IMGUI_CHECKVERSION`
sizes (IO 3112, Style 1368, vertex 20, index 2) are those of the default config. `GImGui` is at `0x101381e70`. `src/ui.cpp` takes the context from `GImGui` and adds an `EndFramePre` context hook;
in it any ImGui call works on the game's frame. Textures of one's own: `ImTextureData` + `RegisterUserTexture`,
the game's backend uploads them.

- In play the only ImGui windows are `balance`, `mission`, `dump` and `Debug##Default`. The tool belt's bar is
  drawn straight into the foreground draw list. Its band: colour `0x73100e0c`, height u (66 px at 1205 px
  display height), corner radius 0.178u, slot pitch 0.941u, separators white `0x24`; dashes white `0x38`, 0.0875u
  long every 0.1765u, 0.096u inside the top and bottom edge; numbers white `0xbf`, 0.27u; the chosen slot is
  1.276u wide, its tile white `0xf5`, 1.176u square, radius 0.14u, shadow `0x38000000` 0.072u down, dark ink
  `0xff111111`. A machine's hint box above the belt has the band's colour, so the belt is found by its dashes.
- A tool's controls card at the bottom right (Next group Tab, Place a stick LMB, ..., under a line Minimize F1) is
  drawn into the foreground draw list too, in the band's colour; its rows are added by `0x100c853c0(list, label,
  key)`, the labels through the game's translation `0x100cc2070(const char *en)`, which returns the text for the
  player's language (or `en`). Measured in belt heights u: 0.28u from the display's right and bottom edges, rows
  0.52u apart, labels white 0.27u, keys dark 0.24u on white chips 0.36u high, radius 0.08u. `src/belt.cpp` draws
  the mods' slots after the game's (`ml_belt_slot`) and a mod tool's card (`ml_hint`, the game's own card made
  see-through under it), and offers the translation as `ml_tr`.
- The main menu is the window `start screen` (children `register`, `chit`); its bar Settings / Mods / Quit is
  drawn into it: an axis-aligned gradient quad (top `0xffd0e7f0`, bottom `0xffb3d2df`, ImGui ABGR) with buttons
  framed in `0xff18232a`, 0.3 of a button's height apart, the strip 0.38 past the last one; the player's name tag
  left of it is tilted paper too. `src/menu.cpp` carries the strip on with its MAC MODS button. The
  game's fonts are Roboto (Regular, Medium, Bold, Black) and Courier Prime.
- `data.pack` is opened for each file the game reads (530 times up to the main menu) and closed again; its index
  is read once, so data overrides count from the next start.
- The controls settings are the window `controls`, with no ImGui items in it (content size 0): the game draws
  its list itself. The list comes from a fixed table of 104 controls at `0x1012a46c8`, 0x68 bytes each (id such
  as `player.belt_camera`, name, description, group, default keys); several loops count to 104, so it takes no
  new entry. Mods' own controls (`own.<item>.<control>`) exist only for seats of a mod's machine.

The mouse: the main loop (`0x1006303c0`) decides each frame at `0x100635bfc` whether the game has the mouse: yes
when its window has the input focus, no menu is open (bytes of its frame at sp+0x2147, +0x164f, +0x2767, +0x270f)
and ImGui's `io.WantTextInput` (io+0xca) is not set. When that changes it calls `0x100666b68(SDL_Window *, bool)`:
SDL's relative mouse mode, and ImGui's `ImGuiConfigFlags_NoMouse` with it; the state is kept at sp+0x4d8 (site -
0x29848), and looking around (`0x100633fdc`) and clicks into the world go by it. So a text field being typed into
frees the pointer, and `ml_free_mouse` does the same: it sets `PlatformImeData.WantTextInput` in `EndFramePre`, which
`EndFrame` turns into `io.WantTextInput` for the next frame.

## The aim

`site + 0x9a0` (`0x9c0` in 35805539, `0x9e0` in CF5E3BC2): `double x, y, z`, the ground point the player aims at (where the spray can sprays). Found by
looking for triples near the walker at ground height (`dev near`).

## The shovel

`examples/shovel` is a code mod. `shovel.c`: an AppKit local event monitor (added on the first site step; at
load AppKit is not up yet) takes the left and right buttons and the scroll wheel while the shovel is in hand, the
player is on foot, no window wants the mouse and the cursor is hidden (when it shows, the click is the game's: it takes
the mouse back after Cmd+Tab); a button's release is swallowed too when its press was. While the left button is held,
every 4 site steps the columns in a disc at the aim (ahead of the walker when the aim is over 6 m away) lose soil,
1 m a second, the same depth across the disc: their layers from the top down, stopping at the first hard one (the
breaker's masks, `0x10049ea14`/`0x10049e2f4` in CF5E3BC2: asphalt, ice, rock, concrete, quartz). Layers are stored
bottom first (a site's `layers` list too). Rocks lying in the soil stay where they are, even with the soil under them
gone. The right button lays the soil found at the aim (else the soil last dug) at the same pace. The wheel sets the
disc's radius, 0.2 to 4 m. Taking it up presses the game's "no tool" key 1, so the game puts its own tool away.
`shovel_ui.cpp`: its key, slot 9 drawn as the game draws its slots, the game's chosen slot drawn as unchosen while
the shovel is in hand, the aim mark (its size follows the radius), and the key field in the controls window's header.
`ground_view.c`: the ground hidden (below). `tests/headless/shovel.sh` digs, lays and hides without clicks
(`SHOVEL_FAKE`, `SHOVEL_HIDE`, site `tests/headless/sites-shovel`: 1 m dirt over rock, a rock buried in it).

## Drawing

CF5E3BC2. The game draws through SDL GPU (SDL3, linked in, with its dynamic API: each function's body is
`SDL_..._REAL`, named in its error messages). `0x100d049cc(device, const char *name, ...)` loads a graphics shader
from `shaders/<name>.metallib`, `0x100d04b34(device, name, info)` a compute pipeline.
`SDL_CreateGPUGraphicsPipeline_REAL` `0x100d7b6f4` (info: vertex shader at +0, fragment +8),
`SDL_BindGPUGraphicsPipeline_REAL` `0x100d7cbbc`, draws: `0x100d7cf0c` (plain), `0x100d7fe6c` (indexed),
`0x100d8027c`, `0x100d803bc` (indirect); each calls the backend through the device's table, +0x130, +0x128, +0x138,
+0x140. `0x100d7fcac`, next to them, binds buffers (slots < 9), it draws nothing. Compute: bind `0x100d80914`,
dispatch `0x100d80f54`, indirect `0x100d812d8`.

A frame: shadows (`*_shadow_vs` + `depth_fs`), `cloud_map_fs`, `sky_fs`, `terrain_vs`/`terrain_fs` (one draw, all
the ground), `clod_*` (crumbs on it, built by the compute `clods_crust`), `rock_*`, `mesh_*`, `part_*`, `tube_vs`
(machines, the walker), `skin_tex_*`, then `outline`, `bright`, `bloom_down`, `composite`, `fxaa` (fullscreen) and
Dear ImGui. Passes are recorded on several threads: whatever tracks the bound pipeline must be per thread. Skipping
the draws of the `terrain_*` and `clod_*` pipelines leaves the ground out (`examples/shovel/ground_view.c`); skipping
all draws leaves the window showing an old frame.

## Machines

Every machine (walkers too) is an object whose first word is its class's vtable; the classes share the slots
(found from the minimap and the rig's script interface). `src/machine.c` has them for mods (`ml_pose`, `ml_yaw`,
`ml_forward`).

| slot | what |
|---|---|
| `0x18` | `step(machine, ctx, const Input *, dt)`: one tick with the driver's input record |
| `0xe0` | position, `double x, y, z` (returned through x8) |
| `0x120` | forward, `float x, y, z` returned in x0/x1; yaw = `atan2(x, z)` |

`Input` is 0xe4 bytes; the game's input log names its fields (`"input throttle %.3f steer %.3f lift ..."`,
`0x100b53af0`): `+0` throttle, `+4` steer (left > 0; on a hauler left turns the yaw down), `+8` lift (a hauler's bed),
`+0xc` tilt, `+0x10` brake, `+0x14` handbrake, `+0x18` slew, `+0x1c` reach, `+0x20` lean, `+0x24` jack, `+0x28`
winch, `+0x2c` outlet, `+0x30` track left, `+0x34` track right, `+0x38` range, `+0x3c` lever gain, `+0x44`
rotator tilt, `+0x48` rotator turn, `+0x4c` gripper, `+0xd8` walk x, y. A machine steps with it whether or not
anyone sits in it: the autopilot drives a hauler nobody sits in.

A hauler's bed load is a float in kg at `+0x13ac` of the machine: the game's debug dump (`0x100b52c28` in build
D2C66119) prints it as `payload_kg` in "hauler tip %.2f gate %.2f payload_kg %.0f tailgate %s", after
`0x1008895ac` has checked the machine against the site's list of haulers: `site + 0x10ca8` points to `{machine
**begin, **end}`. The site's name is in the game's own log, `run.<time>.<pid>.log` in the
account's `log` folder: "site '<name>' loaded in ..." (the main menu's site is `start`).

A hauler (vtable step `0x100234f50` in D2C66119) takes throttle and brake from the record always, but its steering
only while the byte at `machine + 0xca4` is 2 (`0x100234fe8`); otherwise the wheels hold their angle. The byte is
the engine's state (0 off, 1 cranking, 2 running; the debug dump prints it by name) and saved with the site (`+0x168`
of a machine's saved state); a hauler nobody has started has 0, so the autopilot sets 2 for each tick it drives one. The articulation: `[machine + 0x1780]` points to the steering, the angle now
in rad at `+0x28`, turning toward `input+4 * steer_max` at the steer rate (also standing still);
`steer_max_deg` is at `[machine + 0x1158] + 0x804`. The yaw the machine reports is the front body's: it swings by
about half the articulation as the hauler steers, even standing.

The hauler's body, from `machines/hauler.toml` in `data.pack`: the front 2.9 m long (`front_half` z 1.45), the rear
4.15 m (`rear_half` z 2.075), 2.86 m wide; the front axle 0.425 m behind the front's middle, the rear bogie 0.5 m
behind the rear's (`mid_axle_z` 0.405, `rear_axle_z` -1.405), track 2.18 m, `steer_max_deg` 45, `steer_rate` 0.6.
Taking the joint at the front's back end (1.45 m) and the rear's front end, the front axle is 1.03 m ahead of it and
the bogie 2.58 m behind: at full lock the front axle turns about 4.7 m, the bogie 4.0 m. The rear axles do not slide,
so the bogie moves as a car's rear axle does, heading the rear's yaw (front yaw plus articulation); the autopilot plans
and steers that point. Whether the machine's position is the front's middle is a guess the autopilot's drawings make.

Brake and handbrake (`input+0x10`, `+0x14`: space, the pad's left d-pad) act alike in the shared drive code
(`0x1002904e8`, `fmaxnm` of the two): either held while the machine is below 0.5 m/s (`+0x6ac` of the drive state)
toggles the parking brake (`+0x5b1`, 0 parked) once per press (`+0x5b3`); held already as it stops, it parks. Any
throttle releases it.

The vtables are in `__DATA_CONST` (no RTTI); `examples/autopilot` takes them off the machines at run time and puts
its own step in slot `0x18`. The rig (format-2 machines) is vtable step `0x10014acb8`.

Putting a machine somewhere: `0x100a34000(Site *, size_t machine, u64 0, float x, float z, float yaw)`, what the
game's summon ("summon: %s to (%.1f, %.1f) at tick %d"), the station's bring ("step out of the seat first") and the
fleet's rebuild use. It takes the height from `0x10088e278(Site *, float x, float z)`, the ground's height
(`ml_ground`), and calls `0x100a34088(site, machine, double pos[4], yaw, 0)`, which hands it to the machine's
class. `ml_place` does it; whether its yaw is `ml_yaw`'s the autopilot's log says ("yaw .. asked, .. got").

### Resting machines

The site puts a machine to rest when its levers are still: a byte per machine at `site + 0x22f20`, set by
`wake(Site *)` (`0x1008e9cfc`) each tick from the site's own input records (`site + 0x14308` points to them, 0xe4
bytes per machine in the machines' order). A resting machine's joints still follow the record its step is given,
but its soil tools cut nothing: a bucket driven only through the step's record passes through the ground and comes
up empty. So a mod that drives a machine nobody sits in must also write its levers into the site's record before
`wake` runs; `examples/autopilot` hooks `wake` and does that with the levers of its last tick.

### The debug dump

`0x100b4d9e4(Site *, const std::string &path, "all", 3)` writes the game's debug dump (F8): a section per machine
(`[machine N kind]` with its engine, payload, what carries it and what it carries), `[soil_tools]`, `[blocks]` and
`[grains]` (alive, sleeping, moving, and per container its m³, whether it is awake, its lean and lip). A container's
m³ counts only soil a bed has taken in; soil in a bucket stays loose grains. `tests/headless` calls it (`dump FILE`).

### Loose soil

Cut soil is grains, about a litre each (a bed's load: 0.83 kg a grain of sand, 1.05 of dirt). The site mirrors them
for the CPU in a vector at `site + 0x4cb8` (begin, end), 0x30 bytes each: `float x, y, z` in the world, `float`
velocity at `+0x10`, a `u32` at `+0x1c` that is 0 for a dead one, an `i32` at `+0x2c` whose sign bit says it sleeps
(the dump's `mirror_alive` loop, `0x100b5ae44`). The autopilot counts the grains inside a bucket's outline to know
what it holds. Grains collide with a bucket's real profile (`[bucket] profile` in the machine's toml), not a box:
they lie on a sloping floor until it is steeper than the soil's repose (about 38 deg).

### The excavator

Joints: four floats in rad at `machine + 0x1284` (slew, boom, stick, bucket); the house's yaw is the machine's yaw
minus the slew. Measured against `excavator.toml` with the test kit's `trace`: the boom's foot 0.31 m ahead of the
slew's axis and 1.40 m above the machine's position, boom 6.00 m, stick 2.98 m; boom -45..65 deg, stick 35..165,
bucket -40..120; 0.68 / 0.27 / 0.45 / 1.0 rad/s at full lever (slew, boom, stick, bucket). The stick's angle in the
arm's plane is boom - stick; the bucket's floor (hinge to teeth) lies at that minus the bucket's angle minus 1.108
rad; the teeth reach 0.23 m beyond the profile's edge. The arm's plane stands 0.22 m beside the slew's axis.

What fills the bucket (grain counts, `tests/headless`): dragged with its floor raked 25 deg to the path, the bucket
bulldozes a heap ahead of its edge and lifts out a fifth of it. Dragged with its floor along the path (a dustpan),
the heap rides onto the floor; tipped back about its edge before it leaves the ground, then tucked in and curled
shut at half speed (a fast curl flings the soil), it lifts 0.7 to 0.8 t of a 1.2 m³ cut. Tipped out at full speed
the load flies past a hauler's bed; at a third of the lever, with the pin 0.3 m short of the bed's middle, all of
it lands.

### The wheel loader

`large_loader.toml`. The machine's position and yaw are the rear body's; the front hinges 0.88 m ahead of it and
its own middle is 1.32 m ahead of the hinge (axles 0.88 m behind the rear's middle and 0.44 m ahead of the front's,
wheels 0.92 m, bends 40 deg: the least turn about 4.8 m). Steer in the record is the bend wanted (left > 0 turns
the yaw down, as a hauler's). Its bucket is a machine of its own (`large_loader_2_bucket`), in the site's list of
carried machines at `site + 0x10b88` (machine **begin, **end; `0x100b52584`), its carrier at `machine + 0xfe8`: its
position is the bucket's back bottom corner, its forward the floor's direction (so with the tilt), its edge 1.36 m
along that. Joints: floats in rad at `machine + 0x1354` (arms: -0.717 down, 0.767 up, 0.40 rad/s) and `+0x1358`
(tilt: the floor's pitch to the body, 0 level, 0.785 curled back, -0.96 tipped out, 0.94 rad/s); lift > 0 raises,
tilt > 0 curls back. Arms down and tilt 0 lay the floor on the ground, the edge 5.9 m ahead of the machine's
position. Tipped out with the arms at 0.5 rad the edge is 2.3 m up, 2.3 m ahead of the front tyres: over a hauler's
rail (1.6 m). Driven flat into a heap at 1.2 m/s it is full (3 to 6 m³ heaped) within a metre or two.
With 5 t in the bucket and the arms all the way up it falls over where the ground slopes 0.3 across it, or turning
hard: the autopilot raises the bucket only standing level and square at the hauler. A 6 m³ bucket is 4.8 t in a
hauler's bed; the bed takes one, not two.

### Steering a hauler

The joint follows the lever with no lag worth modelling: its angle is steer × lock (0.785 rad). What made a hauler
weave was the law, not a delay: steered from the rear bogie with a short look-ahead the aim is hardly a metre ahead
of the nose, and the rear swings out first as the joint turns. Steered from the front axle (0.425 m behind the
machine's position) to a point on the path 2.5 m + 0.6 s ahead of it, the joint set for that arc
(asin(κ·2.58/√(1+κ²·1.025²)) + atan(κ·1.025)), it holds a rounded course within 0.7 m on average; the rear trails up
to 0.9 m inside a 6.5 m turn (tests/headless/drive.tk).

## Grade sticks and the dozer

Build D2C66119, found statically (the debug dump `0x100b4d9e4` prints most of it); `examples/autopilot` uses it.

The game's grade sticks (belt slot 5) are in the site: 8 areas (colours) at `site + 0x14c8 + 0x20 * area`, each
`{u8 road (1) or pad (0), u32 next id, std::vector<Stick>}`. A stick is 0x18 bytes, `float x, z, mark, foot; int32
steps; u32 id`: planted with `mark = foot` = the ground there, `mark = foot + steps * site[+0x18f4]` (0.02 m,
`sticks.toml` step) as its height is set; ids count up as planted (at most 256 sticks, checked by `0x1003a73cc`).
The area's colour is `float r, g, b` at `site + 0x124c + 12 * area`. How the game joins its sticks into a surface
(between them, a road's width) was not found: the stick tool's readout ("cut / fill / on grade") compares one stick's
mark with the ground under it.

Dozers are listed at `site + 0x10c90` (as haulers at `+0x10ca8`). Their step (`0x1001d8f70`) takes the tracks
(`+0x30`, `+0x34`), lift `+0x8`, curl `+0xc` (the blade's tilt), angle and pitch (`+0x18`, `+0x1c`) from the record;
the joints are floats in rad at `machine + 0x1490` (lift, pitch, angle, tilt). `0x1001d8520(dozer)` returns the
blade's lowest point, `double x, y, z, w` in the world, through x8. The game's own grade hold (key "/") is per
machine at `+0x5b4`: `u8` on, `float y`, `float gx, gz` (a plane's slope), `u32 area`, `float offset`; engaged while
`+0xca4` is 2 too. Holding, the dozer's lift is `gain * (y + offset - edge y)` clamped to ±1 (`0x1001d9608`):
lift > 0 raises the blade.

## The camera

The main loop keeps the site in its own stack frame, and its view 0xed80 bytes below it: `double x, y, z, pad;
float yaw, pitch, fov (degrees), roll`. The game builds a camera from a view and the screen size with
`0x10065dd84` (`+0` double position, `+0x20` float forward, `+0x30` right, `+0x40` fov, width, height; for its
labels) and projects a world point with `0x100069348` (`bool project(const Camera *, const double world[3], float
screen[2])`, screen in pixels of the given size): depth = forward·d, x = (1 + right·d / (depth tan(fov/2) w/h)) w/2,
y = (1 - up·d / (depth tan(fov/2))) h/2, up = forward × right (the sign checked by projecting back). `src/camera.c`
does both with ImGui's display size, and the inverse: `ml_to_screen`, `ml_screen_ray`.

Track flags (`player.belt_flags`): eight tracks, one per colour, 0x38 bytes each, gates of 0x14 bytes (two poles'
x, z); placing checks in `0x1002f7c0c`.

## The drone

Build 35805539. `examples/drone` flies an official (format 2) item by setting its Jolt body's motion.

- A rig machine (format 2) keeps its bodies' records in a `std::vector` at `machine + 0x1b40`, 0xe0 bytes each:
  `+0` the Jolt `BodyID`, `+0x40` the forward, `+0x60` the position (doubles). Its pose (vtable `0xf0`) and forward
  (`0x130`) read them. The rig's step (vtable slot 3, `0x10015836c`) is handed no time: its `d0` reads 0. A site
  step is 1/60 s (a set velocity moved the body by v/60 a tick).
- Jolt is built with double precision. Body: `+0` position (double, the centre of mass), `+0x20` rotation (float x, y,
  z, w), `+0x58` `MotionProperties *`, `+0x80` `BodyID`. MotionProperties: `+0` linear velocity, `+0x10` angular,
  `+0x58` inverse mass, `+0x5c`/`+0x60` damping, `+0x6c` gravity factor, `+0x70` index among the active bodies
  (`0xffffffff` asleep). Writing the velocities there is what `Body::SetLinearVelocity` does.
- The physics: `site + 0x4820`, whose `+0x28` points to an object holding the `PhysicsSystem *` at `+0x38`; its
  `BodyInterface` is at `+0x1a0` (`{lock interface, BodyManager *, broad phase}`), the `BodyManager` starts with its
  `Array<Body *>` (`size`, `capacity`, `data`): body = `data[id & 0x7fffff]`, freed when bit 0 is set.
- `0x100349ab8(site + 0x4820, BodyID, bool)` wakes (1) or puts to sleep a body, what the site's `wake` (`0x1009478dc`)
  calls for resting machines. A machine nobody sits in rests asleep; the drone wakes its body each tick it flies.
- The station's delivery: `int 0x10093a170(Site *, const std::string &class, std::string *why, bool)` ("spawn beside"),
  a mod item by its id; the test kit's `buy`. A site recipe's `machine` row takes no mod item.
- The seat's control channels are assumed to be the input record's floats from `+0x50`, in the item file's order
  (`+0x38`..`+0x4c` are the game's, `+0xd8` the walk); the drone logs each input offset it sees set once.

The drone's look (examples/drone/model/make_drone.py, packed by the official tools/mod_build.py): the body keeps
one heading in flight, since the chase camera's orbit is reckoned from the machine's heading and a turning body drags
the camera round with it. The render script turns the model's `airframe` part toward the body-relative velocity
instead (`Part:turn` about the part's own up, left of forward positive) and spins the props. The skids are a track
pair; a rig file with a belt of two empty shoe nodes keeps the game from drawing its own tracks.

## The breaker

Build 35805539. `examples/superhammer` makes the excavator's breaker turn any rock into gravel at a touch.

- An attachment class's parsed toml (`0x100209fb4` reads `[bucket]`, `[hammer]`, the claw's values) is shared by
  every machine of the class: the tool is `0x10021ac30(machine)` (`machine + 0x1040`, then its vtable `0xc8`), its
  class at `tool + 0x1040`; `class + 0xb18` is `hammer = true`, `class + 0x138c` the chisel's point along the tool's
  z. The tool's frame: `tool + 0x10a0` three float[4] axes (z along the chisel), `+0x10e0` its origin (doubles).
- `[hammer]` at `class + 0x11e0`: blow_hz `+0`, stroke `+4`, shake `+8`, reach `+0xc`, bite_s `+0x10`, bite_radius
  `+0x14`, split_s `+0x18`, split_min_s `+0x1c`, throw_share `+0x20`, piece_volume `+0x24`, soft_bite_s `+0x28`,
  soft_bite_radius `+0x2c`, face_push `+0x30`, bite_height `+0x34`, split_pieces_min/max `+0x38`/`+0x3c` (int),
  split_piece_min `+0x40`, split_piece_share `+0x44`, return_share `+0x48`, spring_travel `+0x4c` .. chip_speed
  `+0x94` (the parser's stores at `0x10020bc4c`).
- The hammer's tick `0x1008f9290(site)`, for each excavator whose class has `hammer`: the point = the chisel's point
  + its axis x reach; `0x1008f9dac(site, x8 out, double p[4], class + 0x11e0)` looks for a rock there: rocks whose
  surface is within reach of p, `out = {rock to split, rock to crumble, float distances}`, a rock of at least twice
  split_piece_min^3 m3 (its volume, a double at `rock + 0x20`) to split, a smaller one to crumble. Running
  (`machine + 0x187a`; armed `+0x1879`, toggled by the input record's `+0x2c`, the grip), the time on that rock
  (`machine + 0x1898`) grows; at max(split_min_s, split_s x volume) the tick breaks it: `0x1008fb79c(site, frame,
  options, 0.01)`, the blast's fragmenting (rock.toml `[blast]` at `site + 0x5960`) with the hammer's piece_volume
  as the piece size and the piece count from split_pieces (0 for a rock to crumble). Pieces smaller than `[blast]`
  min_volume become gravel grains, so a piece_volume of 0.003 m3 turns a whole rock into gravel at once (a 9.4 m3
  boulder: one blow, ~2900 grains).
- The debug dump's (F8) `hammer running .. armed .. toggles .. on .. touch .. blows ..` line reads those fields.
- Ground: with no rock at the point, the tick classes the material there (`0x1008f8e54`, then the masks of
  `0x10049c99c`/`0x10049d11c`; hard ground such as rock, or soft, kind 3, `0x1008fa0b8`). On hard ground it bites
  after bite_s (soft: soft_bite_s) seconds: `0x1008facec` gathers the ground's columns within bite_radius,
  `0x1008faf58` measures the ground standing above them, and over bite_height (4 m: a wall) the bite is refused
  (`machine + 0x18a0` counts refusals); otherwise `0x1008fb79c` breaks the ground within bite_radius.
- `0x1008fb79c(site, double p[4], options, float radius)`: options +0 throw_share, +4 u8 (1: an effect at p),
  +8 piece_volume (0: rock.toml's), +0x24 u8 bite the ground, +0x25 u8 its wall check, +0x28 int pieces (0:
  crumble), +0x34 u8 break rocks at p (it walks every rock), +0x35 u8; the hammer's buffer is 0x420 bytes.
- Rocks: the site's list at `site + 0x10d60` (begin, end; 0x480 each: u32 body id, +0x20 volume). A rock's place is
  its body's: `0x100343024(site + 0x4820, id)` returns, through x8, its axes (float[4][4]) and place (doubles at
  +0x40). Rocks lying still are not in the physics broadphase (`0x100345240`, which `0x1008f1114` and so the
  hammer's search ask): only a rock pushed or let go is found there.
- The ground's class at a point: `0x1008f8e54(site, double p[4], double out[4])` returns a material index (-1:
  none); `0x10049d11c(site + 0x2fd8)` and `0x10049c99c(site + 0x2fd8)` (the materials' vector, 0x168 bytes each) give
  bit masks of the materials the hammer bites as hard and as rock. A ground bite's options: +0x24 = 1, +0x35 = 1
  (hard), +0x38 the hammer's split_piece_min^3 (pieces under it become gravel: 1e9 turns all the ground bitten into
  gravel; 0.003 leaves a rock for each ground cell, 0.016 m3, and a bite of a tall wall then takes seconds), +0x40 a
  push (float[4]); the radius is bite_radius.
- A test site with a fitted breaker: a recipe `machine` row, then `{ tool = "spawn", machine = "excavator", ...,
  attachment = "breaker" }` (tests/headless/superhammer.sh).

## Felled wood

Build 35805539 (offsets here; CF5E3BC2 in its section). The autopilot's "Remove felled trees" button (the Mac Mod Loader window).

- The trees: `site + 0xfce0` {begin, end}, 0x2e0 each: `+0xe0` u8 standing, `+0xe1` u8 a log (limbed), `+0x2c4` its
  physics body (-1: none). The debug dump's "trees N standing S felled F logs L" counts +0xe0, the rest, +0xe1.
- The game drops wood that left the map in `0x100c9a698(site)`: a tree not standing with a body through
  `0x100c69cb4(site, i)` (its body, its root wad, the vector's erase: walk from the last), a toppled tree (`site +
  0xfe90`, 0x1c0 each, `+0x88` body, `+0x194` u8 down) through `0x100c9a3f8(site, i)`; `site + 0x16004` low bits set
  leave it to another peer.
- Crowns (the limbs a felled tree sheds, the dump's "crowns") are an unordered_map at `site + 0xfdf0` (first node
  `+0xfe00`, size `+0xfe08`; key u32 at node + 0x20, boughs 0x140 each at node + 0x40) that nothing but the site's
  reset erases: they stay when their tree is dropped. The button empties the map (buckets zeroed, first and size 0)
  and leaves its nodes allocated, in case the drawing still points at one: the twigs go from the picture and the
  dump. The leak (a few KB a crown) lasts until the site reloads.
- A test site's `[[fell]]` (top level): `tick`, `tree = [x, z]`, and `throw = true` or `butt = [x, z]` (with `butt_y`,
  `keep_m` laying a log).
