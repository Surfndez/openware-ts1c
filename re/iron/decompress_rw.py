# Reimplementation of Keil __decompress1 at 0x4886 (see out/pen.dis), builds SRAM init image
import sys, struct
img = open(sys.argv[1], 'rb').read(); BASE = 0x4000
def rd32(a): return struct.unpack_from('<I', img, a - BASE)[0]
def decomp(src, n):
    out = bytearray(); s = src - BASE
    while len(out) < n:
        b = img[s]; s += 1
        lit = b & 7
        if lit == 0: lit = img[s]; s += 1
        cnt = b >> 4
        if cnt == 0: cnt = img[s]; s += 1
        for _ in range(lit - 1): out.append(img[s]); s += 1
        if b & 8:
            off = img[s]; s += 1
            p = len(out) - off
            for _ in range(cnt + 2): out.append(out[p]); p += 1
        else:
            out += b'\0' * cnt
    return bytes(out), s + BASE
ram = bytearray(0x8000)
tab0, tab1 = 0x1C95C, 0x1C97C
for e in range(tab0, tab1, 16):
    src, dst, ln, fn = struct.unpack_from('<IIII', img, e - BASE)
    if fn & ~1 == 0x4886:
        data, end = decomp(src, ln)
        print('decompress src=%x dst=%x len=%x -> %x bytes, src end %x' % (src, dst, ln, len(data), end))
        ram[dst - 0x20000000: dst - 0x20000000 + ln] = data[:ln]
    else:
        print('zeroinit dst=%x len=%x fn=%x' % (dst, ln, fn))
open(sys.argv[2], 'wb').write(ram)
