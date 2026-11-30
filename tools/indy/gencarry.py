#!/usr/bin/env python3
"""gencarry.py: generates src/hle/indy_carry.inc, the lanes of the vector unit that Indiana Jones' microcode carries from one triangle or vertex load to the next
(docs/ucode-indy.md, section 8).

  gencarry.py OUT.inc RUN...        RUN = a directory with tr.txt (the instruction words: `T pc word` lines of HLE_RSP_TRACE=1) and vd.txt (HLE_RSP_VDUMP=1d8,2ac,744,9e4,834,894)
                                    of one task run on the interpreter (ARMLET_HLE_INTERP=1 armlet-native-replay task.snap); ROM-derived, keep under test-output/

Every drawn triangle and the last vertex pair of every vertex load of the runs is executed by tools/native/rspemu.py with labels: the instruction instances (pc, lane) that
the carried lanes at its end (and, for a bit-12 triangle, its texture lanes at pc 0x470) are computed from. The union over the executions of one path is emitted as
straight-line scalar C, one lane at a time, in the order of the path. What such a slice reads before writing it must be the carried state X or something the generator
knows the DMEM address of (a constant register, a matrix row, the vertex positions): anything else stops the generation. The dependence of every carried lane on X is
emitted too (indy_carry_<variant>_need: which groups of X must be known for the result to be), and is conservative: labels follow every operand.

Nothing of the microcode's text is emitted: the statements are the semantics of its instructions on the lanes that matter."""
import collections
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "native"))
import rspemu as E  # noqa: E402

# the carried state X in groups: (register, lane); the VCO carry of lane 1; the two scratch words a bit-12 triangle reads again (in DMEM, where the microcode has them)
GROUPS = collections.OrderedDict([
    ("V78", [("v", 7, 0), ("v", 7, 2), ("v", 7, 4), ("v", 7, 6), ("v", 7, 7), ("v", 8, 0), ("v", 8, 2), ("v", 8, 4), ("v", 8, 6), ("v", 8, 7)]),
    ("V13", [("v", 13, 2), ("v", 13, 6), ("v", 14, 2), ("v", 14, 6), ("v", 15, 2), ("v", 15, 6)]),
    ("V26", [("v", 26, 0), ("v", 26, 1), ("v", 26, 2), ("v", 27, 0), ("v", 27, 1), ("v", 27, 2)]),
    ("MEM", [("m", 0xfc4), ("m", 0xfc5), ("m", 0xfcc), ("m", 0xfcd)]),
    ("VCO", [("vco", 1)]),
    ("V0", [("v", 0, 6), ("v", 0, 7)]),        # the fourth texture word of a quad that brings none (SLV at 0xb5c)
    # the w words of the three vertices' texture rows in the scratch (integer and fraction): an untextured triangle builds its rows from what the last textured one stored
    ("SCR", [("m", a + i) for a in (0xf94, 0xf9c, 0xfa4, 0xfac, 0xfb4, 0xfbc) for i in (0, 1)]),
])
MEMX = [l[1] for g in GROUPS.values() for l in g if l[0] == "m"]
XV = [(l[1], l[2]) for g in GROUPS.values() for l in g if l[0] == "v"]
GROUP_OF = {l: g for g, ls in GROUPS.items() for l in ls}
CONST = (30, 31)
# the lanes of v9, v10 (the vertices at t3, t4) and v22, v23 (t5) a bit-12 triangle takes as w and as the fractions of s, t, w (pc 0x470)
JUNK = [(9, 2), (9, 6), (22, 2), (10, 0), (10, 1), (10, 2), (10, 4), (10, 5), (10, 6), (23, 0), (23, 1), (23, 2)]


def variant_key(path):
    s = set(path)
    if 0x3f0 not in s:                      # untextured: the texture code and block are skipped
        return ("p" if 0x294 in s else "n") + "u" + ("z" if 0x6dc in s else "f")
    return ("p" if 0x294 in s else "n") + ("b" if 0x404 not in s else "s") + ("z" if 0x6dc in s else "f")


class TEmu(E.Emu):
    """records the scalar registers before every step"""

    def exec1(self, w):
        if not hasattr(self, "reg_trace"):
            self.reg_trace = {}
        self.reg_trace[self.step] = [x.v for x in self.r]
        return super().exec1(w)


class Tri:
    """one triangle of a run (from the dump at pc 0x1d8), executed with labels"""
    kind = "tri"

    def __init__(self, W, D, pcs, i, taint=True):
        self.args = (W, D, pcs, i)
        e = TEmu(W, taint=taint)
        e.load_dump(D[i])
        for a in range(0xf80, 0x1000):
            e.mem[a] = E.V(e.mem[a].v, frozenset([("m", a)]))
        j = i + 1
        junk = None
        stops = {0x7b0, 0x744, 0x9e4, 0x470}
        stop = e.run(stops)
        while stop in (0x7b0, 0x470):
            if stop == 0x470:
                junk = [e.vr[r][k] for r, k in JUNK]
                stops = stops - {0x470}
            else:
                while pcs[j] != 0x2ac:
                    j += 1
                keep = e.mem[0xf80:0x1000]
                e.load_dump(D[j], "sm")
                e.mem[0xf80:0x1000] = keep
                j += 1
                # the excursion (the deferred list, the flush) is not the triangle's path
                e.log = [x for x in e.log if not (0x74c <= x[1] < 0x7cc or x[1] < 0x1a8)]
            stop = e.run(stops)
        self.e, self.stop, self.junk = e, stop, junk
        self.path = tuple(pc for _, pc, _ in e.log)

    def targets(self):
        e = self.e
        out = collections.OrderedDict()
        for r, k in XV:
            out[("v", r, k)] = e.vr[r][k].d
        out[("vco", 1)] = e.vco[1].d
        for a in MEMX:
            out[("m", a)] = e.mem[a].d
        if self.junk:
            for (r, k), x in zip(JUNK, self.junk):
                out[("junk", r, k)] = x.d
        return out


class Vtx:
    """one pair of a vertex load (from the dump at pc 0x894 to the next pair or the load's end), executed with labels. Its targets: the lanes of v7, the VCO carry, and
    v26 / v27, which every pair transforms (the reciprocal routine at 0xa08 works on all lanes)"""
    kind = "vtx"

    def __init__(self, W, D, i, taint=True):
        self.args = (W, D, i)
        e = TEmu(W, taint=taint)
        e.load_dump(D[i])
        e.run({0x898})
        self.stop = e.run({0x894, 0x9e4})
        self.e, self.junk = e, None
        self.path = tuple(pc for _, pc, _ in e.log)

    def targets(self):
        e = self.e
        out = collections.OrderedDict()
        for k in (0, 2, 4, 6, 7):
            out[("v", 7, k)] = e.vr[7][k].d
        for r in (26, 27):
            for k in range(3):
                out[("v", r, k)] = e.vr[r][k].d
        out[("vco", 1)] = e.vco[1].d
        return out


class Ovl:
    """the texture generation overlay (42; from the dump at its entry, pc 0xd60, to its return at 0xb10), executed with labels: all of X is its target"""
    kind = "ovl"

    def __init__(self, W, line, taint=True):
        self.args = (W, line)
        e = TEmu(W, taint=taint)
        e.load_dump(line)
        for a in range(0xf80, 0x1000):
            e.mem[a] = E.V(e.mem[a].v, frozenset([("m", a)]))
        try:
            self.stop = e.run({0xb10, 0x60, 0x1d8, 0x9ec, 0xa08, 0xdc, 0x164}, limit=5000)
        except RuntimeError:
            self.stop = -1
        self.e, self.junk = e, None
        self.path = tuple(pc for _, pc, _ in e.log)

    def targets(self):
        e = self.e
        out = collections.OrderedDict()
        for r, k in XV:
            if r:                           # (v0's last lanes are the fourth vertex's coordinates, which the native code computes anyway)
                out[("v", r, k)] = e.vr[r][k].d
        out[("vco", 1)] = e.vco[1].d
        for a in MEMX:
            out[("m", a)] = e.mem[a].d
        return out


class Vtx24(Vtx):
    """one vertex of the transform by the second matrix (overlay 24; from the dump at its pc 0xde0 through the vertex code at 0x8bc back to 0xe08), executed with labels"""
    kind = "vtx24"

    def __init__(self, W, line, taint=True):
        self.args = (W, line)
        e = TEmu(W, taint=taint)
        e.load_dump(line)
        try:
            self.stop = e.run({0xe08, 0x60, 0x1d8, 0xb10}, limit=400)
        except RuntimeError:
            self.stop = -1
        self.e, self.junk = e, None
        self.path = tuple(pc for _, pc, _ in e.log)
        if self.path[:10] != (0xde0, 0xde4, 0xde8, 0xdec, 0xdf0, 0xdf4, 0xdf8, 0xdfc, 0xe00, 0xe04) or 0x8bc not in self.path:
            self.stop = -1


def entry_expr_vtx24(lab):
    if lab[0] != "v":
        return None
    r, k = lab[1], lab[2]
    if r in (26, 27) and k < 3:
        return "x->v[%d][%d]" % (r, k)
    if r == 2:
        return "hle_dm16(t, p + %d)" % (2 * k) if k < 4 else "x->v[2][%d]" % k      # (the position is loaded into the first half only: the second is what was there)
    if 8 <= r <= 15:
        return "hle_dm16(t, 0x%03x)" % (0xe40 + 8 * (r - 8) + 2 * (k & 3))
    if r in (0, 1):
        return "hle_dm16(t, 0x%03x)" % (0x130 + 8 * r + 2 * (k & 3))
    if r == 19 and k == 0:
        return "hle_dm16(t, 0x14e)"
    return None


def entry_expr_vtx(lab):
    """the DMEM source of what the last pair's code reads from registers the load's prologue (or the pair before) filled; None: not known"""
    if lab[0] != "v":
        return None
    r, k = lab[1], lab[2]
    if r in (26, 27) and k < 3:
        return "x->v[%d][%d]" % (r, k)                                         # carried through the pairs
    if r == 2:
        return "hle_dm16(t, p + %d)" % (2 * k)                                 # the pair's positions (LQV at 0x88c / 0x958)
    if 8 <= r <= 15:
        return "hle_dm16(t, 0x%03x)" % (0x5c0 + 8 * (r - 8) + 2 * (k & 3))      # the matrix rows, both halves alike
    if r == 17:
        return "hle_dm16(t, 0x%03x)" % (0x128 + 2 * (k & 3))                    # the offset vector
    if r in (0, 1):
        return "hle_dm16(t, 0x%03x)" % (0x130 + 8 * r + 2 * (k & 3))            # viewport scale and translation
    if r == 19 and k == 0:
        return "hle_dm16(t, 0x14e)"                                             # the perspective norm
    return None


# ---- emission -----------------------------------------------------------------------------------------------------------------------------------------------------
MAX_LABELLED = 3


def gen_func(name, items, out):
    """items: the executions of one path (run without labels: the first few are run again with them). Emits the function and its dependence masks; returns (instructions,
    lane operations) of the slice"""
    items = [type(t)(*t.args, taint=True) for t in items[:MAX_LABELLED]]
    t0 = items[0]
    kind = t0.kind
    need = collections.defaultdict(set)         # step -> lanes
    entry = set()
    tdeps = collections.defaultdict(set)        # target -> entry items
    for t in items:
        assert t.path == t0.path
        for tg, d in t.targets().items():
            for lab in d:
                if lab[0] == "i":
                    need[lab[1]].add(lab[2])
                elif not (lab[0] == "v" and lab[1] in CONST):
                    entry.add(lab)
                    if kind not in ("vtx", "vtx24") or (lab[0] == "v" and lab[1] in (26, 27)):     # (a vertex pair reads the matrix rows from DMEM, not from X)
                        tdeps[tg].add(lab)
    pre = []
    for x in sorted(entry, key=str):
        if x in GROUP_OF and kind in ("tri", "ovl"):
            continue
        ex = entry_expr_vtx(x) if kind == "vtx" else entry_expr_vtx24(x) if kind == "vtx24" else None
        if ex is None:
            raise SystemExit("%s: the slice reads entry state that is neither X nor a known DMEM value: %s" % (name, x))
        pre.append("V[%d][%d] = %s;" % (x[1], x[2], ex))
    e = t0.e
    steps = {st: (pc, w) for st, pc, w in e.log}
    cap_step = min((st for st, pc, _ in e.log if pc == 0x470), default=None) if kind == "tri" else None
    L = []
    P = L.append
    if kind == "tri":
        P("static void indy_carry_%s(struct indy_vx *x, struct hle_task *t, const unsigned *c, const unsigned *s, uint16_t *junk)" % name)
    elif kind == "ovl":
        P("static void indy_carry_%s(struct indy_vx *x, struct hle_task *t, const uint32_t *r)" % name)
    else:
        P("static void indy_carry_%s(struct indy_vx *x, struct hle_task *t, unsigned p)" % name)
    if kind == "vtx24":
        items[0].path = items[0].path
    P("{")
    P("    uint16_t V[32][8];")
    P("    int64_t A[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };")
    P("    unsigned CO[8] = { 0, 0, 0, 0, 0, 0, 0, 0 }, CC[8] = { 0, 0, 0, 0, 0, 0, 0, 0 }, k;")
    P("    unsigned dout = 0, din = 0, dp = 0;")
    P("    (void)dout; (void)din; (void)dp; (void)A; (void)CC;")
    P("    memset(V, 0, sizeof V);                         /* (an instruction is emitted for the lanes that matter; a side effect of it may read one that does not) */")
    P("    for (k = 0; k < 8; k++) { V[30][k] = hle_dm16(t, 0x30 + 2 * k); V[31][k] = hle_dm16(t, 0x40 + 2 * k); }")
    if kind == "ovl":
        P("    (void)r;")
    if kind == "tri":
        P("    (void)c; (void)s; (void)junk;")
    if kind in ("tri", "ovl"):
        for r, k in XV:
            P("    V[%d][%d] = x->v[%d][%d];" % (r, k, r, k))
        P("    CO[1] = x->vco1;")
    for line in pre:
        P("    " + line)
    sorted_from = min((st for st, pc, _ in e.log if pc == 0x280), default=1 << 30)
    for st in sorted(need):
        if cap_step is not None and st >= cap_step and t0.junk is not None:
            for i, (r, k) in enumerate(JUNK):
                P("    junk[%d] = V[%d][%d];" % (i, r, k))
            cap_step = None
        pc, w = steps[st]
        for line in emit(pc, w, sorted(need[st]), st >= sorted_from, e, st, kind):
            P("    " + line)
    for tg in t0.targets():
        if tg[0] == "v":
            P("    x->v[%d][%d] = V[%d][%d];" % (tg[1], tg[2], tg[1], tg[2]))
    P("    x->vco1 = CO[1] & 1;")
    P("}")
    # which groups must be known for each group of the result (and for the texture lanes) to be
    gneed = collections.OrderedDict()
    for tg in t0.targets():
        g = "JUNK" if tg[0] == "junk" else GROUP_OF[tg]
        gneed.setdefault(g, set())
        for lab in tdeps[tg]:
            if lab in GROUP_OF:
                gneed[g].add(GROUP_OF[lab])
    P("/* %s: the groups of X each group of the result is computed from */" % name)
    P("static const uint8_t indy_carry_%s_need[IVX_NGROUP + 1] = { %s };"
      % (name, ", ".join(" | ".join("IVX_" + q for q in sorted(gneed.get(g, set()))) or "0" for g in list(GROUPS) + ["JUNK"])))
    P("")
    out.extend(L)
    return len(need), sum(len(v) for v in need.values())


def addr_expr(base_reg, concrete, off, is_sorted, kind, entry_val=None):
    a = (concrete + off) & 0xfff
    if kind == "tri" and base_reg in (11, 12, 13):
        return "%s[%d] + %d" % ("s" if is_sorted else "c", base_reg - 11, off)
    if kind == "ovl":                       # a base the overlay sets itself is a constant of its code; one it comes in with is the caller's (r[])
        return "r[%d] + %d" % (base_reg, off) if base_reg and entry_val == concrete else "0x%03x" % a
    if base_reg in (0, 18, 24, 29):         # zero, s2 (0x110), t8 (0xf80), sp (0xf90): constants of the microcode
        return "0x%03x" % a
    raise SystemExit("load / store through register %d" % base_reg)


def emit(pc, w, lanes, is_sorted, e, st, kind):
    op = w >> 26
    out = []
    if op in (0x32, 0x3a):
        base, vt, typ, el = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 7) & 15
        off = w & 0x7f
        off = off - 0x80 if off & 0x40 else off
        conc = e.reg_trace[st][base]
        ev = e.reg_trace[min(e.reg_trace)][base]
        if typ in (1, 2, 3, 4):
            n = 16 if typ == 4 else 1 << typ
            assert not (el & 1), "byte-odd vector load / store at %x" % pc
            for k in lanes:
                if k < 0:
                    continue
                if op == 0x32:
                    i = 2 * k - el
                    if 0 <= i < n:
                        out.append("V[%d][%d] = hle_dm16(t, %s);" % (vt, k, addr_expr(base, conc, (off << typ) + i, is_sorted, kind, ev)))
                else:
                    i = (2 * k - el) & 15
                    if i < n:
                        out.append("hle_st16(t, %s, V[%d][%d]);" % (addr_expr(base, conc, (off << typ) + i, is_sorted, kind, ev), vt, k))
        elif typ == 7 and op == 0x32:
            for k in lanes:
                if k >= 0:
                    out.append("V[%d][%d] = (uint16_t)(hle_dm8(t, %s) << 7);" % (vt, k, addr_expr(base, conc, (off << 3) + k, is_sorted, kind, ev)))
        else:
            raise SystemExit("vector load / store type %d at %x" % (typ, pc))
        return out
    if op == 0x12 and not (w >> 25) & 1:
        sub, rt, rd_, el = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 7) & 15
        if sub == 4:                        # mtc2 of a constant
            val = e.reg_trace[st][rt]
            for k in lanes:
                if k == el >> 1:
                    out.append("V[%d][%d] = 0x%04x;" % (rd_, k, val & 0xffff))
            return out
        raise SystemExit("cop2 move %d at %x in a slice" % (sub, pc))
    if op != 0x12:
        if lanes == [-1]:
            return []                       # a scalar instruction that only set an address or a constant: resolved in the operands
        raise SystemExit("scalar instruction at %x in a slice with lanes %s" % (pc, lanes))
    el, vt, vs, vd, fn = (w >> 21) & 15, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63
    for k in lanes:
        if k < 0:
            continue
        S = "V[%d][%d]" % (vs, k)
        T = "V[%d][%d]" % (vt, E.elem(el, k))
        D = "V[%d][%d]" % (vd, k)
        Ak = "A[%d]" % k
        same = vs == vt and E.elem(el, k) == k
        if fn in (4, 5, 6, 7, 12, 13, 14, 15):
            kind_ = fn & 3
            prod = ("(int64_t)(((uint32_t)%s * %s) >> 16)" % (S, T), "(int64_t)(int16_t)%s * %s" % (S, T), "(int64_t)%s * (int16_t)%s" % (S, T),
                    "(int64_t)((uint64_t)((int64_t)(int16_t)%s * (int16_t)%s) << 16)" % (S, T))[kind_]
            out.append("%s = L48(%s%s); %s = %s(%s);" % (Ak, (Ak + " + ") if fn & 8 else "", prod, D, "LLOW" if kind_ in (0, 2) else "LMID", Ak))
        elif fn == 0x11 and same:
            out.append("{ int32_t r_ = -(int32_t)(CO[%d] & 1); %s = LSETLO(%s, r_); %s = (uint16_t)r_; CO[%d] = 0; }" % (k, Ak, Ak, D, k))
        elif fn in (0x10, 0x11):
            out.append("{ int32_t r_ = (int16_t)%s %s (int16_t)%s %s (int32_t)(CO[%d] & 1); %s = LSETLO(%s, r_); %s = LCLAMP(r_); CO[%d] = 0; }"
                       % (S, "+" if fn == 0x10 else "-", T, "+" if fn == 0x10 else "-", k, Ak, Ak, D, k))
        elif fn == 0x13:
            out.append("{ int16_t s_ = (int16_t)%s; uint16_t r_ = s_ == 0 ? 0 : s_ > 0 ? %s : %s == 0x8000 ? 0x7fff : (uint16_t)-(int16_t)%s; %s = LSETLO(%s, r_); %s = r_; }" % (S, T, T, T, Ak, Ak, D))
        elif fn == 0x14:
            out.append("{ uint32_t r_ = (uint32_t)%s + %s; CO[%d] = r_ >> 16; %s = LSETLO(%s, r_); %s = (uint16_t)r_; }" % (S, T, k, Ak, Ak, D))
        elif fn == 0x15 and same:
            out.append("CO[%d] = 0; %s = LSETLO(%s, 0); %s = 0;" % (k, Ak, Ak, D))
        elif fn == 0x15:
            out.append("{ int32_t r_ = (int32_t)%s - (int32_t)%s; CO[%d] = (r_ < 0 ? 1u : 0u) | ((r_ & 0xffff) ? 2u : 0u); %s = LSETLO(%s, r_); %s = (uint16_t)r_; }" % (S, T, k, Ak, Ak, D))
        elif fn == 0x1d:
            sh = {8: 32, 9: 16, 10: 0}[el]
            out.append("%s = (uint16_t)((uint64_t)%s >> %d);" % (D, Ak, sh))
        elif fn in (0x20, 0x23):
            cmp_ = ("(a_ < b_ || (a_ == b_ && (CO[%d] & 3) == 3))" if fn == 0x20 else "(a_ > b_ || (a_ == b_ && (CO[%d] & 3) != 3))") % k
            out.append("{ int16_t a_ = (int16_t)%s, b_ = (int16_t)%s; unsigned f_ = %s; uint16_t r_ = f_ ? %s : %s; CC[%d] = f_; CO[%d] = 0; %s = LSETLO(%s, r_); %s = r_; }"
                       % (S, T, cmp_, S, T, k, k, Ak, Ak, D))
        elif fn == 0x26:
            out.append("{ int16_t a_ = (int16_t)%s, b_ = (int16_t)%s; uint16_t r_; if ((a_ ^ b_) < 0) r_ = (a_ + b_ + 1 <= 0) ? (uint16_t)~b_ : (uint16_t)a_; else r_ = (a_ - b_ >= 0) ? (uint16_t)b_ : (uint16_t)a_; "
                       "CO[%d] = 0; %s = LSETLO(%s, r_); %s = r_; }" % (S, T, k, Ak, Ak, D))
        elif fn == 0x27:
            out.append("{ uint16_t r_ = (CC[%d] & 1) ? %s : %s; CO[%d] = 0; %s = LSETLO(%s, r_); %s = r_; }" % (k, S, T, k, Ak, Ak, D))
        elif fn == 0x2c and same:
            out.append("%s = LSETLO(%s, 0); %s = 0;" % (Ak, Ak, D))
        elif fn in (0x28, 0x2a, 0x2c):
            out.append("{ uint16_t r_ = %s %s %s; %s = LSETLO(%s, r_); %s = r_; }" % (S, {0x28: "&", 0x2a: "|", 0x2c: "^"}[fn], T, Ak, Ak, D))
        elif fn in (0x30, 0x31, 0x32):
            assert k == (vs & 7)
            src = "V[%d][%d]" % (vt, el & 7)
            if fn == 0x32:
                out.append("%s = (uint16_t)dout; din = %s; dp = 1;" % (D, src))
            else:
                x = "(dp ? (int32_t)((uint32_t)din << 16 | %s) : (int32_t)(int16_t)%s)" % (src, src) if fn == 0x31 else "(int32_t)(int16_t)%s" % src
                out.append("{ uint32_t q_ = hle_rcp32(%s); %s = (uint16_t)q_; dout = (uint16_t)(q_ >> 16); dp = 0; }" % (x, D))
        elif fn == 0x33:
            assert k == (vs & 7)
            out.append("%s = V[%d][%d];" % (D, vt, E.elem(el, k)))
        elif fn == 0x24:
            # VCL in a slice whose VCH is not: only its clearing of VCO matters (were its result or VCC needed, the VCH before it would be in the slice and stop the generation)
            out.append("CO[%d] = 0;" % k)
        else:
            raise SystemExit("vector function %x at %x in a slice" % (fn, pc))
    return out


def load_runs(runs):
    tri = collections.defaultdict(list)
    vtx = collections.defaultdict(list)
    ovl = collections.defaultdict(list)
    early = collections.Counter()
    for run in runs:
        W = E.read_trace_words(os.path.join(run, "tr.txt"))
        D = E.dump_lines(os.path.join(run, "vd.txt"))
        pcs = [int(l[3:6], 16) for l in D]
        for i in range(len(D)):
            if pcs[i] == 0x1d8:
                t = Tri(W, D, pcs, i, taint=False)
                if t.stop != 0x744 or 0x2ac not in t.path:
                    early[hex(t.stop)] += 1
                    continue
                tri[t.path].append(t)
            elif pcs[i] == 0x894:
                v = Vtx(W, D, i, taint=False)
                vtx[v.path].append(v)
        apath = os.path.join(run, "all.txt")
        if os.path.exists(apath):
            lines = open(apath).read().split("\n")
            for i, l in enumerate(lines):
                if not l.startswith("VD d60"):
                    continue
                loc = {}
                for q in lines[i + 1:i + 6000]:
                    if q.startswith("T "):
                        f = q.split()
                        pc = int(f[1], 16)
                        if pc >= 0xd60 and pc not in loc:
                            loc[pc] = int(f[2], 16)
                Wl = dict(W)
                Wl.update(loc)
                o = Ovl(Wl, l, taint=False)
                if o.stop == 0xb10:
                    ovl[o.path].append(o)
                else:
                    early["overlay to %x" % o.stop] += 1
            for i, l in enumerate(lines):
                if not l.startswith("VD de0"):
                    continue
                loc = {}
                for q in lines[i + 1:i + 400]:
                    if q.startswith("T "):
                        f = q.split()
                        pc = int(f[1], 16)
                        if pc >= 0xd60 and pc not in loc:
                            loc[pc] = int(f[2], 16)
                Wl = dict(W)
                Wl.update(loc)
                o = Vtx24(Wl, l, taint=False)
                if o.stop == 0xe08:
                    vtx[("24",) + o.path].append(o)
    return tri, vtx, ovl, early


def main():
    out_path = sys.argv[1]
    tri, vtx, ovl, early = load_runs(sys.argv[2:])
    out = ["/* generated by tools/indy/gencarry.py: do not edit. The carried lanes of Indiana Jones' vector unit (docs/ucode-indy.md, section 8) */", ""]
    names = {}
    for path, items in sorted(tri.items(), key=lambda kv: -len(kv[1])):
        name = variant_key(path)
        if name in names:
            raise SystemExit("two paths for variant %s (lengths %d and %d)" % (name, len(path), len(names[name])))
        names[name] = path
        ni, nl = gen_func(name, items, out)
        print("triangle %s: %d executions, path of %d instructions, slice %d instructions / %d lane operations" % (name, len(items), len(path), ni, nl))
    for n, (path, items) in enumerate(sorted(vtx.items(), key=lambda kv: -len(kv[1]))):
        name = ("vtx24" if path[0] == "24" else "vtx") + ("_fog" if 0x978 in path else "") + ("_odd" if 0x9c0 not in path and path[0] != "24" else "")
        if name in names:
            raise SystemExit("two paths for %s" % name)
        names[name] = path
        ni, nl = gen_func(name, items, out)
        print("vertex %s: %d executions, path of %d instructions, slice %d instructions / %d lane operations" % (name, len(items), len(path), ni, nl))
    for n, (path, items) in enumerate(sorted(ovl.items(), key=lambda kv: -len(kv[1]))):
        name = "texgen" + (str(n) if n else "")
        names[name] = path
        ni, nl = gen_func(name, items, out)
        print("overlay %s: %d executions, path of %d instructions, slice %d instructions / %d lane operations" % (name, len(items), len(path), ni, nl))
    print("triangles that leave early:", dict(early))
    # the triangle paths by index: untextured << 3 | parity << 2 | bit 12 << 1 | z
    idx = {"p": 4, "n": 0, "b": 2, "s": 0, "z": 1, "f": 0, "u": 8}
    out.append("#define INDY_CARRY_TRI(X) " + " ".join("X(%d, %s)" % (idx[n[0]] | idx[n[1]] | idx[n[2]], n) for n in sorted(names) if not n.startswith("vtx") and not n.startswith("texgen")))
    out.append("#define INDY_CARRY_VTX(X) " + " ".join("X(%d, %s)" % (("_fog" in n) * 2 + ("_odd" in n), n) for n in sorted(names) if n.startswith("vtx") and not n.startswith("vtx24")))
    out.append("#define INDY_CARRY_VTX24(X) " + " ".join("X(%d, %s)" % ("_fog" in n, n) for n in sorted(names) if n.startswith("vtx24")))
    open(out_path, "w").write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
