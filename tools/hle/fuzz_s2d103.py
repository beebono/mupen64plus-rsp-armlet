#!/usr/bin/env python3
"""fuzz_s2d103.py OUTDIR N SEED SNAP...: N perturbed copies of each S2DEX 1.03 task snapshot (ARMLET_HLE_CAPTURE) for armlet-native-replay --oracle (docs/testing.md "S2DEX 1.03").
The sprites of the rectangle commands (uObjSprite: the 24-byte rows and the second half of the 48-byte ones) get other positions, scales, sizes and flip flags, and the
G_OBJ_RENDERMODE commands of the display list windows other mode bits, so every row of the rectangle constants is used; some LDTX_RECT_R become LDTX_RECT or G_OBJ_RECTANGLE, and the object matrix's translation and base scale change. Snapshots are ROM-derived: OUTDIR belongs in test-output/."""
import os
import random
import struct
import sys

HDR = "<II48sQIIIII4x"
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "native"))
import snaplib  # noqa: E402

out, n, seed = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
rng = random.Random(seed)
os.makedirs(out, exist_ok=True)
EXT = [0, 1, 2, 3, 4, 0x3ff, 0x400, 0x401, 0x200, 0x800, 0x1000, 0x7fff, 0x8000, 0x8001, 0xffff, 0xfffc, 0xfc00, 0x20, 0x10]


def val(old, wild):
    r = rng.random()
    if r < 0.4:
        return (old + rng.randrange(-40, 41)) & 0xffff
    if r < 0.8 or not wild:
        return rng.randrange(0x1400)
    if r < 0.9:
        return rng.choice(EXT)
    return rng.randrange(0x10000)


for path in sys.argv[4:]:
    base = open(path, "rb").read()
    h = struct.unpack(HDR, base[:struct.calcsize(HDR)])
    rows = []
    o = struct.calcsize(HDR) + snaplib.SNAP_SIZE
    for _ in range(h[6]):
        a, ln = struct.unpack("<II", base[o:o + 8])
        rows.append((o + 8, ln))
        o += 8 + ln
    for k in range(n):
        d = bytearray(base)
        dens, wild = [0.1, 0.3, 0.6, 1.0][k % 4], k % 8 >= 4

        def rh(at):
            return d[at ^ 3] << 8 | d[(at + 1) ^ 3]

        def wh(at, v):
            d[at ^ 3] = (v >> 8) & 0xff
            d[(at + 1) ^ 3] = v & 0xff

        for o, ln in rows:
            if o & 3:
                continue
            if ln in (24, 48):
                s = o + ln - 24
                for f in (0, 2, 4, 8, 10, 12):          # objX scaleW imageW objY scaleH imageH
                    if rng.random() < dens:
                        wh(s + f, val(rh(s + f), wild))
                if rng.random() < dens:
                    d[(s + 23) ^ 3] = rng.choice([0, 1, 0x10, 0x11])
                for f in (16, 18, 20, 22) if ln == 24 and k % 2 else ():      # a 24-byte row may be the object matrix: X Y BaseScaleX BaseScaleY
                    if rng.random() < dens * 0.5:
                        wh(s + f, val(rh(s + f), wild))
            elif ln == 320:
                for c in range(0, 320, 8):
                    if d[(o + c) ^ 3] == 0xb1 and rng.random() < dens:
                        d[(o + c + 7) ^ 3] = rng.randrange(256)
                    elif d[(o + c) ^ 3] == 0xc4 and rng.random() < dens * 0.5:      # LDTX_RECT_R as LDTX_RECT, or as G_OBJ_RECTANGLE of its sprite (the second half of the object)
                        if rng.random() < 0.3:
                            d[(o + c) ^ 3] = 0xc3
                        else:
                            for q in range(4):
                                d[(o + c + q) ^ 3] = [3, 0, 0, 0][q]
                            w1 = struct.unpack(">I", bytes(d[(o + c + 4 + q) ^ 3] for q in range(4)))[0] + 24
                            for q in range(4):
                                d[(o + c + 4 + q) ^ 3] = (w1 >> (24 - 8 * q)) & 0xff
        open(os.path.join(out, os.path.basename(path).replace(".snap", ".z%d.snap" % k)), "wb").write(d)
