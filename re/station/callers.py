import sys
F='re/station/out/functions.tsv'
rows=[l.rstrip('\n').split('\t') for l in open(F)]
for a in sys.argv[1:]:
    a=a.lower().zfill(8)
    cs=[r[0]+'('+r[1]+')' for r in rows if a in r[4].split()]
    print(a, '<-', ' '.join(cs))
