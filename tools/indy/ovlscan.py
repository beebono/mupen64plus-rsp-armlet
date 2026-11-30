#!/usr/bin/env python3
"""ovlscan.py OVL.txt [REG...]: static scan of one overlay image of Indiana Jones' microcode (HLE_INDY_OVL=1 HLE_INDY_OVLDUMP=<dir>: `pc word` lines): the instructions that
write the given vector registers (default v26 v27), and the jumps and calls that leave the image (their targets' code would have to be looked at too)."""
import sys
regs = set(int(x) for x in sys.argv[2:]) or {26, 27}
writes, outs = [], set()
lo = hi = None
rows = [(int(a, 16), int(b, 16)) for a, b in (l.split() for l in open(sys.argv[1]))]
lo, hi = rows[0][0], rows[-1][0]
for pc, w in rows:
    op = w >> 26
    if op == 0x12:
        if (w >> 25) & 1:
            if (w >> 6) & 31 in regs and (w & 63) not in (0x37, 0x3f):
                writes.append((pc, w))
        elif (w >> 21) & 31 in (4,) and (w >> 11) & 31 in regs:
            writes.append((pc, w))
    elif op == 0x32 and (w >> 16) & 31 in regs:
        writes.append((pc, w))
    elif op in (2, 3):
        tg = (w & 0x3ffffff) << 2 & 0xfff
        if not lo <= tg <= hi:
            outs.add((tg, "jal" if op == 3 else "j"))
print("image %03x .. %03x; writes of %s: %s" % (lo, hi, sorted(regs), ", ".join("%03x:%08x" % x for x in writes) or "none"))
print("leaves the image by:", ", ".join("%s %03x" % (k, tg) for tg, k in sorted(outs)) or "nothing")
