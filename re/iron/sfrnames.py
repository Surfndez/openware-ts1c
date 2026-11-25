import sys, json, collections, re
R = json.load(open(sys.argv[1]))
dis = {}
for l in open(sys.argv[4]):
    m = re.match(r'\s+([0-9a-f]+):\s+[0-9a-f ]+\t(\S+)\s*(.*)', l)
    if m: dis[int(m.group(1), 16)] = (m.group(2), m.group(3))
by = collections.defaultdict(dict)
for r in R:
    if 'SLV_' in r['name']: continue
    by[r['addr']][r['width'] // 8] = r['name']
ppb = {0xE000E010:'SYST_CSR',0xE000E014:'SYST_RVR',0xE000E018:'SYST_CVR',0xE000E100:'NVIC_ISER',0xE000E180:'NVIC_ICER',0xE000E200:'NVIC_ISPR',0xE000E280:'NVIC_ICPR',0xE000ED0C:'SCB_AIRCR',0xE000ED10:'SCB_SCR',0xE000ED04:'SCB_ICSR',0xE000ED1C:'SCB_SHPR2',0xE000ED20:'SCB_SHPR3'}
def name(a, sz):
    d = by.get(a)
    if d and sz in d: return d[sz]
    if d: return '/'.join(d.values()) + '(sz%d)' % sz
    for base in range(a, a - 4, -1):
        if base in by: return list(by[base].values())[0] + '+%d' % (a - base)
    if a in ppb: return ppb[a]
    if 0xE000E400 <= a < 0xE000E420: return 'NVIC_IPR%d' % ((a - 0xE000E400) // 4)
    return '?%08x' % a
rows = []
for l in open(sys.argv[2]):
    p = l.rstrip('\n').split('\t')
    a = int(p[0], 16); ia = int(p[5], 16)
    mn, ops = dis.get(ia, ('?', ''))
    sz = {'ldrb':1,'strb':1,'ldrh':2,'strh':2,'ldr':4,'str':4,'ldrsb':1,'ldrsh':2}.get(mn, 0)
    rw = 'R' if mn.startswith('ld') else ('W' if mn.startswith('st') else p[2])
    v = p[3]
    m = re.match(r'CALLOTHER 0x10000002 (0x[0-9a-f]+)', v)
    if m: v = m.group(1)
    elif v.startswith('CALLOTHER'): v = ''
    rows.append((a, sz, name(a, sz or 1), rw, v, p[4], ia, mn + ' ' + ops))
rows.sort(key=lambda x: (x[0], x[6]))
with open(sys.argv[3], 'w') as f:
    for r in rows: f.write('%08x %d %-22s %s %-10s %-28s %05x  %s\n' % r)
