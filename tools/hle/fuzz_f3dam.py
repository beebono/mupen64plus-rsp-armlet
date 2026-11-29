#!/usr/bin/env python3
"""fuzz_f3dam.py OUTDIR BITS[m] SNAP...: copies of F3DAM task snapshots (ARMLET_HLE_CAPTURE) with the geometry mode bits BITS (hex) set by every G_GEOMETRYMODE of the display list rows,
for armlet-native-replay --oracle (docs/testing.md "F3DAM"): 2000 the fog-to-colour flag, 10000 fog, 20000 lighting, 40000 / 80000 texture generation. The games' own lists leave
most of these modes off. A trailing `m` also plants a texture offset and second matrix row in the microcode's data image (the row of 2048 bytes: 0x1ec .. 0x1f4),
which the games leave as the image has them. Snapshots are ROM-derived: OUTDIR belongs in test-output/."""
import os
import struct
import sys

HDR = "<II48sQIIIII4x"
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "native"))
import snaplib  # noqa: E402

out, bits, mat = sys.argv[1], int(sys.argv[2].rstrip("m"), 16), sys.argv[2].endswith("m")
os.makedirs(out, exist_ok=True)
for path in sys.argv[3:]:
    d = bytearray(open(path, "rb").read())
    h = struct.unpack(HDR, d[:struct.calcsize(HDR)])
    o = struct.calcsize(HDR) + snaplib.SNAP_SIZE
    hit = 0
    for _ in range(h[6]):
        a, ln = struct.unpack("<II", d[o:o + 8])
        if mat and ln == 2048:
            struct.pack_into("<II", d, o + 8 + 0x1ec, 0x0123fe80, 0x2000e000)
        for k in range(0, ln - 7, 8):
            w0, w1 = struct.unpack("<II", d[o + 8 + k:o + 16 + k])
            if w0 >> 24 == 0xd9:
                struct.pack_into("<I", d, o + 12 + k, w1 | bits)
                hit += 1
        o += 8 + ln
    if hit:
        open(os.path.join(out, os.path.basename(path).replace(".snap", ".g%x%s.snap" % (bits, "m" if mat else ""))), "wb").write(d)
