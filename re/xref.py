"""String cross references for the stripped arm64 Dirt Town binary.

    objdump -d --no-show-raw-insn "Dirt Town" > dis.txt
    python3 xref.py "Dirt Town" dis.txt index        # writes dis.txt.xref (string -> functions), once
    python3 xref.py "Dirt Town" dis.txt find TEXT    # functions using strings that contain TEXT
    python3 xref.py "Dirt Town" dis.txt strings ADDR # strings the function at ADDR uses

A function start is a bl target. Strings are found by adrp + add pairs into __cstring.
"""
import bisect
import os
import pickle
import re
import struct
import sys

LINE = re.compile(r"^\s*([0-9a-f]+):\s+(\S+)\s*(.*)$")


def sections(binary):
    """{name: (addr, size, offset)} for __TEXT,__cstring and __TEXT,__const."""
    out = {}
    with open(binary, "rb") as f:
        data = f.read()
    magic, cpu, sub, ftype, ncmds, sizeofcmds, flags, _ = struct.unpack_from("<8I", data, 0)
    q = 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", data, q)
        if cmd == 0x19:  # LC_SEGMENT_64
            seg = data[q + 8:q + 24].rstrip(b"\0").decode()
            nsects = struct.unpack_from("<I", data, q + 64)[0]
            s = q + 72
            for _ in range(nsects):
                name = data[s:s + 16].rstrip(b"\0").decode()
                addr, sz = struct.unpack_from("<QQ", data, s + 32)
                off = struct.unpack_from("<I", data, s + 48)[0]
                out[seg + "," + name] = (addr, sz, off)
                s += 80
        q += size
    return out, data


def cstring_at(data, sec, addr):
    a, sz, off = sec
    if not a <= addr < a + sz:
        return None
    p = off + addr - a
    e = data.index(b"\0", p)
    return data[p:e].decode("utf-8", "replace")


def build(binary, dis):
    secs, data = sections(binary)
    cs = secs["__TEXT,__cstring"]
    page = {}
    funcs = set()
    refs = {}   # string addr -> [insn addr]
    with open(dis) as f:
        for line in f:
            m = LINE.match(line)
            if not m:
                continue
            at, op, args = int(m.group(1), 16), m.group(2), m.group(3)
            if op == "bl":
                t = args.split()[0] if args else ""
                if t.startswith("0x"):
                    funcs.add(int(t, 16))
            elif op == "adrp":
                r, v = [x.strip() for x in args.split(";")[0].split(",")]
                page[r] = int(v.split()[0], 16)
            elif op == "add" and "#" in args:
                parts = [x.strip() for x in args.split(";")[0].split(",")]
                if len(parts) == 3 and parts[1] in page and parts[2].startswith("#"):
                    imm = int(parts[2][1:], 0)
                    t = page[parts[1]] + imm
                    if cs[0] <= t < cs[0] + cs[1]:
                        refs.setdefault(t, []).append(at)
    starts = sorted(funcs)
    index = []
    for t, ats in refs.items():
        s = cstring_at(data, cs, t)
        fs = sorted({starts[bisect.bisect_right(starts, a) - 1] if bisect.bisect_right(starts, a) else 0 for a in ats})
        index.append((s, t, ats, fs))
    with open(dis + ".xref", "wb") as f:
        pickle.dump((index, starts), f)
    print("%d strings referenced, %d functions" % (len(index), len(starts)))


def find(dis, text):
    with open(dis + ".xref", "rb") as f:
        index, _ = pickle.load(f)
    for s, t, ats, fs in sorted(index, key=lambda x: x[1]):
        if text.lower() in s.lower():
            print("%r @%x  insn %s  funcs %s" % (s[:90], t, " ".join("%x" % a for a in ats[:6]),
                                              " ".join("%x" % x for x in fs[:6])))


def strings_of(dis, func):
    with open(dis + ".xref", "rb") as f:
        index, _ = pickle.load(f)
    for s, t, ats, fs in sorted(index, key=lambda x: min(x[2])):
        if func in fs:
            print("%r" % s[:110])


if __name__ == "__main__":
    binary, dis, what = sys.argv[1:4]
    if what == "index":
        build(binary, dis)
    elif what == "strings":
        strings_of(dis, int(sys.argv[4], 16))
    else:
        find(dis, sys.argv[4])
