import sys,re
D='re/station/out/objdump.txt'
lo=int(sys.argv[1],16); hi=int(sys.argv[2],16)
for l in open(D):
    m=re.match(r'\s*([0-9a-f]+):',l)
    if m:
        a=int(m.group(1),16)
        if lo<=a<hi: print(l.rstrip())
