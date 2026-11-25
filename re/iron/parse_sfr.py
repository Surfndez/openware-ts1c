import re, sys, json
src = open(sys.argv[1], 'rb').read().decode('gb18030', errors='replace')
bases = {}
for m in re.finditer(r'#define\s+(\w+_BASE_ADDR)\s+\(?(0x[0-9A-Fa-f]+)\)?', src):
    bases[m.group(1)] = int(m.group(2), 16)
regs = []
pat = re.compile(r'#define\s+(R(8|16|32)_\w+)\s+\(\*\(\(PUINT(8|16|32)V\)\(?\s*([\w]+)\s*(?:\+\s*(0x[0-9A-Fa-f]+|\d+))?\s*\)?\)\)(.*)')
for line in src.splitlines():
    m = pat.match(line.strip())
    if not m: continue
    name, w, w2, base, off, rest = m.groups()
    if base.startswith('0x'): a = int(base, 16)
    elif base in bases: a = bases[base]
    else: continue
    if off: a += int(off, 0)
    cmt = rest.strip().lstrip('/').strip(' */')
    regs.append({'name': name, 'addr': a, 'width': int(w2), 'comment': cmt})
json.dump(regs, open(sys.argv[2], 'w'), indent=0, ensure_ascii=False)
print(len(regs), 'regs;', 'bases', {k: hex(v) for k, v in bases.items()})
