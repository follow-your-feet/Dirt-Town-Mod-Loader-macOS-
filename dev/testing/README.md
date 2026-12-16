# Local game tests over MCP

This optional code mod lets a stdio MCP client inspect a running solo game and
exercise its real bindings. The game handles one small request at a time on
its own thread. Python runs outside the game. Nothing listens on TCP. The
normal build and app package do not include the driver.

## Start a session

Use Apple silicon, Xcode command line tools, Steam, Python 3.11 or newer and
uv. The launcher checks for game UUID D2C66119-9835-3851-8EDE-4BCA9354C1C6,
the build tested with loader 0.11.0. A branch name alone does not identify
a compatible binary.

1. Close the game. Make a disposable copy of that build in a separate writable
   folder. In that copy, put the single line `5275590` in `steam_appid.txt`.
   Check that the game creates its local profile under the copy's `out/home`
   before using automation. Use a throwaway site and keep multiplayer off.
   Driving, clicking menus, placing machines and saving have real effects.
2. From the repository root, build and launch the copy. Leave out
   `DT_TEST_CONTROLS` for observation only.

   ```sh
   ./build.sh
   DIRT_TOWN="/absolute/path/to/test copy" DT_TEST_CONTROLS=1 dev/testing/run.sh
   ```

3. In a separate terminal or MCP host, use the command printed by the
   launcher. Set the host's working directory to the repository root, command
   to `uv`, args to `run dev/testing/server.py` and environment variable
   `DT_TEST_DIR` to the printed directory. Use a fresh session for each launch.
   Keep this directory private. Any process running as your user with access
   to it can send requests. Only connect trusted clients.

The launcher places the mod in a private loader home under `build/testing`.
For a custom launch, build with `dev/testing/build.sh`, put
`build/testing/testing.dylib` in the test loader's `mods/testing/`, and
pass the same short absolute directory from `mktemp -d /tmp/dt.XXXXXX`
to the game and server. Without a private directory the mod stays dormant.
After quitting both processes, remove that session's socket and empty directory.

## Exercise the game

* Call `state` first. Check `active`, `controls`, `stepping`, `controlled`,
  `held`, `clicking` and the machine list. IDs are temporary. Names are
  best effort. Long or unavailable labels can appear as `?`. Machine data
  is omitted in menus and paused frames. Use `ground(x, z)` for terrain height.
* With a clear path and a driver seated, record its x and z, then call
  `press(action="forward", ticks=60)`. Wait for `held` to clear before reading
  the displacement. The acknowledgement is a schedule. Key delivery and
  physics can differ by frames. Holds last up to 180 ticks or four seconds.
  `also` adds one simultaneous action. `stop` releases input without braking.
* Actions use the game's default Mac keys. Bindings vary with vehicle and
  profile. For example, reset and stow both use R. Focus loss or a stopped
  simulation can end an action early. The game needs focus for input. This
  is not a headless simulator. Events stay in the game's AppKit and ImGui
  queues. The driver does not synthesize desktop keystrokes or move the cursor.
* `screenshot` captures the game window and returns a JPEG scaled and cropped
  to the top-left content coordinates used by `click(x, y)`. Screen Recording
  permission may be needed for the MCP host. Check dimensions again after
  resizing. Clicks hold for 1–90 frames. In menus use clicks or `press("back")`.
* `place(machine, x, z, yaw)` expects a vehicle ID, metres and radians.
  Only use empty vehicles in a solo game. Walkers and the local player's
  active machine are rejected. Restore a saved fixture between terrain tests.
  Moving a machine does not restore the ground.

## Verify

Run the transport and stdio tests without launching the game.

```sh
uv run --python 3.12 --with 'mcp>=1.12,<2' python -m unittest discover -s dev/testing -v
```

For a live smoke test, verify that read-only mode rejects a press. Launch
again with controls enabled, record a short drive, pause and resume, and
confirm that a held input releases when the game loses focus. Check that a
click on a visible menu item matches its screenshot position.
