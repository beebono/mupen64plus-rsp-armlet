#!/usr/bin/env python3
"""fuzz_sprite2d.py OUTDIR N SEED SNAP...: N perturbed copies of each Sprite2D task snapshot (ARMLET_HLE_CAPTURE) for armlet-native-replay --oracle (docs/testing.md "Sprite2D").
The display list is walked in the snapshot's RDRAM rows; the uSprite operands of G_SPRITE2D_BASE (format, size, width, height, stride, offsets), the words of G_SPRITE2D_SCALEFLIP (scales, flips)
and of G_SPRITE2D_DRAW (the position) are replaced by random values around and outside what the games use (scales 0 and negative, 32-bit images, sprites wider than TMEM, positions
off every edge). The native front-end and the JIT then run from the same perturbed state. Snapshots are ROM-derived: OUTDIR belongs in test-output/."""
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


def scale(wild):
    r = rng.random()
    if not wild:
        return 0x400 if r < 0.4 else rng.randrange(0x40, 0x1001)
    if r < 0.35:
        return 0x400
    if r < 0.85:
        return rng.randrange(0x40, 0x1001)
    if r < 0.93:
        return rng.choice([1, 0x7fff, 0x2000, 0x3ff, 0x401])
    return rng.choice([0, 0xffff, 0x8000, rng.randrange(0x8000, 0x10000)])


def s16(v):
    return v & 0xffff


for path in sys.argv[4:]:
    d = bytearray(open(path, "rb").read())
    h = struct.unpack(HDR, d[:struct.calcsize(HDR)])
    s = snaplib.read(path)
    # the byte of RDRAM address a in the file (rows are host words: big-endian byte a at (a - start) ^ 3)
    where = {}
    o = struct.calcsize(HDR) + snaplib.SNAP_SIZE
    for _ in range(h[6]):
        a, ln = struct.unpack("<II", d[o:o + 8])
        for i in range(ln):
            where[(a + (i ^ 3)) & 0xffffff] = o + 8 + i
        o += 8 + ln
    b = s["before"]
    seg = [b.dm32(0x160 + 4 * i) for i in range(16)]

    def r32(a):
        try:
            return int.from_bytes(bytes(d[where[(a + i) & 0xffffff]] for i in range(4)), "big")
        except KeyError:
            return None

    def w8(a, v):
        if (a & 0xffffff) in where:
            d[where[a & 0xffffff]] = v & 0xff

    def w16(a, v):
        w8(a, v >> 8)
        w8(a + 1, v)

    def w32(a, v):
        w16(a, v >> 16)
        w16(a + 2, v)
    k0, stack, cmds = b.dm32(0xff0) & 0xffffff, [], []
    for _ in range(20000):
        w0, w1 = r32(k0), r32(k0 + 4)
        if w0 is None or w1 is None:
            break
        op = w0 >> 24
        cmds.append((k0, op, w0, w1))
        k0 += 8
        res = (seg[(w1 >> 24) & 15] + (w1 & 0xffffff)) & 0xffffff
        if op == 0x06:
            if not (w0 >> 16) & 0xff:
                stack.append(k0)
            k0 = res
        elif op == 0xb8:
            if not stack:
                break
            k0 = stack.pop()
        elif op == 0xbc and (w0 & 0xff) == 6 and ((w0 >> 8) & 0xffff) < 64:
            seg[((w0 >> 8) & 0xffff) // 4] = w1
    sprites = sorted({(seg[(w1 >> 24) & 15] + (w1 & 0xffffff)) & 0xffffff for a, op, w0, w1 in cmds if op == 0x09})
    if not sprites:
        continue
    orig = bytes(d)
    for k in range(n):
        d[:] = orig
        dens = rng.choice([0.25, 0.6, 1.0])
        wild = rng.random() < 0.25                  # (values the front-end declines: one variant in four)
        for sp in sprites:
            if rng.random() > dens:
                continue
            fmt = rng.choice([0, 0, 2, 2, 2, 3, 4, 4, 1])
            siz = rng.choice([0, 0, 1, 1, 2, 2]) if not wild else rng.choice([0, 1, 2, 3, rng.randrange(-2, 6)])
            width = rng.choice([rng.randrange(1, 17), rng.randrange(1, 65), rng.randrange(1, 330)])
            height = rng.choice([rng.randrange(1, 17), rng.randrange(1, 65), rng.randrange(1, 250)])
            stride = width + rng.choice([0, 0, 1, rng.randrange(0, 64)])
            w8(sp + 14, fmt)
            w8(sp + 15, siz)
            w16(sp + 8, stride)
            w16(sp + 10, width if not wild or rng.random() < 0.9 else s16(rng.randrange(-8, 1)))
            w16(sp + 12, height if not wild or rng.random() < 0.9 else s16(rng.randrange(-8, 1)))
            w16(sp + 16, rng.choice([0, 0, rng.randrange(0, 64), rng.randrange(0, 512)]))
            w16(sp + 18, rng.choice([0, 0, rng.randrange(0, 64), rng.randrange(0, 256)]))
        for a, op, w0, w1 in cmds:
            if op == 0xbe and rng.random() < dens:
                fl = lambda: rng.choice([0, 0, 1, 1, 0xff, rng.randrange(256)])  # noqa: E731
                w32(a, (w0 & 0xffff0000) | fl() << 8 | fl())
                w32(a + 4, scale(wild) << 16 | scale(wild))
            elif op == 0xbd and rng.random() < dens:
                def pos(lim):
                    r = rng.random()
                    if r < 0.6:
                        v = rng.randrange(0, lim * 4)
                    elif r < 0.8:
                        v = rng.randrange(-200 * 4, 0)
                    elif r < 0.95:
                        v = rng.randrange(lim * 4, 1100 * 4)
                    else:
                        v = rng.randrange(-0x8000, 0x8000)
                    return s16(v)
                w32(a + 4, pos(320) << 16 | pos(240))
        open(os.path.join(out, "%s.f%d.snap" % (os.path.basename(path)[:-5], k)), "wb").write(d)
