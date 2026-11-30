#!/usr/bin/env python3
"""rspemu.py: a small RSP emulator in Python for following what a stretch of microcode carries in the vector unit (docs/ucode-indy.md, section 8).

Not a general emulator: the scalar unit without CP0 (a stretch must not poll or DMA), the vector instructions the Fast3D-style triangle and vertex code uses. Every value can
carry a set of labels (`Emu(taint=True)`): the entry lanes it was computed from and the instruction instances that produced it, which is what the lane slices are made from.
The state comes from a dump line of the interpreter (HLE_RSP_VDUMP: vector registers, accumulator, flags, divide unit, scalar registers, DMEM), the instruction words from its
trace (HLE_RSP_TRACE: `T pc word`)."""
import struct

M16 = 0xffff


def s16(v):
    v &= M16
    return v - 0x10000 if v & 0x8000 else v


def s32(v):
    v &= 0xffffffff
    return v - (1 << 32) if v & 0x80000000 else v


def clamp_s(v):
    return -32768 if v < -32768 else 32767 if v > 32767 else v


RCP = [(((1 << 34) // (i + 512)) + 1) >> 8 & M16 for i in range(512)]
RCP[0] = 0xffff                         # (the ROM's first entry: the formula gives 0x20000)


def _rom():
    """the divide unit's ROM (1024 entries: reciprocals, then reciprocal square roots) from the fork's table"""
    import os
    import re
    p = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "ext", "parallel-rsp", "rsp", "reciprocal.cpp")
    t = open(p).read()
    t = t[t.index("rsp_reciprocal_rom[1024]"):]
    t = t[t.index("{") + 1:t.index("};")]
    return [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", t)]


ROM = _rom()
assert len(ROM) == 1024 and ROM[:512] == RCP


def rsq32(x):
    mask = -1 if x < 0 else 0
    data = x ^ mask
    if x > -32768:
        data -= mask
    if data == 0:
        return 0x7fffffff
    if x == -32768:
        return 0xffff0000
    shift = 32 - data.bit_length()
    idx = ((data << shift) & 0x7fc00000) >> 22
    idx = ((idx | 0x200) & 0x3fe) | (shift & 1)
    r = ((0x10000 | ROM[idx]) << 14) >> ((31 - shift) >> 1)
    return (r ^ mask) & 0xffffffff


def rcp32(x):
    """the reciprocal of the divide unit (x signed 32 bits) -> 32 bits"""
    mask = -1 if x < 0 else 0
    data = x ^ mask
    if x > -32768:
        data -= mask
    if data == 0:
        return 0x7fffffff
    if x == -32768:
        return 0xffff0000
    shift = 32 - data.bit_length()
    idx = ((data << shift) & 0x7fc00000) >> 22
    r = (0x10000 | RCP[idx]) << 14
    return ((r >> (31 - shift)) ^ mask) & 0xffffffff


def elem(e, i):
    """the lane of vt that lane i of the operation reads for element specifier e"""
    if e < 2:
        return i
    if e < 4:
        return (i & 6) | (e & 1)
    if e < 8:
        return (i & 4) | (e & 3)
    return e & 7


class V:
    """a value with labels"""
    __slots__ = ("v", "d")

    def __init__(self, v, d=frozenset()):
        self.v = v
        self.d = d


class Emu:
    def __init__(self, words, taint=False):
        self.w = words                      # pc -> instruction word
        self.taint = taint
        self.vr = [[V(0) for _ in range(8)] for _ in range(32)]
        self.acc = [V(0) for _ in range(8)]             # 48 bits a lane
        self.vco = [V(0) for _ in range(8)]             # bit 0 carry, bit 1 not equal
        self.vcc = [V(0) for _ in range(8)]             # bit 0 compare, bit 1 clip
        self.vce = [V(0) for _ in range(8)]
        self.div_out = V(0)
        self.div_in = V(0)
        self.dp = V(0)
        self.r = [V(0) for _ in range(32)]
        self.mem = [V(0) for _ in range(4096)]          # DMEM bytes
        self.pc = 0
        self.step = 0
        self.log = []                       # (step, pc, word)
        self.stores = []                    # (step, addr, n)
        self.cl = -1                        # the lane the instruction instance is working on (labels: ("i", step, lane); -1: not a lane)

    # ---- state from a dump line -----------------------------------------------------------------------------------------------------------------
    def load_dump(self, line, what="vsm"):
        parts = [p.split() for p in line.split("|")]
        v = [int(x, 16) for x in parts[0][2:]]
        a = [int(x, 16) for x in parts[1]]
        sr = [int(x, 16) for x in parts[2]]
        dm = [int(x, 16) for x in parts[3]]
        if "v" in what:
            for i in range(32):
                for k in range(8):
                    self.vr[i][k] = V(v[8 * i + k], self.lab(("v", i, k)))
            for k in range(8):
                self.acc[k] = V(a[k] << 32 | a[8 + k] << 16 | a[16 + k], self.lab(("acc", k)))
                f = a[24:]
                # (each flag register is 16 halfwords in the dump: the high half's lanes first, then the low half's)
                self.vco[k] = V((1 if f[8 + k] else 0) | (2 if f[k] else 0), self.lab(("vco", k)))
                self.vcc[k] = V((1 if f[24 + k] else 0) | (2 if f[16 + k] else 0), self.lab(("vcc", k)))
                self.vce[k] = V(1 if f[40 + k] else 0, self.lab(("vce", k)))
            self.div_out = V(a[72], self.lab(("div",)))
            self.div_in = V(a[73], self.lab(("div",)))
            self.dp = V(a[74] & 1, self.lab(("div",)))
        if "s" in what:
            for i in range(32):
                self.r[i] = V(sr[i])
        if "m" in what:
            for i in range(1024):
                for k in range(4):
                    self.mem[4 * i + k] = V((dm[i] >> (24 - 8 * k)) & 0xff)
        self.pc = int(parts[0][1], 16)

    def lab(self, x):
        return frozenset([x]) if self.taint else frozenset()

    def vec_state(self):
        return [[x.v for x in reg] for reg in self.vr]

    # ---- helpers --------------------------------------------------------------------------------------------------------------------------------
    def J(self, *xs):
        if not self.taint:
            return frozenset()
        d = frozenset([("i", self.step, self.cl)])
        for x in xs:
            d |= x.d
        return d

    def rd(self, a, n):
        a &= 0xfff
        b = [self.mem[(a + i) & 0xfff] for i in range(n)]
        v = 0
        for x in b:
            v = v << 8 | x.v
        return v, b

    def wr(self, a, vals):
        for i, x in enumerate(vals):
            self.mem[(a + i) & 0xfff] = x
        self.stores.append((self.step, a & 0xfff, len(vals)))

    def acc_set(self, k, v, d):
        self.acc[k] = V(v & 0xffffffffffff, d)

    def acc_s(self, k):
        v = self.acc[k].v
        return v - (1 << 48) if v >> 47 else v

    def res_mid(self, k):
        return clamp_s(self.acc_s(k) >> 16) & M16

    def res_low(self, k):
        a = self.acc_s(k)
        h = a >> 16
        return 0 if h < -32768 else M16 if h > 32767 else a & M16

    # ---- one instruction ------------------------------------------------------------------------------------------------------------------------
    def run(self, stop, limit=100000):
        """until pc is in `stop` (before executing it); returns the pc"""
        pend = None
        while True:
            if pend is None and self.pc in stop:
                return self.pc
            if limit <= 0:
                raise RuntimeError("limit")
            limit -= 1
            w = self.w[self.pc]
            self.log.append((self.step, self.pc, w))
            nxt = self.pc + 4
            tgt = self.exec1(w)
            self.step += 1
            if pend is not None:
                nxt = pend
                pend = None
            if tgt is not None:
                pend = tgt
            self.pc = nxt & 0xffc

    def exec1(self, w):
        self.cl = -1
        op = w >> 26
        rs, rt, rd_, sa, fn = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63
        imm = w & M16
        simm = s16(imm)
        R = self.r

        def setr(i, v, *src):
            if i:
                R[i] = V(v & 0xffffffff, self.J(*src))

        if op == 0:
            a, b = R[rs], R[rt]
            if fn == 0:
                setr(rd_, b.v << sa, b)
            elif fn == 2:
                setr(rd_, b.v >> sa, b)
            elif fn == 3:
                setr(rd_, s32(b.v) >> sa, b)
            elif fn == 4:
                setr(rd_, b.v << (a.v & 31), a, b)
            elif fn == 6:
                setr(rd_, b.v >> (a.v & 31), a, b)
            elif fn == 7:
                setr(rd_, s32(b.v) >> (a.v & 31), a, b)
            elif fn == 8:
                return R[rs].v
            elif fn == 9:
                t = R[rs].v
                setr(rd_, self.pc + 8)
                return t
            elif fn in (0x20, 0x21):
                setr(rd_, a.v + b.v, a, b)
            elif fn in (0x22, 0x23):
                setr(rd_, a.v - b.v, a, b)
            elif fn == 0x24:
                setr(rd_, a.v & b.v, a, b)
            elif fn == 0x25:
                setr(rd_, a.v | b.v, a, b)
            elif fn == 0x26:
                setr(rd_, a.v ^ b.v, a, b)
            elif fn == 0x27:
                setr(rd_, ~(a.v | b.v), a, b)
            elif fn == 0x2a:
                setr(rd_, int(s32(a.v) < s32(b.v)), a, b)
            elif fn == 0x2b:
                setr(rd_, int(a.v < b.v), a, b)
            elif fn == 0x0d:
                raise RuntimeError("break")
            else:
                raise RuntimeError("special %x at %x" % (fn, self.pc))
            return None
        if op == 1:
            c = s32(R[rs].v) < 0 if rt in (0, 0x10) else s32(R[rs].v) >= 0
            if rt & 0x10:
                setr(31, self.pc + 8)
            return self.pc + 4 + (simm << 2) if c else None
        if op in (2, 3):
            if op == 3:
                setr(31, self.pc + 8)
            return (w & 0x3ffffff) << 2
        if op in (4, 5, 6, 7):
            a, b = s32(R[rs].v), s32(R[rt].v)
            c = (a == b, a != b, a <= 0, a > 0)[op - 4]
            return self.pc + 4 + (simm << 2) if c else None
        if op in (8, 9):
            setr(rt, R[rs].v + simm, R[rs])
        elif op == 10:
            setr(rt, int(s32(R[rs].v) < simm), R[rs])
        elif op == 11:
            setr(rt, int(R[rs].v < (simm & 0xffffffff)), R[rs])
        elif op == 12:
            setr(rt, R[rs].v & imm, R[rs])
        elif op == 13:
            setr(rt, R[rs].v | imm, R[rs])
        elif op == 14:
            setr(rt, R[rs].v ^ imm, R[rs])
        elif op == 15:
            setr(rt, imm << 16)
        elif op in (0x20, 0x21, 0x23, 0x24, 0x25):
            n = {0x20: 1, 0x21: 2, 0x23: 4, 0x24: 1, 0x25: 2}[op]
            v, b = self.rd(R[rs].v + simm, n)
            if op == 0x20 and v & 0x80:
                v -= 0x100
            if op == 0x21 and v & 0x8000:
                v -= 0x10000
            setr(rt, v, R[rs], *b)
        elif op in (0x28, 0x29, 0x2b):
            n = {0x28: 1, 0x29: 2, 0x2b: 4}[op]
            d = self.J(R[rt], R[rs])
            self.wr(R[rs].v + simm, [V((R[rt].v >> (8 * (n - 1 - i))) & 0xff, d) for i in range(n)])
        elif op == 0x12:
            self.cop2(w)
        elif op == 0x32:
            self.lwc2(w)
        elif op == 0x3a:
            self.swc2(w)
        elif op == 0x10:
            raise RuntimeError("cop0 at %x" % self.pc)
        else:
            raise RuntimeError("op %x at %x" % (op, self.pc))
        return None

    # ---- vector loads and stores ----------------------------------------------------------------------------------------------------------------
    def vbytes(self, i):
        out = []
        for x in self.vr[i]:
            out.append(V(x.v >> 8, x.d))
            out.append(V(x.v & 0xff, x.d))
        return out

    def set_vbytes(self, i, by):
        for k in range(8):
            a, b = by[2 * k], by[2 * k + 1]
            self.vr[i][k] = V(a.v << 8 | b.v, a.d | b.d)

    def lwc2(self, w):
        base, vt, typ, e = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 7) & 15
        off = w & 0x7f
        off = off - 0x80 if off & 0x40 else off
        B = self.r[base]
        if typ in (0, 1, 2, 3):
            n = 1 << typ
            a = B.v + (off << typ)
            _, b = self.rd(a, n)
            by = self.vbytes(vt)
            for i in range(n):
                if e + i < 16:
                    self.cl = (e + i) >> 1
                    by[e + i] = V(b[i].v, self.J(b[i], B))
            self.set_vbytes(vt, by)
        elif typ == 4:                      # LQV: up to the end of the 16-byte row
            a = B.v + (off << 4)
            n = 16 - (a & 15)
            _, b = self.rd(a, n)
            by = self.vbytes(vt)
            for i in range(n):
                if e + i < 16:
                    self.cl = (e + i) >> 1
                    by[e + i] = V(b[i].v, self.J(b[i], B))
            self.set_vbytes(vt, by)
        elif typ in (6, 7):                 # LPV / LUV (e = 0)
            a = B.v + (off << 3)
            _, b = self.rd(a, 8)
            if e:
                raise RuntimeError("LUV e")
            for i in range(8):
                self.cl = i
                self.vr[vt][i] = V(b[i].v << (8 if typ == 6 else 7), self.J(b[i], B))
        else:
            raise RuntimeError("lwc2 %d at %x" % (typ, self.pc))

    def swc2(self, w):
        base, vt, typ, e = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 7) & 15
        off = w & 0x7f
        off = off - 0x80 if off & 0x40 else off
        B = self.r[base]
        if typ in (0, 1, 2, 3, 4):
            n = 1 << typ
            by = self.vbytes(vt)
            if typ == 4:                    # SQV: up to the end of the 16-byte row
                n = 16 - ((B.v + (off << 4)) & 15)
            vals = []
            for i in range(n):
                self.cl = ((e + i) & 15) >> 1
                vals.append(V(by[(e + i) & 15].v, self.J(by[(e + i) & 15], B)))
            self.wr(B.v + (off << typ), vals)
        elif typ in (6, 7) and e == 0:      # SPV / SUV
            vals = []
            for i in range(8):
                self.cl = i
                x = self.vr[vt][i]
                vals.append(V((x.v >> (8 if typ == 6 else 7)) & 0xff, self.J(x, B)))
            self.wr(B.v + (off << 3), vals)
        else:
            raise RuntimeError("swc2 %d at %x" % (typ, self.pc))

    # ---- COP2 -----------------------------------------------------------------------------------------------------------------------------------
    def cop2(self, w):
        if not (w >> 25) & 1:
            sub, rt, rd_, e = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 7) & 15
            if sub == 0:                    # mfc2
                by = self.vbytes(rd_)
                a, b = by[e], by[(e + 1) & 15]
                if rt:
                    self.r[rt] = V(s16(a.v << 8 | b.v) & 0xffffffff, self.J(a, b))
            elif sub == 4:                  # mtc2
                by = self.vbytes(rd_)
                s = self.r[rt]
                self.cl = e >> 1
                by[e] = V((s.v >> 8) & 0xff, self.J(s))
                if e < 15:
                    by[e + 1] = V(s.v & 0xff, self.J(s))
                self.set_vbytes(rd_, by)
            elif sub == 2:                  # cfc2
                fl = (self.vco, self.vcc, self.vce)[rd_ & 3 if (rd_ & 3) < 3 else 2]
                v = 0
                for k in range(8):
                    self.cl = k
                    v |= (fl[k].v & 1) << k | ((fl[k].v >> 1) & 1) << (8 + k)
                if rt:
                    self.r[rt] = V(s16(v) & 0xffffffff, self.J(*fl))
            else:
                raise RuntimeError("cop2 sub %d at %x" % (sub, self.pc))
            return
        e, vt, vs, vd, fn = (w >> 21) & 15, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63
        S = self.vr[vs]
        T = [self.vr[vt][elem(e, i)] for i in range(8)]
        out = [None] * 8
        if fn in (4, 5, 6, 7, 12, 13, 14, 15):      # VMUDL VMUDM VMUDN VMUDH VMADL VMADM VMADN VMADH
            kind = fn & 3
            for k in range(8):
                self.cl = k
                s, t = S[k], T[k]
                if kind == 0:
                    p = (s.v * t.v) >> 16
                elif kind == 1:
                    p = s16(s.v) * t.v
                elif kind == 2:
                    p = s.v * s16(t.v)
                else:
                    p = (s16(s.v) * s16(t.v)) << 16
                if fn & 8:
                    d = self.J(s, t, self.acc[k])
                    self.acc_set(k, self.acc_s(k) + p, d)
                else:
                    d = self.J(s, t)
                    self.acc_set(k, p, d)
                out[k] = V(self.res_low(k) if kind in (0, 2) else self.res_mid(k), d)
        elif fn in (0, 1, 8, 9):            # VMULF VMULU VMACF VMACU
            for k in range(8):
                self.cl = k
                s, t = S[k], T[k]
                p = (s16(s.v) * s16(t.v)) * 2
                if fn & 8:
                    d = self.J(s, t, self.acc[k])
                    self.acc_set(k, self.acc_s(k) + p, d)
                else:
                    d = self.J(s, t)
                    self.acc_set(k, p + 0x8000, d)
                a_ = self.acc_s(k)
                if fn & 1:
                    v = 0 if a_ < 0 else M16 if (a_ >> 16) > 32767 else (a_ >> 16) & M16
                else:
                    v = self.res_mid(k)
                out[k] = V(v, d)
        elif fn in (0x10, 0x11):            # VADD VSUB
            for k in range(8):
                self.cl = k
                s, t, c = S[k], T[k], self.vco[k]
                v = s16(s.v) + s16(t.v) + (c.v & 1) if fn == 0x10 else s16(s.v) - s16(t.v) - (c.v & 1)
                d = self.J(c) if fn == 0x11 and s is t else self.J(s, t, c)       # (x - x: no dependence on x)
                self.acc_set(k, (self.acc[k].v & ~M16) | (v & M16), d | self.acc[k].d)
                out[k] = V(clamp_s(v) & M16, d)
                self.vco[k] = V(0, self.J())
        elif fn == 0x13:                    # VABS
            for k in range(8):
                self.cl = k
                s, t = S[k], T[k]
                sv = s16(s.v)
                v = 0 if sv == 0 else (s16(t.v) if sv > 0 else (32767 if t.v == 0x8000 else -s16(t.v)))
                d = self.J(s, t)
                self.acc_set(k, (self.acc[k].v & ~M16) | (v & M16), d | self.acc[k].d)
                out[k] = V(v & M16, d)
        elif fn in (0x14, 0x15):            # VADDC VSUBC
            for k in range(8):
                self.cl = k
                s, t = S[k], T[k]
                d = self.J() if fn == 0x15 and s is t else self.J(s, t)
                if fn == 0x14:
                    v = s.v + t.v
                    self.vco[k] = V(v >> 16, d)
                else:
                    v = s.v - t.v
                    self.vco[k] = V((1 if v < 0 else 0) | (2 if v & M16 else 0), d)
                self.acc_set(k, (self.acc[k].v & ~M16) | (v & M16), d | self.acc[k].d)
                out[k] = V(v & M16, d)
        elif fn == 0x1d:                    # VSAR
            for k in range(8):
                self.cl = k
                a = self.acc[k]
                v = (a.v >> 32) & M16 if e == 8 else (a.v >> 16) & M16 if e == 9 else a.v & M16 if e == 10 else 0
                out[k] = V(v, self.J(a))
        elif fn in (0x20, 0x21, 0x22, 0x23):        # VLT VEQ VNE VGE
            for k in range(8):
                self.cl = k
                s, t, c = S[k], T[k], self.vco[k]
                a, b = s16(s.v), s16(t.v)
                ne, cy = (c.v >> 1) & 1, c.v & 1
                if fn == 0x20:
                    f = a < b or (a == b and ne and cy)
                elif fn == 0x21:
                    f = a == b and not ne
                elif fn == 0x22:
                    f = a != b or ne
                else:
                    f = a > b or (a == b and not (ne and cy))
                d = self.J(s, t, c)
                v = (s.v if f else t.v) if fn in (0x20, 0x23) else (t.v if fn == 0x21 else s.v)
                self.vcc[k] = V(1 if f else 0, d)
                self.vco[k] = V(0, self.J())
                self.acc_set(k, (self.acc[k].v & ~M16) | v, d | self.acc[k].d)
                out[k] = V(v, d)
        elif fn == 0x26:                    # VCR
            for k in range(8):
                self.cl = k
                s, t = S[k], T[k]
                a, b = s16(s.v), s16(t.v)
                if (a ^ b) < 0:
                    ge = b < 0
                    le = a + b + 1 <= 0
                    v = (~b) & M16 if le else s.v
                else:
                    le = b < 0
                    ge = a - b >= 0
                    v = t.v if ge else s.v
                d = self.J(s, t)
                self.vcc[k] = V((1 if le else 0) | (2 if ge else 0), d)
                self.vco[k] = V(0, self.J())
                self.vce[k] = V(0, self.J())
                self.acc_set(k, (self.acc[k].v & ~M16) | v, d | self.acc[k].d)
                out[k] = V(v, d)
        elif fn == 0x27:                    # VMRG
            for k in range(8):
                self.cl = k
                s, t, c = S[k], T[k], self.vcc[k]
                v = s.v if c.v & 1 else t.v
                d = self.J(s, t, c)
                self.acc_set(k, (self.acc[k].v & ~M16) | v, d | self.acc[k].d)
                self.vco[k] = V(0, self.J())
                out[k] = V(v, d)
        elif fn in (0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d):     # VAND VNAND VOR VNOR VXOR VNXOR
            for k in range(8):
                self.cl = k
                s, t = S[k], T[k]
                v = (s.v & t.v, s.v & t.v, s.v | t.v, s.v | t.v, s.v ^ t.v, s.v ^ t.v)[fn - 0x28]
                if fn & 1:
                    v ^= M16
                d = self.J() if fn in (0x2c, 0x2d) and s is t else self.J(s, t)
                self.acc_set(k, (self.acc[k].v & ~M16) | v, d | self.acc[k].d)
                out[k] = V(v, d)
        elif fn in (0x30, 0x31, 0x32, 0x34, 0x35, 0x36):      # VRCP VRCPL VRCPH, VRSQ VRSQL VRSQH: vd[vs & 7] from vt[e & 7]
            de = vs & 7
            src = self.vr[vt][e & 7]
            for k in range(8):
                self.cl = k
                self.acc_set(k, (self.acc[k].v & ~M16) | T[k].v, self.J(T[k]) | self.acc[k].d)
            self.cl = de
            if fn in (0x32, 0x36):
                res = V(self.div_out.v & M16, self.J(self.div_out))
                self.div_in = V(src.v, self.J(src))
                self.dp = V(1, self.J())
            else:
                if fn in (0x31, 0x35) and self.dp.v:
                    x = s32(self.div_in.v << 16 | src.v)
                    d = self.J(src, self.div_in, self.dp)
                else:
                    x = s16(src.v)
                    d = self.J(src, self.dp) if fn in (0x31, 0x35) else self.J(src)
                q = rcp32(x) if fn < 0x34 else rsq32(x)
                res = V(q & M16, d)
                self.div_out = V(q >> 16, d)
                self.dp = V(0, self.J())
            out = list(self.vr[vd])
            out[de] = res
        elif fn == 0x33:                    # VMOV
            de = vs & 7
            src = T[de]
            for k in range(8):
                self.cl = k
                self.acc_set(k, (self.acc[k].v & ~M16) | T[k].v, self.J(T[k]) | self.acc[k].d)
            self.cl = de
            out = list(self.vr[vd])
            out[de] = V(src.v, self.J(src))
        elif fn in (0x24, 0x25):            # VCL VCH
            for k in range(8):
                self.cl = k
                s, t = S[k], T[k]
                a, b = s16(s.v), s16(t.v)
                if fn == 0x25:
                    sign = (a ^ b) < 0
                    if sign:
                        ge = b < 0
                        le = a + b <= 0
                        vce = a + b == -1
                        eq = a + b == 0
                        v = (-b) & M16 if le else s.v
                    else:
                        le = b < 0
                        ge = a - b >= 0
                        vce = False
                        eq = a - b == 0
                        v = t.v if ge else s.v
                    ne = not eq and not vce
                    d = self.J(s, t)
                    self.vcc[k] = V((1 if le else 0) | (2 if ge else 0), d)
                    self.vco[k] = V((1 if sign else 0) | (2 if ne else 0), d)
                    self.vce[k] = V(1 if vce else 0, d)
                else:
                    c, cc, ce = self.vco[k], self.vcc[k], self.vce[k]
                    sign, ne = c.v & 1, (c.v >> 1) & 1
                    le, ge = cc.v & 1, (cc.v >> 1) & 1
                    if sign:
                        if not ne:
                            sm = s.v + t.v
                            lz = (sm & M16) == 0
                            carry = sm > M16
                            le = (lz and not carry) if not ce.v else (lz or not carry)
                        v = (-t.v) & M16 if le else s.v
                    else:
                        if not ne:
                            ge = s.v - t.v >= 0
                        v = t.v if ge else s.v
                    d = self.J(s, t, c, cc, ce)
                    self.vcc[k] = V((1 if le else 0) | (2 if ge else 0), d)
                    self.vco[k] = V(0, self.J())
                    self.vce[k] = V(0, self.J())
                self.acc_set(k, (self.acc[k].v & ~M16) | v, d | self.acc[k].d)
                out[k] = V(v, d)
        else:
            raise RuntimeError("cop2 fn %x at %x" % (fn, self.pc))
        self.vr[vd] = out


def read_trace_words(path):
    w = {}
    for l in open(path):
        if l.startswith("T "):
            f = l.split()
            w[int(f[1], 16)] = int(f[2], 16)
    return w


def dump_lines(path):
    return [l for l in open(path) if l.startswith("VD ")]
