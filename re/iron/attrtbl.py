import struct, sys
ram = open(sys.argv[1], 'rb').read(); img = open(sys.argv[2], 'rb').read()
def rd(addr, n):
    if 0x20000000 <= addr < 0x20008000: return ram[addr - 0x20000000: addr - 0x20000000 + n]
    if 0x4000 <= addr < 0x4000 + len(img): return img[addr - 0x4000: addr - 0x4000 + n]
    return None
base = int(sys.argv[3], 16); n = int(sys.argv[4])
for i in range(n):
    e = base + 16 * i
    ln, uptr, perm, hnd, vptr = struct.unpack('<B3xIBxHI', rd(e, 16))
    u = rd(uptr, ln)
    us = u[::-1].hex() if u else '?'
    v = rd(vptr, 8)
    print('%2d @%08x uuid(len%d @%08x)=%s perm=0x%02x handle=%d value@%08x %s' % (i, e, ln, uptr, us, perm, hnd, vptr, v.hex() if v else ''))
