# Finds old addresses in a new build of the game: matches the instruction run at each old address, normalised
# (branch targets, adrp pages and all immediates wildcarded, so moved struct fields still match), growing the run
# until it is unique in the new disassembly. Usage: port.py DIR 0xADDR...   (DIR has dis.txt and dis_new.txt, objdump -d
# --no-show-raw-insn of the old and the new executable). Check each result: a field offset can have moved.
import re, sys
FUZZY = 1
R = sys.argv[1].rstrip('/') + '/'   # folder with dis.txt (old build) and dis_new.txt (new build)
def load(p):
    addrs, norm = [], []
    pending = {}
    for line in open(p, errors='replace'):
        m = re.match(r'^\s*([0-9a-f]{9}):\s+(.*)$', line)
        if not m: continue
        a, ins = int(m.group(1), 16), m.group(2).split(';')[0].split('<')[0].strip()
        ins = re.sub(r'\s+', ' ', ins)
        op = ins.split(' ', 1)[0]
        regs = re.findall(r'\b[xw]\d+\b', ins)
        if op == 'adrp':
            pending[regs[0][1:]] = 2
            ins = 'adrp ' + regs[0]
        else:
            if regs and any(pending.get(r[1:], 0) for r in regs[1:2] + regs[:1]):
                ins = re.sub(r'#0x[0-9a-f]+|#\d+', '#I', ins)
            pending = {k: v - 1 for k, v in pending.items() if v > 1}
        ins = re.sub(r'0x1[0-9a-f]{8}', 'A', ins)
        if FUZZY: ins = re.sub(r'#-?0x[0-9a-f]+|#-?\d+', '#I', ins)
        addrs.append(a); norm.append(ins)
    return addrs, norm
oa, on = load(R + 'dis.txt')
na, nn = load(R + 'dis_new.txt')
oi = {a: i for i, a in enumerate(oa)}
first = {}
for i, s in enumerate(nn): first.setdefault(s, []).append(i)
for arg in sys.argv[2:]:
    a = int(arg, 16)
    i = oi.get(a)
    if i is None: print(arg, 'not an instruction'); continue
    cands = first.get(on[i], [])
    n = 1
    while len(cands) > 1 and n < 400:
        cands = [c for c in cands if c + n < len(nn) and nn[c + n] == on[i + n]]
        n += 1
    print(arg, '->', ' '.join(hex(na[c]) for c in cands[:4]) if cands else 'none', f'({len(cands)} after {n})')
