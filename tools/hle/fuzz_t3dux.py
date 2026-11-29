#!/usr/bin/env python3
"""fuzz_t3dux.py OUTDIR N SEED SNAP...: N perturbed copies of each T3DUX / T3D task snapshot (ARMLET_HLE_CAPTURE) for armlet-native-replay --oracle (docs/testing.md "T3DUX").
The task's object list is walked through the RDRAM rows its DMA reads read, and what the objects point to is changed: vertices (model coordinates; screen coordinates and depths
to the extremes for objects switched to "already transformed"), triangle bytes (vertex, colour and texture coordinate indices, the tile byte), the states' mode bits (cull, colour
per vertex, texture, depth, skip-transform, write-back), matrices, the viewport and the perspective scale, the UX tables. Counts and addresses stay, so the task still walks its list.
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
EXT = [0, 1, 2, 3, 4, 0xffff, 0xfffc, 0x7fff, 0x8000, 0x8001, 0x7ffc, 0x0ffa, 0x0ffc, 0x1000, 0xf000, 0x4000, 0xc000]
DR = 0x967bd40d505cb9cc


class Img:
    def __init__(self, base):
        self.d = bytearray(base)
        h = struct.unpack(HDR, base[:struct.calcsize(HDR)])
        self.ucode = h[3]
        self.rows = []
        o = struct.calcsize(HDR) + snaplib.SNAP_SIZE
        for _ in range(h[6]):
            a, ln = struct.unpack("<II", base[o:o + 8])
            self.rows.append((a, o + 8, ln))
            o += 8 + ln

    def find(self, phys, need=1):
        """file offset base and row-relative offset of RDRAM byte `phys`, or None"""
        phys &= 0xffffff
        for a, o, ln in self.rows:
            if a <= phys and phys + need <= a + ln and not (a & 3):
                return o, phys - a
        return None

    def rb(self, at, k):
        return self.d[at[0] + ((at[1] + k) ^ 3)]

    def wb(self, at, k, v):
        self.d[at[0] + ((at[1] + k) ^ 3)] = v & 0xff

    def rh(self, at, k):
        return self.rb(at, k) << 8 | self.rb(at, k + 1)

    def wh(self, at, k, v):
        self.wb(at, k, v >> 8)
        self.wb(at, k + 1, v)

    def rw(self, at, k):
        return self.rh(at, k) << 16 | self.rh(at, k + 2)


def coord(old, wild):
    r = rng.random()
    if r < 0.4:
        return (old + rng.randrange(-16, 17)) & 0xffff
    if r < 0.75 or not wild:
        return rng.randrange(-600, 1900) & 0xffff
    if r < 0.9:
        return rng.choice(EXT)
    return rng.randrange(0x10000)


def fuzz(im, dens, wild):
    dr = im.ucode == DR
    osz, vsz, tsz = (16, 16, 4) if dr else (24, 8, 8)
    seg = [0] * 16

    def res(p):
        return (p & 0xffffff) + seg[(p >> 24) & 15]

    for a, o, ln in im.rows:
        if ln != (240 if dr else 360):
            continue
        for i in range(15):
            cmd = (o, i * osz)
            w = [im.rw(cmd, 4 * k) for k in range(osz // 4)]
            if w[0]:
                g = im.find(res(w[0]), 100)
                if g:
                    seg = [im.rw(g, 16 + 4 * k) for k in range(16)]
                    if rng.random() < dens * 0.3:
                        im.wh(g, 0, rng.choice([im.rh(g, 0), rng.randrange(0x10000), 0xffff, 1, 0]))
                    if rng.random() < dens * 0.3:
                        for k in range(3):
                            if rng.random() < 0.5:
                                im.wh(g, 0x50 + 2 * k, rng.choice([rng.randrange(0x400), rng.randrange(0x10000)]))
                            if rng.random() < 0.5:
                                im.wh(g, 0x58 + 2 * k, rng.choice([rng.randrange(0x400), rng.randrange(0x10000)]))
            if not w[1]:
                return
            st = im.find(res(w[1]), 24)
            if not st:
                continue
            for lp in ([im.rw(g, 0x60)] if w[0] and g else []) + [im.rw(st, 12)]:      # the RDP lists: a G_SETTILE's tile bits, which the microcode masks
                ch = im.find(res(lp), 120) if lp else None
                for k in range(0, 112, 8) if ch else []:
                    if im.rb(ch, k) == 0xf5 and rng.random() < dens:
                        im.wb(ch, k + 5, im.rb(ch, k + 5) ^ rng.choice([0x10, 0x70, 0xf0]))
            fb, mb, cb, tb = (2, 11, 3, 7) if dr else (4, 9, 5, 3)      # flag bits 8..15, the mode byte, the command byte, the tile / level byte
            nv, v0, nt = (im.rb(st, 8), im.rb(st, 9), im.rb(st, 10)) if dr else (im.rb(st, 6), im.rb(st, 7), im.rb(st, 8))
            screen = False
            if rng.random() < dens:
                im.wb(st, fb, im.rb(st, fb) ^ rng.choice([0x02, 0x20, 0x22]))
            if rng.random() < dens:
                im.wb(st, cb, im.rb(st, cb) ^ rng.choice([1, 2, 3]))
            if rng.random() < dens * 0.3:
                im.wb(st, tb, rng.randrange(256))
            if rng.random() < dens * 0.5:
                im.wb(st, mb, im.rb(st, mb) | 2)
            if wild and rng.random() < dens * 0.1:
                im.wb(st, mb, im.rb(st, mb) ^ rng.choice([1, 4, 5]))
            screen = bool(im.rb(st, mb) & 2)
            mt = im.find(res(w[1] + 24), 64)
            if mt and rng.random() < dens * 0.3:
                for k in range(rng.choice([1, 1, 2, 16])):
                    e = rng.randrange(32)
                    im.wh(mt, 2 * e, rng.choice([0, 1, 0xffff, rng.randrange(0x10000), (im.rh(mt, 2 * e) + rng.randrange(-64, 65)) & 0xffff]))
            vt = im.find(res(w[2]), max(nv, 1) * vsz) if w[2] else None
            if vt and 0 < nv < 128:
                ys = []
                for v in range(nv):
                    b = v * vsz
                    if rng.random() >= dens:
                        continue
                    for k in range(2):
                        im.wh(vt, b + 2 * k, coord(im.rh(vt, b + 2 * k), wild) if screen else (im.rh(vt, b + 2 * k) + rng.randrange(-300, 301)) & 0xffff)
                    if screen and ys and rng.random() < 0.2:
                        im.wh(vt, b + 2, rng.choice(ys))
                    ys.append(im.rh(vt, b + 2))
                    if screen:
                        if rng.random() < 0.5:
                            im.wh(vt, b + 4, rng.choice([rng.randrange(0x400), rng.randrange(0x8000), 0x7fff, 0, 0x7ffc] + ([0x8000, 0xffff] if wild else [])))
                            im.wh(vt, b + 6, rng.randrange(0x10000))
                    elif rng.random() < 0.5:
                        im.wh(vt, b + 4, (im.rh(vt, b + 4) + rng.randrange(-300, 301)) & 0xffff)
                    if dr and rng.random() < 0.5:
                        for k in range(8, 16):
                            im.wb(vt, b + k, rng.randrange(256))
                        if not wild:
                            im.wh(vt, b + 8, rng.randrange(0x2000))
                            im.wh(vt, b + 10, rng.randrange(0x2000))
            tr = im.find(res(w[3]), max(nt, 1) * tsz) if w[3] else None
            if tr and 0 < nt < 128:
                for q in range(nt):
                    b = q * tsz
                    if rng.random() >= dens:
                        continue
                    for k in range(3):
                        if rng.random() < 0.5:
                            im.wb(tr, b + k, rng.randrange(v0, v0 + max(nv, 1)) if not wild or rng.random() < 0.8 else rng.randrange(256))
                    if dr:
                        if rng.random() < 0.5:
                            im.wb(tr, b + 3, rng.choice([0, 1, 2]) if not wild or rng.random() < 0.9 else rng.randrange(256))
                    else:
                        if rng.random() < 0.3:
                            im.wb(tr, b + 3, rng.randrange(256))
                        for k in range(4, 7):
                            if rng.random() < 0.3:
                                im.wb(tr, b + k, rng.randrange(256))
                        if rng.random() < 0.4:
                            im.wb(tr, b + 7, rng.choice([0, 0x80, 0x01, 0x81, 0x07, 0x87] + ([rng.randrange(256)] if wild else [])))
            if not dr and w[4]:
                tabn = im.rb(st, 10)
                tab = im.find(res(w[4]), max(tabn, 1) * 4)
                if tab and rng.random() < dens:
                    for k in range(tabn * 4):
                        if rng.random() < 0.3:
                            im.wb(tab, k, rng.randrange(256))


for path in sys.argv[4:]:
    base = open(path, "rb").read()
    for k in range(n):
        im = Img(base)
        fuzz(im, [0.05, 0.2, 0.5, 1.0][k % 4], k % 8 >= 4)
        open(os.path.join(out, os.path.basename(path).replace(".snap", ".z%d.snap" % k)), "wb").write(im.d)
