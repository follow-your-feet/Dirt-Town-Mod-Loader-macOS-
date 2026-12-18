# Machine delivery

Press **F10** while on foot in a single-player site on staging3 (Mac build C490278E). Search for a
vehicle or attachment by its station name or ID, including loaded local and Workshop items.

- **Beside me** brings your existing machine or orders one and looks for clear ground nearby. If the
  search fails, the machine stays at its current position or the original delivery point.
- **At station** asks the game to deliver or recover it at the forward station.
- **Send back** returns your machine through the station. Unload it first. The game saves changes normally.
- **Free delivery** defaults to on for F10 orders. The game still logs the charge. The mod reverses a
  matching debit and expense within that same order. Turn it off to pay the usual delivery charge.
  Moving an existing machine beside you uses the loader's placement API.

The game decides which orders it can fulfill. Standalone trailers and special items are excluded.
F10 closes the panel. Switch off spawner under MAC MODS to disable it entirely.

Other code mods can export `ML_MOD_STATION_LIMITS(void)` and return a combination of flags.
`ML_STATION_NO_BESIDE` prevents moving machines remotely, `ML_STATION_NO_REFUND` keeps delivery
fees, and `ML_STATION_BOARD_DELIVERY` requires orders through the game's board. Send back still
works. The loader combines the flags from all enabled mods when you place an order.

Build with `./build.sh`. Test without the game using
`clang++ -std=c++17 -Iinclude tests/spawner_test.cpp -o build/spawner_test && build/spawner_test`.
