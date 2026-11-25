import sys
d = open(sys.argv[1], 'rb').read(); base = 0x4000
src = 0x26360 - base; dst_addr = 0x20000100; size = 0x1BEC
out = bytearray()
s = src
while len(out) < size:
    tok = d[s]; s += 1
    lit = tok & 7
    if lit == 0: lit = d[s]; s += 1
    ln = tok >> 4
    if ln == 0: ln = d[s]; s += 1
    for _ in range(lit - 1): out.append(d[s]); s += 1
    if tok & 8 == 0:
        out += bytes(ln)
    else:
        off = d[s]; s += 1
        p = len(out) - off
        for _ in range(ln + 2): out.append(out[p]); p += 1
print('consumed src', hex(base+src), '->', hex(base+s), 'out', hex(len(out)))
open(sys.argv[2], 'wb').write(bytes(out[:size]))
# full SRAM image 32K
ram = bytearray(0x8000)
ram[0x100:0x100+size] = out[:size]
open(sys.argv[3], 'wb').write(bytes(ram))
