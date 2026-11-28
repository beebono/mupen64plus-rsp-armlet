#!/usr/bin/env python3
"""fuzz_flat1.py OUTDIR N SEED SNAP...: N copies of each F3DEX 1.x task snapshot (ARMLET_HLE_CAPTURE) with flat shading forced and the vertex alphas made unequal, for
armlet-native-replay --oracle (docs/testing.md "F3DLX 1.22"). In the display list windows the task reads (the 320-byte DMA rows) G_SETGEOMETRYMODE loses G_SHADING_SMOOTH and
G_CLEARGEOMETRYMODE gains it; in the vertex rows (16 bytes a vertex) the alpha byte is drawn anew. Snapshots are ROM-derived: OUTDIR belongs in test-output/."""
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
for path in sys.argv[4:]:
    base = open(path, "rb").read()
    h = struct.unpack(HDR, base[:struct.calcsize(HDR)])
    rows = []
    o = struct.calcsize(HDR) + snaplib.SNAP_SIZE
    for _ in range(h[6]):
        a, ln = struct.unpack("<II", base[o:o + 8])
        rows.append((o + 8, ln, a))
        o += 8 + ln
    for k in range(n):
        d = bytearray(base)
        hit = 0
        win = 0
        text = next((a for _, ln, a in rows if ln > 3000), 0)       # (the start-up code's load of the text; the overlays the task loads lie behind it)
        for ro, ln, a in rows:                         # (the row's bytes are host words: byte k is at ro + (k ^ 3))
            if ln == 320:
                win = 1
                for c in range(0, ln, 8):
                    op = d[ro + (c ^ 3)]
                    if op == 0xb7:
                        d[ro + ((c + 6) ^ 3)] &= ~0x02 & 0xff
                        hit += 1
                    elif op == 0xb6:
                        d[ro + ((c + 6) ^ 3)] |= 0x02
            elif win and not text <= a < text + 0x3000 and ln % 16 == 0 and ln <= 512 and ln != 64:     # (the reads before the first window are the start-up code's)
                for v in range(0, ln, 16):
                    if rng.random() < 0.8:
                        d[ro + ((v + 15) ^ 3)] = rng.choice([0, 255, rng.randrange(256)])
        if hit:
            open(os.path.join(out, "%s.f%d.snap" % (os.path.basename(path)[:-5], k)), "wb").write(d)
