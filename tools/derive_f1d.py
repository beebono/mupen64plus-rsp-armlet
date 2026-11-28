"""The F3DEX 1.x (F3DEX / F3DLX / .NoN, 0.95 .. 1.23) family of tools/derive_build.py (src/hle/f3dex.c, f3dex_bld.h), and the record class it shares with the F3D family (tools/derive_f3d.py).
The derivation is the same alignment as for F3DEX2; the attributes are read from the text."""
import struct

import derive_f2 as F2
import derive_lib as L
import rsp_isa as isa


class RecV:
    """a variant-family record: numeric fields with a kind, plus variant flags"""

    def __init__(self, fam, name):
        self.fam = fam
        self.name = name
        self.ids = []
        self.num = {}       # field -> (value, kind)  kind: addr | mask | pc | const
        self.flags = {}     # field -> value (discrete variant attributes: switches, slot counts; decided by which references explain the code)
        self.ext = []
        self.load_key = None
        self.lay = {}
        self.pc = {}

    def knobs(self):
        out = []
        for k, (v, kind) in self.num.items():
            if kind in ("addr", "mask") and v >= 0x10:
                out.append(F2.Knob(k, v, kind))
        return out

    def fields(self):
        d = {}
        for k, (v, kind) in self.num.items():
            d[k] = v
        for k, v in self.flags.items():
            d["flag." + k] = v
        if self.fam in ("f3dex1", "f3d"):
            d["load_key"] = self.load_key
        return d


# the F3DEX 1.x record (src/hle/f3dex_bld.h, f3dex_dmem.h): the DMEM layout (the first F1_LAY_NKNOB fields are addresses the code names, the rest constants of the data segment that are copied), the handler
# pcs, the reject mask and three variant attributes
F1_LAY_FIELDS = ["jt0", "jt2", "half1", "persp", "geom", "omh", "oml", "texture", "rdp_wp", "lights", "mtx_sp", "mtx_lim", "depth", "fifo", "segs", "light", "mm_tab", "mw_tab", "vtab",
                 "viewport", "fog", "retstack", "mv", "proj", "mvp", "vbuf", "window", "operand", "outbuf",
                 "lim", "tgbias", "vsign", "clip_k", "planes", "tg", "plane_masks"]
F1_LAY_NKNOB = 29
F1_PC_FIELDS = ["head", "nop", "mtx", "movemem", "vtx", "dl", "loaduc", "branchz", "tri2", "modvtx", "half2", "half1", "persp", "quad", "clrgeom", "setgeom", "enddl", "oml", "omh", "texture",
                "moveword", "popmtx", "culldl", "tri1"]
F1_FLAGS = ["non", "dlx", "culldl_off", "rej1"]
REJ1, REJ1_TEXF0, REJ1_FLAT1, REJ1_LP = 1, 2, 4, 8      # the rej1 attribute (derive_int.h DERIVE_REJ1*): a 1.x Rej build, the top vertex's texture fractions 0, the second triangle's flat vertex the first's
REJ1_W_TEXF, REJ1_W_FLAT = 0xcaf01c01, 0x21040000      # `ldv v16[8], 8(s7)` (the load of those fractions), `addi a0, t0, 0` (the second triangle's flat vertex)
REJ1_W_LP = 0x4b1e73f3                                 # `vmov v15, v14, v30[8]`: F3DLP.Rej's constant texture lane (present: lp, F3DLP.Rej's 16-byte records)
F1_BASE29 = 0x110           # $29: the constant base register of the whole run (`addi sp, zero, 0x110` at IMEM 0x84); state words are addressed relative to it
F1_GEOM_DEF = 0x1 | 0x2 | 0x4 | 0x200 | 0x1000 | 0x2000 | 0x10000 | 0x20000 | 0x40000 | 0x80000 | 0x100000 | 0x800000     # F3DEX_G_DEFINED: the geometry bits the front-end gives a meaning to


def new_f1_record(name):
    r = RecV("f3dex1", name)
    return r


def load_f1_records(T, C):
    """one record per registered F3DEX 1.x build table (struct f3dex1_build of f3dex.c)"""
    recs = {}
    for var, f in T.ucodes:
        if f.get("_macro") not in ("U", "UR"):
            continue
        bn = f["fam_data"].lstrip("&").strip("()")
        if bn not in T.vars or T.vars[bn][0] != "f3dex1_build":
            continue
        b = T.vars[bn][1]
        r = recs.get(bn)
        if r is None:
            r = recs[bn] = new_f1_record(bn)
            fx = b["fx"]
            lay = T.vars[fx[3][1]][1]
            for k in F1_LAY_FIELDS[:F1_LAY_NKNOB]:
                r.num["lay." + k] = (lay[k], "addr")
            r.num["reject_mask"] = (fx[0], "mask")
            for k in F1_LAY_FIELDS[F1_LAY_NKNOB:]:
                r.num["lay." + k] = (lay[k], "const")
            for k, v in zip(F1_PC_FIELDS, b["pc"]):
                r.num["pc." + k] = (v, "const" if k == "head" else "pc")
            r.flags["non"] = fx[1]
            r.flags["dlx"] = fx[2]
            r.flags["culldl_off"] = int(b.get("culldl_off", 0))
            rj = b.get("rej")
            if rj:
                rv = T.vars[rj[1]][1]
                r.flags["rej1"] = REJ1 | (REJ1_TEXF0 if rv.get("texf0") else 0) | (REJ1_FLAT1 if rv.get("flat1") else 0) | (REJ1_LP if rv.get("lp") else 0)
            else:
                r.flags["rej1"] = 0
            r.load_key = b.get("load_key") or None
        r.ids.append(L.uhex(f["id"]))
    return list(recs.values())


class ItemV:
    def __init__(self, uc, rec=None, name=None):
        self.uc = uc
        self.rec = rec
        self.name = name or (rec.name if rec else uc.stem[:16])
        self.img = L.Image(uc, [])
        self.data = uc.data


class ResultV:
    def __init__(self):
        self.rec = None
        self.verdict = "NONE"
        self.primary = None
        self.contrib = {}
        self.x = {}
        self.xr = {}
        self.near = {}
        self.notes = []
        self.unanchored = []
        self.conflicts = {}
        self.derived = {}
        self.flag_evidence = {}


def u_table_targets(U, lay):
    """the handler pcs the unknown's own tables lead the GBI's opcodes to (class 0: 0x00 .. 0x09 at jt0 + 2 op; class 2: 0xaf .. 0xbf at jt2 + 2 (op & 0x7f)), as f3dex.c's make_kinds reads them"""
    out = set()
    d = U.data
    for op in list(range(0x00, 0x0a)) + list(range(0xaf, 0xc0)):
        a = (lay["jt0"] + 2 * op) if op < 0x40 else (lay["jt2"] + 2 * (op & 0x7f))
        if 0 <= a and a + 2 <= len(d):
            out.add(((d[a] << 8) | d[a + 1]) & 0xffc)
    return out


def tail_calls(P):
    """The one known equivalent rewrite between the F3DEX 1.x versions: a call that returns through a saved ra (`add rX, zero, ra ; ... jal T ; ... jr rX`, 1.21 / 1.22, in the display-list window refill)
    against the tail jump `j T` (1.23); the only difference is the value left in rX, which the code sets again before it reads it (it is the overlay entry register $21). -> (U words, R words) it explains"""
    iu, ir = P.U.img, P.R.img
    xu = sorted(j for j, (k, _) in P.status.items() if k == "X")
    xr = set(P.xr)
    uw, rw = set(), set()

    def anchor_r(j):
        k = j - 1
        while k >= 0 and k not in P.pu:
            k -= 1
        return P.pu[k] if k >= 0 else -1

    def save_reg(w):
        d = isa.decode(w)
        return d["rd"] if d.get("name") == "add" and d.get("rs") == 0 and d.get("rt") == 31 and d.get("rd", 0) != 0 else -1
    def jal_tgt(w):
        d = isa.decode(w)
        return d["tgt"] if d.get("name") == "jal" else -1
    def j_tgt(w):
        d = isa.decode(w)
        return d["tgt"] if d.get("name") == "j" else -1
    def jr_reg(w):
        d = isa.decode(w)
        return d["rs"] if d.get("name") == "jr" else -1

    def triple(img, cand, k0):
        """the call form starting at index k0 among the candidate indices: (k0, k1, k2, target) or None"""
        r = save_reg(img.w[k0])
        if r < 0:
            return None
        for k1 in cand:
            if k0 < k1 <= k0 + 8 and jal_tgt(img.w[k1]) >= 0:
                for k2 in cand:
                    if k1 < k2 <= k0 + 8 and jr_reg(img.w[k2]) == r:
                        return (k0, k1, k2, jal_tgt(img.w[k1]))
                return None
        return None
    # the unknown has the call form, the reference the tail jump
    for j0 in xu:
        t = triple(iu, xu, j0)
        if not t:
            continue
        a = anchor_r(j0)
        hit = [i for i in sorted(xr - rw) if a - 12 <= i <= a + 12 and j_tgt(ir.w[i]) == t[3]]
        if hit:
            uw |= {t[0], t[1], t[2]}
            rw.add(hit[0])
    # the unknown has the tail jump, the reference the call form
    xrs = sorted(xr - rw)
    for j0 in xu:
        if j0 in uw or j_tgt(iu.w[j0]) < 0:
            continue
        a = anchor_r(j0)
        for i0 in xrs:
            if not (a - 12 <= i0 <= a + 12):
                continue
            t = triple(ir, xrs, i0)
            if t and t[3] == j_tgt(iu.w[j0]):
                uw.add(j0)
                rw |= {t[0], t[1], t[2]}
                break
    return uw, rw


def geom_guarded(P, lay):
    """unaligned runs of the unknown that start with a test of a geometry-mode bit the front-end does not define (`lw rA, geom ; andi rA, rA, BIT ; beq rA, zero, END` where END is the first word after
    the run): code that runs only with that bit set, which the front-end declines (f3dex.c, the G_VTX / triangle guard). Iggy's Reckin' Balls' F3DEX.NoN 1.22 has 14 such words in its vertex loop
    (bit 0x4000). -> the U words"""
    iu = P.U.img
    out = set()
    for run in P.u_runs:
        if len(run) < 3 or any(P.status[j][0] != "X" for j in run):
            continue
        d0, d1, d2 = (isa.decode(iu.w[j]) for j in run[:3])
        if not (d0.get("name") == "lw" and d1.get("name") == "andi" and d2.get("name") == "beq"):
            continue
        addr = ((d0["imm"] + (F1_BASE29 if d0["rs"] == 29 else 0)) & 0xffff) if d0["rs"] in (0, 29) else -1
        bit = d1["imm"]
        if addr != lay["geom"] or d1["rs"] != d0["rt"] or d1["rt"] != d0["rt"] or bit == 0 or (bit & (bit - 1)) or (bit & F1_GEOM_DEF):
            continue
        if d2["rs"] != d0["rt"] or d2["rt"] != 0:
            continue
        end = run[-1] + 1
        tgt = (iu.pc[run[2]] + 4 + 4 * d2["off"]) & 0xfff
        if end >= iu.n or iu.seg[end] != iu.seg[run[0]] or iu.pc[end] != tgt or end not in P.pu:
            continue
        out |= set(run)
    return out


def ov0_span(I):
    """(text offset, bytes in the 4 KiB image) of overlay 0, the loop head code that the microcode loads to IMEM 0 (descriptor at DMEM 8), or None when the data has no such descriptor"""
    d = I.data
    if len(d) < 16:
        return None
    off, b = struct.unpack(">II", d[8:16])
    ln = ((b >> 16) & 0xfff) + 1
    if (b & 0xfff) != 0 or not 0x800 <= off < 0x1000 or ln > 0x100 or (off & 3):
        return None
    return off, min(ln, 0x1000 - off)


def tail_cut(P):
    """The image is the first 4 KiB of the text, and overlay 0 sits at a text offset that differs between builds: what follows it in the image is the start of overlay 1, of which each build's image
    holds another amount (none of it runs at the image's pcs), and a late overlay 0 is itself cut short. Past the part of overlay 0 that both images hold nothing is compared:
    -> (the unknown's word indices, the reference's word indices) that are not judged"""
    su, sr = ov0_span(P.U), ov0_span(P.R)
    if su is None or sr is None:
        return frozenset(), frozenset()
    shared = min(su[1], sr[1])
    return frozenset(range((su[0] + shared) >> 2, 1024)), frozenset(range((sr[0] + shared) >> 2, 1024))


def shared_gaps(prim, order, xr):
    """Reference-only words of the primary reference that another reference lacks in the same place: a run (under 16 words) between two words that the unknown has next to each other, and that
    some other reference has next to each other too (nops aside). The unknown's code there is that registered build's, not the primary's with something missing (G_POPMTX's stale-flag store,
    G_PERSPNORMALIZE's handler, the near-plane code of the NoN builds). -> the set of those reference words"""
    R, U = prim.R.img, prim.U.img
    out = set()
    runs = []
    for i in sorted(xr):
        if runs and runs[-1][-1] == i - 1:
            runs[-1].append(i)
        else:
            runs.append([i])

    def only_nops(img, lo, hi):
        return hi > lo and all(img.w[k] == 0 for k in range(lo + 1, hi))
    for run in runs:
        if len(run) >= 16:
            continue
        lo, hi = run[0] - 1, run[-1] + 1
        while lo >= 0 and lo not in prim.pr and R.w[lo] == 0:
            lo -= 1
        while hi < R.n and hi not in prim.pr and R.w[hi] == 0:
            hi += 1
        if lo < 0 or hi >= R.n or lo not in prim.pr or hi not in prim.pr or R.seg[lo] != R.seg[hi]:
            continue
        a, b = prim.pr[lo], prim.pr[hi]
        if not only_nops(U, a, b):
            continue
        for P in order:
            if P is prim or a not in P.pu or b not in P.pu:
                continue
            if only_nops(P.R.img, P.pu[a], P.pu[b]):
                out.update(run)
                break
    return out


def derive_f1(U, refs):
    """The F3DEX 1.x derivation (docs/ucode-derive.md, "F3DEX 1.x records that run"): the record of struct f3dex1_build from the alignment with the registered builds."""
    res = ResultV()
    prs = {R.name: F2.Pairing(R, U) for R in refs}
    order = sorted(prs.values(), key=lambda P: (len(P.x_set()), len(P.xr), -len(P.pr)))
    expl = {P.R.name: {j for j in range(U.img.n) if P.status[j][0] != "X"} for P in order}
    undecided = []
    flags = {}
    # dlx: the words that only references of one value explain (the F3DLX triangle code and flush differ in hundreds of words)
    g = {0: set(), 1: set()}
    for P in order:
        g[P.R.rec.flags["dlx"]] |= expl[P.R.name]
    ev0, ev1 = len(g[0] - g[1]), len(g[1] - g[0])
    res.flag_evidence["dlx"] = (ev0, ev1)
    hi, lo = max(ev0, ev1), min(ev0, ev1)
    if hi >= 8 and hi >= 4 * lo:
        flags["dlx"] = 1 if ev1 > ev0 else 0
    else:
        flags["dlx"] = order[0].R.rec.flags["dlx"]
        undecided.append("dlx")
        res.notes.append("dlx: the evidence (%d / %d words) does not decide it; taken from the best reference" % (ev0, ev1))
    # non: read from the text. The NoN vertex code masks the near-plane bit off one vertex's flags (`andi rX, rY, 0x703`; the others use 0x707 only) and adds the signs of w
    # (`andi rX, rX, 0x8000 ; srl rX, rX, 13` and `... srl 9`); both signatures, or neither (and a 0x707 mask), decide it; anything else leaves it undecided (NONE)
    dec = [isa.decode(w) for w in U.img.w]
    n703 = sum(1 for d in dec if d.get("name") == "andi" and d["imm"] == 0x703)
    n707 = sum(1 for d in dec if d.get("name") == "andi" and d["imm"] == 0x707)
    nsign = sum(1 for q in range(1, len(dec)) if dec[q].get("name") == "srl" and dec[q]["sa"] in (9, 13) and dec[q]["rd"] == dec[q]["rt"] and dec[q - 1].get("name") == "andi"
                and dec[q - 1]["imm"] == 0x8000 and dec[q - 1]["rt"] == dec[q]["rt"])
    res.flag_evidence["non"] = (n707, n703, nsign)
    if n703 and nsign >= 2:
        flags["non"] = 1
    elif not n703 and not nsign and n707:
        flags["non"] = 0
    else:
        flags["non"] = order[0].R.rec.flags["non"]
        undecided.append("non")
        res.notes.append("non: the text has %d near-plane masks 0x703, %d masks 0x707 and %d w-sign shifts: no consistent NoN or non-NoN vertex code; taken from the best reference" % (n703, n707, nsign))
    # the primary reference: the one that leaves the fewest words unexplained, after the composite (its unaligned words that the others explain) and counting its own words the unknown lacks
    # (a reference of the other NoN value has 8 words of NoN code the unknown lacks, or the unknown 8 that the reference lacks, which the composite gives to a NoN reference)
    cuts = {P.R.name: tail_cut(P) for P in order}

    def composite(prim):
        cur = set(prim.x_set()) - cuts[prim.R.name][0]
        pool = [P for P in order if P is not prim]
        contrib = {}
        while cur and pool:
            best = max(pool, key=lambda P: len(cur & expl[P.R.name]))
            n = len(cur & expl[best.R.name])
            if n == 0:
                break
            contrib[best.R.name] = n
            cur -= expl[best.R.name]
            pool.remove(best)
        return cur, contrib

    def cost(P):
        cur, _ = composite(P)
        nxr = sum(1 for i in P.xr if i not in cuts[P.R.name][1] and (i not in P.hunk_of_r or any(j in cur for j in P.hunk_of_r[i])))
        return len(cur) + nxr
    costs = [cost(P) for P in order]
    prim = order[min(range(len(order)), key=lambda q: (costs[q], q))]
    order1 = [prim] + [P for P in order if P is not prim]
    flags["rej1"] = 0
    if prim.R.rec.flags.get("rej1", 0):                # (the variants from the text: the primary's are a reference's, and the composite explains the words of the other one)
        flags["rej1"] = REJ1 | (0 if REJ1_W_TEXF in U.img.w else REJ1_TEXF0) | (0 if REJ1_W_FLAT in U.img.w else REJ1_FLAT1) | (REJ1_LP if REJ1_W_LP in U.img.w else 0)
    if flags["rej1"]:                       # (a 1.x Rej primary: its vertex and triangle code has neither the NoN nor the F3DLX signatures; the attributes are its)
        for k in ("non", "dlx"):
            flags[k] = prim.R.rec.flags[k]
            if k in undecided:
                undecided.remove(k)
                res.notes = [n for n in res.notes if not n.startswith(k + ":")]
    res.primary, res.prs, res.prim = prim.R.name, prs, prim
    cur, res.contrib = composite(prim)
    # the record: knobs (layout, reject mask), the constants and pcs, the flags
    rec = RecV("f3dex1", "(derived)")
    merged = F2.merge_knobs(order1)
    res.merged = merged
    for k, (v, kind) in prim.R.rec.num.items():
        if kind in ("addr", "mask"):
            rec.num[k] = (merged[k][0] if k in merged else v, kind)
            if k not in merged and v >= 0x10:
                res.unanchored.append((k, v, 0))
        elif kind == "const":
            rec.num[k] = (v, kind)
    lay = {k[4:]: v for k, (v, kind) in rec.num.items() if k.startswith("lay.")}
    targets = u_table_targets(U, lay)
    res.how = {}
    for k in F1_PC_FIELDS[1:]:
        v = 0
        for P in order1:
            pr = P.R.rec.num["pc." + k][0]
            if not pr:
                continue
            m = F2.map_pc(P, pr)
            if m is not None and m > 0 and (k == "head" or m in targets):
                v = m
                res.how["pc." + k] = P.R.name
                break
        rec.num["pc." + k] = (v, "pc")
    # culldl_off: the index form looks the two vertex numbers up in the vertex table (`lhu rX, vtab(rY)` in the handler's first words); the 0.95 form uses byte offsets
    cpc = rec.num["pc.culldl"][0]
    if cpc and not flags["rej1"]:
        ws = [U.img.w[U.img.idx_text(cpc) + q] for q in range(8) if U.img.idx_text(cpc) + q < U.img.n]
        flags["culldl_off"] = 0 if any(isa.decode(w).get("name") == "lhu" and isa.decode(w)["rs"] != 0 and (isa.decode(w)["imm"] & 0xffff) == lay["vtab"] for w in ws) else 1
    else:
        flags["culldl_off"] = prim.R.rec.flags["culldl_off"]
    for k in F1_FLAGS:
        rec.flags[k] = flags[k]
    rec.load_key = L.fnv(U.uc.text_b, 0xf48)
    res.rec = rec
    res.conflicts = dict(prim.conflict)
    # known equivalent rewrites and guarded features
    uw, rw = tail_calls(prim)
    gw = geom_guarded(prim, lay)
    for j in uw:
        cur.discard(j)
    res.waived = {j: "tail call" for j in uw}
    res.near = {}
    for j in gw:
        if j in cur:
            cur.discard(j)
            res.near[j] = "geom-guarded"
    res.x = {j: prim.status[j][1] for j in cur}
    res.xr = {i: v for i, v in prim.xr.items() if i not in rw and i not in cuts[prim.R.name][1]}
    res.shared = shared_gaps(prim, order, {i for i in res.xr if i not in prim.hunk_of_r})
    res.xr = {i: v for i, v in res.xr.items() if i not in res.shared}
    xr = {i: "extra" for i in res.xr if i not in prim.hunk_of_r or any(j in res.x for j in prim.hunk_of_r[i])}
    runs = []
    for i in sorted(xr):
        if runs and runs[-1][-1] == i - 1:
            runs[-1].append(i)
        else:
            runs.append([i])
    for run in runs:
        if len(run) < 16:
            for i in run:
                xr[i] = "deleted"
    res.xr_res = xr
    res.undecided = undecided
    trouble = bool(prim.conflict or prim.ambig)
    if trouble:
        res.notes.append("a constant or address of the record is read differently at different places: %s" % dict(prim.conflict, **prim.ambig))
    res.trouble = trouble
    res.verdict = "NONE" if (res.x or any(c == "deleted" for c in xr.values()) or undecided or trouble) else ("NEAR" if (xr or res.near) else "EXACT")
    return res
