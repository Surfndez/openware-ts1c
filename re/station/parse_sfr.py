import re, sys
src = open(sys.argv[1], encoding='utf-8', errors='replace').read().splitlines()
out = {}
pat = re.compile(r'#define\s+(R(8|16|32)_[A-Za-z0-9_]+)\s+\(\*\(\(PUINT(8|16|32)V\)\(?\s*(0x[0-9A-Fa-f]+)\s*\)?\)\)\s*(//.*|/\*.*)?')
for l in src:
    m = pat.match(l)
    if m:
        name, w, _, addr, cmt = m.groups()
        a = int(addr, 16)
        cmt = (cmt or '').strip('/* ').strip()
        out.setdefault(a, []).append((name, int(w)//8, cmt))
with open(sys.argv[2], 'w') as f:
    for a in sorted(out):
        for name, sz, cmt in out[a]:
            f.write(f"{a:08X},{name},{sz},{cmt.replace(',', ';')}\n")
print(len(out), 'addresses', sum(len(v) for v in out.values()), 'names')
