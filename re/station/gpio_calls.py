import re,sys
D='re/station/out/objdump.txt'
F='re/station/out/functions.tsv'
funcs=sorted((int(l.split('\t')[0],16),l.split('\t')[1]) for l in open(F))
import bisect
def fof(a):
    i=bisect.bisect_right([f[0] for f in funcs],a)-1
    return '%s@%x'%(funcs[i][1],funcs[i][0]) if i>=0 else '?'
lines=[]
for l in open(D):
    m=re.match(r'\s*([0-9a-f]+):\t([0-9a-f ]+)\t(\S+)\s*(.*)',l)
    if m: lines.append((int(m.group(1),16),m.group(3),m.group(4)))
targets={0xa140:'GPIOA_ModeCfg',0xa1dc:'GPIOB_ModeCfg',0xa0f8:'GPIOA_ITModeCfg',0xa190:'GPIOB_ITModeCfg',0xa22c:'GPIOPinRemap'}
modes=['IN_Floating','IN_PU','IN_PD','Out_PP_5mA','Out_PP_20mA']
itm=['LowLevel','HighLevel','FallEdge','RiseEdge']
def emu(idx):
    # forward emulate from function start-ish: take 12 previous instructions
    regs={}
    start=max(0,idx-14)
    for a,op,args in lines[start:idx]:
        args=args.split('@')[0].strip()
        m=re.match(r'(r\d+), #(\d+)$',args)
        if op in('movs','mov.w','mov') and m: regs[m.group(1)]=int(m.group(2)); continue
        m=re.match(r'(r\d+), (r\d+), #(\d+)$',args)
        if op=='lsls' and m and m.group(2) in regs: regs[m.group(1)]=regs[m.group(2)]<<int(m.group(3)); continue
        if op=='adds' and m and m.group(2) in regs: regs[m.group(1)]=regs[m.group(2)]+int(m.group(3)); continue
        m=re.match(r'(r\d+), #(\d+)$',args)
        if op=='adds' and m and m.group(1) in regs: regs[m.group(1)]+=int(m.group(2)); continue
        m=re.match(r'(r\d+), (r\d+)$',args)
        if op in('mov','movs') and m:
            if m.group(2) in regs: regs[m.group(1)]=regs[m.group(2)]
            else: regs.pop(m.group(1),None)
            continue
        m=re.match(r'(r\d+)',args)
        if m and op not in ('str','strb','strh','cmp','push','pop','b','bl','blx','tst','bx') and not op.startswith('b'):
            regs.pop(m.group(1),None)
        if op=='bl': 
            for r in ('r0','r1','r2','r3'): regs.pop(r,None)
    return regs
for i,(a,op,args) in enumerate(lines):
    if op=='bl':
        t=int(args.split()[0],16) if args.startswith('0x') else None
        if t in targets:
            r=emu(i)
            p=r.get('r0'); m=r.get('r1')
            port='PA' if 'A' in targets[t][4:6] else 'PB'
            pins=[f'{port}{b}' for b in range(24) if p is not None and p>>b&1] if t!=0xa22c else []
            if t in (0xa140,0xa1dc): ms=modes[m] if m is not None and m<5 else str(m)
            elif t in (0xa0f8,0xa190): ms=itm[m] if m is not None and m<4 else str(m)
            else: ms=f'en={p} perph={m}'
            print(f'{a:06x} {fof(a):40s} {targets[t]:16s} {",".join(pins) or hex(p) if p is not None else "?"} {ms}')
