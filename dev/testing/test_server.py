"""Black-box stdio tests against a local stand-in for the game."""
import asyncio
import json
import os
from pathlib import Path
import socket
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

from client import request


class DriverTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir="/tmp")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.enterContext(patch.dict(os.environ, DT_TEST_DIR=tmp.name))

    def test_private_directory(self):
        self.root.chmod(0o755)
        with self.assertRaises(ValueError):
            request("state")

    def test_missing_game_cleans_up_reply(self):
        with self.assertRaises(OSError):
            request("state")
        self.assertEqual(list(self.root.iterdir()), [])

    async def test_protocol(self):
        game = self.enterContext(socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM))
        game.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 65536)
        game.bind(str(self.root / "game"))
        game.setblocking(False)
        loop = asyncio.get_running_loop()
        params = StdioServerParameters(command=sys.executable,
            args=[str(Path(__file__).with_name("server.py"))], env={"DT_TEST_DIR": str(self.root)})

        async with stdio_client(params) as streams, ClientSession(*streams) as session:
            await session.initialize()
            tools = await session.list_tools()
            self.assertEqual({t.name for t in tools.tools},
                             {"state", "press", "stop", "click", "place", "ground", "screenshot"})

            async def exchange(op, fields, response):
                call = asyncio.create_task(session.call_tool(op, fields))
                data, address = await asyncio.wait_for(loop.sock_recvfrom(game, 1024), 3)
                payload = json.loads(data)
                self.assertGreater(payload.pop("deadline"), time.monotonic())
                self.assertEqual(payload, dict(op=op, **fields))
                self.assertRegex(Path(address).name, r"^[a-f0-9]{10}$")
                game.sendto(json.dumps(response).encode(), address)
                result = await call
                self.assertFalse(Path(address).exists())
                return result

            state = {"tick": 123, "machines": [{"id": i, "kind": "dozer"} for i in range(500)]}
            reply = await exchange("state", {}, state)
            self.assertFalse(reply.isError, reply.content[0].text)
            self.assertEqual(reply.structuredContent or json.loads(reply.content[0].text), state)
            self.assertTrue((await session.call_tool("press", {"action": "invalid"})).isError)
            reply = await exchange("press", {"action": "lift", "ticks": 5, "also": "forward"},
                                   {"error": "Game window needs focus."})
            self.assertTrue(reply.isError)
            self.assertIn("focus", reply.content[0].text)
            self.assertFalse((await exchange("stop", {}, {"released": True})).isError)


if __name__ == "__main__":
    unittest.main()
