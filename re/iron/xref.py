# list functions in decomp that mention a symbol (regex), with matching lines
import re, sys
D = 're/iron/out/decomp3.c'
txt = open(D).read()
parts = re.split(r'(?m)^(?=// ==== )', txt)
for pat in sys.argv[1:]:
    print('###', pat)
    for p in parts:
        m = re.match(r'// ==== (\S+) @ ([0-9a-f]+)', p)
        if not m: continue
        lines = [l.strip() for l in p.splitlines() if re.search(pat, l) and not l.startswith('// ====')]
        if lines: print('  %s %s: %s' % (m.group(2), m.group(1), ' | '.join(lines[:6])))
