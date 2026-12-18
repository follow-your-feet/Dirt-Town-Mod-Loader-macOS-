"""Prepare Windows loader data packages for the Mac pack builder. Python 3.11+."""
from collections import defaultdict
from hashlib import sha256
from pathlib import Path
import os
import re
import stat
import struct
import sys
import tempfile
import tomllib
import zipfile
import zlib


def log(message):
    print(message, file=sys.stderr)


# The manifest's game field uses the internal build ID. Only list verified
# pairs here. A UUID supported by src/game.c alone doesn't establish that ID.
BUILDS = {
    "d2c66119983538518ede4bca9354c1c6": "25c710534b58",
    "c490278e6b10378e8a72d769fb52aedb": "a6b08be93651",
}


def game_id(exe):
    with exe.open("rb") as stream:
        data = stream.read(1024 * 1024)
    if data[:4] != b"\xcf\xfa\xed\xfe" or len(data) < 32:
        return None
    pos = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        if pos + 8 > len(data):
            break
        cmd, size = struct.unpack_from("<II", data, pos)
        if size < 8 or pos + size > len(data):
            break
        if cmd == 27 and size == 24:
            return BUILDS.get(data[pos+8:pos+24].hex())
        pos += size
    return None


# Read only the original text requested by a site_edit. See src/pack.c for
# DIGP v1. No native plugin or executable from a package is ever loaded here.
def original(pack, path):
    key = bytes.fromhex("13d27a8adf022f76cac10a0a53bec444b6d5165d27bff9685ee55d3fecd6f75a")
    with pack.open("rb") as stream:
        def block(offset, size):
            if size > 16 << 20:
                raise ValueError("text or index too large")
            stream.seek(offset)
            return bytes(b ^ key[(offset+i) % 32] for i, b in enumerate(stream.read(size)))

        if stream.read(4) != b"DIGP":
            raise ValueError("unknown data.pack")
        version, start, length = struct.unpack("<IQQ", block(4, 20))
        if version != 1:
            raise ValueError("unknown pack version")
        index = block(start, length)
        pos = 4
        for _ in range(struct.unpack_from("<I", index)[0]):
            size, = struct.unpack_from("<H", index, pos)
            pos += 2
            name = index[pos:pos+size].decode()
            pos += size
            compressed, offset, raw, stored = struct.unpack_from("<BQQQ", index, pos)
            pos += 25
            if name.lower() != path:
                continue
            if raw > 16 << 20:
                raise ValueError("text too large")
            data = block(offset, stored)
            if compressed:
                data = zlib.decompress(data, -15)
            if len(data) != raw:
                raise ValueError("wrong file length")
            return data
    raise ValueError("file not in data.pack")


def relative(name):
    name = name.replace("\\", "/")
    if (any(part in ("", ".", "..") for part in name.split("/")) or ":" in name
            or any(ord(c) < 32 for c in name) or len(name.encode()) > 768):
        raise ValueError(f"invalid path {name!r}")
    return name.lower()


def read_files(folder):
    # Never use extractall. Treat a ZIP as a table of game paths, just like
    # a loose folder. Bound expansion and reject collisions on macOS.
    files = {}
    size = 0

    def add(name, length, read):
        nonlocal size
        key = relative(name)
        if any(p.startswith(".") or p == "__macosx" for p in key.split("/")):
            return
        if key in files:
            raise ValueError(f"duplicate path {key}")
        size += length
        if size > 256 << 20 or len(files) >= 8192:
            raise ValueError("package exceeds 256 MiB or 8192 files")
        files[key] = read()

    if folder.is_dir():
        for p in folder.rglob("*"):
            if p.is_symlink():
                raise ValueError("symlink in package")
            if p.is_file():
                add(p.relative_to(folder).as_posix(), p.stat().st_size, p.read_bytes)
    else:
        with zipfile.ZipFile(folder) as z:
            for entry in z.infolist():
                if stat.S_ISLNK(entry.external_attr >> 16) or entry.flag_bits & 1:
                    raise ValueError("symlink or encrypted ZIP member")
                if not entry.is_dir():
                    add(entry.filename, entry.file_size, lambda: z.read(entry))
    return files


def packages(source):
    # Loose folders take precedence over archives. A ZIP can contain several
    # packages under mods/, one named folder, or a bare mod.toml.
    seen = set()
    for p in sorted(source.iterdir(), key=lambda p: (not p.is_dir(), p.name.lower(), p.name)):
        if p.name.startswith((".", "_")) or p.is_symlink():
            continue
        if not p.is_dir() and (not p.is_file() or p.suffix.lower() != ".zip"):
            continue
        try:
            files = read_files(p)
            groups = defaultdict(dict)
            if p.is_dir() or "mod.toml" in files or any(k.startswith("override/") for k in files):
                groups[relative(p.name if p.is_dir() else p.stem)] = files
            else:
                for key, data in files.items():
                    folder, _, name = key.removeprefix("mods/").partition("/")
                    if name and not folder.startswith("_"):
                        groups[folder][name] = data
            for name, fileset in groups.items():
                if not name or "/" in name or name.startswith((".", "_")):
                    continue
                if name in seen:
                    log(f"skip {p.name}: duplicate {name}")
                    continue
                seen.add(name)
                yield name, fileset
        except (OSError, ValueError, zipfile.BadZipFile, NotImplementedError, zlib.error) as exc:
            log(f"skip {p.name}: {exc}")


def inspect(files, build):
    manifest = tomllib.loads(files.get("mod.toml", b"").decode("utf-8-sig"))
    has_override = any(k.startswith("override/") for k in files)
    if not has_override and "mod.toml" not in files:
        raise ValueError("no mod.toml or override/")
    if manifest.get("enabled", True) is not True:
        raise ValueError("disabled")
    if "format" in manifest or any(k.startswith("official/") for k in files):
        raise ValueError("use the game's own machine installer")
    if any(manifest.get(k) for k in ("events", "byte_patch", "catalog", "excavator_bucket")):
        raise ValueError("requires unsupported code features")
    minimum = manifest.get("loader", "0")
    if not isinstance(minimum, str) or not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", minimum):
        raise ValueError("invalid loader version")
    if tuple(map(int, minimum.split("."))) > (4, 0, 5):
        raise ValueError(f"requires loader {minimum}")
    for field in ("game", "requires", "needs"):
        values = manifest.get(field, [])
        if field == "game" and isinstance(values, str):
            values = [values]
        if not isinstance(values, list) or not all(isinstance(v, str) and v for v in values):
            raise ValueError(f"invalid {field}")
        manifest[field] = [relative(v) for v in values]
    if manifest["game"] and build not in manifest["game"]:
        raise ValueError(f"game restriction {manifest['game']}")
    for field in ("site_edit", "setting"):
        rows = manifest.get(field, [])
        if not isinstance(rows, list) or not all(isinstance(r, dict) for r in rows):
            raise ValueError(f"invalid {field}")
    if has_override:
        files = {k[9:]: v for k, v in files.items() if k.startswith("override/")}
    else:
        files = {k: v for k, v in files.items() if k not in ("mod.toml", "readme.md", "readme.txt")
                 and not k.startswith(("docs/", "sites/", "loader/", "official/"))}
    data = {k: v for k, v in files.items() if not k.endswith((".dll", ".dylib", ".exe", ".zip", ".command"))}
    for need in manifest["needs"]:
        if need not in data:
            raise ValueError(f"missing {need}")
    if not data and not manifest.get("site_edit"):
        raise ValueError("no supported data")
    return manifest, data


def ordered(source, build):
    pending, ready = {}, set()
    for name, files in packages(source):
        try:
            pending[name] = inspect(files, build)
        except ValueError as exc:
            log(f"skip {name}: {exc}")
    while pending:
        before = len(pending)
        for name in sorted(pending):
            doc, files = pending[name]
            if ready.issuperset(doc["requires"]):
                del pending[name]
                ready.add(name)
                yield name, doc, files
        if len(pending) == before:
            for name, (doc, _) in pending.items():
                log(f"skip {name}: missing or circular dependencies {sorted(set(doc['requires']) - ready)}")
            break


def settings(root, name, rows):
    if not rows:
        return
    folder = root / "mod_configs"
    folder.mkdir(exist_ok=True)
    path = folder / (name + ".ini")
    if folder.is_symlink() or path.is_symlink():
        log(f"skip settings for {name}: symlink")
        return
    existing = path.read_text() if path.exists() else ""
    known = {line.partition("=")[0].strip().lower() for line in existing.splitlines() if "=" in line}
    additions = []
    for row in rows:
        key, value = row.get("name"), row.get("default", "")
        if not isinstance(key, str) or not key.strip() or "=" in key or not isinstance(value, (str, int, float)):
            continue
        if isinstance(value, bool):
            value = str(value).lower()
        if any(c in key + str(value) for c in "\n\r\0") or key.strip().lower() in known:
            continue
        known.add(key.strip().lower())
        for line in str(row.get("help", "")).splitlines():
            additions.append("# " + line)
        additions.append(f"{key.strip()} = {value}")
    if additions:
        with path.open("a") as f:
            if existing and not existing.endswith("\n"):
                f.write("\n")
            f.write("\n".join(additions) + "\n")


def edit(data, row):
    if b"\0" in data or len(data) > 16 << 20:
        raise ValueError("not a small text file")
    text = data.decode()
    if not all(isinstance(row[k], str) for k in ("find", "replace", "append") if k in row):
        raise ValueError("expected text fields")
    if "find" in row:
        key = row["find"]
        pos = text.find(key)
        if not key or pos == -1 or text.find(key, pos + 1) != -1:
            raise ValueError("find must match exactly once")
        text = text.replace(key, row.get("replace", ""), 1)
    elif "replace" in row or "append" not in row:
        raise ValueError("expected find or append")
    if "append" in row:
        text = text.rstrip("\n") + "\n\n" + row["append"].strip("\n") + "\n"
    return text.encode()


def prepare(root, game):
    source = root / "windows_mods"
    build = game_id(game / "Dirt Town")
    log(f"Windows data mods, game {build or 'unknown'}")
    output, owners, edits = {}, {}, []
    for name, doc, files in ordered(source, build):
        log(f"ready {name}")
        for key, data in files.items():
            if key in owners:
                log(f"conflict {key}: {name} wins over {owners[key]}")
            owners[key] = name
            output[key] = data
        try:
            settings(root, name, doc.get("setting", []))
        except (OSError, UnicodeError) as exc:
            log(f"skip settings for {name}: {exc}")
        edits.extend((name, e) for e in doc.get("site_edit", []))
    for name, row in edits:
        path = row.get("file")
        try:
            if not isinstance(path, str):
                raise ValueError("missing text path")
            key = relative(path)
            data = output[key] if key in output else original(game / "data.pack", key)
            output[key] = edit(data, row)
            log(f"edit {name}: {key}")
        except (ValueError, OSError, struct.error, zlib.error) as exc:
            log(f"skip edit {name} {path}: {exc}")
    if not output:
        return None

    # A complete immutable tree keeps concurrent launches and disabled mods
    # independent. Never extract an archive into the native plugin directory.
    digest = sha256()
    for path, data in sorted(output.items()):
        digest.update(path.encode() + b"\0" + sha256(data).digest())
    cache = root / "cache" / "windows"
    cache.mkdir(parents=True, exist_ok=True)
    dest = cache / digest.hexdigest()
    if not dest.is_dir():
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            stage = Path(tmp) / "stage"
            for name, data in output.items():
                target = stage / "data" / "override" / name
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("xb") as f:
                    f.write(data)
            try:
                stage.rename(dest)
            except OSError:
                if not dest.is_dir():
                    raise
    log(f"{len(output)} game file(s) ready")
    return dest


if __name__ == "__main__":
    result = prepare(Path(sys.argv[1]), Path(sys.argv[2]))
    if result:
        print(result)
