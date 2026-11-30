/*
 * arMLEt - hle_f3dex2_dialects.c: further builds of the F3DEX2 family and its dialects, as DATA for the front-end of hle_f3dex2.c
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>

#include "f3dexbg_dmem.h"
#include "hle_f3dex2_int.h"

#ifdef ARMLET_NATIVE

static const struct f3dex2_build l_b_ex2_208 = {
    .head = 0x194, .copy = 0x210, .sync = 0x214, .segcopy = 0x220, .ef = 0x240, .ed = 0x24c, .tri1 = 0x7bc, .tri2 = 0x7b4, .vtx = 0x4f8,
    .mtx = 0x0f0, .geom = 0x1d8, .enddl = 0x1ec, .half2 = 0x200, .modvtx = 0xc80, .culldl = 0xc40, .branchz = 0xc68, .reject_mask = 0x7070, .load_key = 0xcf7664aee1658511ull };

/* F3DEX fifo 2.08 as Cruis'n Exotica has it (docs/ucode-f3dex2-dialects.md): 2.08's code with a command of its own (0xd5: a block of commands DMAed to DMEM and run from there, f3dex2_build.blk),
 * no G_POPMTX (0xd8 is a no-op), the clipper's vertices and the two output buffers 0x88 higher behind the block's room (the buffers 280 bytes each), and the FIFO bounds as constants in the flush
 * (0x1f0000 / 0x200000: what the game's OSTask has; f3dex2_run declines another task). The handlers are those of 2.08 at other pcs. */
static const struct f2_layout l_lay_cx = {
    .mv = 0x00, .p = 0x40, .mvp = 0x80, .persp_norm = 0xdc, .viewport_scale = 0xe0, .viewport_trans = 0xe8, .clip_ratio = 0x186, .const31 = 0x1b0, .const30 = 0x1c0,
    .fog_mul = 0x1e0, .fog_ofs = 0x1e2, .texture = 0x1e4, .tex_scale_s = 0x1e8, .tex_scale_t = 0x1ea, .geom = 0x1ec, .mvp_valid = 0x1d9, .lights_valid = 0x1dc, .lights_size = 0x1dd,
    .light_raw = 0x1f8, .light_base = 0x200, .tg = 0x1d0, .light_scale = 0x1c6, .light_scale_zex = 0x1ce, .vtab = 0x380, .clipmask = 0x3cc, .culltab = 0x3c2, .in = 0x920, .in_end = 0x9c8,
    .jump_table = 0x36e, .mw_max = 14, .geom_def = F2_GEOM_DEF, .movemem_tab = 0x2f0, .moveword_adj = 10238, .desc_light = 0x410, .desc_clip = 0x418, .clip_planes = 0x180, .clip_masks = 0x3f8, .out_bytes = 280, .out_toggle = 0x258 };
static const struct f2_pcs l_pcs_cx = { .dl = 0x000, .texture = 0x028, .texrect = 0x02c, .half1 = 0x030, .moveword = 0x038, .popmtx = 0xffff, .movemem = 0x0fc, .omh = 0x120, .oml = 0x124 };
static const struct f3dex2_build l_b_cx = {
    .head = 0x194, .copy = 0x27c, .sync = 0x280, .segcopy = 0x28c, .ef = 0x2ac, .ed = 0x2b8, .tri1 = 0x834, .tri2 = 0x82c, .vtx = 0x568,
    .mtx = 0x0c4, .geom = 0x244, .enddl = 0x258, .half2 = 0x26c, .modvtx = 0xcf8, .culldl = 0xcb8, .branchz = 0xce0, .reject_mask = 0x7070, .lay = &l_lay_cx, .pcs = &l_pcs_cx,
    .blk = 0x1e8, .blk_end = 0xa50, .load_key = 0x7cd0ff938bd03cb7ull };
static const struct hle_dead_range l_dead_cx[] = { F3DEX2_DEAD_RANGES, { 0xfb8, 0xfc0 } };
HLE_UCODE(l_ex2_cx) = { .id = 0x483b2d21de556d52ull, .name = "F3DEX 2.08 (Cruis'n Exotica)", .fam = &f3dex2_fam, .flags = HLE_F_NEAR_CLIP, .fam_data = &l_b_cx,
    .ring_off = 0xfe8, .dead = l_dead_cx, .n_dead = F3DEX2_N_DEAD_OUT + 1 };

/* (Bass Rush's tasks end in the L3DEX fifo 2.08 text they load: its display list buffer starts at 0x8e8, hle_l3dex2.c) */
static const struct hle_dead_range l_dead_ex2_208[] = { F3DEX2_DEAD_RANGES, { 0x8e8, 0x920 } };
HLE_UCODE(l_ex2_d2d1) = { .id = 0xd2d1f9f2e7dfe1abull, .name = "F3DEX 2.08 (WinBack, Mario Golf, Hydro Thunder, Dr. Mario 64, RR64 ...)", .fam = &f3dex2_fam, .flags = HLE_F_NEAR_CLIP, .fam_data = &l_b_ex2_208,
    .ring_off = 0xfe8, .dead = l_dead_ex2_208, .n_dead = F3DEX2_N_DEAD_OUT + 1 };

/* F3DEX2 2.04 (Buck Bumble, Cruis'n World) and 2.04H (Kirby 64, Super Smash Bros.) */
static const struct f3dex2_build l_b_ex2_204 = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x794, .tri2 = 0x78c, .vtx = 0x4e8,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc54, .culldl = 0xc14, .branchz = 0xc3c, .zex = 1, .gen204 = 1, .clip204 = 1, .reject_mask = 0x7070, .load_key = 0xc9eb7be30bec9b96ull };
static const struct f3dex2_build l_b_ex2_204h = {
    .head = 0x18c, .copy = 0x220, .sync = 0x224, .segcopy = 0x230, .ef = 0x250, .ed = 0x25c, .tri1 = 0x7ac, .tri2 = 0x7a4, .vtx = 0x500,
    .mtx = 0x0f0, .geom = 0x1e8, .enddl = 0x1fc, .half2 = 0x210, .modvtx = 0xc6c, .culldl = 0xc2c, .branchz = 0xc54, .mvp = 0x1b8, .zex = 1, .gen204 = 1, .clip204 = 1, .reject_mask = 0x7070, .load_key = 0xb5044ba83c39d3afull };
/* Cruis'n World's RDP ring (RDRAM 0x353380 ..) overlaps the last 0x120 bytes of the ucode data (0x352ca0 + 0x800): the lists a task writes there come back as data at the start of the next task,
 * into DMEM [0x6e0, 0x800), which is vertex slots 17 .. 22 (written before they are read). The lists differ from the JIT's in the stale second words of the sync commands (docs/design.md, "The RDP output
 * ring is a mask in RDRAM"), so those bytes of the next task's DMEM differ too; dead like the rest of the vertex area at the end of a task. */
static const struct hle_dead_range l_dead_204[] = { F3DEX2_DEAD_RANGES, { 0x6e0, 0x800 } };
HLE_UCODE(l_ex2_5dce) = { .id = 0x6635562b2dde31aeull, .name = "F3DEX 2.04 (Buck Bumble, Cruis'n World)", .fam = &f3dex2_fam, .flags = HLE_F_NEAR_CLIP, .fam_data = &l_b_ex2_204,
    .ring_off = 0xfe8, .dead = l_dead_204, .n_dead = F3DEX2_N_DEAD_OUT + 1 };
/* F3DEX.NoN 2.04: 2.04's record with the NoN reject mask (the derivation's, EXACT) */
static const struct f3dex2_build l_b_ex2_204n = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x794, .tri2 = 0x78c, .vtx = 0x4e8,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc54, .culldl = 0xc14, .branchz = 0xc3c, .zex = 1, .gen204 = 1, .clip204 = 1, .reject_mask = 0x70b0, .load_key = 0xea85615596620796ull };
HLE_UCODE(l_ex2_85b6) = { .id = 0x85b6239fe453f5aeull, .name = "F3DEX.NoN 2.04 (California Speed, CyberTiger, Monster Truck Madness 64)", .fam = &f3dex2_fam, .fam_data = &l_b_ex2_204n, F3DEX2_DEAD };
/* Kirby 64's tasks load S2DEX in the middle (G_LOAD_UCODE, docs/ucode-f3dex2-dialects.md section 5.6) and end with whatever DMEM the last build left: the S2DEX display list buffer and RDP output buffers are dead too
 * (the ranges of hle_s2dex2.c). The equivalence shim masks by the ucode a task starts with, so they are in this entry; Super Smash Bros., which shares the text, has them dead as well (the data segment of the next task
 * covers them, as in every build). */
static const struct hle_dead_range l_dead_204h[] = { F3DEX2_DEAD_RANGES, { 0x418, 0x890 }, { 0x8c0, 0xc90 } };
HLE_UCODE(l_ex2_e857) = { .id = 0xe857446754069ab5ull, .name = "F3DEX 2.04H (Kirby 64, Super Smash Bros.)", .fam = &f3dex2_fam, .flags = HLE_F_NEAR_CLIP, .fam_data = &l_b_ex2_204h,
    .ring_off = 0xfe8, .dead = l_dead_204h, .n_dead = F3DEX2_N_DEAD_OUT + 2 };

/* F3DEXBG.NoN 2.08 (Conker's Bad Fur Day): the F3DEX2 code with the state moved (the structures between 0x1d0 and 0x2e0 by 0x60 / 0x68, everything above by 0x260 / 0x298), a 16-byte output buffer
 * threshold (two buffers 320 bytes apart), a reject mask with the w lane instead of z, and G_TRI4 (opcodes 0x10 .. 0x1f). */

/* the lit G_VTX of F3DEXBG: the standard vertex pipeline with the build's own lighting (f3dexbg_fx.h) */
static int bg_lit_vtx(struct f3 *f)
{
    struct hle_task *t = f->t;
    uint32_t va = seg_addr(t, f->w1);
    const char *why;
    unsigned n = (f->w0 >> 12) & 0xff;
    if (f->ov == OV_UNKNOWN)
        return hle_decline(t, "unknown overlay");
    if (f->ov == OV_CLIP)                               /* the code at 0x2d8 (the clipping overlay's) loads the lighting overlay */
        f3_overlay_load(f, OV_LIGHT);
    if (f->lean) {
        if (va & 7)
            return hle_decline(t, "unaligned vertices");
    } else if (n >= 1 && n <= 32) {
        unsigned endslot = hle_dm16(t, F2_VTAB + (f->w0 & 0xfff));
        hle_dma_read(t, endslot - n * 16, va, n * 16 - 1);
    }
    why = fbg_cmd_vtx(t, f->w0, va, f->lean, f->k0 - F2_IN_REFILL);
    return why ? hle_decline(t, why) : HLE_OK;
}

static const struct f2_layout l_lay_bg = {
    .mv = 0x00, .p = 0x40, .mvp = 0x80, .persp_norm = 0xdc, .viewport_scale = 0xe0, .viewport_trans = 0xe8, .clip_ratio = 0x186, .const31 = 0x210, .const30 = 0x220,
    .fog_mul = 0x248, .fog_ofs = 0x24a, .texture = 0x24c, .tex_scale_s = 0x250, .tex_scale_t = 0x252, .geom = 0x254, .mvp_valid = 0x239, .lights_valid = 0x23c, .lights_size = 0x23f,
    .light_raw = 0x268, .light_base = 0x278, .tg = 0x230, .light_scale = 0x226, .light_scale_zex = 0x22e, .vtab = 0x618, .clipmask = 0x664, .culltab = 0x65a, .in = 0xbb8, .in_end = 0xc60,
    .jump_table = 0x5d6, .mw_max = 16, .geom_def = F2_GEOM_DEF | 0x400000, .movemem_tab = 0x550, .moveword_adj = 10848, .desc_light = 0x6a8, .desc_clip = 0x6b0, .clip_planes = 0x180, .clip_masks = 0x690, .out_bytes = 16, .out_toggle = 0x140, .no_lit = 1, .lit_vtx = bg_lit_vtx };
static const struct f3dex2_build l_b_bg = {
    .head = 0x194, .copy = 0x210, .sync = 0x214, .segcopy = 0x220, .ef = 0x240, .ed = 0x24c, .tri1 = 0xa70, .tri2 = 0xa68, .vtx = 0x6d8,
    .mtx = 0x0f0, .geom = 0x1d8, .enddl = 0x1ec, .half2 = 0x200, .modvtx = 0xf34, .culldl = 0xef4, .branchz = 0xf1c, .reject_mask = 0x70b0, .tri4 = 0x994, .lay = &l_lay_bg, .load_key = 0xe1ba4ab13432a1dfull };
/* dead at the end of a task, the standard table moved with the layout: the input buffer 0xbb8 .. 0xc60, the clipper's new vertices 0xc60 .. 0xe40, the two output buffers (16 bytes each, 0xe40 and 0xf00, with 0xb0 of
 * slack: up to 0xfb8), the clipper's polygon lists (0x662 .. 0x6a0), the OSTask word the initialisation stores, and the pad bytes of the light slots (13 slots of 48 bytes from 0x278: the lighting code stores whole vector lanes, the pad lane holds what the vector registers had) */
static const struct hle_dead_range l_dead_bg[] = { { 0x662, 0x6a0 }, { 0xbb8, 0xfb8 }, { 0xfc8, 0xfcc },
    { 0x27b, 0x27c }, { 0x27f, 0x280 }, { 0x2ab, 0x2ac }, { 0x2af, 0x2b0 }, { 0x2db, 0x2dc }, { 0x2df, 0x2e0 }, { 0x30b, 0x30c }, { 0x30f, 0x310 }, { 0x33b, 0x33c }, { 0x33f, 0x340 }, { 0x36b, 0x36c }, { 0x36f, 0x370 }, { 0x39b, 0x39c }, { 0x39f, 0x3a0 }, { 0x3cb, 0x3cc }, { 0x3cf, 0x3d0 }, { 0x3fb, 0x3fc }, { 0x3ff, 0x400 }, { 0x42b, 0x42c }, { 0x42f, 0x430 }, { 0x45b, 0x45c }, { 0x45f, 0x460 }, { 0x48b, 0x48c }, { 0x48f, 0x490 }, { 0x4bb, 0x4bc }, { 0x4bf, 0x4c0 } };
HLE_UCODE(l_bg) = { .id = 0xe48f5dc9bed2fe3dull, .name = "F3DEXBG.NoN 2.08 (Conker's Bad Fur Day)", .fam = &f3dex2_fam, .fam_data = &l_b_bg, .ring_off = 0xfe8, .dead = l_dead_bg, .n_dead = sizeof(l_dead_bg) / sizeof(l_dead_bg[0]) };

/* Builds derived offline from their texts (tools/derive_build.py, docs/ucode-derive.md; the jump tables and the load keys re-read from the dumps) and verified with ARMLET_HLE_VERIFY on the games that run them:
 * F3DEX.NoN 2.08 (the registered 2.08 with the NoN reject mask), F3DEX 2.06 (the pcs of OoT's F3DZEX.NoN 2.06H, the near-clipping reject mask, zex, but G_BRANCH_Z compares the screen z: bz_z; found by the synthetic `misc` case, 149 of 1000 seeds), F3DEX.NoN 2.07 (Donkey Kong 64's pcs, NoN reject mask).
 * Rocket's F3DEX 2.07 is Donkey Kong 64's text: the same id since the id covers the whole 4 KiB. */
/* a task that ends in a text it loaded leaves that build's scratch: S2DEX's display list buffer and output buffers (hle_s2dex2.c), the Rej texts' buffer at 0x910 (the equivalence shim masks by the ucode a task
 * starts with). Battlezone and Bomberman 64: The Second Attack load S2DEX fifo 2.08 from F3DEX.NoN 2.08. */
static const struct hle_dead_range l_dead_ex2_ld2[] = { F3DEX2_DEAD_RANGES, { 0x910, 0x920 }, { 0x418, 0x890 }, { 0x8c0, 0xc90 } };
#define EX2_LD2 .ring_off = 0xfe8, .dead = l_dead_ex2_ld2, .n_dead = sizeof(l_dead_ex2_ld2) / sizeof(l_dead_ex2_ld2[0])
static const struct f3dex2_build l_b_ex2_208n = {
    .head = 0x194, .copy = 0x210, .sync = 0x214, .segcopy = 0x220, .ef = 0x240, .ed = 0x24c, .tri1 = 0x7bc, .tri2 = 0x7b4, .vtx = 0x4f8,
    .mtx = 0x0f0, .geom = 0x1d8, .enddl = 0x1ec, .half2 = 0x200, .modvtx = 0xc80, .culldl = 0xc40, .branchz = 0xc68, .reject_mask = MUT(318, 0x70b0, 0x7070), .load_key = 0x6f36ef1549b31211ull };
HLE_UCODE(l_ex2_9875) = { .id = 0x9875370e17e420abull, .name = "F3DEX.NoN 2.08 (Banjo-Tooie, LEGO Racers, Star Wars Episode I Racer)", .fam = &f3dex2_fam, .fam_data = &l_b_ex2_208n, EX2_LD2 };
static const struct f3dex2_build l_b_ex2_206 = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x7b4, .tri2 = 0x7ac, .vtx = 0x4f0,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc74, .culldl = 0xc34, .branchz = 0xc5c, .zex = 1, .bz_z = 1, .reject_mask = MUT(320, 0x7070, 0x70b0), .load_key = 0x549ebb163e63b994ull };
HLE_UCODE(l_ex2_0bbe) = { .id = 0x0bbec7c325e9cca8ull, .name = "F3DEX 2.06 (Blues Brothers 2000, Harvest Moon 64, Gauntlet Legends)", .fam = &f3dex2_fam, .flags = HLE_F_NEAR_CLIP, .fam_data = &l_b_ex2_206, F3DEX2_DEAD };
static const struct f3dex2_build l_b_ex2_207n = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x7b4, .tri2 = 0x7ac, .vtx = 0x4f0,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc78, .culldl = 0xc38, .branchz = 0xc60, .reject_mask = MUT(319, 0x70b0, 0x7070), .load_key = 0xa8d17cd78a5b4e14ull };
HLE_UCODE(l_ex2_d8bd) = { .id = 0xd8bde2727be1cf28ull, .name = "F3DEX.NoN 2.07 (Tonic Trouble)", .fam = &f3dex2_fam, .fam_data = &l_b_ex2_207n, F3DEX2_DEAD };
/* F3DZEX.NoN fifo 2.08I (Majora's Mask): Paper Mario's 2.08 text plus four words: the init `vor`, the NoN reject mask (twice) and the G_BRANCH_Z source `lh 6(vertex)` with zex = 0 (bz_w) */
static const struct f3dex2_build l_b_mm = {
    .head = 0x194, .copy = 0x210, .sync = 0x214, .segcopy = 0x220, .ef = 0x240, .ed = 0x24c, .tri1 = 0xa44, .tri2 = 0xa3c, .vtx = 0x780,
    .mtx = 0x0f0, .geom = 0x1d8, .enddl = 0x1ec, .half2 = 0x200, .modvtx = 0xf08, .culldl = 0xec8, .branchz = 0xef0, .bz_w = 1, .reject_mask = 0x70b0, .load_key = 0xc9efea08ae04999bull };
HLE_UCODE(l_mm) = { .id = 0x1c724a38139c0669ull, .name = "F3DZEX.NoN fifo 2.08I (Majora's Mask)", .fam = &f3dex2_fam, .fam_data = &l_b_mm, F3DEX2_DEAD };
/* F3DEX.NoN fifo 2.05 (the Turok 2 engine): F3DEX 2.06's text with the NoN mask, the 2.04 clipper reciprocal (clip204) and a point-light pass in G_VTX (0x624 .. 0x6dc, the code behind it
 * 0xb0 higher): with geometry bit 0x80, up to 8 lights at DMEM 0x250 add colour x max(radius - Manhattan distance, 0) x scale to the vertex colour (plight, hle_f3dex2.c plight_pass) */
static const struct f3dex2_build l_b_turok = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x864, .tri2 = 0x85c, .vtx = 0x4e8,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xd24, .culldl = 0xce4, .branchz = 0xd0c, .zex = 1, .clip204 = MUT(494, 1, 0), .bz_z = 1, .plight = 1,
    .reject_mask = 0x70b0, .load_key = 0x140511db5b423647ull };
static const struct hle_dead_range l_dead_turok[] = { F3DEX2_DEAD_RANGES, { 0x2d0, 0x2d8 } };      /* (the point-light pass's scratch: the colours of a pair, written before every read) */
HLE_UCODE(l_turok) = { .id = 0x7847866d95f40933ull, .name = "F3DEX.NoN fifo 2.05 (Turok 2, Turok 3, Turok: Rage Wars, Armorines, South Park)", .fam = &f3dex2_fam, .fam_data = &l_b_turok,
    .ring_off = 0xfe8, .dead = l_dead_turok, .n_dead = F3DEX2_N_DEAD_OUT + 1 };

/* Texts of the retail sweep that derive EXACT (docs/ucode-derive.md; registered 2026-11-28 so that they run from the first task and on every command, not only on what a latch has validated).
 * The records are the derivation's: 2.06's commands with the flags the text decides. */
/* their tasks may end in a text they load (F3DLX.Rej 2.03 / 2.05: its display list buffer begins 0x10 lower; S2DEX 2.05: its state and buffers), whose dead ranges are theirs too
 * (the equivalence shim masks by the ucode a task starts with) */
static const struct hle_dead_range l_dead_ex2_ld[] = { F3DEX2_DEAD_RANGES, { 0x910, 0x920 } };
#define EX2_LD .ring_off = 0xfe8, .dead = l_dead_ex2_ld, .n_dead = sizeof(l_dead_ex2_ld) / sizeof(l_dead_ex2_ld[0])
static const struct f3dex2_build l_b_ex2_205n = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x7ac, .tri2 = 0x7a4, .vtx = 0x4e8,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc6c, .culldl = 0xc2c, .branchz = 0xc54, .clip204 = 1, .zex = 1, .bz_z = 1, .reject_mask = 0x70b0, .load_key = 0xe72e59bba43c0541ull };
HLE_UCODE(l_ex2_1393) = { .id = 0x139348abec82deadull, .name = "F3DEX.NoN 2.05 (Carmageddon 64, Extreme-G XG2, NFL Quarterback Club 2000 / 2001)", .fam = &f3dex2_fam, .fam_data = &l_b_ex2_205n, EX2_LD };
/* F3DAM fifo 2.05 (docs/ucode-f3dex2-dialects.md): F3DEX.NoN 2.05 with the state from the geometry mode up 8 bytes higher */
static const struct f2_layout l_lay_am = {
    .mv = 0x00, .p = 0x40, .mvp = 0x80, .persp_norm = 0xdc, .viewport_scale = 0xe0, .viewport_trans = 0xe8, .clip_ratio = 0x186, .const31 = 0x1b0, .const30 = 0x1c0,
    .fog_mul = 0x1e0, .fog_ofs = 0x1e2, .texture = 0x1e4, .tex_scale_s = 0x1e8, .tex_scale_t = 0x1ea, .geom = 0x1f4, .mvp_valid = 0x1d9, .lights_valid = 0x1dc, .lights_size = 0x1dd,
    .light_raw = 0x200, .light_base = 0x208, .tg = 0x1d0, .light_scale = 0x1c6, .light_scale_zex = 0x1ce, .vtab = 0x388, .clipmask = 0x3d4, .culltab = 0x3ca, .in = 0x928, .in_end = 0x9d0,
    .jump_table = 0x376, .mw_max = 14, .geom_def = F2_GEOM_DEF | 0x2000u, .movemem_tab = 0x2f8, .moveword_adj = 10246, .desc_light = 0x418, .desc_clip = 0x420, .clip_planes = 0x180, .clip_masks = 0x400, .out_bytes = 344, .out_toggle = 0x218 };
static const struct hle_dead_range l_dead_am[] = { { 0x3d2, 0x410 }, { 0x928, 0xfb8 }, { 0xfc8, 0xfcc },
    { 0x20b, 0x20c }, { 0x20f, 0x210 }, { 0x223, 0x224 }, { 0x227, 0x228 }, { 0x23b, 0x23c }, { 0x23f, 0x240 }, { 0x253, 0x254 }, { 0x257, 0x258 },
    { 0x26b, 0x26c }, { 0x26f, 0x270 }, { 0x283, 0x284 }, { 0x287, 0x288 }, { 0x29b, 0x29c }, { 0x29f, 0x2a0 }, { 0x2b3, 0x2b4 }, { 0x2b7, 0x2b8 }, { 0x2cb, 0x2cc }, { 0x2cf, 0x2d0 } };
static const struct f3dex2_build l_b_am = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x80c, .tri2 = 0x804, .vtx = 0x4e8, .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8,
    .modvtx = 0xcd0, .culldl = 0xc90, .branchz = 0xcb8, .clip204 = 1, .zex = 1, .bz_z = 1, .reject_mask = 0x7070, .am = 1, .lay = &l_lay_am, .load_key = 0x335c2ecc230ff508ull };
HLE_UCODE(l_am_3f72) = { .id = 0x3f727d8637366f14ull, .name = "F3DAM fifo 2.05 (Hey You, Pikachu!)", .fam = &f3dex2_fam, .fam_data = &l_b_am, .ring_off = 0xfe8, .dead = l_dead_am, .n_dead = sizeof(l_dead_am) / sizeof(l_dead_am[0]) };
static const struct f3dex2_build l_b_ex2_205 = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x7ac, .tri2 = 0x7a4, .vtx = 0x4e8,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc6c, .culldl = 0xc2c, .branchz = 0xc54, .clip204 = 1, .zex = 1, .bz_z = 1, .reject_mask = 0x7070, .load_key = 0x9a8102d791623c41ull };
HLE_UCODE(l_ex2_9798) = { .id = 0x97989ee9c10ef7adull, .name = "F3DEX 2.05 (Chameleon Twist 2, NBA Jam 2000, NFL Blitz, Nushi Zuri 64, V-Rally Edition 99)", .fam = &f3dex2_fam, .fam_data = &l_b_ex2_205, EX2_LD2 };
static const struct f3dex2_build l_b_ex2_206n = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x7b4, .tri2 = 0x7ac, .vtx = 0x4f0,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc74, .culldl = 0xc34, .branchz = 0xc5c, .zex = 1, .bz_z = 1, .reject_mask = 0x70b0, .load_key = 0xacd169b25cb06f94ull };
HLE_UCODE(l_ex2_f8d3) = { .id = 0xf8d3b2039771caa8ull, .name = "F3DEX.NoN 2.06 (Rally Challenge 2000, Big Mountain 2000)", .fam = &f3dex2_fam, .fam_data = &l_b_ex2_206n, EX2_LD };
static const struct f3dex2_build l_b_ex2_203n = {
    .head = 0x18c, .copy = 0x208, .sync = 0x20c, .segcopy = 0x218, .ef = 0x238, .ed = 0x244, .tri1 = 0x794, .tri2 = 0x78c, .vtx = 0x4e8,
    .mtx = 0x0f0, .geom = 0x1d0, .enddl = 0x1e4, .half2 = 0x1f8, .modvtx = 0xc54, .culldl = 0xc14, .branchz = 0xc3c, .gen204 = 1, .clip204 = 1, .zex = 1, .reject_mask = 0x70b0, .load_key = 0x150c9a0407abff96ull };
HLE_UCODE(l_ex2_4ecf) = { .id = 0x4ecfff3f7a5e1daeull, .name = "F3DEX.NoN 2.03 (Starshot)", .fam = &f3dex2_fam, .fam_data = &l_b_ex2_203n, EX2_LD };
/* (the last word of a light slot, + 0x14: lanes the light setup stores along with the transformed direction and nothing reads; they differ from the JIT's where the setup ran on other vector
 * leftovers. Proven by the poison run of Doubutsu no Mori, docs/testing.md) */
#define ZEX_J_L(k) { 0x214 + 0x18 * (k), 0x218 + 0x18 * (k) }
static const struct hle_dead_range l_dead_zex_208j[] = { F3DEX2_DEAD_RANGES, ZEX_J_L(0), ZEX_J_L(1), ZEX_J_L(2), ZEX_J_L(3), ZEX_J_L(4), ZEX_J_L(5), ZEX_J_L(6), ZEX_J_L(7) };
static const struct f3dex2_build l_b_zex_208j = {
    .head = 0x194, .copy = 0x210, .sync = 0x214, .segcopy = 0x220, .ef = 0x240, .ed = 0x24c, .tri1 = 0xa44, .tri2 = 0xa3c, .vtx = 0x780,
    .mtx = 0x0f0, .geom = 0x1d8, .enddl = 0x1ec, .half2 = 0x200, .modvtx = 0xf08, .culldl = 0xec8, .branchz = 0xef0, .bz_w = 1, .reject_mask = 0x70b0, .load_key = 0x3142cd005ff99d95ull };
HLE_UCODE(l_zex_c9d9) = { .id = 0xc9d913532a419fbfull, .name = "F3DZEX.NoN 2.08J (Doubutsu no Mori)", .fam = &f3dex2_fam, .fam_data = &l_b_zex_208j, .ring_off = 0xfe8, .dead = l_dead_zex_208j, .n_dead = sizeof(l_dead_zex_208j) / sizeof(l_dead_zex_208j[0]) };

#endif
