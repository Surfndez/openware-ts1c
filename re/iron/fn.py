# print decompiled function(s) by hex address from out/decomp.c
import sys, re
D = 're/iron/out/decomp.c'
if len(sys.argv) > 2 and sys.argv[1] == '-f': D = sys.argv[2]; sys.argv = sys.argv[2:]
txt = open(D).read()
parts = re.split(r'(?m)^(?=// ==== )', txt)
idx = {}
for p in parts:
    m = re.match(r'// ==== (\S+) @ ([0-9a-f]+)', p)
    if m: idx[int(m.group(2), 16)] = p; idx[m.group(1)] = p
for a in sys.argv[1:]:
    k = a if not re.fullmatch(r'(0x)?[0-9a-fA-F]+', a) else int(a, 16)
    print(idx.get(k, '// not found %s\n' % a))
