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

## Blasts: digging and grains

`data/rock.toml` `[blast]` sets a dynamite blast: `crater_radius`, `crater_depth`, `soil_radius`, `soil_depth`,
`spray_grains` (loose soil thrown out). A shovel needs the same two things on a small scale: take soil out of
the ground, put grains down elsewhere.

- `0x100454fc0(toml, blast*, belt*, rock*)` reads `rock.toml`. Called from `0x1009b62d0` with the site:
  `site + 0x5888` = `[blast]`, `site + 0x5900` = `[belt]`, `site + 0x10d04` = `[rock]`.
  In `[blast]`: `+0x64` soil_radius, `+0x68` soil_depth.
- `0x10085cad0(site, spot*, options*, s0 charge)` makes a crater: logs
  `crater at %.1f %.1f %.1f %s: asked r %.2f d %.2f, used r %.2f d %.2f, ...` and
  `crater spray: %zu grains of soil, ...`. Six callers.
- `0x1009fec44`: each tick the site runs its queued blasts, a vector at `site + 0x7400`, 0x18 bytes each:
  `u32 tick` (run when equal to `site + 0x16274`), `f32 x`, `f32 z`, `f32 y`, `f32 charge` (<= 0: the
  `[blast]` default), `u8 has_y` (else the ground height is used). The spot passed on is `{double x, double y,
  double z, double z}`; the options struct is about 0x58 bytes (+0 `1.0f`, two bools at +0x34).
- `0x1008477fc(site, s0 x, s1 z)` returns the ground height at x, z.

Next: which calls inside the crater function cut the ground and which put the grains down, and where the
player's position and aim are.
