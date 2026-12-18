"""Run from the repo root with python3 -m unittest discover -s tests."""
from contextlib import redirect_stderr
import io
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from zipfile import ZipFile, ZipInfo

from tools import windows_data as wd


class DataTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "windows_mods"
        self.source.mkdir()
        (self.root / "Dirt Town").write_bytes(
            struct.pack("<8I", 0xfeedfacf, 0, 0, 2, 1, 24, 0, 0)
            + struct.pack("<II", 27, 24) + bytes.fromhex("c490278e6b10378e8a72d769fb52aedb"))

    def mod(self, name, manifest="", **files):
        folder = self.source / name
        folder.mkdir()
        (folder / "mod.toml").write_text(manifest)
        for filename, text in files.items():
            path = folder / filename
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)

    def archive(self, name, files):
        with ZipFile(self.source / name, "w") as z:
            for filename, data in files.items():
                z.writestr(filename, data)

    def prepare(self):
        self.messages = io.StringIO()
        with redirect_stderr(self.messages):
            dest = wd.prepare(self.root, self.root)
        return dest / "data/override" if dest else None

    def test_override_before_edits_and_stable_load_order(self):
        self.mod("z", "enabled=true", **{"override/map.txt": "Base", "wrong": "ignored"})
        self.archive("set.zip", {
            "mods/early/mod.toml": 'requires=["Z"]\n[[site_edit]]\nfile="map.txt"\nfind="New"\nreplace="Final"',
            "mods/last/mod.toml": 'requires=["early"]\n[[site_edit]]\nfile="MAP.txt"\nappend="End"',
            "mods/last/map.txt": "New", "mods/last/README.md": "doc",
            "mods/z/mod.toml": "", "mods/z/unwanted.txt": "zip loses",
            "mods/_off/mod.toml": "", "mods/_off/off.txt": "no"})
        output = self.prepare()
        self.assertEqual((output / "map.txt").read_text(), "Final\n\nEnd\n")
        self.assertEqual([p.name for p in output.iterdir()], ["map.txt"])
        self.assertIn("duplicate z", self.messages.getvalue())
        self.assertIn("last wins over z", self.messages.getvalue())
        self.assertEqual(output, self.prepare())
        (self.source / "z").rename(self.source / "_z")
        (self.source / "set.zip").rename(self.source / "_set.zip")
        self.assertIsNone(self.prepare())

    def test_bare_zip_settings_and_legacy(self):
        self.archive("item.zip", {"mod.toml": 'loader="4.0"\ngame=["a6b08be93651"]\nneeds=["a.ini"]\n'
                      '[[setting]]\nname="pitch"\ndefault=2\nhelp="Test"', "a.ini": "data", "lib.dll": "ignored"})
        path = self.source / "old/override"
        path.mkdir(parents=True)
        (path / "old.txt").write_text("legacy")
        output = self.prepare()
        self.assertEqual(sorted(p.name for p in output.iterdir()), ["a.ini", "old.txt"])
        ini = self.root / "mod_configs/item.ini"
        self.assertIn("pitch = 2", ini.read_text())
        ini.write_text("pitch = 5")
        self.assertEqual(output, self.prepare())
        self.assertEqual(ini.read_text(), "pitch = 5")

    def test_unmapped_build_only_loads_unrestricted_packages(self):
        self.mod("pinned", 'game="a6b08be93651"', pinned="staging3")
        self.mod("portable", "", portable="all builds")
        exe = self.root / "Dirt Town"
        exe.write_bytes(exe.read_bytes()[:-16] + bytes(16))
        output = self.prepare()
        self.assertEqual([p.name for p in output.iterdir()], ["portable"])
        self.assertIn("game restriction", self.messages.getvalue())

    def test_disabled_and_incompatible(self):
        for i, text in enumerate(['requires=["absent"]', 'game="wrong"', 'loader="5.0"',
                                  'needs=["missing"]', 'events=["tick"]', 'enabled=false',
                                  '[[byte_patch]]', 'format=2', 'name=', 'requires=["8"]']):
            self.mod(str(i), text, sample="skip")
        self.mod("a", 'requires=["b"]', a="no")
        self.mod("b", 'requires=["a"]', b="no")
        self.mod("official", "", **{"official/mod.toml": "skip"})
        self.assertIsNone(self.prepare())
        self.assertIn("circular", self.messages.getvalue())

    def test_text_edits(self):
        for key in ("x", "aa", ""):
            with self.assertRaises(ValueError):
                wd.edit(b"aaa", {"find": key})
        self.assertEqual(wd.edit(b"abc", {"find": "b"}), b"ac")
        self.assertEqual(wd.edit(b"a\n", {"append": "\nb\n"}), b"a\n\nb\n")
        with self.assertRaises(ValueError):
            wd.edit(b"\0", {"append": "bad"})

    def test_no_escaping_or_native_plugins(self):
        for i, invalid in enumerate(("../oops", "/absolute", "a\\..\\oops", "C:/bad")):
            self.archive(f"bad{i}.zip", {"mod.toml": "", invalid: "bad", "ok": "skip whole archive"})
        link = ZipInfo("link")
        link.external_attr = 0o120777 << 16
        self.archive("link.zip", {"mod.toml": "", link: "../outside"})
        (self.source / "broken.zip").write_bytes(b"bad")
        self.mod("plugin", "", **{"p.dylib": "never", "p.dll": "never", "loader/a": "no"})
        self.mod("links", "", sample="skip")
        (self.source / "links/s").symlink_to(self.root / "Dirt Town")
        self.assertIsNone(self.prepare())
        self.assertFalse((self.root / "oops").exists())

    @unittest.skipUnless(os.getenv("DIRT_TOWN"), "set DIRT_TOWN and build pack_test to test a real pack")
    def test_real_pack_roundtrip(self):
        game = Path(os.environ["DIRT_TOWN"])
        self.mod("tune", '[[site_edit]]\nfile="machines/dozer.toml"\nappend="# local test"')
        with redirect_stderr(io.StringIO()):
            prepared = wd.prepare(self.root, game)
        self.assertTrue(prepared)
        native = self.root / "mods"
        native.mkdir()
        cache = self.root / "cache"
        def build():
            return subprocess.check_output(
                ["build/pack_test", game / "data.pack", native, cache],
                env=dict(os.environ, DT_WINDOWS_DATA=str(prepared)), text=True)
        build()
        self.assertTrue(wd.original(cache / "data.pack", "machines/dozer.toml").endswith(b"# local test\n"))
        self.assertIn("unchanged", build())
        # A ZIP with long game paths used to overflow the 64 KiB cache stamp.
        many = native / "test/override/long"
        many.mkdir(parents=True)
        for i in range(750):
            (many / (str(i) + "x" * 55)).write_text("one")
        build()
        self.assertIn("unchanged", build())
        (many / ("749" + "x" * 55)).write_text("two")
        self.assertNotIn("unchanged", build())
        own = native / "test/override/machines"
        own.mkdir(parents=True)
        (own / "dozer.toml").write_text("native wins")
        build()
        self.assertEqual(wd.original(cache / "data.pack", "machines/dozer.toml"), b"native wins")
