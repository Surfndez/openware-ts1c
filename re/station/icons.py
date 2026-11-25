import sys,struct
d=open(sys.argv[1],'rb').read(); base=0x4000
rd=lambda a,n: d[a-base:a-base+n]
u32=lambda a: struct.unpack('<I',rd(a,4))[0]
def render(desc):
    dp=u32(desc); w=rd(desc+4,1)[0]; h=rd(desc+5,1)[0]
    if not (0<w<=128 and 0<h<=64 and 0x4000<=dp<0x269a8): return None,w,h
    bpc=(h+7)//8
    grid=[[' ']*w for _ in range(h)]
    for x in range(w):
        col=rd(dp+x*bpc,bpc)
        y=0
        for b in col:
            for k in range(8):
                if y>=h: break
                if b&(0x80>>k): grid[y][x]='#'
                y+=1
    return grid,w,h
for n in range(int(sys.argv[2]),int(sys.argv[3])):
    e=0x241b8+n*8
    desc=u32(e); x=rd(e+4,1)[0]; y=rd(e+5,1)[0]
    if desc==0: continue
    g,w,h=render(desc)
    print(f'icon {n} (0x{n:x}) desc={desc:#x} pos=({x},{y}) size={w}x{h}')
    if g:
        for row in g: print('   |'+''.join(row)+'|')
