import re, struct, sys
s = open(sys.argv[1]).read()
def rep(m):
    h = m.group(0); v = int(h, 16)
    if len(h) - 2 < 7: return h
    e = (v >> 23) & 0xff
    if 100 < e < 160:
        f = struct.unpack('<f', struct.pack('<I', v))[0]
        return '%s/*%.7gf*/' % (h, f)
    return h
s = re.sub(r'0x[0-9a-f]{7,8}\b', rep, s)
open(sys.argv[2], 'w').write(s)
