#!/usr/bin/env python3
"""vxcheck.py NATIVE.log INTERP.log: the carried lanes the native path has at every triangle (HLE_INDY_VXLOG=1: `VXL` lines) against the interpreter's registers at pc 0x1d8
(ARMLET_HLE_INTERP=1 HLE_RSP_VDUMP=1d8: `VD 1d8` lines) of the same task; only the groups the native path says it knows are compared."""
import sys
LANES = [(7, 0), (7, 2), (7, 4), (7, 6), (7, 7), (8, 0), (8, 2), (8, 4), (8, 6), (8, 7), (13, 2), (13, 6), (14, 2), (14, 6), (15, 2), (15, 6), (26, 0), (26, 1), (26, 2), (27, 0), (27, 1), (27, 2), (0, 6), (0, 7)]
GROUP = [1] * 10 + [2] * 6 + [4] * 6 + [32] * 2
nat = [l.split() for l in open(sys.argv[1]) if l.startswith("VXL ")]
ref = [l for l in open(sys.argv[2]) if l.startswith("VD 1d8")]
print("triangles: native %d, interpreter %d" % (len(nat), len(ref)))
bad = 0
for i, (n, r) in enumerate(zip(nat, ref)):
    parts = [p.split() for p in r.split("|")]
    v = [int(x, 16) for x in parts[0][2:]]
    fl = [int(x, 16) for x in parts[1]][24:]
    dm = [int(x, 16) for x in parts[3]]
    ok = int(n[1], 16)
    diffs = []
    for q, (reg, k) in enumerate(LANES):
        if ok & GROUP[q] and int(n[3 + q], 16) != v[8 * reg + k]:
            diffs.append("v%d[%d] native %s true %04x" % (reg, k, n[3 + q], v[8 * reg + k]))
    if ok & 16 and int(n[2]) != (1 if fl[8 + 1] else 0):
        diffs.append("vco1 native %s true %d" % (n[2], 1 if fl[8 + 1] else 0))
    if ok & 8:
        m4, mc = dm[0xfc4 >> 2] >> 16, dm[0xfcc >> 2] >> 16
        if int(n[-2], 16) != m4 or int(n[-1], 16) != mc:
            diffs.append("mem native %s %s true %04x %04x" % (n[-2], n[-1], m4, mc))
    if diffs:
        bad += 1
        if bad <= 6:
            print("triangle %d (ok %02x): %s" % (i, ok, "; ".join(diffs)))
print("triangles with a wrong known lane: %d" % bad)
