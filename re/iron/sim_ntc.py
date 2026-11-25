# Port of table_Lookup @0x5c50 (from out/decomp3.c) applied to the CJ table in SRAM init @0x200001b2 (163 x u16)
import struct, sys
r = open(sys.argv[1], 'rb').read()
T = list(struct.unpack_from('<163H', r, 0x1b2))
def lookup(t, n, v):
    it = 100; lo = 0; hi = n
    if not (v <= t[0] and t[n - 1] <= v): return 0.0
    mid = n // 2
    while it != 0 and mid <= n:
        if t[mid] < v:
            if v < t[mid - 1]:
                return (mid * 0.5 - 1.0) - (v - t[mid]) * 0.5 / (t[mid - 1] - t[mid])
            if t[mid - 1] == v: return (mid - 1) * 0.5 - 1.0
            hi = mid; mid = (mid + lo) >> 1; it -= 1
        else:
            if t[mid] == v: return mid * 0.5 - 1.0
            if t[mid + 1] < v:
                return ((mid + 1) * 0.5 - 1.0) - (v - t[mid + 1]) * 0.5 / (t[mid] - t[mid + 1])
            if t[mid + 1] == v: return (mid + 1) * 0.5 - 1.0
            lo = mid; mid = (mid + hi) // 2; it -= 1
    return 0.0
fixed = list(T); fixed[46] = 2982; fixed[64] = 2615
worst = []
for v in range(T[162], T[0] + 1):
    a = lookup(T, 163, v); b = lookup(fixed, 163, v)
    if abs(a - b) > 0.25: worst.append((v, round(a, 2), round(b, 2)))
print('codes with |err|>0.25C:', len(worst), 'of', T[0] - T[162] + 1)
import itertools
# group contiguous ranges
grp = []
for v, a, b in worst:
    if grp and v == grp[-1][1] + 1: grp[-1][1] = v; grp[-1][2].append((a, b))
    else: grp.append([v, v, [(a, b)]])
for g in grp:
    errs = [x[0] - x[1] for x in g[2]]
    print('ADC %d..%d  buggy %.1f..%.1f C  fixed %.1f..%.1f C  max err %.1f C' % (g[0], g[1], min(x[0] for x in g[2]), max(x[0] for x in g[2]), min(x[1] for x in g[2]), max(x[1] for x in g[2]), max(errs, key=abs)))
