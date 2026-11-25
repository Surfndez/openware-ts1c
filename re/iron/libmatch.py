# Match functions from ELF objects (Keil .lib members) against a raw firmware image.
# usage: libmatch.py image.bin base_hex out.txt obj1.o obj2.o ...
import sys, struct, re
img = open(sys.argv[1], 'rb').read(); base = int(sys.argv[2], 16); out = open(sys.argv[3], 'w')
def parse(path):
    d = open(path, 'rb').read()
    if d[:4] != b'\x7fELF': return []
    e_shoff, = struct.unpack_from('<I', d, 0x20)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', d, 0x2e)
    secs = []
    for i in range(e_shnum):
        secs.append(struct.unpack_from('<IIIIIIIIII', d, e_shoff + i * e_shentsize))
    def sname(off, tab):
        s = secs[tab]; o = s[4] + off; e = d.index(b'\0', o); return d[o:e].decode('latin1')
    names = [sname(s[0], e_shstrndx) for s in secs]
    symtab = None
    for i, s in enumerate(secs):
        if s[1] == 2: symtab = i
    syms = []
    s = secs[symtab]; strtab = s[6]
    for j in range(s[5] // 16):
        st_name, st_value, st_size, st_info, st_other, st_shndx = struct.unpack_from('<IIIBBH', d, s[4] + j * 16)
        syms.append((sname(st_name, strtab), st_value, st_size, st_info, st_shndx))
    # relocations per section
    rel = {}
    for i, s in enumerate(secs):
        if s[1] == 9:  # SHT_REL
            tgt = s[7]
            lst = rel.setdefault(tgt, [])
            for j in range(s[5] // 8):
                r_off, r_info = struct.unpack_from('<II', d, s[4] + j * 8)
                lst.append((r_off, r_info & 0xff, r_info >> 8))
    res = []
    for (nm, val, size, info, shndx) in syms:
        if info & 0xf != 2 or shndx == 0 or shndx >= 0xff00: continue  # STT_FUNC
        sec = secs[shndx]
        if sec[1] != 1: continue
        code = bytearray(d[sec[4] + (val & ~1): sec[4] + (val & ~1) + size])
        mask = bytearray(b'\xff' * len(code))
        for (ro, rt, rs) in rel.get(shndx, []):
            ro -= (val & ~1)
            if ro < 0 or ro >= len(code): continue
            n = 4
            for k in range(n):
                if ro + k < len(code): mask[ro + k] = 0
        relnames = []
        for (ro, rt, rs) in rel.get(shndx, []):
            if 0 <= ro - (val & ~1) < len(code): relnames.append((ro - (val & ~1), rt, syms[rs][0]))
        res.append((nm, bytes(code), bytes(mask), relnames, names[shndx]))
    return res
allf = []
for p in sys.argv[4:]:
    for f in parse(p): allf.append((p.split('/')[-1],) + f)
found = 0
for (obj, nm, code, mask, rels, sn) in allf:
    if len(code) < 12: continue
    # build regex with wildcards
    pat = b''.join((re.escape(bytes([c])) if m else b'.') for c, m in zip(code, mask))
    hits = [m.start() for m in re.finditer(pat, img, re.S) if m.start() % 2 == 0]
    if hits:
        found += 1
        out.write('%s %s %s size=%d hits=%s\n' % (obj, nm, sn, len(code), ','.join('%x' % (base + h) for h in hits[:5])))
print('functions', len(allf), 'matched', found)
