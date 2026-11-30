/*
 * arMLEt - hle_rogue.c: Factor 5's first microcode (Star Wars: Rogue Squadron; docs/ucode-indy.md has the family, hle_fac5.h what it shares with Indiana Jones')
 *
 * The command loop in C on the real DMEM: the list chunks, the RDP commands and their flush (after every command here), the list calls, the other-mode and state commands, the
 * matrices, the vertices, the triangle commands, the terrain patches and the sprites. Not the microcode's bits everywhere (the plain triangle kernel, the patches after armN64's
 * reading): judged by its pictures against the reference and by its cost on the handhelds (docs/testing.md). What is left on the microcode's own code (fac5_interp): the start and the
 * end of a task and a triangle that needs the clipper. HLE_ROGUE_JIT=1 leaves every task to the JIT (a comparison aid); HLE_ROGUE_NOTRI / NOVTX / NOPATCH / NOSPRITE put one kind of
 * command back on the microcode's code (development).
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hle.h"
#include "hle_fx.h"
#include "hle_fac5.h"

#ifdef ARMLET_NATIVE


/* pcs of the handlers, as the tables at DMEM 214 (class 0) and 100 (classes 1 and 2) hold them */
enum { H_NOP = 0x0d8, H_NEXT = 0x0e0, H_DL = 0x2a0, H_BRANCH = 0x2b8, H_END = 0x2c4, H_MASK_H = 0x2e4, H_MASK_L = 0x2ec, H_OTHER_H = 0x2fc, H_OTHER_L = 0x304,
       H_GSET = 0x350, H_GCLR = 0x35c, H_TEXTURE = 0x370, H_MOVEWORD = 0x390, H_VTX = 0x5b4, H_PATCH = 0x5ac, H_SPRITE = 0x5a4, H_MTX = 0x504, H_COLS = 0x4f0, H_VEC = 0x4d4, MTX_MV = 0x5d0, MTX_P = 0x590, POS = 0x280, MTX = 0x610, H_TRI1 = 0x46c, H_TRI2 = 0x484, VREC = 0x670, COLS = 0xb70, SORT = 0xaa, STAGE = 0x280, PC_EXIT = 0x0e8, RA_TAIL = 0x10d8, RA_HEAD = 0x090, RA_LOOP = 0x1088, R_S8 = 30, R_RA = 31, SIG0 = 0x80, POLL_LIMIT = 30000 };
static const struct fac5_layout l_lay = { .head = 0x090, .cmd_lo = 0x170, .cmd_hi = 0x278, .chunk_len = 271, .out_lo = 0xd60, .stack = 0x650 };

struct rogue {
    struct fac5 g;
    struct fac5_layout lay;             /* (l_lay with the addresses that hang on the pointer block) */
    int trace, notri, novtx, nopatch, nosprite;
    unsigned ncmd;
};
#define REG(f, n) ((f)->g.c->r[n])

/* an other-mode command: the word at pb + 12 (high) or + 16 (low) becomes (word & keep) | w1, and the pair goes out as the RDP's command */
static int other_mode(struct rogue *f, unsigned hi, uint32_t keep, uint32_t w1)
{
    struct hle_task *t = f->g.t;
    unsigned a = f->g.pb + (hi ? 12 : 16);
    uint32_t s0 = REG(f, FAC5_S0);
    hle_st32(t, a, (hle_dm32(t, a) & keep) | w1);
    hle_st32(t, s0, hle_dm32(t, f->g.pb + 12));
    hle_st32(t, s0 + 4, hle_dm32(t, f->g.pb + 16));
    REG(f, FAC5_S0) = s0 + 8;
    REG(f, R_RA) = REG(f, R_S8) = RA_TAIL;
    return fac5_flush(&f->g);
}

/* ---- the triangle commands (0xbf, pc 0x46c: one; 0xb4, pc 0x484: two, (a, b, c) and (a, c, d)) -------------------------------------------------------------------------------- */
/* The command carries the records' addresses (w1: three or four fields of 8 bits x 8, from 0x670), a word of four byte offsets into the colour table at 0xb70 and, textured (w0 bit 1), 16
 * bytes of texture coordinates. pc 0x3a8: with fog (geometry bit 16) the records' fog bytes go into the alpha bytes of the table's entries first; each record gets its colour word and,
 * textured, its coordinates scaled by the two scale vectors of the state (pb + 72 the fraction, pb + 64 the integer part). Then the triangle code (pc 0x7f0), shared with Indiana Jones'
 * (fac5_tri_kernel), and the flush. A triangle that needs the clipper is not drawn here: the command runs on the microcode's own code then (-1, before anything is changed). */
static inline uint32_t ld32b(const struct hle_task *t, unsigned a)
{
    return (uint32_t)hle_dm8(t, a) << 24 | (uint32_t)hle_dm8(t, a + 1) << 16 | (uint32_t)hle_dm8(t, a + 2) << 8 | hle_dm8(t, a + 3);
}

static int tri_flags(const struct hle_task *t, unsigned a, unsigned b, unsigned c)     /* 0: drawn without the clipper, 1: rejected, 2: clipped */
{
    unsigned fa = hle_dm16(t, a + 36), fb = hle_dm16(t, b + 36), fc = hle_dm16(t, c + 36);
    if (fa & fb & fc & 0x7070)
        return 1;
    return ((fa | fb | fc) & 0x4343) ? 2 : 0;
}

static int rogue_tri(struct rogue *f, unsigned t3, unsigned t4, unsigned t5, unsigned ra)
{
    struct hle_task *t = f->g.t;
    unsigned a[3] = { t3, t4, t5 }, len = 0;
    struct f3d_tri_in ti;
    struct f3d_vtx v[3];
    uint8_t cmd[0xc0];
    int rc;
    if (tri_flags(t, t3, t4, t5))
        return HLE_OK;                                  /* (rejected: back to the caller; a clipped one does not get here) */
    REG(f, R_S8) = ra;
    rc = fac5_tri_kernel(t, a, hle_dm32(t, f->g.pb + 52), hle_dm16(t, f->g.pb + 62), hle_dm8(t, f->g.pb + 58), SORT, STAGE, &ti, v, cmd, &len);
    if (rc < 0)
        return HLE_DECLINE;
    if (rc == F3D_TRI_OK)
        fac5_emit(&f->g, cmd, len);
    return HLE_OK;
}

/* A command on the microcode's own code (the patches' and the clipper's overlays) reaches the triangle code by itself: at its entry (pc 0x7f0, the flag tests) and behind them
 * (pc 0x828) the C code takes over and returns where the code would. A triangle for the clipper goes on in the code. */
enum { PC_TRI = 0x7f0, PC_DRAW = 0x828 };
static int tri_hook(void *ctx, unsigned pc)
{
    struct rogue *f = (struct rogue *)ctx;
    struct hle_task *t = f->g.t;
    unsigned a[3] = { REG(f, 11) & 0xfff, REG(f, 12) & 0xfff, REG(f, 13) & 0xfff }, len = 0, k;
    struct f3d_tri_in ti;
    struct f3d_vtx v[3];
    uint8_t cmd[0xc0];
    int rc;
    for (k = 0; k < 3; k++)
        if (a[k] + 40 > 0x1000)
            return HLE_STOP;
    if (pc == PC_TRI) {
        int fl = tri_flags(t, a[0], a[1], a[2]);
        if (fl == 2)
            return HLE_STOP;
        if (fl == 1) {
            f->g.c->pc = REG(f, R_RA) & 0xffc;
            return HLE_OK;
        }
    }
    REG(f, R_S8) = REG(f, R_RA);
    rc = fac5_tri_kernel(t, a, hle_dm32(t, f->g.pb + 52), hle_dm16(t, f->g.pb + 62), hle_dm8(t, f->g.pb + 58), SORT, STAGE, &ti, v, cmd, &len);
    if (rc < 0)
        return HLE_DECLINE;
    REG(f, 11) = a[ti.ord[0]];
    REG(f, 12) = a[ti.ord[1]];
    REG(f, 13) = a[ti.ord[2]];
    if (rc == F3D_TRI_OK)
        fac5_emit(&f->g, cmd, len);
    f->g.c->pc = REG(f, R_S8) & 0xffc;
    return HLE_OK;
}

static int rogue_interp(struct rogue *f)
{
    static uint8_t stops[1024];
    stops[PC_TRI >> 2] = stops[PC_DRAW >> 2] = (uint8_t)!f->notri;
    return fac5_interp_hooked(&f->g, 4, stops, tri_hook, f);
}

static int rogue_tri_cmd(struct rogue *f, uint32_t w0, uint32_t w1, unsigned s1, int quad)
{
    struct hle_task *t = f->g.t;
    const struct fac5_layout *L = f->g.L;
    uint32_t pb = f->g.pb;
    unsigned off = s1 - L->cmd_lo, tex = (w0 >> 1) & 1, len = tex ? 32 : 16, k;
    unsigned t3 = VREC + ((w1 >> 13) & 0x7f8), t4 = VREC + ((w1 >> 5) & 0x7f8), t5 = VREC + ((w1 << 3) & 0x7f8), t7 = quad ? VREC + ((w1 >> 21) & 0x7f8) : 0;
    uint32_t idx, c3, c4, c5, c7;
    unsigned i3, i4, i5, i7;
    int rc;
    uint16_t (*vr)[8], (*fl)[16];
    if (s1 + len > L->cmd_hi)
        return hle_decline(t, "a triangle command across the end of a chunk");
    if (tri_flags(t, t3, t4, t5) == 2 || (quad && tri_flags(t, t3, t5, t7) == 2) || !hle_vview(t, &vr, &fl))
        return -1;
    idx = fac5_chunk_word(&f->g, off + 8);
    i7 = idx >> 24;                                     /* (the bytes of the word: d, a, b, c) */
    i3 = (idx >> 16) & 255;
    i4 = (idx >> 8) & 255;
    i5 = idx & 255;
    if (hle_dm16(t, pb + 52) & 1) {                     /* fog */
        unsigned f3 = hle_dm8(t, t3 + 19), f4 = hle_dm8(t, t4 + 19), f5 = hle_dm8(t, t5 + 19), f7 = hle_dm8(t, t7 + 19);
        hle_st8(t, COLS + 3 + i3, (uint8_t)f3);
        hle_st8(t, COLS + 3 + i4, (uint8_t)f4);
        hle_st8(t, COLS + 3 + i5, (uint8_t)f5);
        if (w0 & 4)
            hle_st8(t, COLS + 3 + i7, (uint8_t)f7);
    }
    c3 = ld32b(t, COLS + i3);
    c4 = ld32b(t, COLS + i4);
    c5 = ld32b(t, COLS + i5);
    c7 = ld32b(t, COLS + i7);
    hle_st32(t, t3 + 16, c3);
    hle_st32(t, t4 + 16, c4);
    if (tex) {                                          /* v2 = clamp((frac * st + (int * st << 16)) >> 16), the registers as the code leaves them */
        for (k = 0; k < 8; k++) {
            int32_t st = (int16_t)(fac5_chunk_word(&f->g, off + 16 + 4 * (k >> 1)) >> (k & 1 ? 0 : 16));
            uint32_t fr = hle_dm16(t, pb + 72 + 2 * (k & 3));
            int32_t in = (int16_t)hle_dm16(t, pb + 64 + 2 * (k & 3));
            int64_t acc = (int64_t)fr * st + (((int64_t)in * st) << 16), r = acc >> 16;
            vr[0][k] = (uint16_t)fr;
            vr[1][k] = (uint16_t)in;
            vr[3][k] = (uint16_t)((int64_t)fr * st);
            vr[2][k] = (uint16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
        hle_st16(t, t3 + 20, vr[2][0]);
        hle_st16(t, t3 + 22, vr[2][1]);
        hle_st16(t, t4 + 20, vr[2][2]);
        hle_st16(t, t4 + 22, vr[2][3]);
        hle_st16(t, t5 + 20, vr[2][4]);
        hle_st16(t, t5 + 22, vr[2][5]);
    }
    hle_st32(t, t5 + 16, c5);
    REG(f, FAC5_S1) = s1 + len;
    if (quad) {
        hle_st32(t, t7 + 16, c7);
        hle_st16(t, t7 + 20, vr[2][6]);                 /* (whatever v2 holds when the command has no coordinates) */
        hle_st16(t, t7 + 22, vr[2][7]);
        hle_st16(t, pb + 84, (uint16_t)t3);
        hle_st16(t, pb + 86, (uint16_t)t5);
        hle_st16(t, pb + 88, (uint16_t)t7);
        if ((rc = rogue_tri(f, t3, t4, t5, 0x4b0)) != HLE_OK)
            return rc;
        REG(f, R_RA) = REG(f, R_S8) = 0x4b8;
        if ((rc = fac5_flush(&f->g)) != HLE_OK)
            return rc;
        if ((rc = rogue_tri(f, t3, t5, t7, 0x4cc)) != HLE_OK)
            return rc;
    } else if ((rc = rogue_tri(f, t3, t4, t5, 0x47c)) != HLE_OK)
        return rc;
    REG(f, R_RA) = REG(f, R_S8) = RA_TAIL;
    return fac5_flush(&f->g);
}

/* ---- the vertex command (0x04, pc 0x5b4) --------------------------------------------------------------------------------------------------------------------------------------- */
/* (w0 & 1023) + 1 bytes from the address in w1 (not a segment address) go to DMEM 0x280, and (w0 >> 10) & 63 of the 8-byte positions there are transformed to the records at 0x670 by
 * the matrix at 0x610: Indiana Jones' transform without its offset vector (fac5_vertices), the viewport at pb + 32 / + 40, the screen limits at 0x60, the fog words at 0x160. More
 * vertices than the records below the output buffer hold: the command runs on the microcode's own code (-1). The registers a later command on that code may read from the transform
 * (the viewport, the matrix rows, the normalisation) are put into the register file. */
static void rogue_vctx(struct rogue *f, struct f3d_vctx *c)
{
    struct hle_task *t = f->g.t;
    uint32_t pb = f->g.pb;
    unsigned k;
    memset(c, 0, sizeof(*c));
    f3d_load_mtx(&c->mp, t->dmem, MTX, 0);
    for (k = 0; k < 4; k++) {
        c->vscale[k] = (int16_t)hle_dm16(t, pb + 32 + 2 * k);
        c->vtrans[k] = (int16_t)hle_dm16(t, pb + 40 + 2 * k);
        c->vsign[k] = 1;
    }
    c->lim[0] = c->lim[2] = 32767;
    c->lim[1] = (int16_t)hle_dm16(t, 0x62);
    c->lim[3] = (int16_t)hle_dm16(t, 0x66);
    c->persp = hle_dm16(t, pb + 62);
    c->clip_k = (int16_t)hle_dm16(t, 6);
    c->fog_wide = 1;
    for (k = 0; k < 5; k++)
        c->fogw[k] = (int16_t)hle_dm16(t, 0x160 + 2 * k);
    c->flags_variant = F3D_FLAGS_SM64;
    c->clip_acc = 1;
    c->geom = (hle_dm16(t, pb + 52) & 1) ? F3D_G_FOG : 0;
}

/* the registers the transform's prologue loads, for code of the microcode that runs later and reads them */
static void rogue_vregs(struct rogue *f, uint16_t (*vr)[8])
{
    struct hle_task *t = f->g.t;
    uint32_t pb = f->g.pb;
    unsigned k, r;
    for (k = 0; k < 8; k++) {
        vr[0][k] = hle_dm16(t, pb + 32 + 2 * (k & 3));
        vr[1][k] = hle_dm16(t, pb + 40 + 2 * (k & 3));
        for (r = 0; r < 8; r++)
            vr[8 + r][k] = hle_dm16(t, MTX + 8 * r + 2 * (k & 3));
    }
    vr[19][0] = hle_dm16(t, pb + 62);
}

static int rogue_vtx(struct rogue *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->g.t;
    unsigned n = (w0 >> 10) & 63, cnt = n ? n : 1;
    struct f3d_vctx c;
    uint16_t (*vr)[8], (*fl)[16];
    if (cnt > 42 || !hle_vview(t, &vr, &fl))
        return -1;
    hle_dma_read(t, POS, w1, w0 & 1023);
    f->g.last_list = 1;
    rogue_vctx(f, &c);
    REG(f, 11) = fac5_vertices(t, &c, cnt, POS, VREC, NULL);
    REG(f, R_S8) = RA_TAIL;
    REG(f, R_RA) = 0x6b8;
    rogue_vregs(f, vr);
    return HLE_OK;
}

/* ---- the terrain patches (0x05; the overlays 12 .. 36) -------------------------------------------------------------------------------------------------------------------------- */
/* Adapted from armN64's reading of them (src/hle.c f5Patch5, f5Patch3, f5Quad and their helpers; GPL-2.0, itself after GLideN64's F5Rogue.cpp), not from the code bit by bit: a 40-byte
 * command names heights (signed bytes, x 16) and colour words in RDRAM for a 5 x 5 or 3 x 3 grid, or carries the four corners of a quad. Edge options average two neighbours into a
 * point and add two triangles, weights pull points towards such an average; the grid's vertices (x and z stepped, y the height plus a base) go through the vertex command's transform
 * into the records from 0x670, get the colours and the texture coordinates of a regular lattice (scaled as a triangle command's), and the triangles are drawn back to front by their mean
 * screen depth. What the microcode leaves in DMEM besides the records (its scratch tables, the colour table entries it uses) is not reproduced. */
static void rg_havg(uint16_t *d, int a, int b, int to) { d[to] = (uint16_t)(int16_t)(((int16_t)d[a] + (int16_t)d[b]) >> 1); }
static void rg_cavg(uint32_t *c, int a, int b, int to)
{
    uint32_t r = 0;
    int k;
    for (k = 0; k < 32; k += 8)
        r |= ((((c[a] >> k) & 0xff) + ((c[b] >> k) & 0xff)) >> 1) << k;
    c[to] = r;
}
static void rg_hw(uint16_t *d, int a, int b, int to, uint16_t w)
{
    int32_t v = (int16_t)d[to] * (0x10000 - w) + ((((int16_t)d[a] + (int16_t)d[b]) * w) >> 1);
    d[to] = (uint16_t)(v >> 16);
}
static void rg_cw(uint32_t *c, int a, int b, int to, uint16_t w)
{
    uint32_t r = 0;
    int k;
    for (k = 0; k < 32; k += 8) {
        uint32_t v = ((c[to] >> k) & 0xff) * (0x10000u - w) + (((((c[a] >> k) & 0xff) + ((c[b] >> k) & 0xff)) * w) >> 1);
        r |= ((v >> 16) & 0xff) << k;
    }
    c[to] = r;
}
struct rg_tri { uint8_t v[3]; uint16_t opt; };          /* opt: an edge option's triangle (the list's direction test is always true for it) */
static void rg_opt(uint32_t param, uint32_t mask, uint32_t want, uint16_t *d, uint32_t *c, const int (*h)[3], const int (*col)[3], int pairs, const int (*tris)[3], int ntris,
                   struct rg_tri *tr, int *count)
{
    int i;
    if ((param & mask) != want)
        return;
    for (i = 0; i < pairs; i++) {
        rg_havg(d, h[i][0], h[i][1], h[i][2]);
        rg_cavg(c, col[i][0], col[i][1], col[i][2]);
    }
    (void)tris, (void)ntris, (void)tr, (void)count;       /* (the triangles are listed in the code's order by rg_grid_draw) */
}
static void rg_weight(uint16_t w, uint16_t *d, uint32_t *c, const int (*h)[3], const int (*col)[3], int pairs)
{
    int i;
    if (!w)
        return;
    for (i = 0; i < pairs; i++) {
        rg_hw(d, h[i][0], h[i][1], h[i][2], w);
        rg_cw(c, col[i][0], col[i][1], col[i][2], w);
    }
}

static int tri_hook(void *ctx, unsigned pc);

/* one triangle of records: rejected, drawn, or (the clipper) the microcode's own code from the triangle routine's entry, with its draws taken back by tri_hook */
static int rg_draw(struct rogue *f, unsigned ia, unsigned ib, unsigned ic)
{
    struct hle_task *t = f->g.t;
    struct hle_cpu *c = f->g.c;
    unsigned a = VREC + 40 * ia, b = VREC + 40 * ib, d = VREC + 40 * ic, n = 0;
    int fl = tri_flags(t, a, b, d), rc;
    static uint8_t stops[1024];
    if (fl == 1)
        return HLE_OK;
    if (fl == 0) {
        if ((rc = rogue_tri(f, a, b, d, RA_TAIL)) != HLE_OK)
            return rc;
        REG(f, R_RA) = REG(f, R_S8) = RA_TAIL;
        return fac5_flush(&f->g);
    }
    stops[PC_DRAW >> 2] = 1;
    REG(f, 11) = a;
    REG(f, 12) = b;
    REG(f, 13) = d;
    REG(f, 15) = a;
    REG(f, R_RA) = RA_TAIL;
    c->pc = PC_TRI;
    c->steps = 0;
    f->g.last_list = 1;
    for (;;) {
        c->stop_pc = RA_TAIL & 0xffc;
        c->stop_set = stops;
        rc = hle_rsp_run(t, c);
        c->stop_set = NULL;
        if (rc != HLE_STOP)
            return rc == HLE_OK ? hle_decline(t, "the task ended inside the clipper") : rc;
        if (c->pc == (RA_TAIL & 0xffc))
            break;
        rc = tri_hook(f, c->pc);
        if (rc != HLE_OK && rc != HLE_STOP)
            return rc;
        if (++n > 64)
            return hle_decline(t, "a clipped triangle that does not end");
        c->steps = 0;
    }
    REG(f, R_RA) = REG(f, R_S8) = RA_TAIL;
    return fac5_flush(&f->g);
}

/* the grid's or the quad's vertices are in pos[]: transformed into the records, coloured, given their texture coordinates; then the triangles, the deepest first */
static int rg_finish(struct rogue *f, const struct f3d_vin *pos, unsigned nv, const uint32_t *col, const uint32_t *st, struct rg_tri *tr, int ntri, int dir0)
{
    struct hle_task *t = f->g.t;
    struct f3d_vctx c;
    uint16_t (*vr)[8], (*fl)[16];
    unsigned k;
    int i, rc, dir;
    if (!hle_vview(t, &vr, &fl))
        return -1;
    for (k = 0; k < nv; k++)
        hle_st32(t, VREC + 40 * k + 16, col[k]);
    rogue_vctx(f, &c);
    fac5_vertices(t, &c, nv, 0, VREC, pos);
    rogue_vregs(f, vr);
    for (k = 0; k < nv; k++) {                          /* (the lattice's coordinates as they are: against the microcode's output they are not scaled by the state's texture scales) */
        hle_st16(t, VREC + 40 * k + 20, (uint16_t)(st[k] >> 16));
        hle_st16(t, VREC + 40 * k + 22, (uint16_t)st[k]);
    }
    /* The order (overlays 28 and 32, read from the code): each triangle's key is the sum of its corners' screen z times the constant at DMEM 0x74 (a third), as the code's VMUDM / VMADM
     * leave it; the triangles go one by one into a doubly linked list, the search starting at the node put in last: towards the head while the keys there are smaller, else away from
     * it past the keys that are not smaller (the command's direction bit turns the tests of the walks, not the first one, around), and the list is drawn from its head. */
    if (dir0 < 0) {                                     /* the quad: its two triangles; (0, 1, 3) first when the third corner's screen z (its integer part) is beyond the second's, found against the microcode's output */
        int first = (int16_t)hle_dm16(t, VREC + 40 * 2 + 28) > (int16_t)hle_dm16(t, VREC + 40 * 1 + 28) ? 0 : 1;
        if ((rc = rg_draw(f, tr[first].v[0], tr[first].v[1], tr[first].v[2])) != HLE_OK || (rc = rg_draw(f, tr[!first].v[0], tr[!first].v[1], tr[!first].v[2])) != HLE_OK)
            return rc;
        return HLE_OK;
    }
    {
        uint8_t A[72], B[72], ord[72];
        int16_t key[72];
        unsigned head = 0, gp = 0, n, x, a0, K = hle_dm16(t, 0x74);
        for (i = 0; i < ntri && i < 70; i++) {
            int64_t acc = 0;
            int v;
            for (k = 0; k < 3; k++)
                acc += (int64_t)(int16_t)hle_dm16(t, VREC + 40 * tr[i].v[k] + 28) * (int64_t)K;
            acc >>= 16;
            v = acc > 32767 ? 32767 : acc < -32768 ? -32768 : (int)acc;
            x = (unsigned)i + 1;                        /* (node numbers from 1: 0 is the end of a chain) */
            dir = tr[i].opt ? 0x670 : dir0;             /* (the option triangles go in with the register that holds the direction bit reused as a pointer, 0x670: the walks' tests are true whatever the keys) */
            if (!gp) {
                A[x] = B[x] = 0;
                head = x;
            } else if (key[gp] < v) {                   /* towards the head */
                for (;;) {
                    a0 = B[gp];
                    if (!a0) {                          /* in front of the head */
                        A[x] = (uint8_t)gp;
                        B[x] = 0;
                        B[gp] = (uint8_t)x;
                        head = x;
                        break;
                    }
                    gp = a0;
                    if (!(((int)(key[gp] < v)) ^ dir)) {        /* behind gp */
                        a0 = A[gp];
                        B[x] = (uint8_t)gp;
                        A[gp] = (uint8_t)x;
                        A[x] = (uint8_t)a0;
                        if (a0)
                            B[a0] = (uint8_t)x;
                        break;
                    }
                }
            } else {                                    /* away from the head */
                for (;;) {
                    a0 = A[gp];
                    if (!a0) {                          /* at the end */
                        B[x] = (uint8_t)gp;
                        A[gp] = (uint8_t)x;
                        A[x] = 0;
                        break;
                    }
                    gp = a0;
                    if (((int)(key[gp] < v)) ^ dir) {   /* in front of gp */
                        a0 = B[gp];
                        A[x] = (uint8_t)gp;
                        B[x] = (uint8_t)a0;
                        B[gp] = (uint8_t)x;
                        if (a0)
                            A[a0] = (uint8_t)x;
                        else
                            head = x;
                        break;
                    }
                }
            }
            key[x] = (int16_t)v;
            gp = x;
        }
        for (n = 0, x = head; x && n < 70; x = A[x])
            ord[n++] = (uint8_t)(x - 1);
        for (i = 0; i < (int)n; i++)
            if ((rc = rg_draw(f, tr[ord[i]].v[0], tr[ord[i]].v[1], tr[ord[i]].v[2])) != HLE_OK)
                return rc;
    }
    return HLE_OK;
}

static unsigned rg_grid(const uint32_t *p, int step, const uint16_t *h, struct f3d_vin *pos)
{
    uint16_t s = (uint16_t)p[9], y0 = (uint16_t)((p[8] & 0xffff) << 4), x0 = (uint16_t)(p[8] >> 16), z0 = (uint16_t)(p[9] >> 16), x = 0;
    unsigned n = 0;
    int col, row;
    for (col = 0; col < step; col++, x = (uint16_t)(x + s)) {
        uint16_t z = 0;
        for (row = 0; row < step * (step - 1) + 1; row += step, z = (uint16_t)(z + s), n++) {
            pos[n].x = (int16_t)(uint16_t)(x + x0);
            pos[n].y = (int16_t)(uint16_t)(h[(col + row) ^ 1] + y0);
            pos[n].z = (int16_t)(uint16_t)(z + z0);
        }
    }
    return n;
}

/* the triangles in the order the code puts them into its list: the cells row by row, two each, (i, i + step, i + step + 1) and (i, i + step + 1, i + 1); then the edge options
 * (bytes 2, 3, 0, 1 of the command's second word, each taken when it is not the grid's type: 0 for 5 x 5, 1 for 3 x 3) with their one or two triangles */
static int rg_grid_draw(struct rogue *f, const uint32_t *p, int step, const uint16_t *h, const uint32_t *cd)
{
    static const uint8_t opt5[4][2][3] = { { { 0, 10, 5 }, { 10, 20, 15 } }, { { 4, 9, 14 }, { 14, 19, 24 } }, { { 0, 1, 2 }, { 2, 3, 4 } }, { { 20, 22, 21 }, { 22, 24, 23 } } };
    static const uint8_t opt3[4][3] = { { 0, 6, 3 }, { 2, 5, 8 }, { 0, 1, 2 }, { 6, 8, 7 } };
    static const uint8_t sh[4] = { 8, 0, 24, 16 };
    struct f3d_vin pos[26];                             /* (the transform takes pairs: one more behind an odd count) */
    uint32_t col[25], st[25];
    struct rg_tri tr[72];
    uint16_t tex = (uint16_t)p[7];
    unsigned nv, type = step == 3, o;
    int i, j, k = 0, count = 0;
    memset(pos, 0, sizeof(pos));
    nv = rg_grid(p, step, h, pos);
    for (i = 0; i < step; i++)
        for (j = 0; j < step; j++)
            col[k++] = cd[i + j * step];
    k = 0;
    for (i = 0; i < step; i++) {
        uint32_t w = (uint32_t)(uint16_t)(tex * i) << 16 | (uint16_t)(tex * (step - 1));
        for (j = 0; j < step; j++, w -= tex)
            st[k++] = w;
    }
    for (i = 0; i < step - 1; i++)
        for (j = 0; j < step - 1; j++) {
            unsigned v = (unsigned)(i * step + j);
            tr[count].opt = 0, tr[count].v[0] = (uint8_t)v, tr[count].v[1] = (uint8_t)(v + step), tr[count].v[2] = (uint8_t)(v + step + 1), count++;
            tr[count].opt = 0, tr[count].v[0] = (uint8_t)v, tr[count].v[1] = (uint8_t)(v + step + 1), tr[count].v[2] = (uint8_t)(v + 1), count++;
        }
    for (o = 0; o < 4; o++) {
        if (((p[1] >> sh[o]) & 255) == type)
            continue;
        for (i = 0; i < (type ? 1 : 2); i++, count++) {
            const uint8_t *q = type ? opt3[o] : opt5[o][i];
            tr[count].opt = 1, tr[count].v[0] = q[0], tr[count].v[1] = q[1], tr[count].v[2] = q[2];
        }
    }
    return rg_finish(f, pos, nv, col, st, tr, count, (int)((p[0] >> 8) & 1));
}

static inline unsigned rd8b(const struct hle_task *t, uint32_t a) { return (hle_rd32(t, a & ~3u) >> (24 - 8 * (a & 3))) & 255; }

static int rogue_patch(struct rogue *f, unsigned s1)
{
    struct hle_task *t = f->g.t;
    unsigned off = s1 - f->g.L->cmd_lo, mode, sub;
    uint32_t p[10];
    struct rg_tri tr[64];
    int count = 0, i, k, rc;
    if (s1 + 40 > f->g.L->cmd_hi)
        return -1;
    for (i = 0; i < 10; i++)
        p[i] = fac5_chunk_word(&f->g, off + 4 * (unsigned)i);
    mode = (p[0] >> 8) & 255;
    sub = p[0] & 255;
    if (mode == 0 && sub == 0) {
        static const int o1h[2][3] = { { 1, 3, 0 }, { 3, 5, 2 } }, o1c[2][3] = { { 0, 2, 1 }, { 2, 4, 3 } }, o1t[2][3] = { { 0, 10, 5 }, { 10, 20, 15 } };
        static const int o2h[2][3] = { { 21, 23, 20 }, { 23, 25, 22 } }, o2c[2][3] = { { 20, 22, 21 }, { 22, 24, 23 } }, o2t[2][3] = { { 4, 9, 14 }, { 14, 19, 24 } };
        static const int o3h[2][3] = { { 1, 11, 4 }, { 11, 21, 14 } }, o3c[2][3] = { { 0, 10, 5 }, { 10, 20, 15 } }, o3t[2][3] = { { 0, 1, 2 }, { 2, 3, 4 } };
        static const int o4h[2][3] = { { 5, 15, 8 }, { 15, 25, 18 } }, o4c[2][3] = { { 4, 14, 9 }, { 14, 24, 19 } }, o4t[2][3] = { { 22, 24, 23 }, { 20, 22, 21 } };
        static const int w5h[8][3] = { { 1, 13, 7 }, { 3, 13, 6 }, { 3, 15, 9 }, { 11, 13, 10 }, { 13, 15, 12 }, { 11, 23, 17 }, { 13, 23, 16 }, { 13, 25, 19 } };
        static const int w5c[8][3] = { { 0, 12, 6 }, { 2, 12, 7 }, { 2, 14, 8 }, { 10, 12, 11 }, { 12, 14, 13 }, { 10, 22, 16 }, { 12, 22, 17 }, { 12, 24, 18 } };
        uint32_t cd[25], ca = p[3] & 0xffffff, ha = p[2] & 0xffffff;
        uint16_t d[26] = { 0 };
        for (i = 0; i < 25; i++) {
            int8_t v = (int8_t)rd8b(t, ha + (unsigned)i);
            cd[i] = hle_rd32(t, ca + 4 * (unsigned)i);
            d[i ^ 1] = (uint16_t)((v & 0xff) << 4 | (v < 0 ? 0xf000 : 0));
        }
        rg_opt(p[1], 0xff00, 0x0100, d, cd, o1h, o1c, 2, o1t, 2, tr, &count);
        rg_weight((uint16_t)p[6], d, cd, o1h, o1c, 2);
        rg_opt(p[1], 0xff, 0x01, d, cd, o2h, o2c, 2, o2t, 2, tr, &count);
        rg_weight((uint16_t)(p[7] >> 16), d, cd, o2h, o2c, 2);
        rg_opt(p[1], 0xff000000u, 0x01000000u, d, cd, o3h, o3c, 2, o3t, 2, tr, &count);
        rg_weight((uint16_t)p[5], d, cd, o3h, o3c, 2);
        rg_opt(p[1], 0xff0000, 0x010000, d, cd, o4h, o4c, 2, o4t, 2, tr, &count);
        rg_weight((uint16_t)(p[6] >> 16), d, cd, o4h, o4c, 2);
        rg_weight((uint16_t)(p[5] >> 16), d, cd, w5h, w5c, 8);
        rc = rg_grid_draw(f, p, 5, d, cd);
    } else if (mode == 0 && sub == 1) {
        static const int o1h[1][3] = { { 1, 3, 0 } }, o1c[1][3] = { { 0, 2, 1 } }, o1t[1][3] = { { 0, 6, 3 } };
        static const int o2h[1][3] = { { 7, 9, 6 } }, o2c[1][3] = { { 6, 8, 7 } }, o2t[1][3] = { { 2, 5, 8 } };     /* (armN64 has { 7, 9, 8 } for the heights: a point outside the grid; against the microcode's records it is the edge's middle) */
        static const int o3h[1][3] = { { 1, 7, 2 } }, o3c[1][3] = { { 0, 6, 3 } }, o3t[1][3] = { { 0, 1, 2 } };
        static const int o4h[1][3] = { { 3, 9, 4 } }, o4c[1][3] = { { 2, 8, 5 } }, o4t[1][3] = { { 6, 8, 7 } };
        static const int w5h[1][3] = { { 1, 9, 5 } }, w5c[1][3] = { { 0, 8, 4 } };
        uint32_t cd[32] = { 0 }, end = ((p[4] & 0xffff) + 0x13) & 0xff0, o = p[3] & 7, size, ca, hs, ha, at, q;
        uint16_t d[64] = { 0 };
        int nc = 0;
        if (end < o)
            return -1;
        size = (end - o) / 4;
        ca = (p[3] & 0xfffff8) + o;
        for (q = 0; nc + 3 <= 32;) {
            cd[nc++] = hle_rd32(t, ca + 4 * q), q += 2;
            cd[nc++] = hle_rd32(t, ca + 4 * q), q += 2;
            cd[nc++] = hle_rd32(t, ca + 4 * q), q += 6;
            if (size <= q)
                break;
        }
        hs = ((p[4] >> 16) + 0x16) & 0xff0;
        ha = p[2] & 0xfffff8;
        at = p[2] & 7;
        for (i = 0; i < 64;) {
            for (k = 0; k < 3 && i < 64; k++, i++, at += 2) {
                int8_t v = (int8_t)rd8b(t, ha + at);
                d[i ^ 1] = (uint16_t)((v & 0xff) << 4 | (v < 0 ? 0xf000 : 0));
            }
            at += 4;
            if (hs <= at)
                break;
        }
        rg_opt(p[1], 0xff00, 0x0200, d, cd, o1h, o1c, 1, o1t, 1, tr, &count);
        rg_weight((uint16_t)p[6], d, cd, o1h, o1c, 1);
        rg_opt(p[1], 0xff, 0x02, d, cd, o2h, o2c, 1, o2t, 1, tr, &count);
        rg_weight((uint16_t)(p[7] >> 16), d, cd, o2h, o2c, 1);
        rg_opt(p[1], 0xff000000u, 0x02000000u, d, cd, o3h, o3c, 1, o3t, 1, tr, &count);
        rg_weight((uint16_t)p[5], d, cd, o3h, o3c, 1);
        rg_opt(p[1], 0x00ff0000, 0x00020000, d, cd, o4h, o4c, 1, o4t, 1, tr, &count);
        rg_weight((uint16_t)(p[6] >> 16), d, cd, o4h, o4c, 1);
        rg_weight((uint16_t)(p[5] >> 16), d, cd, w5h, w5c, 1);
        rc = rg_grid_draw(f, p, 3, d, cd);
    } else if (mode == 2) {
        uint16_t sp = (uint16_t)p[9], y0 = (uint16_t)((p[8] & 0xffff) << 4), x0 = (uint16_t)(p[8] >> 16), z0 = (uint16_t)(p[9] >> 16);
        uint16_t hh[4] = { (uint16_t)(p[1] >> 16), (uint16_t)p[1], (uint16_t)(p[2] >> 16), (uint16_t)p[2] }, dx[4] = { 0, sp, 0, sp }, dz[4] = { 0, 0, sp, sp };
        uint32_t tex = (uint16_t)p[7], col[4] = { p[3], p[4], p[5], p[6] }, st[4] = { tex, tex | tex << 16, 0, tex << 16 };
        struct f3d_vin pos[4];
        memset(pos, 0, sizeof(pos));
        for (i = 0; i < 4; i++) {
            pos[i].x = (int16_t)(uint16_t)(x0 + dx[i]);
            pos[i].y = (int16_t)(uint16_t)(y0 + hh[i]);
            pos[i].z = (int16_t)(uint16_t)(z0 + dz[i]);
        }
        tr[0].opt = tr[1].opt = 0;
        tr[0].v[0] = 0, tr[0].v[1] = 1, tr[0].v[2] = 3;
        tr[1].v[0] = 0, tr[1].v[1] = 3, tr[1].v[2] = 2;
        rc = rg_finish(f, pos, 4, col, st, tr, 2, -1);
    } else
        return -1;
    if (rc != HLE_OK)
        return rc;
    REG(f, FAC5_S1) = s1 + 40;
    return HLE_OK;
}

/* ---- the sprite (0xbd, overlay 44; 24 bytes) ---------------------------------------------------------------------------------------------------------------------------------- */
/* A textured rectangle centred on a vertex record's screen position: G_SETPRIMDEPTH with the record's z (>> 11), G_SETPRIMCOLOR with w1, with fog a G_SETFOGCOLOR of the third word with
 * the record's fog byte, then the rectangle (flipped with w0 bit 0), its half size the fourth word's two halves x the viewport scale x the projection's diagonal over w, its texture
 * steps the fifth word's halves over that size, mirrored with bits 1 / 2. Read from the overlay, multiply by multiply (armN64's f5Sprite gave the meaning). A record with a clip flag
 * draws nothing. */
static int rogue_sprite(struct rogue *f, uint32_t w0, uint32_t w1, unsigned s1)
{
    struct hle_task *t = f->g.t;
    const struct fac5_layout *L = f->g.L;
    uint32_t pb = f->g.pb, s0 = REG(f, FAC5_S0), p2, p3, p4;
    unsigned off = s1 - L->cmd_lo, rec = VREC + ((w0 >> 5) & 0x7f8), flip = w0 & 1;
    int32_t sx, sy, xh, yh, xl, yl;
    if (s1 + 24 > L->cmd_hi)
        return -1;
    REG(f, FAC5_S1) = s1 + 24;
    if (hle_dm16(t, rec + 36) & 0x4343)
        return HLE_OK;
    p2 = fac5_chunk_word(&f->g, off + 8);
    p3 = fac5_chunk_word(&f->g, off + 12);
    p4 = fac5_chunk_word(&f->g, off + 16);
    hle_st32(t, s0, 0x2e000000u);
    hle_st16(t, s0 + 4, (uint16_t)((int32_t)hle_dm32(t, rec + 28) >> 11));
    hle_st16(t, s0 + 6, 0);
    hle_st32(t, s0 + 8, 0x3a000000u);
    hle_st32(t, s0 + 12, w1);
    s0 += 16;
    if (hle_dm16(t, pb + 52) & 1) {
        hle_st32(t, s0, 0x38000000u);
        hle_st32(t, s0 + 4, (p2 & 0xffffff00u) | hle_dm8(t, rec + 19));
        s0 += 8;
    }
    REG(f, FAC5_S0) = s0;
    {   /* the overlay's arithmetic, lane by lane (two lanes: x and y), on a 48-bit accumulator as the vector unit's multiplies use it */
        uint16_t (*vr)[8], (*fl)[16];
        int32_t v8[2], v11[2], v12[2], v4[2], o[2], lo, hi;
        uint16_t c31, vs14[2], p15[2], p16[2], rwi = hle_dm16(t, rec + 32), rwf = hle_dm16(t, rec + 34), persp = hle_dm16(t, pb + 62);
        int32_t t3, t4, t5 = 0, t6 = 0, g0, g1;
        unsigned k;
        if (!hle_vview(t, &vr, &fl)) {
            REG(f, FAC5_S1) = s1;
            REG(f, FAC5_S0) = REG(f, FAC5_S0) - (hle_dm16(t, pb + 52) & 1 ? 24 : 16);
            return -1;
        }
        c31 = vr[31][5];
#define SX(v) ((int64_t)(int16_t)(v))
#define UX(v) ((int64_t)(uint16_t)(v))
#define CL(a) ((int32_t)((a) > 32767 ? 32767 : (a) < -32768 ? -32768 : (a)))
#define ACCLO(a) ((int32_t)(((a) >> 16) > 32767 ? 0xffff : ((a) >> 16) < -32768 ? 0 : (uint16_t)(a)))
        p15[0] = hle_dm16(t, MTX_P);
        p15[1] = hle_dm16(t, MTX_P + 10);
        p16[0] = hle_dm16(t, MTX_P + 32);
        p16[1] = hle_dm16(t, MTX_P + 42);
        for (k = 0; k < 2; k++) {
            int32_t in = (int16_t)(p3 >> (k ? 0 : 16));
            vs14[k] = (uint16_t)((SX(hle_dm16(t, pb + 32 + 2 * k)) * UX(c31)) >> 16);
            v8[k] = in;
        }
        if (flip) {
            int32_t x = v8[0];
            v8[0] = v8[1], v8[1] = x;
        }
        for (k = 0; k < 2; k++) {
            int64_t a;
            int32_t r8, r9;
            a = SX(v8[k]) * UX(rwf);                    /* VMUDM v9 = v8 x v3[0] */
            r9 = (int32_t)((a >> 16) & 0xffff);
            a += (SX(v8[k]) * SX(rwi)) << 16;           /* VMADH v8 = v8 x v2[0] */
            r8 = CL(a >> 16);
            a = (UX(r9) * UX(persp)) >> 16;             /* VMUDL v9 = v9 x v10[0] */
            a += SX(r8) * UX(persp);                    /* VMADM v8 */
            r8 = CL(a >> 16);
            r9 = ACCLO(a);                              /* VMADN v9 (x 0) */
            a = UX(r9) * SX(vs14[k]);                   /* VMUDN v9 = v9 x v14 */
            r9 = (int32_t)(a & 0xffff);
            a += (SX(r8) * SX(vs14[k])) << 16;          /* VMADH v8 */
            r8 = CL(a >> 16);
            a = (UX(r9) * UX(p16[k])) >> 16;            /* VMUDL v9 = v9 x v16 */
            a += SX(r8) * UX(p16[k]);                   /* VMADM v9 = v8 x v16 */
            r9 = CL(a >> 16);
            a += UX(r9) * SX(p15[k]);                   /* VMADN v9 = v9 x v15 (the value the line above left in v9) */
            r9 = ACCLO(a);
            a += (SX(r8) * SX(p15[k])) << 16;           /* VMADH v8 = v8 x v15 */
            r8 = CL(a >> 16);
            v8[k] = r8;
        }
        sx = (int16_t)hle_dm16(t, rec + 24);
        sy = (int16_t)hle_dm16(t, rec + 26);
        o[0] = (int16_t)(sx - v8[0]);                   /* v0 = v13 - v8, v1 = v13 + v8 (16-bit) */
        o[1] = (int16_t)(sy - v8[1]);
        xl = (int16_t)(sx + v8[0]);
        yl = (int16_t)(sy + v8[1]);
        v11[0] = (int16_t)(p4 >> 16);
        v11[1] = (int16_t)p4;
        v12[0] = hle_dm16(t, MTX + 32);                 /* (v12: what the vertex transform left there, the fractions of the matrix' first row) */
        v12[1] = hle_dm16(t, MTX + 34);
        if (flip) {
            int32_t x = v8[0];
            v8[0] = v8[1], v8[1] = x;
        }
        for (k = 0; k < 2; k++) {
            uint32_t r = hle_rcp32((int32_t)(int16_t)v8[k]);
            int64_t a;
            int32_t r8 = (int16_t)(r >> 16), r9 = (uint16_t)r, n12;
            a = (UX(r9) * 128) >> 16;                   /* VMUDL v9 = v9 x v3[2] (128) */
            a += SX(r8) * 128;                          /* VMADM v8 */
            r8 = CL(a >> 16);
            r9 = ACCLO(a);                              /* VMADN v9 */
            a = (UX(v12[k]) * UX(r9)) >> 16;            /* VMUDL v12 = v12 x v9 */
            a += SX(v11[k]) * UX(r9);                   /* VMADM v12 = v11 x v9 */
            n12 = CL(a >> 16);
            a += UX(n12) * SX(r8);                      /* VMADN v12 = v12 x v8 */
            a += (SX(v11[k]) * SX(r8)) << 16;           /* VMADH v11 = v11 x v8 */
            v11[k] = CL(a >> 16);
        }
        t3 = v11[0];
        t4 = v11[1];
        if (w0 & 2)
            t3 = -t3, t5 = (int32_t)(p4 >> 16);
        if (w0 & 4)
            t4 = -t4, t6 = (int32_t)(p4 & 0xffff);
        g0 = -(t3 << 6);
        g1 = -(t4 << 6);
        v4[0] = o[0] < 0 ? o[0] : 0;                    /* VLT v4 = min(v0, 0); v0 = max(v0, 0); v1 = max(v1, 0) */
        v4[1] = o[1] < 0 ? o[1] : 0;
        xh = o[0] < 0 ? 0 : o[0];
        yh = o[1] < 0 ? 0 : o[1];
        if (xl < 0)
            xl = 0;
        if (yl < 0)
            yl = 0;
        if (flip) {
            int32_t x = v4[0];
            v4[0] = v4[1], v4[1] = x;
        }
        lo = (int32_t)(((int64_t)(uint16_t)g0 * v4[0] + (((int64_t)(int16_t)(g0 >> 16) * v4[0]) << 16)) >> 16);
        hi = (int32_t)(((int64_t)(uint16_t)g1 * v4[1] + (((int64_t)(int16_t)(g1 >> 16) * v4[1]) << 16)) >> 16);
        t5 += CL(lo) << 3;
        t6 += CL(hi) << 3;
        if (xl - xh <= 0 || yl - yh <= 0)
            goto done;
        hle_st32(t, s0, ((uint32_t)xl << 12) | (uint32_t)yl);
        hle_st8(t, s0, (uint8_t)(0x24 | flip));
        hle_st32(t, s0 + 4, ((uint32_t)xh << 12) | (uint32_t)yh);
        hle_st16(t, s0 + 12, (uint16_t)t3);
        hle_st16(t, s0 + 14, (uint16_t)t4);
        hle_st8(t, s0 + 4, (uint8_t)(hle_dm8(t, pb + 58) & 7));
        hle_st16(t, s0 + 8, (uint16_t)(t5 - 16));
        hle_st16(t, s0 + 10, (uint16_t)(t6 - 16));
        REG(f, FAC5_S0) = s0 + 16;
#undef SX
#undef UX
#undef CL
#undef ACCLO
    }
done:
    REG(f, R_RA) = REG(f, R_S8) = RA_TAIL;
    return fac5_flush(&f->g);
}

static int rogue_loop(struct rogue *f)
{
    struct hle_task *t = f->g.t;
    const struct fac5_layout *L = f->g.L;
    for (;;) {
        unsigned s1 = REG(f, FAC5_S1), off = s1 - L->cmd_lo, pc;
        uint32_t w0, w1, pb = f->g.pb;
        int rc = HLE_OK, cls, tail = 1;
        if (++f->ncmd > POLL_LIMIT)
            return hle_decline(t, "more commands than the status polls allow");
        if (s1 < L->cmd_lo + 8u || s1 > L->cmd_hi)        /* (at cmd_hi behind a list's return: the chunk's 33rd slot, which the chunk load reads too) */
            return hle_decline(t, "the command pointer is outside the command buffer");
        {   /* the loop head's poll of SP_STATUS, through the JIT's own counters: its time-out and its idle-poll tracker see every command, as in its own run */
            uint32_t st;
            if (hle_poll_status(t, 2, &st))
                return hle_decline(t, "SP_STATUS polled too often (the JIT would halt)");
            if (st & SIG0)
                return hle_decline(t, "a yield request in the middle of the task");
        }
        w0 = fac5_chunk_word(&f->g, off);
        w1 = fac5_chunk_word(&f->g, off + 4);
        REG(f, 19) = w0;                                /* (s3, s4: the loop's fetch; a command on the microcode's own code and the JIT's idle-poll tracker see them) */
        REG(f, 20) = w1;
        cls = (int)(w0 >> 30);
        if (f->trace)
            fprintf(stderr, "ROGUE %5u s1=%03x %08x %08x s0=%03x\n", f->ncmd, s1, w0, w1, REG(f, FAC5_S0));
        if (cls == 3) {                                 /* an RDP command: copied; a texture rectangle takes the next 8 bytes of the list too */
            uint32_t s0 = REG(f, FAC5_S0);
            REG(f, FAC5_S1) = s1 + 8;
            hle_st32(t, s0, w0);
            hle_st32(t, s0 + 4, w1);
            if ((w0 >> 25) == 0x72) {
                if (s1 + 16 > L->cmd_hi)
                    return hle_decline(t, "a texture rectangle across the end of a chunk");
                hle_st32(t, s0 + 8, fac5_chunk_word(&f->g, off + 8));
                hle_st32(t, s0 + 12, fac5_chunk_word(&f->g, off + 12));
                REG(f, FAC5_S1) = s1 + 16;
                s0 += 8;
            }
            REG(f, FAC5_S0) = s0 + 8;
            REG(f, R_RA) = REG(f, R_S8) = RA_TAIL;       /* (the registers a later command on the microcode's own code finds: the return addresses) */
            rc = fac5_flush(&f->g);
        } else {
            int32_t sv = (int32_t)w0 >> 23;
            pc = cls ? hle_dm16(t, 100 + ((unsigned)-sv & 510)) : hle_dm16(t, 214 + ((unsigned)sv & 510));
            switch (pc & 0xfff) {
            case H_NOP:
                REG(f, FAC5_S1) = s1 + 8;
                break;
            case H_NEXT:                                /* (the end-of-chunk code behind its test: the next chunk now) */
                REG(f, FAC5_S1) = s1 + 8;
                REG(f, R_RA) = RA_HEAD;
                rc = fac5_set_list(&f->g, hle_dm32(t, L->next_chunk));
                tail = 0;
                break;
            case H_DL:
                REG(f, FAC5_S1) = s1 + 8;
                REG(f, R_RA) = RA_HEAD;
                rc = fac5_call(&f->g, w1, 0x18);
                tail = 0;
                break;
            case H_BRANCH:
                REG(f, R_RA) = RA_HEAD;
                rc = fac5_set_list(&f->g, w1);
                tail = 0;
                break;
            case H_END: {
                int depth = (int)hle_dm8(t, L->depth) - 8;
                REG(f, FAC5_S1) = s1 + 8;
                hle_st8(t, L->depth, (uint8_t)depth);
                if (depth < 0)
                    return FAC5_EXIT;                   /* the end of the task: the caller runs the exit code */
                REG(f, R_RA) = RA_HEAD;
                rc = fac5_set_list(&f->g, hle_dm32(t, L->stack + depth));
                REG(f, FAC5_S1) = hle_dm32(t, L->stack + depth + 4);
                tail = 0;                               /* (0x088: to the loop head, not through the end-of-chunk test) */
                break;
            }
            case H_MASK_H:
            case H_MASK_L:
                if (s1 + 16 > L->cmd_hi)
                    return hle_decline(t, "an other-mode command across the end of a chunk");
                REG(f, FAC5_S1) = s1 + 16;
                rc = other_mode(f, (pc & 0xfff) == H_MASK_H, fac5_chunk_word(&f->g, off + 8), w1);
                break;
            case H_OTHER_H:
            case H_OTHER_L: {
                uint32_t m = ((1u << (w0 & 31)) - 1) << ((w0 >> 8) & 31);
                REG(f, FAC5_S1) = s1 + 8;
                rc = other_mode(f, (pc & 0xfff) == H_OTHER_H, ~m, w1);
                break;
            }
            case H_GSET:
                REG(f, FAC5_S1) = s1 + 8;
                hle_st32(t, pb + 52, hle_dm32(t, pb + 52) | w1);
                break;
            case H_GCLR:
                REG(f, FAC5_S1) = s1 + 8;
                hle_st32(t, pb + 52, hle_dm32(t, pb + 52) & ~w1);
                break;
            case H_TEXTURE:
                REG(f, FAC5_S1) = s1 + 8;
                hle_st16(t, pb + 54, (uint16_t)((hle_dm16(t, pb + 54) & 0xfffd) | ((w0 & 1) << 1)));
                hle_st32(t, pb + 56, w0);
                break;
            case H_MOVEWORD: {                          /* w1 to the address of the table entry (DMEM 198 + the low byte of w0) plus the offset in the middle of w0 */
                unsigned a = (hle_dm16(t, 198 + (w0 & 255)) + ((w0 >> 8) & 0xffff)) & 0xfff, k;
                REG(f, FAC5_S1) = s1 + 8;
                for (k = 0; k < 4 && a + k < 0x1000; k++)
                    hle_st8(t, a + k, (uint8_t)(w1 >> (24 - 8 * k)));
                break;
            }
            case H_VEC: {                               /* 0x03: the 16 bytes behind the command to the address of a table entry (DMEM 70 + byte 1 of w0); as the code's SQV, up to a 16-byte boundary */
                unsigned a = hle_dm16(t, 70 + ((w0 >> 16) & 255)) & 0xfff, n = 16 - (a & 15), k;
                uint16_t (*vr)[8], (*fl)[16];
                if (s1 + 24 > L->cmd_hi)
                    return hle_decline(t, "a vector command across the end of a chunk");
                for (k = 0; k < n; k++)
                    hle_st8(t, a + k, (uint8_t)(fac5_chunk_word(&f->g, off + 8 + (k & ~3u)) >> (24 - 8 * (k & 3))));
                if (hle_vview(t, &vr, &fl))
                    for (k = 0; k < 8; k++)
                        vr[0][k] = (uint16_t)(fac5_chunk_word(&f->g, off + 8 + 4 * (k >> 1)) >> (k & 1 ? 0 : 16));
                REG(f, FAC5_S1) = s1 + 24;
                break;
            }
            case H_COLS:                                /* 0x02: (w0 & 0xffff) + 1 bytes from the address in w1 to the colour table */
                REG(f, FAC5_S1) = s1 + 8;
                hle_dma_read(t, COLS, w1, w0 & 0xfff);
                f->g.last_list = 1;
                break;
            case H_MTX: {                               /* 0x01: 64 bytes from the address in w1 to the projection (byte 1 bit 0) or the model matrix; behind a model matrix the product at 0x610 */
                unsigned proj = (w0 >> 16) & 1;
                REG(f, FAC5_S1) = s1 + 8;
                hle_dma_read(t, proj ? MTX_P : MTX_MV, w1, 63);
                f->g.last_list = 1;
                if (!proj) {
                    struct f3d_mtx a, b2, o;
                    f3d_load_mtx(&a, t->dmem, MTX_MV, 0);
                    f3d_load_mtx(&b2, t->dmem, MTX_P, 0);
                    f3d_mtx_mul(&a, &b2, &o);
                    f3d_store_mtx(&o, t->dmem, MTX);
                }
                break;
            }
            case H_SPRITE:
                rc = f->nosprite ? -1 : rogue_sprite(f, w0, w1, s1);
                if (rc == -1) {
                    int r = rogue_interp(f);
                    if (r)
                        return r;
                    continue;
                }
                break;
            case H_PATCH:
                rc = f->nopatch ? -1 : rogue_patch(f, s1);
                if (rc == -1) {
                    int r = rogue_interp(f);
                    if (r)
                        return r;
                    continue;
                }
                break;
            case H_VTX:
                rc = f->novtx ? -1 : rogue_vtx(f, w0, w1);
                if (rc == -1) {
                    int r = rogue_interp(f);
                    if (r)
                        return r;
                    continue;
                }
                REG(f, FAC5_S1) = s1 + 8;
                break;
            case H_TRI1:
            case H_TRI2:
                rc = f->notri ? -1 : rogue_tri_cmd(f, w0, w1, s1, (pc & 0xfff) == H_TRI2);
                if (rc != -1)
                    break;
                rc = HLE_OK;
                /* fall through */
            default: {                                  /* the microcode's own code */
                int r = rogue_interp(f);          /* (behind the poll, which the loop made) */
                if (r)
                    return r;                           /* (FAC5_ENDED: the code's break has run) */
                continue;
            }
            }
        }
        if (rc != HLE_OK)
            return rc;
        if (tail)
            REG(f, R_RA) = RA_LOOP;                     /* (the end-of-chunk test's delay slot) */
        if (tail && REG(f, FAC5_S1) == L->cmd_hi) {
            REG(f, R_RA) = RA_HEAD;
            if ((rc = fac5_set_list(&f->g, hle_dm32(t, L->next_chunk))) != HLE_OK)
                return rc;
        }
    }
}

static int rogue_run(struct hle_task *t, const struct hle_ucode *u)
{
    static int dev = -1;
    struct hle_cpu c;
    struct rogue f;
    int rc;
    (void)u;
    if (dev < 0)
        dev = getenv("HLE_ROGUE_JIT") == NULL;
    if (!dev)
        return hle_decline(t, "Rogue Squadron: left to the JIT (HLE_ROGUE_JIT)");
    if (hle_exact())
        return hle_interp_task(t);
    hle_cpu_init(t, &c, t->start_pc, 1u << 22);
    c.stop_pc = l_lay.head;
    rc = hle_rsp_run(t, &c);
    while (rc == HLE_STOP && t->imem[l_lay.head >> 2] != 0x40022000u && c.steps < 4096)    /* (the boot code passes this pc before the text is there: `mfc0 v0, SP_STATUS` is the loop's) */
        rc = hle_rsp_run(t, &c);
    if (rc != HLE_STOP)
        return rc;
    if (t->imem[l_lay.head >> 2] != 0x40022000u)
        return hle_decline(t, "the command loop was not reached");
    if (*t->cr[4] & SIG0)
        return hle_decline(t, "the task yields");
    memset(&f, 0, sizeof(f));
    f.g.t = t;
    f.g.c = &c;
    f.g.lean = 1;
    f.g.buf_chunk = 1;
    f.g.last_list = 1;
    f.g.flush_dma = 1;
    f.g.pb = c.r[FAC5_S2];
    if (f.g.pb > 0xf00 || (f.g.pb & 3))
        return hle_decline(t, "unusual pointer block");
    f.lay = l_lay;
    f.lay.next_chunk = (uint16_t)(f.g.pb + 48);
    f.lay.this_chunk = (uint16_t)(f.g.pb + 92);
    f.lay.depth = (uint16_t)(f.g.pb + 82);
    f.g.L = &f.lay;
    f.trace = getenv("HLE_ROGUE_TRACE") != NULL;
    f.novtx = getenv("HLE_ROGUE_NOVTX") != NULL;
    f.nopatch = getenv("HLE_ROGUE_NOPATCH") != NULL;
    f.nosprite = getenv("HLE_ROGUE_NOSPRITE") != NULL;
    f.notri = getenv("HLE_ROGUE_NOTRI") != NULL;      /* (development: the triangle commands on the microcode's own code) */
    rc = rogue_loop(&f);
    if (rc == FAC5_ENDED)
        return HLE_OK;
    if (rc != FAC5_EXIT)
        return rc == HLE_OK ? hle_decline(t, "the loop left without an end") : rc;
    fac5_settle(&f.g);
    c.pc = PC_EXIT;
    c.stop_pc = 0x1000;
    return hle_rsp_run(t, &c);
}

static const struct hle_family l_fam = { .name = "rogue", .run = rogue_run };

/* dead at the end of a task: the command buffer, which the lean mode fills only for the commands that run on the interpreter */
static const struct hle_dead_range l_dead[] = { { 0x170, 0x280 }, { 0x286, 0x2d0 }, { 0xd60, 0xe40 } };      /* (the triangle code's scratch behind its three staging words; the output buffer, flushed after every command: the rows the triangle code leaves behind a command) */
HLE_UCODE(l_f5_rogue) = { .id = 0xbfbf54965f2e9bc4ull, .name = "Star Wars: Rogue Squadron", .fam = &l_fam, .ring_off = 0xfe8, .dead = l_dead, .n_dead = 3 };

#endif
