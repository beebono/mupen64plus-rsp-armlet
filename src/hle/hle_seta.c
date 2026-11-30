/*
 * arMLEt - hle_seta.c: the Fast3D relative of SETA's games (Eikou no Saint Andrews, Morita Shougi 64, Pachinko 365 Nichi, Tetris 64; docs/ucode-seta.md)
 *
 * An adapter, not a port: the command loop and the state commands are C on the microcode's own DMEM layout, and the vertices, the clipper and the triangles go through the Fast3D
 * kernels (f3d_fx.h) with a context filled from that layout. The vertex record is Fast3D's; the lighting (the microcode transforms the normals, Fast3D's kernel the light directions)
 * and whatever else the two differ in make the output close to the microcode's, not its bits: judged by the pictures (docs/testing.md). Texture generation, a yield request and a
 * yielded task's resume decline to the JIT. HLE_SETA_JIT=1 leaves every task to the JIT (a comparison aid); HLE_SETA_TRACE=1 lists the commands (development).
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
#include "f3d_fx.h"
#include "f3d_dmem.h"

#ifdef ARMLET_NATIVE

enum { R_V0 = 2, R_S7 = 23, R_T8 = 24, R_T9 = 25, R_GP = 28, R_RA = 31 };
enum { SIG0 = 0x80 };
/* DMEM: the viewport (scale, translation), fog, the screen limits, the segment mask and table, the RDPHALF word, the perspective scale, the geometry mode, the other modes, G_TEXTURE's
 * two words, the FIFO write position, the lights word (sign: the matrix changed; low bits: 32 x (lights + 1)), the light slots (look-at x 2, then lights, the ambient one last), the
 * matrices, G_MOVEMEM's and G_MOVEWORD's tables, the vertex slot table, the command tables, the list stack (frames of 0x80: the saved pointer, the RDRAM address of the next chunk,
 * 15 commands), the vertex buffer, the DMA buffer, the multiply's scratch, the output buffer */
enum { VIEWPORT = 0x000, FOG = 0x010, LIM = 0x018, PLANES = 0x078, SEG_MASK = 0x08c, HALF = 0x0a4, PERSP = 0x0b2, GEOM = 0x0b4, OMH = 0x0b8, OML = 0x0bc, TEXTURE = 0x0c0, FIFO_WP = 0x0c8,
       LIGHTS = 0x0cc, SEGS = 0x0e0, LSLOT = 0x130, RELIGHT_K = 0x188, MM_TAB = 0x1f0, MW_TAB = 0x28e, MV = 0x2c0, PROJ = 0x300, MP = 0x340, VTAB = 0x3c0, JT = 0x3e0,
       FRAME0 = 0x470, FRAME_MAX = 0x5f0, VTX = 0x670, NVTX = 16, DMABUF = 0x8f0 };
enum { ACC_MAX = 4096 };

/* The three texts that run (the id is the OSTask's ucode text, which Morita Shougi does not run: its boot image is Saint Andrews' code): where the loop's poll and its fetch are, where
 * the task's BREAK leaves the pc, and the encodings of G_VTX and G_TRI1 */
struct variant {
    const char *name;
    uint16_t poll, loop, exit_pc, out;  /* (out: the microcode's output buffer, where gp stands when it is empty) */
    uint32_t vtx_w0;                    /* the vertex handler's first instruction */
    uint8_t ex;                         /* Tetris 64: G_VTX as n << 10 | v0 << 17, G_TRI1's bytes are 2 x the index, command 0xb5 sets the perspective scale */
};
static const struct variant l_var[] = {
    { "Tetris 64", 0x110, 0x120, 0xea8, 0xb00, 0x001a3c02, 1 },
    { "Saint Andrews / Morita Shougi", 0x110, 0x120, 0xeac, 0xb00, 0x001a3bc2, 0 },
    { "Pachinko 365 Nichi", 0x150, 0x15c, 0xec4, 0xad0, 0x001a3bc2, 0 },
};

struct seta {
    struct hle_task *t;
    struct hle_cpu *c;
    const struct variant *v;
    struct f3d_vctx ctx;
    int ctx_ok, trace;
    struct f3d_vtx vb[NVTX];
    unsigned vb_ok;
    uint32_t acc[ACC_MAX / 4];          /* RDP commands not yet in the FIFO, acc_n bytes */
    unsigned acc_n, acc_lim;
};
#define REG(f, n) ((f)->c->r[n])

static inline unsigned b16(const struct hle_task *t, unsigned a) { return (unsigned)hle_dm8(t, a) << 8 | hle_dm8(t, a + 1); }
static inline void s16b(struct hle_task *t, unsigned a, unsigned v) { hle_st8(t, a, (uint8_t)(v >> 8)); hle_st8(t, a + 1, (uint8_t)v); }
static inline uint32_t seg(const struct hle_task *t, uint32_t x) { return (x & hle_dm32(t, SEG_MASK)) + hle_dm32(t, SEGS + ((x >> 22) & 0x3c)); }

/* ---- the RDP output: blocks to the FIFO at the write position (pc 0xf04 of Tetris 64's text does it a buffer of 0x4c0 bytes at a time) ------------------------------------------------ */
static int flush(struct seta *f)
{
    struct hle_task *t = f->t;
    uint32_t wp = hle_dm32(t, FIFO_WP), n = f->acc_n, cr;
    if (!n)
        return HLE_OK;
    if ((int32_t)(wp + n - hle_dm32(t, 0xfec)) > 0) {
        if (*t->cr[11] & 0x400)
            return hle_decline(t, "FIFO: DPC start valid while wrapping");
        wp = hle_dm32(t, 0xfe8);
        if (*t->cr[10] == wp)
            return hle_decline(t, "FIFO: the RDP stands at the start while wrapping");
        hle_mtc0(t, 8, wp);
    }
    cr = *t->cr[10];
    if ((int32_t)(cr - wp) > 0 && (int32_t)(cr - (wp + n)) <= 0)
        return hle_decline(t, "FIFO: the RDP is in the way");
    if ((wp & 7) || (wp & 0x7fffff) + n > 0x800000)
        return hle_decline(t, "FIFO: the write position is not 8-byte aligned or at the end of RDRAM");
    hle_rdram_write(t, wp, f->acc, n);
    wp += n;
    hle_st32(t, FIFO_WP, wp);
    f->acc_n = 0;
    hle_mtc0(t, 9, wp);
    return HLE_OK;
}

static inline int emit(struct seta *f, uint32_t a, uint32_t b)
{
    if (f->acc_n + 8 > f->acc_lim && flush(f) != HLE_OK)
        return HLE_DECLINE;
    f->acc[f->acc_n >> 2] = a;
    f->acc[(f->acc_n >> 2) + 1] = b;
    f->acc_n += 8;
    return HLE_OK;
}

static int emit_bytes(struct seta *f, const uint8_t *cmd, unsigned len)
{
    unsigned k;
    if (f->acc_n + len > f->acc_lim && flush(f) != HLE_OK)
        return HLE_DECLINE;
    for (k = 0; k < len; k += 4)
        f->acc[(f->acc_n + k) >> 2] = (uint32_t)cmd[k] << 24 | (uint32_t)cmd[k + 1] << 16 | (uint32_t)cmd[k + 2] << 8 | cmd[k + 3];
    f->acc_n += len;
    return HLE_OK;
}

/* ---- matrices: 16 integer halfwords, then their 16 fractions; d = a x b (pc 0x1ec) --------------------------------------------------------------------------------------------- */
static void mtx_mul(struct hle_task *t, unsigned pa, unsigned pb, unsigned pd)
{
    uint16_t out[32];
    unsigned r, c, j;
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++) {
            int64_t s = 0, hi;
            for (j = 0; j < 4; j++) {
                int64_t ai = (int16_t)hle_dm16(t, pa + 8 * r + 2 * j), af = hle_dm16(t, pa + 32 + 8 * r + 2 * j);
                int64_t bi = (int16_t)hle_dm16(t, pb + 8 * j + 2 * c), bf = hle_dm16(t, pb + 32 + 8 * j + 2 * c);
                s += ((af * bf) >> 16) + bi * af + bf * ai + ((ai * bi) << 16);
            }
            hi = s >> 16;
            out[4 * r + c] = (uint16_t)(hi < -32768 ? -32768 : hi > 32767 ? 32767 : hi);
            out[16 + 4 * r + c] = hi < -32768 ? 0 : hi > 32767 ? 0xffff : (uint16_t)s;
        }
    for (j = 0; j < 32; j++)
        hle_st16(t, pd + 2 * j, out[j]);
}

static void cmd_mtx(struct seta *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    unsigned fl = (w0 >> 16) & 0xff, dst = (fl & 1) ? PROJ : MV, k;
    hle_dma_read(t, DMABUF, seg(t, w1), 0x3f);
    hle_st8(t, LIGHTS, 0xff);                           /* (the light directions are to be redone) */
    if (fl & 2)
        for (k = 0; k < 64; k += 4)
            hle_st32(t, dst + k, hle_dm32(t, DMABUF + k));
    else
        mtx_mul(t, DMABUF, dst, dst);
    mtx_mul(t, MV, PROJ, MP);
    f->ctx_ok = 0;
}

/* ---- the kernels' context from this layout ----------------------------------------------------------------------------------------------------------------------------------------- */
static int load_ctx(struct seta *f)
{
    static const uint16_t pmask[6] = { 0x0040, 0x4000, 0x0200, 0x0100, 0x0002, 0x0001 };  /* (Fast3D's flag word: the kernels make and test their own flags) */
    struct hle_task *t = f->t;
    struct f3d_vctx *c = &f->ctx;
    unsigned k, i, p;
    memset(c, 0, sizeof(*c));
    f3d_load_mtx(&c->mp, t->dmem, MP, 0);
    for (k = 0; k < 4; k++) {
        c->vscale[k] = (int16_t)hle_dm16(t, VIEWPORT + 2 * k);
        c->vtrans[k] = (int16_t)hle_dm16(t, VIEWPORT + 8 + 2 * k);
        c->vsign[k] = 1;                                /* (no sign vector here: the viewport is used as the game gives it) */
        c->lim[k] = (int16_t)hle_dm16(t, LIM + 2 * k);
    }
    c->persp = hle_dm16(t, PERSP);
    c->clip_k = 1;
    c->tscale[0] = hle_dm16(t, TEXTURE + 4);
    c->tscale[1] = hle_dm16(t, TEXTURE + 6);
    c->geom = hle_dm32(t, GEOM);
    for (k = 0; k < 3; k++)
        c->fog[k] = (int16_t)hle_dm16(t, FOG + 2 * k);
    for (p = 0; p < 6; p++) {
        for (k = 0; k < 4; k++)
            c->plane[p][k] = (int16_t)hle_dm16(t, PLANES - 8 * p + 2 * k);
        c->plane_mask[p] = pmask[p];
    }
    c->flags_variant = F3D_FLAGS_SM64;
    c->clip_acc = 0;
    if (c->geom & F3D_G_LIGHTING) {
        /* the kernel's slots: 0 a dark dummy (it wants one slot below the lights), 1 .. n the lights, n + 1 the ambient colour; its directions are the lights' in model space */
        uint32_t w = hle_dm32(t, LIGHTS) & 0xfff;
        unsigned n = w >> 5;
        int8_t raw[F3D_MAX_SLOTS + 1][3], res[F3D_MAX_SLOTS + 1][4];
        int16_t cl[3];
        struct f3d_mtx mv;
        if ((w & 31) || n < 2 || n - 1 > F3D_MAX_SLOTS - 1)
            return hle_decline(t, "lights: an unusual count");
        n -= 1;
        c->nslot = n;
        memset(raw, 0, sizeof(raw));
        for (k = 0; k < n; k++) {
            for (i = 0; i < 8; i++)
                c->lcol[k + 1][i] = hle_dm8(t, LSLOT + 0x40 + 32 * k + i);
            for (i = 0; i < 3; i++)
                raw[k + 1][i] = (int8_t)hle_dm8(t, LSLOT + 0x48 + 32 * k + i);
        }
        for (i = 0; i < 8; i++)
            c->lcol[n + 1][i] = hle_dm8(t, LSLOT + 0x40 + 32 * n + i);
        for (i = 0; i < 3; i++)
            cl[i] = (int16_t)hle_dm16(t, RELIGHT_K + 2 * i);
        f3d_load_mtx(&mv, t->dmem, MV, 0);
        f3d_relight(&mv, raw, n, cl, res);
        for (k = 0; k <= n; k++)
            for (i = 0; i < 8; i++)
                c->ldir[k][i] = k ? res[k][i & 3] : 0;
    }
    f->ctx_ok = 1;
    return HLE_OK;
}

static int cmd_vtx(struct seta *f, uint32_t w0, uint32_t w1)
{
    struct hle_task *t = f->t;
    unsigned v0, n, i;
    struct f3d_vin in[NVTX];
    struct f3d_vtx out[NVTX];
    if (f->v->ex) {
        v0 = (w0 >> 17) & 0xf;
        n = (w0 >> 10) & 0x1f;
        if (!n)
            n = 1;
    } else {
        v0 = (w0 >> 16) & 0xf;
        n = ((w0 >> 20) & 0xf) + 1;
    }
    if (v0 + n > NVTX || (w0 & 0x1ff) + 1 < 16 * n)
        return hle_decline(t, "G_VTX: slot range or length unusual");
    hle_dma_read(t, DMABUF, seg(t, w1), w0 & 0x1ff);
    if (hle_dm32(t, GEOM) & F3D_G_TEXGEN)
        return hle_decline(t, "G_VTX: texture generation");
    if ((int32_t)hle_dm32(t, LIGHTS) < 0) {             /* (the microcode renormalises its matrix here and clears the mark) */
        hle_st32(t, LIGHTS, hle_dm32(t, LIGHTS) & 0xfff);
        f->ctx_ok = 0;
    }
    if (!f->ctx_ok && load_ctx(f) != HLE_OK)
        return HLE_DECLINE;
    for (i = 0; i < n; i++)
        f3d_load_vin(&in[i], t->dmem, DMABUF + 16 * i, 0);
    if (f3d_vtx_xform(&f->ctx, in, n, out))
        return hle_decline(t, "G_VTX: state outside what the kernel supports");
    for (i = 0; i < n; i++) {
        f3d_store_vtx(&out[i], t->dmem, VTX + F3D_VSTRIDE * (v0 + i));
        f->vb[v0 + i] = out[i];
        f->vb_ok |= 1u << (v0 + i);
    }
    return HLE_OK;
}

static int cmd_tri(struct seta *f, uint32_t w1)
{
    struct hle_task *t = f->t;
    struct f3d_vtx v[3];
    struct f3d_tri_in ti;
    uint8_t cmd[0xc0];
    unsigned len = 0, k, flag = w1 >> 24;
    int rc;
    memset(&ti, 0, sizeof(ti));
    for (k = 0; k < 3; k++) {
        unsigned b = (w1 >> (16 - 8 * k)) & 0xff, slot = f->v->ex ? b >> 1 : b / 10;
        if (slot >= NVTX || (f->v->ex ? (b & 1) : (b % 10)))
            return hle_decline(t, "G_TRI1: a vertex byte that is not a slot");
        if (!(f->vb_ok >> slot & 1)) {
            f3d_load_vtx(&f->vb[slot], t->dmem, VTX + F3D_VSTRIDE * slot);
            f->vb_ok |= 1u << slot;
        }
        v[k] = f->vb[slot];
        ti.v[k] = &v[k];
    }
    ti.geom = hle_dm32(t, GEOM);
    ti.variant = F3D_TRIV_SM64;
    ti.flat = &v[flag > 2 ? 0 : flag];
    ti.persp = hle_dm16(t, PERSP);
    ti.tile_byte = hle_dm8(t, TEXTURE + 2);
    ti.zclamp = hle_dm8(t, TEXTURE + 1);
    ti.reject_mask = 0x7070;
    ti.clip_mask = 0x4343;
    rc = f3d_tri_setup(&ti, cmd, &len);
    if (rc == F3D_TRI_OK)
        return emit_bytes(f, cmd, len);
    if (rc == F3D_TRI_CLIP) {
        struct f3d_clip_out co;
        const struct f3d_vtx *vp[3] = { &v[0], &v[1], &v[2] };
        unsigned i;
        if (!f->ctx_ok && load_ctx(f) != HLE_OK)
            return HLE_DECLINE;
        f3d_clip_tri(&f->ctx, vp, &co);
        for (i = 0; i < co.ntri; i++) {
            struct f3d_tri_in tj = ti;
            unsigned l2 = 0;
            for (k = 0; k < 3; k++)
                tj.v[k] = co.tri[i][k];
            if (f3d_tri_setup_noclip(&tj, cmd, &l2) == F3D_TRI_OK && emit_bytes(f, cmd, l2) != HLE_OK)
                return HLE_DECLINE;
        }
    }
    return HLE_OK;
}

/* ---- the loop (pc 0x120): the command's class is its top two bits, its slot the low four; the tables at 0x3e0 are 16 halfwords a class ------------------------------------------- */
static int loop(struct seta *f)
{
    struct hle_task *t = f->t;
    uint32_t *r = f->c->r;
    unsigned n;
    for (n = 0; n < (1u << 22); n++) {
        uint32_t w0, w1;
        unsigned op, cls, slot, t8 = r[R_T8] & 0xfff, t9 = r[R_T9] & 0xfff;
        if (t9 >= t8 + 0x80) {                          /* the next chunk of 15 commands */
            hle_dma_read(t, t8 + 8, hle_dm32(t, t8 + 4), 119);
            hle_st32(t, t8 + 4, hle_dm32(t, t8 + 4) + 120);
            t9 = t8 + 8;
        }
        w0 = hle_dm32(t, t9);
        w1 = hle_dm32(t, t9 + 4);
        t9 += 8;
        r[R_T9] = t9;
        op = w0 >> 24;
        cls = op >> 6;
        slot = op & 15;
        if (f->trace)
            fprintf(stderr, "seta %08x %08x\n", w0, w1);
        if (cls == 3) {                                 /* an RDP command; the three image commands carry a segment address */
            if (emit(f, w0, op >= 0xfd ? seg(t, w1) : w1) != HLE_OK)
                return HLE_DECLINE;
        } else if (cls == 0) {
            if (slot == 1) {
                cmd_mtx(f, w0, w1);
            } else if (slot == 3) {                     /* G_MOVEMEM: 16 bytes to the address the table has for byte 1 */
                unsigned dst = b16(t, MM_TAB + ((w0 >> 16) & 0xff)), k;
                hle_dma_read(t, DMABUF, seg(t, w1), 0xf);
                for (k = 0; k < 16; k++)
                    hle_st8(t, dst + k, hle_dm8(t, DMABUF + k));
                f->ctx_ok = 0;
            } else if (slot == 4) {
                uint32_t st;
                if (cmd_vtx(f, w0, w1) != HLE_OK)
                    return HLE_DECLINE;
                if (hle_poll_status(t, R_V0, &st))
                    return hle_decline(t, "SP_STATUS polled too often");
                if (st & SIG0)
                    return hle_decline(t, "the task yields");
            } else if (slot == 6) {                     /* G_DL: byte 1 nonzero branches, else the list is pushed (four frames; a call beyond them is dropped) */
                if (!((w0 >> 16) & 0xff)) {
                    s16b(t, t8, t9);
                    if (t8 >= FRAME_MAX)
                        continue;
                    t8 += 0x80;
                    r[R_T8] = t8;
                    r[R_S7] = t8 + 0x80;
                }
                hle_st32(t, t8 + 4, seg(t, w1));
                r[R_T9] = t8 + 0x80;
            }
        } else if (cls == 2) {
            switch (slot) {
            case 2: case 3:                             /* G_RDPHALF_CONT, G_RDPHALF_2: the stored word and w1 go out */
                if (emit(f, hle_dm32(t, HALF), w1) != HLE_OK)
                    return HLE_DECLINE;
                break;
            case 4:
                hle_st32(t, HALF, w1);
                break;
            case 5:
                if (f->v->ex) {
                    s16b(t, PERSP, w1 & 0xffff);
                    f->ctx_ok = 0;
                }
                break;
            case 6:
                hle_st32(t, GEOM, hle_dm32(t, GEOM) & ~w1);
                f->ctx_ok = 0;
                break;
            case 7:
                hle_st32(t, GEOM, hle_dm32(t, GEOM) | w1);
                f->ctx_ok = 0;
                break;
            case 8:                                     /* G_ENDDL: the frame below, or the end of the task */
                if (t8 <= FRAME0) {
                    if (flush(f) != HLE_OK)
                        return HLE_DECLINE;
                    hle_mtc0(t, 4, 0x4000);
                    hle_break(t, f->v->exit_pc);
                    return HLE_OK;
                }
                t8 -= 0x80;
                r[R_T8] = t8;
                r[R_T9] = b16(t, t8);
                r[R_S7] = t8 + 0x80;
                break;
            case 9: case 10: {                          /* G_SETOTHERMODE_L / _H: w1 into the field of byte 2 (shift) and byte 3 (length) */
                unsigned a = slot == 9 ? OML : OMH;
                uint32_t m = (((uint32_t)1 << (w0 & 31)) - 1) << ((w0 >> 8) & 31);
                hle_st32(t, a, (hle_dm32(t, a) & ~m) | w1);
                if (emit(f, hle_dm32(t, OMH), hle_dm32(t, OML)) != HLE_OK)
                    return HLE_DECLINE;
                break;
            }
            case 11:                                    /* G_TEXTURE: its on bit is geometry mode bit 1 */
                hle_st32(t, TEXTURE, w0);
                hle_st32(t, TEXTURE + 4, w1);
                s16b(t, GEOM + 2, (b16(t, GEOM + 2) & 0xfffd) | ((w0 & 1) << 1));
                f->ctx_ok = 0;
                break;
            case 12: {                                  /* G_MOVEWORD: w1 to the table's base for byte 3, plus bytes 1 and 2 */
                unsigned a = (b16(t, MW_TAB + (w0 & 0xff)) + ((w0 >> 8) & 0xffff)) & 0xfff;
                s16b(t, a, w1 >> 16);
                s16b(t, a + 2, w1 & 0xffff);
                f->ctx_ok = 0;
                if (a + 4 > VTX && a < VTX + NVTX * F3D_VSTRIDE)
                    f->vb_ok = 0;
                break;
            }
            case 13: case 14: case 15: {                /* (G_POPMTX and G_CULLDL do nothing but pass the loop's poll, as G_TRI1 does) */
                uint32_t st;
                if (slot == 15 && cmd_tri(f, w1) != HLE_OK)
                    return HLE_DECLINE;
                if (hle_poll_status(t, R_V0, &st))
                    return hle_decline(t, "SP_STATUS polled too often");
                if (st & SIG0)
                    return hle_decline(t, "the task yields");
                break;
            }
            default:
                break;
            }
        }
    }
    return hle_decline(t, "a display list without an end");
}

static int seta_run(struct hle_task *t, const struct hle_ucode *u)
{
    /* the tables as the data segments have them, relative to the loop's fetch: class 0 (slots 1, 3, 4, 6), class 2 from slot 2 */
    static const uint16_t tab_ex[18] = { 0x038, 0x130, 0x154, 0x438, 0x468, 0x468, 0x470, 0x478, 0x480, 0x498, 0x4a8, 0x4c0, 0x4c8, 0x504, 0x528, 0x430, 0x430, 0x53c };
    static const uint16_t tab_f3[18] = { 0x038, 0x130, 0x154, 0x438, 0x468, 0x468, 0x470, 0x000, 0x478, 0x490, 0x4a0, 0x4b8, 0x4c0, 0x4fc, 0x520, 0x430, 0x430, 0x534 };
    static const uint8_t idx[18] = { 1, 3, 4, 6, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47 };
    static int jit = -1;
    static uint8_t stops[1024];
    struct hle_cpu c;
    static struct seta f;
    const uint16_t *tab;
    unsigned k;
    int rc;
    (void)u;
    if (jit < 0)
        jit = getenv("HLE_SETA_JIT") != NULL;
    if (jit)
        return hle_decline(t, "SETA: left to the JIT (HLE_SETA_JIT)");
    if (hle_exact())
        return hle_interp_task(t);
    if (hle_dm32(t, 0xfc4) & 1)
        return hle_decline(t, "a yielded task's resume");
    stops[0x110 >> 2] = stops[0x150 >> 2] = 1;
    hle_cpu_init(t, &c, t->start_pc, 1u << 20);
    c.stop_set = stops;
    c.stop_pc = 0x1000;
    rc = hle_rsp_run(t, &c);
    while (rc == HLE_STOP && (t->imem[c.pc >> 2] != 0x40022000u || t->imem[(c.pc >> 2) + 1] != 0x30420080u) && c.steps < 8192)   /* (`mfc0 v0, SP_STATUS; andi v0, v0, 0x80`: the loop's poll) */
        rc = hle_rsp_run(t, &c);
    if (rc != HLE_STOP)
        return rc == HLE_OK ? hle_decline(t, "the task ended in its start-up code") : rc;
    memset(&f, 0, sizeof(f));
    f.t = t;
    f.c = &c;
    for (k = 0; k < sizeof(l_var) / sizeof(l_var[0]); k++)
        if (l_var[k].poll == c.pc && (hle_dm16(t, JT) & 0xfff) == l_var[k].loop && t->imem[(hle_dm16(t, JT + 8) & 0xfff) >> 2] == l_var[k].vtx_w0)
            f.v = &l_var[k];
    if (!f.v)
        return hle_decline(t, "none of the three texts");
    tab = f.v->ex ? tab_ex : tab_f3;
    for (k = 0; k < 18; k++)
        if ((hle_dm16(t, JT + 2 * idx[k]) & 0xfff) != (tab[k] ? f.v->loop + tab[k] : f.v->loop))
            return hle_decline(t, "the command tables are not what they were");
    if (*t->cr[4] & SIG0)
        return hle_decline(t, "the task yields");
    {
        uint32_t size = hle_dm32(t, 0xfec) - hle_dm32(t, 0xfe8);
        f.acc_lim = size >= ACC_MAX ? ACC_MAX : size & ~7u;
        if (f.acc_lim < 512)
            return hle_decline(t, "an RDP output buffer of less than 512 bytes");
    }
    if (hle_dm16(t, VTAB) != VTX || (REG(&f, R_GP) & 0xfff) != f.v->out)
        return hle_decline(t, "the buffers are not where they were");
    f.trace = getenv("HLE_SETA_TRACE") != NULL;
    return loop(&f);
}

static const struct hle_family l_fam = { .name = "seta", .run = seta_run };

/* dead at the end of a task: the lighting's scratch, the FIFO write position (the blocks are not the microcode's), the normalised matrix the microcode lights with, and everything
 * from the DMA buffer up (the multiply's scratch, the registers a flush saves, the output buffer) */
static const struct hle_dead_range l_dead[] = { { 0x090, 0x098 }, { FIFO_WP, FIFO_WP + 4 }, { 0x380, 0x3c0 }, { DMABUF, 0xfc0 } };
HLE_UCODE(l_seta_t) = { .id = 0x62a69d74a4d9e6f1ull, .name = "SETA Fast3D (Tetris 64)", .fam = &l_fam, .ring_off = 0xfe8, .dead = l_dead, .n_dead = 4 };
HLE_UCODE(l_seta_a) = { .id = 0x0d9f2668be9a09e3ull, .name = "SETA Fast3D (Eikou no Saint Andrews)", .fam = &l_fam, .ring_off = 0xfe8, .dead = l_dead, .n_dead = 4 };
HLE_UCODE(l_seta_p) = { .id = 0x3256b256ccee49d1ull, .name = "SETA Fast3D (Pachinko 365 Nichi, Morita Shougi 64)", .fam = &l_fam, .ring_off = 0xfe8, .dead = l_dead, .n_dead = 4 };

#endif
