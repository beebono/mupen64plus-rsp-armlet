/*
 * arMLEt - hle_rogue.c: Factor 5's first microcode (Star Wars: Rogue Squadron; docs/ucode-indy.md has the family, hle_fac5.h what it shares with Indiana Jones')
 *
 * The command loop in C on the real DMEM: the list chunks, the RDP commands and their flush (after every command here), the list calls, the other-mode and state commands.
 * The geometry commands (matrices, vertices, triangles, patches, sprites) run on the microcode's own code, one command at a time (fac5_interp): under construction, and only with
 * HLE_ROGUE_DEV set, because a task on the interpreter costs more than on the JIT.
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

#ifdef ARMLET_HLE_MUTATE
#define MUT(n, ok, bad) (ARMLET_HLE_MUTATE == (n) ? (bad) : (ok))
#else
#define MUT(n, ok, bad) (ok)
#endif

/* pcs of the handlers, as the tables at DMEM 214 (class 0) and 100 (classes 1 and 2) hold them */
enum { H_NOP = 0x0d8, H_NEXT = 0x0e0, H_DL = 0x2a0, H_BRANCH = 0x2b8, H_END = 0x2c4, H_MASK_H = 0x2e4, H_MASK_L = 0x2ec, H_OTHER_H = 0x2fc, H_OTHER_L = 0x304,
       H_GSET = 0x350, H_GCLR = 0x35c, H_TEXTURE = 0x370, H_MOVEWORD = 0x390, PC_EXIT = 0x0e8, RA_TAIL = 0x10d8, RA_HEAD = 0x090, RA_LOOP = 0x1088, R_S8 = 30, R_RA = 31, SIG0 = 0x80, POLL_LIMIT = 30000 };
static const struct fac5_layout l_lay = { .head = 0x090, .cmd_lo = 0x170, .cmd_hi = 0x278, .chunk_len = 271, .out_lo = 0xd60, .stack = 0x650 };

struct rogue {
    struct fac5 g;
    struct fac5_layout lay;             /* (l_lay with the addresses that hang on the pointer block) */
    int trace;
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
            default: {                                  /* the microcode's own code */
                int r = fac5_interp(&f->g, 4);          /* (behind the poll, which the loop made) */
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
        dev = getenv("HLE_ROGUE_DEV") != NULL;
    if (!dev)
        return hle_decline(t, "Rogue Squadron's microcode: no native front-end yet");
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
static const struct hle_dead_range l_dead[] = { { 0x170, 0x280 } };
HLE_UCODE(l_f5_rogue) = { .id = 0xbfbf54965f2e9bc4ull, .name = "Star Wars: Rogue Squadron", .fam = &l_fam, .ring_off = 0xfe8, .dead = l_dead, .n_dead = 1 };

#endif
