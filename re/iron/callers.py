import sys, collections
cg = collections.defaultdict(set); ce = collections.defaultdict(set)
for l in open('re/iron/out/callgraph.txt'):
    p = l.split()
    cg[p[3]].add(p[1]); ce[p[1]].add(p[3])
    cg[p[2]].add(p[1]); ce[p[0]].add(p[3])
for a in sys.argv[1:]:
    k = a if not all(c in '0123456789abcdef' for c in a) else a.zfill(8)
    print(a, '<-', sorted(cg.get(k, [])))
