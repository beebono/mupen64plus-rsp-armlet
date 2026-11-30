/*
 * arMLEt - hle_fac5.h: what Factor 5's two microcodes have in common (Rogue Squadron's: hle_rogue.c; Indiana Jones' and Battle for Naboo's: hle_indy.c; docs/ucode-indy.md)
 *
 * Both run the same command loop: the display list is a chain of chunks (a link word, a second word, 32 commands) read into a buffer in DMEM, s1 the next command; the RDP
 * commands are collected in an output buffer (s0) and flushed to the FIFO in RDRAM, whose bounds and write pointer are three words of a pointer block (s2); a list call pushes
 * the chunk and the command pointer on a stack in DMEM. The addresses differ and are a layout record here. The lean mode reads the list from RDRAM and does not keep the buffer.
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef ARMLET_HLE_FAC5_H
#define ARMLET_HLE_FAC5_H

#include <stdint.h>
#include <string.h>

#include "f3d_dmem.h"
#include "f3d_fx.h"
#include "hle.h"

/* the mutation checks of the task-level path (tools/hle/mutcheck.sh): 173 the flush's wrap test, 174 the command pointer a list call pushes */
#ifndef MUT
#ifdef ARMLET_HLE_MUTATE
#define MUT(n, ok, bad) (ARMLET_HLE_MUTATE == (n) ? (bad) : (ok))
#else
#define MUT(n, ok, bad) (ok)
#endif
#endif

struct fac5_layout {
    uint16_t head;                      /* the command loop's first instruction (the status poll) */
    uint16_t cmd_lo, cmd_hi;            /* the command buffer: the chunk's first word, and where s1 stands when the chunk is used up */
    uint16_t chunk_len;                 /* the DMA length register of a chunk load */
    uint16_t out_lo;                    /* the output buffer */
    uint16_t next_chunk, this_chunk;    /* DMEM: the link of the chunk after the buffer's, the address of the buffer's */
    uint16_t stack, depth;              /* the list stack (8 bytes a level: chunk, command pointer) and its depth byte */
};

struct fac5 {
    struct hle_task *t;
    struct hle_cpu *c;
    const struct fac5_layout *L;
    uint32_t pb;                        /* the pointer block (register s2): FIFO start, end, write pointer */
    int lean;
    int flush_dma;                      /* the flush is the microcode's DMA in the lean mode too (the DMA registers end as its last one leaves them) */
    uint32_t last_list;                 /* lean: the chunk whose load was the microcode's last DMA (no flush since), or 1: fac5_settle makes that DMA at the end of the task */
    uint32_t buf_chunk;                 /* the chunk the DMEM buffer was last filled with for the interpreter (fac5_stage; 1: none) */
};

enum { FAC5_S0 = 16, FAC5_S1 = 17, FAC5_S2 = 18, FAC5_ENDED = 1000, FAC5_EXIT = 1001 };

/* the word at byte `off` of the command buffer */
static inline uint32_t fac5_chunk_word(const struct fac5 *g, unsigned off)
{
    if (!g->lean)
        return hle_dm32(g->t, g->L->cmd_lo + off);
    return hle_rd32(g->t, hle_dm32(g->t, g->L->this_chunk) + off);
}

/* The flush: the bytes between the buffer's start and s0 go to the FIFO at the write pointer; a block that does not fit before the end starts over at the FIFO's start, for which the
 * microcode waits for the RDP (nothing waits with the video plugin synchronous: a state in which it would wait for ever declines). */
static inline int fac5_flush(struct fac5 *g)
{
    struct hle_task *t = g->t;
    uint32_t s0 = g->c->r[FAC5_S0], cur = hle_dm32(t, g->pb + 8), n = s0 - g->L->out_lo, end = hle_dm32(t, g->pb + 4), cr;
    if (!n)
        return HLE_OK;
    if ((int32_t)(end - (cur + n)) < MUT(173, 0, 1)) {
        if (*t->cr[11] & 0x400)
            return hle_decline(t, "FIFO: DPC start valid while wrapping");
        cur = hle_dm32(t, g->pb);
        if (*t->cr[10] == cur)
            return hle_decline(t, "FIFO: the RDP stands at the start while wrapping");
        hle_mtc0(t, 8, cur);
    }
    cr = *t->cr[10];
    if ((int32_t)(cur - cr) < 0 && (int32_t)(cur + n - cr) >= 0)
        return hle_decline(t, "FIFO: the RDP is in the way");
    if (g->lean && !g->flush_dma && !(cur & 7) && !(n & 7))
        hle_rdram_write(t, cur, &t->dmem[g->L->out_lo >> 2], n);
    else
        hle_dma_write(t, g->L->out_lo, cur, n - 1);
    g->last_list = 1;
    hle_st32(t, g->pb + 8, cur + n);
    hle_mtc0(t, 9, cur + n);
    g->c->r[FAC5_S0] = g->L->out_lo;
    return HLE_OK;
}

/* the chunk at RDRAM address `addr` becomes the buffer's: s1 at its first command, the link of the chunk after it kept */
static inline int fac5_set_list(struct fac5 *g, uint32_t addr)
{
    struct hle_task *t = g->t;
    if (g->lean && (addr & 7))
        return hle_decline(t, "a display list chunk that is not 8-byte aligned");
    hle_st32(t, g->L->this_chunk, addr);
    g->c->r[FAC5_S1] = g->L->cmd_lo + 8u;
    if (!g->lean)
        hle_dma_read(t, g->L->cmd_lo, addr, g->L->chunk_len);
    else
        g->last_list = addr;
    hle_st32(t, g->L->next_chunk, fac5_chunk_word(g, 0));
    return HLE_OK;
}

/* a list call: the chunk and the command pointer (past the command) are pushed, the list goes on at `target` */
static inline int fac5_call(struct fac5 *g, uint32_t target, unsigned max_depth)
{
    struct hle_task *t = g->t;
    unsigned depth = hle_dm8(t, g->L->depth);
    if (depth > max_depth)
        return hle_decline(t, "the display list stack is deeper than DMEM allows");
    hle_st32(t, g->L->stack + depth, hle_dm32(t, g->L->this_chunk));
    hle_st32(t, g->L->stack + depth + 4, g->c->r[FAC5_S1] + MUT(174, 0u, 8u));
    hle_st8(t, g->L->depth, (uint8_t)(depth + 8));
    return fac5_set_list(g, target);
}

/* The end of a lean task: when the microcode's last DMA was a chunk load, it is made now, so that the DMA registers end as its own run leaves them */
static inline void fac5_settle(struct fac5 *g)
{
    if (g->lean && g->last_list != 1) {
        hle_dma_read(g->t, g->L->cmd_lo, g->last_list, g->L->chunk_len);
        g->buf_chunk = g->last_list;
        g->last_list = 1;
    }
}

/* The command at s1 on the microcode's own code, to the next command fetch (`skip`: the bytes of the loop head the caller has done itself: the status poll). The lean mode does not keep the command buffer in DMEM: the chunk is copied in first (once per chunk).
 * Returns HLE_OK at the next fetch, FAC5_ENDED when the task ended there (the code's break), or a decline. */
/* fac5_interp_hooked: the same with more stops (`stops`, 1024 flags by pc / 4): at one of them `hook` does in C what the code there does and sets the pc to go on at (HLE_OK), or leaves
 * the pc for the code to run itself (HLE_STOP), or declines */
static inline int fac5_interp_hooked(struct fac5 *g, unsigned skip, const uint8_t *stops, int (*hook)(void *ctx, unsigned pc), void *ctx)
{
    struct hle_task *t = g->t;
    struct hle_cpu *c = g->c;
    unsigned n;
    int rc;
    if (g->lean) {
        uint32_t a = hle_dm32(t, g->L->this_chunk);
        if (a != g->buf_chunk) {
            unsigned i;
            n = (g->L->chunk_len | 7u) + 1;
            for (i = 0; i < n; i += 4)
                hle_st32(t, g->L->cmd_lo + i, hle_rd32(t, a + i));
            g->buf_chunk = a;
        }
    }
    c->pc = g->L->head + skip;
    c->stop_pc = g->L->head;
    c->steps = 0;
    g->last_list = 1;                                   /* (whatever DMA the code makes is the last one; a chunk load before it no longer is) */
    for (n = 0;;) {
        c->stop_set = stops;
        rc = hle_rsp_run(t, c);
        c->stop_set = NULL;
        if (rc != HLE_STOP || c->pc == g->L->head || !hook)
            break;
        rc = hook(ctx, c->pc);
        if (rc != HLE_OK && rc != HLE_STOP)
            return rc;
        if (++n > 100000)
            return hle_decline(t, "a command on the microcode's own code that does not end");
        c->steps = 0;
    }
    if (g->lean && hle_dm32(t, g->L->this_chunk) != g->buf_chunk)
        g->buf_chunk = hle_dm32(t, g->L->this_chunk);       /* (the code loaded another chunk itself: the buffer is that one's) */
    return rc == HLE_STOP ? HLE_OK : rc == HLE_OK ? FAC5_ENDED : rc;
}

static inline int fac5_interp(struct fac5 *g, unsigned skip)
{
    return fac5_interp_hooked(g, skip, NULL, NULL, NULL);
}

/* The triangle code both microcodes share (Indiana Jones' pc 0x1d8, Rogue Squadron's 0x828), without what it leaves in the vector registers: the three 40-byte vertex records at a[] are
 * sorted through the tables at `sort` (four of 7 bytes: the offsets of the three records in the staging words at `stage`, and the parity), and the setup makes the RDP command. Returns
 * F3D_TRI_OK with the command in cmd[0 .. *len) and the sorted order in ord[], or F3D_TRI_CULL / another result with nothing drawn. This is the plain form: a textured triangle with
 * geometry mode bit 12 takes its texture rows from lanes earlier code left in the registers, which hle_indy.c follows (its section 8) and this does not: such a triangle comes out with the
 * rows of the records instead, close but not the microcode's bits. */
static inline int fac5_tri_kernel(struct hle_task *t, const unsigned a[3], uint32_t geom, unsigned persp, unsigned tile_byte, unsigned sort, unsigned stage, struct f3d_tri_in *ti,
                                  struct f3d_vtx v[3], uint8_t *cmd, unsigned *len)
{
    unsigned code, k;
    for (k = 0; k < 3; k++)
        f3d_load_vtx(&v[k], t->dmem, a[k]);
    memset(ti, 0, sizeof(*ti));
    for (k = 0; k < 3; k++)
        ti->v[k] = &v[k];
    ti->geom = geom;
    ti->persp = (uint16_t)persp;
    ti->tile_byte = (uint8_t)tile_byte;
    ti->reject_mask = 0x7070;
    ti->clip_mask = 0x4343;
    ti->variant = F3D_TRIV_INDY;
    ti->sort_given = 1;
    code = (unsigned)(v[2].sy < v[1].sy) << 2 | (unsigned)(v[1].sy < v[0].sy) << 1 | (unsigned)(v[0].sy < v[2].sy);
    ti->ord[2] = hle_dm8(t, sort + code) >> 1;
    ti->ord[1] = hle_dm8(t, sort + 7 + code) >> 1;
    ti->ord[0] = hle_dm8(t, sort + 14 + code) >> 1;
    ti->par = hle_dm8(t, sort + 21 + code) != 0;
    for (k = 0; k < 3; k++)
        if (ti->ord[k] > 2 || (hle_dm8(t, sort + 7 * (2 - k) + code) & 1)) {
            hle_decline(t, "the sort table is not what it was");
            return -1;
        }
    hle_st16(t, stage, (uint16_t)a[0]);
    hle_st16(t, stage + 2, (uint16_t)a[1]);
    hle_st16(t, stage + 4, (uint16_t)a[2]);
    if ((geom & 0x1002) == 0x1002) {                    /* bit 12: s and t unscaled; their fractions and w are the leftover lanes: taken as 0 and 1 here */
        static int32_t raw[9];
        for (k = 0; k < 3; k++) {
            unsigned r = a[ti->ord[k]];
            raw[3 * k] = (int32_t)((uint32_t)hle_dm16(t, r + 20) << 16);
            raw[3 * k + 1] = (int32_t)((uint32_t)hle_dm16(t, r + 22) << 16);
            raw[3 * k + 2] = 0x00010000;
        }
        ti->tex_raw = raw;
        ti->tex_wm = 0;
    }
    return f3d_tri_setup_noclip(ti, cmd, len);
}

/* The vertex transform both microcodes share (Indiana Jones' pc 0x834, with an offset vector added to the positions first; Rogue Squadron's 0x5d8): n positions of 8 bytes at `src` to the
 * 40-byte records at `dst`, in pairs (an odd count transforms one more, of which the fog byte is stored and the clip flags are kept). The context is the caller's (matrix, viewport,
 * limits, fog). Returns the word the code leaves in t3: the clip flags of the last pair. `in` gives the positions when the caller has changed them (the offset), else NULL. */
static inline uint32_t fac5_vertices(struct hle_task *t, const struct f3d_vctx *c, unsigned cnt, unsigned src, unsigned dst, const struct f3d_vin *pos)
{
    unsigned tot = (cnt + 1) & ~1u, i, k;
    int fog = (c->geom & F3D_G_FOG) != 0;
    struct f3d_vin in[64];
    struct f3d_vtx out[64];
    if (!pos) {
        memset(in, 0, sizeof(in[0]) * tot);
        for (i = 0; i < tot; i++) {
            in[i].x = (int16_t)hle_dm16(t, src + 8 * i);
            in[i].y = (int16_t)hle_dm16(t, src + 8 * i + 2);
            in[i].z = (int16_t)hle_dm16(t, src + 8 * i + 4);
        }
        pos = in;
    }
    f3d_vtx_xform(c, pos, tot, out);
    for (i = 0; i < tot; i++) {
        unsigned a = dst + 40 * i;
        if (i < cnt) {
            for (k = 0; k < 4; k++) {
                hle_st16(t, a + 2 * k, (uint16_t)out[i].cx[k]);
                hle_st16(t, a + 8 + 2 * k, out[i].cf[k]);
            }
            hle_st16(t, a + 24, (uint16_t)out[i].sx);
            hle_st16(t, a + 26, (uint16_t)out[i].sy);
            hle_st16(t, a + 28, (uint16_t)out[i].sz);
            hle_st16(t, a + 30, out[i].szf);
            hle_st16(t, a + 32, (uint16_t)out[i].rwi);
            hle_st16(t, a + 34, out[i].rwf);
            hle_st16(t, a + 36, out[i].flags);
            if (i & 1)                                  /* (the pair's word store at +76: the first vertex's flags land in the second record's padding) */
                hle_st16(t, a + 38, out[i - 1].flags);
        }
        if (fog)
            hle_st8(t, a + 19, out[i].col[3]);
    }
    return (out[tot - 2].flags & 0x7070u) | ((uint32_t)(out[tot - 1].flags & 0x7070u) << 16);
}

/* the command's bytes to the output buffer at s0 */
static inline void fac5_emit(struct fac5 *g, const uint8_t *cmd, unsigned len)
{
    uint32_t s0 = g->c->r[FAC5_S0];
    unsigned k;
    for (k = 0; k < len; k += 4)
        hle_st32(g->t, s0 + k, (uint32_t)cmd[k] << 24 | (uint32_t)cmd[k + 1] << 16 | (uint32_t)cmd[k + 2] << 8 | cmd[k + 3]);
    g->c->r[FAC5_S0] = s0 + len;
}

#endif
