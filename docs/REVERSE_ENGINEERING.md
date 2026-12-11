# Reverse engineering notes

Addresses are for **Dirt Town 0.2.0 (5c25db8fe242)**, macOS arm64, unslid (as `objdump` shows them). The
executable is stripped: functions have no names, they are found by the texts they use. At run time add
`ml_slide()`.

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

## The shovel

`src/shovel.c` puts it together: an AppKit local event monitor (added on the first site step; at load AppKit
is not up yet and the game crashes) takes key 9 and the left click; on the next site step the shovel thins
the top layer of the cells in a 0.45 m disc 1.1 m ahead of the walker, or lays the same volume and material
there as a cone. Not done: a slot 9 on the belt's bar and a hint on screen (the belt HUD and its hints are
built inside the frame function `0x1005ea68c`).
