# /// script
# requires-python = ">=3.11"
# dependencies = ["mcp>=1.12,<2"]
# ///
"""A stdio MCP server for a local Dirt Town test session."""
from pathlib import Path
import subprocess
import tempfile
from typing import Literal

from mcp.server.fastmcp import FastMCP, Image

from client import request

mcp = FastMCP("Dirt Town test driver")


@mcp.tool()
def state() -> dict:
    """Read tick, focus, UI windows and current machines. IDs expire on site change.
    Coordinates are metres, Y is up, yaw is radians. Paused frames omit machine data.
    """
    return request("state")


@mcp.tool()
def ground(x: float, z: float) -> dict:
    """Sample terrain height in metres at a world position on the running site."""
    return request("ground", x=x, z=z)


@mcp.tool()
def place(machine: int, x: float, z: float, yaw: float) -> dict:
    """Move an empty vehicle from state() onto the ground. Yaw is in radians.
    Use only on a disposable solo site with clear space. Changes persist in saves.
    """
    return request("place", machine=machine, x=x, z=z, yaw=yaw)


Action = Literal[
    "forward", "reverse", "left", "right", "lift", "lower", "tilt_left", "tilt_right",
    "reach", "retract", "pitch_forward", "pitch_back", "reset", "float", "interact",
    "back", "camera", "behind", "dump", "range_1", "range_2", "range_3", "range_4", "range_5",
    "horn", "stow", "align", "follow", "swing_left", "swing_right", "hold_grade",
]


@mcp.tool()
def press(action: Action, ticks: int = 3, also: Action | None = None) -> dict:
    """Request a bounded in-game key hold (1-180 ticks) for the local player.
    Uses default bindings. Check state() afterwards for actual motion and key release.
    """
    return request("press", action=action, ticks=ticks, **({"also": also} if also else {}))


@mcp.tool()
def stop() -> dict:
    """Release the driver's held action. Does not brake the vehicle."""
    return request("stop")


@mcp.tool()
def click(x: float, y: float, hold_frames: int = 2) -> dict:
    """Click an in-game UI control at content coordinates from state(), top left origin.
    For local test menus only. Coordinates match screenshot() pixels.
    """
    return request("click", x=x, y=y, hold_frames=hold_frames)


@mcp.tool()
def screenshot() -> Image:
    """Capture the game content in click coordinates. Requires Screen Recording."""
    info = state()
    window = info["window"]
    width, height = int(info["width"]), int(info["height"])
    if type(window) is not int or window <= 0 or min(width, height) <= 0:
        raise RuntimeError("No game window available")
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "game.png"
        result = Path(tmp) / "content.jpg"

        def run(*args):
            return subprocess.run(args, check=True, timeout=8, capture_output=True, text=True).stdout

        run("/usr/sbin/screencapture", "-x", "-o", "-l", str(window), str(path))
        # Scale Retina pixels to ImGui units first. The title bar, if present,
        # is above the content. The window shadow is already excluded by -o.
        run("/usr/bin/sips", "--resampleWidth", str(width), str(path))
        full = int(run("/usr/bin/sips", "-g", "pixelHeight", str(path)).rsplit(":", 1)[1])
        if not 0 <= full - height <= 100:
            raise RuntimeError("Window dimensions changed. Try again.")
        run("/usr/bin/sips", "-c", str(height), str(width), "--cropOffset", str(full-height),
            "0", "-s", "format", "jpeg", str(path), "--out", str(result))
        return Image(data=result.read_bytes(), format="jpeg")


if __name__ == "__main__":
    mcp.run(transport="stdio")
