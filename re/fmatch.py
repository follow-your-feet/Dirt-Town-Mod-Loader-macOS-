"""Matches the functions of two builds of the game, for addresses port.py cannot find (a function that changed).

    python3 fmatch.py OLD_DIS NEW_DIS 0xADDR...   (each dis has its .xref from xref.py index)
    python3 fmatch.py OLD_DIS NEW_DIS imm 0xOFFSET...   what each immediate (a struct field's offset) became


Anchors: functions with the same unique set of strings, or the same unique normalised code. Then the call graph:
a matched pair's callees, aligned by what is matched already, pair up where the rest lines up. An address inside a
function maps through the aligned instructions. Prints the new address, how it was matched and how alike the two
functions are (the share of equal normalised instructions); check anything below about 0.8 by hand.
"""
import bisect
import difflib
import pickle
import re
import sys
from collections import Counter

LINE = re.compile(r"^\s*([0-9a-f]{9}):\s+(\S+)\s*(.*)$")


def norm(op, args):
    s = op + " " + args.split(";")[0].split("<")[0].strip()
    s = re.sub(r"0x1[0-9a-f]{8}", "A", s)
    return re.sub(r"#-?0x[0-9a-f]+|#-?\d+(\.\d+)?", "#I", re.sub(r"\s+", " ", s))


def load(dis):
    index, starts = pickle.load(open(dis + ".xref", "rb"))
    sset = set(starts)
    addrs, ins, calls, raw = [], [], [], []
    for line in open(dis, errors="replace"):
        m = LINE.match(line)
        if not m:
            continue
        a, op, args = int(m.group(1), 16), m.group(2), m.group(3)
        addrs.append(a)
        ins.append(norm(op, args))
        raw.append(op + " " + args.split(";")[0].split("<")[0].strip())
        calls.append(int(args.split()[0], 16) if op == "bl" and args.startswith("0x") else None)
    pos = {a: i for i, a in enumerate(addrs)}
    funcs = {}
    for k, s in enumerate(starts):
        if s not in pos:
            continue
        i = pos[s]
        j = pos.get(starts[k + 1], len(addrs)) if k + 1 < len(starts) else len(addrs)
        j = min(j, i + 20000)
        funcs[s] = (i, j)
    strs = {}
    for s, _, _, fs in index:
        for f in fs:
            strs.setdefault(f, set()).add(s)
    return addrs, ins, calls, funcs, {f: frozenset(v) for f, v in strs.items()}, starts, raw


def body(b, f):
    i, j = b[3][f]
    return b[1][i:j]


def callees(b, f):
    i, j = b[3][f]
    return [c for c in b[2][i:j] if c is not None and c in b[3]]


def anchors(o, n):
    m = {}
    for key in (lambda b, f: b[4].get(f), lambda b, f: hash(tuple(body(b, f))) if b[3][f][1] - b[3][f][0] >= 8 else None):
        co = Counter(key(o, f) for f in o[3])
        cn = Counter(key(n, f) for f in n[3])
        byn = {key(n, f): f for f in n[3]}
        for f in o[3]:
            k = key(o, f)
            if k is not None and co[k] == 1 and cn.get(k) == 1 and f not in m:
                m[f] = byn[k]
    return m


def propagate(o, n, m):
    while True:
        votes = {}
        inv = set(m.values())
        for f, g in list(m.items()):
            co, cn = callees(o, f), callees(n, g)
            a = [m.get(c, ("o", c)) for c in co]
            sm = difflib.SequenceMatcher(None, a, cn, autojunk=False)
            for tag, i1, i2, j1, j2 in sm.get_opcodes():
                if tag == "replace" and i2 - i1 == j2 - j1:
                    for x, y in zip(co[i1:i2], cn[j1:j2]):
                        if x not in m and y not in inv:
                            votes.setdefault(x, Counter())[y] += 1
        added = 0
        taken = Counter()
        best = {x: v.most_common(1)[0][0] for x, v in votes.items() if len(v) == 1}
        for y in best.values():
            taken[y] += 1
        for x, y in best.items():
            if taken[y] == 1:
                m[x] = y
                added += 1
        if not added:
            return m


def alike(o, n, f, g):
    return difflib.SequenceMatcher(None, body(o, f), body(n, g), autojunk=False).ratio()


def map_addr(o, n, m, a):
    f = o[5][bisect.bisect_right(o[5], a) - 1]
    if f not in m:
        return None, f
    g = m[f]
    i, _ = o[3][f]
    k = o[0].index(a, i) - i if a != f else 0
    sm = difflib.SequenceMatcher(None, body(o, f), body(n, g), autojunk=False)
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if i1 <= k < i2 and tag in ("equal", "replace") and i2 - i1 == j2 - j1:
            return n[0][n[3][g][0] + j1 + k - i1], f
    return -g, f   # the function's match, not the instruction's


IMM = re.compile(r"#(-?0x[0-9a-f]+|-?\d+)")


def values(raw):
    """Each instruction's immediates, with the composed ones: add xR, xS, #h, lsl #12 then [xR, #l] or add .., xR, #l
    (a field past 0xfff), mov wR, #l then movk wR, #h, lsl #16."""
    hi, lo, out = {}, {}, []
    for n_, r in enumerate(raw):
        v = [int(x, 0) for x in IMM.findall(r)]
        regs = re.findall(r"\b[xw](\d+)\b", r)
        m = re.match(r"add [xw](\d+), [xw]\d+, #(0x[0-9a-f]+|\d+), lsl #12", r)
        k = re.match(r"movk [xw](\d+), #(0x[0-9a-f]+|\d+), lsl #16", r)
        if m:
            hi[m.group(1)] = (int(m.group(2), 0) << 12, n_)
        elif k and k.group(1) in lo:
            v.append(lo[k.group(1)] + (int(k.group(2), 0) << 16))
        else:
            if r.startswith("mov ") and regs and v:
                lo[regs[0]] = v[0]
            base = re.search(r"\[x(\d+), #|^add [xw]\d+, x(\d+), #", r)
            b = base and (base.group(1) or base.group(2))
            if b in hi and n_ - hi[b][1] < 10 and v:
                v.append(hi[b][0] + v[-1])
        out.append(v)
    return out


def imms(o, n, m, wanted):
    """{old value: Counter(new value)}: the immediates at the same place in aligned instructions."""
    out = {v: Counter() for v in wanted}
    for f, g in m.items():
        i, j = o[3][f]
        ov = values(o[6][i:j])
        if not any(x in out for vs in ov for x in vs):
            continue
        k, l = n[3][g]
        nv = values(n[6][k:l])
        sm = difflib.SequenceMatcher(None, o[1][i:j], n[1][k:l], autojunk=False)
        for tag, i1, i2, j1, j2 in sm.get_opcodes():
            if tag != "equal":
                continue
            for x in range(i2 - i1):
                a, b = ov[i1 + x], nv[j1 + x]
                if len(a) == len(b):
                    for p, q in zip(a, b):
                        if p in out:
                            out[p][q] += 1
    return out


if __name__ == "__main__":
    o, n = load(sys.argv[1]), load(sys.argv[2])
    m = propagate(o, n, anchors(o, n))
    print("%d of %d functions matched" % (len(m), len(o[3])), file=sys.stderr)
    if sys.argv[3] == "imm":
        for v, c in imms(o, n, m, [int(x, 16) for x in sys.argv[4:]]).items():
            print("0x%x ->" % v, " ".join("0x%x:%d" % (k, x) for k, x in c.most_common(4)))
        sys.exit()
    for arg in sys.argv[3:]:
        a = int(arg, 16)
        r, f = map_addr(o, n, m, a)
        if r is None:
            print(arg, "-> none (function %x not matched)" % f)
        elif r < 0:
            print(arg, "-> instruction not aligned; function %x -> %x, alike %.2f" % (f, -r, alike(o, n, f, -r)))
        else:
            print(arg, "-> %x (function %x -> %x, alike %.2f)  %s  =>  %s" % (r, f, m[f], alike(o, n, f, m[f]),
                  o[6][o[0].index(a, o[3][f][0])], n[6][n[0].index(r, n[3][m[f]][0])]))
