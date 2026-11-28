#!/usr/bin/env python3
"""fuzz_zsortp.py OUTDIR N SEED SNAP...: N perturbed copies of each ZSortp task snapshot (ARMLET_HLE_CAPTURE) for armlet-native-replay --oracle (docs/testing.md "ZSortp").
Only the vertices of the objects change (the rows of 32, 40, 64 and 80 bytes the task's DMA reads read: shaded triangle and quad, textured triangle and quad); the links and the sub-list
addresses stay, so the task still walks its lists. Coordinates go to the extremes and to equal y, colours and s / t to anything, 1/w to zero, negative and the largest values.
Snapshots are ROM-derived: OUTDIR belongs in test-output/."""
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
EXT = [0, 1, 0xffff, 0x7fff, 0x8000, 0x8001, 0x7ffe, 4, 0xfffc, 0x1000, 0xf000]


def coord(old, wild):
    r = rng.random()
    if r < 0.5:
        return (old + rng.randrange(-16, 17)) & 0xffff
    if r < 0.8 or not wild:
        return rng.randrange(0, 1280 * 4) & 0xffff
    if r < 0.9:
        return rng.choice(EXT)
    return rng.randrange(0x10000)


def w32(old, wild):
    r = rng.random()
    if r < 0.4:
        return (old + rng.randrange(-0x4000, 0x4001)) & 0xffffffff
    if r < 0.75 or not wild:
        return rng.randrange(1, 0x7fffffff)
    if r < 0.9:
        return rng.choice([0, 1, 0xffffffff, 0x80000000, 0x7fffffff, 0x8000, 0x10000, 0xffff, 0xffff0000, 0x7fff0000, 0x80000001])
    return rng.randrange(0x100000000)


for path in sys.argv[4:]:
    base = open(path, "rb").read()
    h = struct.unpack(HDR, base[:struct.calcsize(HDR)])
    rows = []
    o = struct.calcsize(HDR) + snaplib.SNAP_SIZE
    for _ in range(h[6]):
        a, ln = struct.unpack("<II", base[o:o + 8])
        if ln in (32, 40, 64, 80):
            rows.append((o + 8, ln))
        o += 8 + ln
    for k in range(n):
        d = bytearray(base)
        dens = [0.02, 0.1, 0.4, 1.0][k % 4]
        wild = k % 8 >= 4

        for ro, ln in rows:
            if rng.random() >= dens:
                continue
            def rd(k):                              # (the row's bytes are host words: byte k of the object is at ro + (k ^ 3))
                return d[ro + (k ^ 3)] << 8 | d[ro + ((k + 1) ^ 3)]

            def wr(k, v):
                d[ro + (k ^ 3)] = (v >> 8) & 0xff
                d[ro + ((k + 1) ^ 3)] = v & 0xff

            shaded = ln in (32, 40)
            first, size, cnt = (8, 8, (ln - 8) // 8) if shaded else (16, 16, (ln - 16) // 16)
            ys = []
            for v in range(cnt):
                b = first + v * size
                if rng.random() < 0.7:
                    wr(b, coord(rd(b), wild))
                if rng.random() < 0.7:
                    wr(b + 2, coord(rd(b + 2), wild))
                if ys and rng.random() < 0.15:
                    wr(b + 2, rng.choice(ys))
                ys.append(rd(b + 2))
                if rng.random() < 0.5:
                    for c in range(4):
                        d[ro + ((b + 4 + c) ^ 3)] = rng.choice([0, 255, rng.randrange(256)])
                if not shaded:
                    if rng.random() < 0.5:
                        wr(b + 8, rng.randrange(0x10000) if wild else rng.randrange(0, 0x2000))
                        wr(b + 10, rng.randrange(0x10000) if wild else rng.randrange(0, 0x2000))
                    if rng.random() < 0.5:
                        w = w32(rd(b + 12) << 16 | rd(b + 14), wild)
                        wr(b + 12, w >> 16)
                        wr(b + 14, w & 0xffff)
        open(os.path.join(out, os.path.basename(path).replace(".snap", ".z%d.snap" % k)), "wb").write(d)
