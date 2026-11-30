# F3DEX2 dialects on the task-level path

[ucode-f3dex2.md](ucode-f3dex2.md) describes the four builds the F3DEX2 front-end was written from (Donkey Kong 64, Paper Mario, Ocarina of Time, Pokemon Snap). This page is what was found when
the survey's other F3DEX2 texts ([ucode-survey.md](ucode-survey.md)) were put through the same front-end, which builds are claimed, which are not and why. Each build is a table entry in
`src/hle/hle_f3dex2_dialects.c` (its own translation unit; the types it shares with `hle_f3dex2.c` are in `hle_f3dex2_int.h`); a build that moved the microcode's DMEM state has a `struct f2_layout` of its own (`f3dex2_dmem.h`), a build with other
handler pcs for the commands below 0x170 a `struct f2_pcs`, and commands the standard front-end does not have are run by the build's `ext_cmd` hook (`hle_f3dex2_int.h`, `K_EXT`).

## 1. Claimed

| id | build | games | what is different from the four |
|---|---|---|---|
| `d2d1f9f2e7dfe1ab` | F3DEX 2.08 | Dr. Mario 64, RR64; WinBack (the main text), 007 TWINE, Hot Wheels, Hydro Thunder, Mario Golf / Tennis, Ogre Battle | only pcs (vertex 0x4f8, triangles 0x7bc / 0x7b4, MODIFYVTX 0xc80, CULLDL 0xc40, BRANCH_Z 0xc68); Dr. Mario 64 / RR64 were registered as a second id (`ac310503c83b23ea`) until 2026-10-16: the same 4 KiB, hashed over a smaller `ucode_size` |
| `33dc705a5e4d39ae` | F3DEX 2.03 | F-Zero X (its first text) | pcs again (vertex 0x4e8, triangles 0x794 / 0x78c, `.head 0x18c`, `.copy 0x208`, `.sync 0x20c`, `.segcopy 0x218`, `.ef 0x238`, `.ed 0x244`, `.mtx 0x0f0`, `.geom 0x1d0`, `.enddl 0x1e4`, `.half2 0x1f8`, `.modvtx 0xc54`, `.culldl 0xc14`, `.branchz 0xc3c`, load key `0xd02467acf66d7396`) with **`zex = 1` and `gen204 = 1`** (the 2.04 values): registered again (`l_b_ex2_203` in `hle_rej.c`) after the removal of 2026-10-16, which was an entry with both off ([ucode-rej.md](ucode-rej.md) section 2). The text ends by loading F3DFLX.Rej; its lit vertices are the F3DFLX.Rej lighting of the next text, not this one's, so the lit synthetic case is not tested here (the overlay is missing in the snapshots) and lit vertices decline |
| `e48f5dc9bed2fe3d` | F3DEXBG.NoN 2.08 | Conker's Bad Fur Day | section 2 |
| `6635562b2dde31ae` | F3DEX 2.04 | Buck Bumble, Cruis'n World | the generation before 2.05: the triangle code of F3DZEX, an unclamped screen z, another clipper tail, a lighting overlay with a slip; section 5 |
| `e857446754069ab5` | F3DEX 2.04H | Super Smash Bros.; Kirby 64 (loads S2DEX and back in every task: section 5.6) | 2.04 with `G_SPECIAL_1` (0xd5) added: 24 bytes inserted at 0x1b8, the pcs above it +0x18; section 5 |
| `9875370e17e420ab` | F3DEX.NoN 2.08 | Banjo-Tooie, LEGO Racers, Star Wars Episode I Racer | the registered 2.08's pcs and constants with the `.NoN` reject mask 0x70b0 (derived by `tools/derive_build.py`: EXACT; [ucode-derive.md](ucode-derive.md)); section 6 |
| `0bbec7c325e9cca8` | F3DEX 2.06 | Blues Brothers 2000, Harvest Moon 64, Gauntlet Legends (declines: section 6) | Donkey Kong 64's pcs with modvtx 0xc74 / culldl 0xc34 / branchz 0xc5c and the F3DZEX triangle code (`zex`): NEAR (one `init` word); section 6 |
| `d8bde2727be1cf28` | F3DEX.NoN 2.07 | Tonic Trouble | Donkey Kong 64's 2.07 with the `.NoN` reject mask 0x70b0: EXACT; section 6 |

## 2. F3DEXBG.NoN 2.08

The code of F3DEX2.NoN 2.08 with the DMEM state moved, a smaller output-buffer threshold, `G_TRI4`, and its own lighting.

**2.1 Layout.** The structures between 0x1d0 and 0x2e0 moved up by 0x60 (the constant vectors, the matrix-valid flag) or 0x68 (fog, the texture words, the geometry mode), everything above by
0x260 / 0x298. `f2_layout` holds them by name; `l_lay_bg` in `hle_f3dex2_dialects.c`:

| | standard | F3DEXBG |
|---|---|---|
| jump table (by signed opcode) | 0x36e | 0x5d6 |
| vertex slot address table | 0x380 | 0x618 |
| display list input buffer / its end | 0x920 / 0x9c8 | 0xbb8 / 0xc60 |
| geometry mode word, texture words, fog | 0x1ec, 0x1e4, 0x1e0 | 0x254, 0x24c, 0x248 |
| MVP-valid byte, lights-valid byte, lights-size byte | 0x1d9, 0x1dc, 0x1dd | 0x239, 0x23c, 0x23f |
| constant vectors v31 / v30, texgen polynomial | 0x1b0 / 0x1c0, 0x1d0 | 0x210 / 0x220, 0x230 |
| clip mask word, cull table, clip plane masks | 0x3cc, 0x3c2, 0x3f8 | 0x664, 0x65a, 0x690 |
| G_MOVEMEM table, G_MOVEWORD index arithmetic (`lhu at, N(v0)`) | 0x2f0, N = 10238 | 0x550, N = 10848 |
| overlay descriptors (light / clip) | 0x410 / 0x418 | 0x6a8 / 0x6b0 |
| light slots (raw / processed) | 24 bytes at 0x1f8 / 0x200 | **48** bytes at 0x268 / 0x278 |

The values were found from the code (the immediates that differ in an alignment against 2.08, `tools/ucode_survey.py` and the tables in the data segment) and confirmed by the replay of 289 captured tasks.

**2.2 Output buffer.** The flush threshold is 16 bytes instead of 344: the two buffers are 320 apart (`s6 ^= 0x140`), `s7 = s6 - 16` after the toggle, the DMA length is `s7 - s6 + 16`. With the start of the task at
`s6 = 0xe50, s7 = 0xe40` the buffers are [0xe40, 0xf00) and [0xf00, 0xfc0) including the 0xb0 of slack of a triangle. Dead at the end of a task (poisoned, the pictures and the audio identical): the input buffer
and the clipper's new vertices 0xbb8 .. 0xe40, the output buffers to 0xfb8, the clipper's polygon lists 0x662 .. 0x6a0, the OSTask word 0xfc8, the pad bytes of the light slots.

**2.3 Triangles.** The reject mask is 0x70b0: the w lane (bit 7) instead of z (bit 6) of the two flag halves. `G_TRI1` (0xa70), `G_TRI2` / `G_QUAD` (0xa68) are the standard ones. **`G_TRI4`** (opcodes 0x10 .. 0x1f, handler 0x994):
four triangles in one command, each vertex number a 5-bit field stored times 2 (a 6-bit mask on `x >> n`):

```
T0 = (w1 >> 24, w1 >> 19, w1 >> 14)    T1 = (w1 >> 9, w1 >> 4, w1 << 1)
T2 = (w0 >> 9,  w0 >> 4,  w0 << 1)     T3 = (w0 >> 22, w0 >> 17, ((w0 >> 12) & 56) | ((w1 >> 29) & 6))     (each & 62)
```

drawn in that order through the usual triangle code (each followed by the flush check).

**2.4 Lighting.** The vertex pipeline (matrix, projection, clip flags, viewport) is the F3DEX2 one: the records a lit command leaves are those of `fx2_vtx_xform` except the colour and, with texture generation, s and t. The lighting stage
is `src/hle/f3dexbg_fx.c` (`fbg_lit_pass`, pure C on structs; the DMEM adapters and the whole command are `f3dexbg_dmem.h`). What the microcode does, per vertex (the pair loop runs two vertices in the two halves of the vector unit):

- **Inputs.** The normal is (x, y) from the halfword table at 0x510 (`G_MOVEMEM` 14, indexed by the vertex's buffer slot) and z from the vertex's pad byte 7; pad byte 6 negative means "not lit" (the colour stays); the vertex colour is the base
  colour the lit result is multiplied by (the alpha is kept). Light slots are 48 bytes: raw direction at +0, attenuation byte at +4, the setup's normalised direction at +16 (twice), position (x y z w, s16, twice) at +24, colour at +40 (twice).
  The setup (first lit command after the lights changed) is the F3DEX2 one (`fx2_light_setup`) with that stride; `lights_size` (halfword at 0x23e) is 48 per light plus the ambient slot, and the loop below needs an odd number of lights (an even one never ends on the microcode).
- **View position.** The clip coordinates (integer and fraction, z first moved by the constant at 0x1f0) times per-axis 32-bit constants (0x1d0 high, 0x1e0 low halves), the integer half of the product: the eye-space position the projection came from.
- **Lights.** Start from the ambient colour (slot top = lights + 1). The top light (direction of slot top, colour of slot top - 1) is lambert-weighted with no attenuation, the lambert term not masked to 15 bits. The others go in pairs (slots m, m - 1;
  direction and position of the slot, colour of the slot below): d = view position - light position, D2 = sum of the squares as a saturating 32-bit sum (four lanes, w included), R = reciprocal(D2), F = R x (a / 16) (the attenuation byte: high nibble integer,
  low nibble sixteenths), colour' = min(colour x F, colour). Positional lighting (geometry mode bit 6): colour = colour x 0x7fff + colour' x lambert for each light of the pair; without it the attenuated colours are just added.
- **Result.** colour x vertex colour (rounded), byte = lane >> 7. Texture generation: s = 0x4000 + (n . lookat0) / 2, t likewise with lookat1 (slots 0 and 1), or the F3DEX2 polynomial with the linear bit.
- **Odd counts at the last slot.** A lit `G_VTX` with an odd count that ends at slot 31 (`v0 + n = 32`, e.g. 5 vertices from slot 27) pairs its last vertex with a phantom partner computed from the 16 bytes at the end of the input vertices, which are the first bytes of the input buffer (0xbb8): the display list's current chunk, `k0 - 168` in RDRAM (the lean mode keeps no copy). The partner's clip bits go into the last vertex's flag word (`(cb << 4)` into the high halfword), so reading stale DMEM there was a one-byte difference at 0xbb4 (found by `ARMLET_HLE_VERIFY` on Conker; mutation 121, synthetic case `bgph`).
- **Scratch the microcode leaves** (reproduced, the verification compares them): the MVP integer rows 0 and 1 twice at 0x1b0 / 0x1c0, the last pair's clip-coordinate fractions (halves swapped) at 0x200, its input colours at 0x258.

On aarch64 `fbg_lit_pass` is the NEON form in `f3dexbg_fx_neon.h`, bit-exact with the scalar `fbg_lit_pass_scalar` (which is also the non-aarch64 build): four vertices per vector (the two lane groups of the slots alternate over the lanes), the lights as the outer loop; the bounds that keep every step exact (64-bit view-space and falloff products, the reciprocal as clz plus the ROM lane loads, the halving-add form of the 3-product `macf` chain, `n . d` in `(sum nb d + 64) >> 7`) are in the file's header. Texgen stays scalar per vertex.

It reproduces all 289 + 313 captured Conker tasks, 300 000 randomised commands (lights, positions, attenuations, normals, flags, geometry bits, counts, matrices) against the microcode's transliteration, and the verify runs
of docs/testing.md. On x86 the lit tasks run 3.4 to 3.9 times faster than the JIT (the transliteration was 0.8 times), so lit vertices are native by default.

## 3. `G_LOAD_UCODE` (0xdd) inside a task

The command's handler (pc 0xfac in every F3DEX2 build) is the microcode's way of loading another ucode text and data and continuing in it: the exit stub (from the descriptor at 0x2e0) flushes the output
buffer, stores the display list position in the OSTask header, DMAs the new text to IMEM 0x80 and the new data to DMEM 0x180 (the address of the data is the previous `G_RDPHALF_1` word), and jumps to the new text's
initialisation, which finds the rest of the display list. Rare's Conker (BG) ends *every* task this way, loading its own text again (a re-initialisation of the DMEM state); F-Zero X loads the F3DLX.Rej text.

The front-end hands the command to the interpreter (the stub and the initialisation of the loaded text, about 400 instructions) when the text loaded is identical to the text the task started with (`memcmp` of the 0xf48
bytes in RDRAM), and continues the native loop at the loop head the new initialisation reaches (the jump table, the overlay in IMEM and the registers are re-read). Any other text declines the task: it would run the
rest of the task on the interpreter, three times slower than the JIT.

## 4. Not claimed

| build | games | why |
|---|---|---|
| F3DLX.Rej 2.08 `f67036e9d2a701c3`, 2.03 `7de803fdbd8fb8b0`, F3DFLX.Rej 2.03F `c750be26762c28b0`, F3DEX.Rej 2.06 `95129dc7d307dd43` | Excitebike 64; F-Zero X; Resident Evil 2 | **the F3DEX2 skeleton with a vertex stage that never clips**: 20-byte vertex records (no clip coordinates), a vertex outside the guard band is marked and its triangles are dropped, F3DEX2's triangle setup without the clipper. About 970 of 1000 instruction words differ from F3DEX2 2.08 (the code is scheduled differently throughout), but not what it computes. **Registered 2026-10-17** (`hle_rej.c`, `rej_fx.c`, [ucode-rej.md](ucode-rej.md)); the F3DEX.Rej 2.06's lit vertices decline. |
| L3DEX 2.08 `cd32d8e5555c1bfc` | WinBack (every second task) | the line microcode: `G_LINE3D` and a triangle code that draws lines; 763 words differ from F3DEX2 2.08. |

## 5. F3DEX2 2.04 and 2.04H

The two texts of the survey's "F3DEX2 2.04 / 2.04H" cluster ([ucode-survey.md](ucode-survey.md): 96 % against the registered builds, "20 to 40 real words" in the vertex and triangle code). 2.04 is the older generation: the text is the standard F3DEX2
skeleton (same DMEM layout as Donkey Kong 64: `l_lay_std`, the 344-byte output buffers, the loop head at 0x18c, the handlers below 0x170 at the standard pcs) and its handlers sit at the pcs of the 2.03 table (vertex 0x4e8, `G_TRI1` 0x794, `G_TRI2` 0x78c, ...). 2.04H
(Kirby 64, Super Smash Bros.) is the same code plus one handler: `G_SPECIAL_1` (0xd5) at 0x1b8, the "concatenate the matrices now and set the valid byte to the low byte of w0" command that F3DEX.NoN 2.08H (Pokemon Snap) has at 0x1c0 (the front-end's `K_MVP`); everything from 0x1b8 on
moves up by 0x18 (copy 0x220, sync 0x224, segcopy 0x230, `G_RDPSETOTHERMODE` 0x250, `G_SETSCISSOR` 0x25c, geometry mode 0x1e8, `G_ENDDL` 0x1fc, `G_RDPHALF_2` 0x210, vertex 0x500, triangles 0x7ac / 0x7a4, `G_CULLDL` 0xc2c, `G_BRANCH_Z` 0xc54, `G_MODIFYVTX` 0xc6c). The two builds are
table entries (`l_b_ex2_204`, `l_b_ex2_204h` in `hle_f3dex2_dialects.c`); the pcs are read off the jump table in the data segment, the differences below off the instruction streams (`tools/native/disasm.py`, an alignment of the L3-normalised words like `tools/ucode_survey.py`'s).

**5.1 What is the same as which build.** 2.04 against Donkey Kong 64 (2.07): 34 blocks differ. Against Ocarina of Time's F3DZEX.NoN 2.06H only 20 do, and none of them in the triangle code. The triangle code, its constants (the data's vector constants at
0x1b0 / 0x1c0 are F3DZEX's, not 2.07's), the slope handling (no mask on the fractions), the polynomial of the lighting at 0x1ce, the lighting overlay and the clipper's six-plane loop are F3DZEX's. So the front-end's existing `zex` parameter set (the constants are read from the data) carries the triangle
setup; only the reject mask is the standard 0x7070. The 2.03 text (F-Zero X) is 2.04 with a few lane choices of the vertex code permuted: its entry `l_b_ex2_203` is the 2.04 build's pcs with `zex = 1` and `gen204 = 1` ([ucode-rej.md](ucode-rej.md) section 2); with the two parameters off (the entry of 2026-10-16) the vertex clip flags were wrong from the first `G_VTX`.

**5.2 What differs from 2.05 and later, found and how it is handled.** Each is a field of the builds' `gen204` flag; all of them are small closed-form changes inside the existing functions, none needs new kernels.

| # | where | 2.05+ (what the front-end did) | 2.04 / 2.04H | handled in |
|---|---|---|---|---|
| 1 | vertex loop's stores (0x5f4 ... 0x73c; `G_VTX` and the new vertices of the clipper) | the screen z's integer part is `max(z, 0)` (`VGE v3, v25, v0`; `SSV v3`) | `SDV v25` stores the unclamped integer part together with x and y; the fraction is the same. A vertex behind the z = 0 plane of the viewport (negative `z / w * scale + trans`) keeps a negative z in its record, so the triangle's z block, `G_BRANCH_Z` and the clipper see it | `fx2_vctx.gen204` (`vtx_project`; the NEON vertex form: `NMUT(6)`) |
| 2 | the clipper, intersection of an edge with a plane (0x394 ...) | the sign of the doubled reciprocal is that of `(int | 1)` of the distance difference's integer part (`VOR v29, v11, v1` first): never 0 | `VABS v29, v11, v25[3]` on the integer part itself: a distance difference below 1.0 (integer part 0) gives 0, the reciprocal's scale is 0, `t` becomes the minimum (1) | `fx2_clip_ctx.sign0` |
| 3 | the clipper, the fan (0x4b4 ...) | triangles (L[k], L[k+1], L[n-1]), k = 0 .. n-3 | (L[0], L[n-2-k], L[n-1-k]), k = 0 .. n-3: the first vertex of the polygon is the pivot and the last triangle comes first. The order of the vertices within a triangle decides the flat colour, the winding and the ties of the sort | `fx2_clip_ctx.fan_l0` |
| 4 | the lighting overlay, linear texture generation (overlay offset 0x1d0) | `VMUDH v21, v1, v31[13]` restarts the accumulator at 0x4000 and writes v21 | the same instruction writes **v22**, which holds x: the following `VMACF v22, v22, c1` then multiplies 0x4000 (not x) with c1, so the linear term of the polynomial is `2 * 0x4000 * c1` | `fx2_texgen_linear` (`gen204`) |
| 5 | triangle setup | F3DEX2 constants (rcp 0x20, dx 0x1000, limit 0x100, fraction mask) | F3DZEX's lanes (8, 0x4000, 0x1cc, none), read from the data | `zex` |

Found in the same work, **not 2.04-specific** (they were in the front-end for every F3DEX2 build; the captured games never reached them, the synthetic tasks of section 5.5 did): the flat-shading colour of the triangles the clipper makes comes from the vertex the *original* triangle command started with (the microcode's `a0`, set at
the triangle entry, is not set again on the clipper's way in), not from the first vertex of the fan triangle (`fx2_tri_in.flat`); and an odd vertex count that ends at the last vertex slot (31) computes its phantom partner from the first bytes of the display list's current chunk at 0x920, which the lean mode does not keep in DMEM
(`cmd_vtx` reads them from RDRAM: `k0 - 168`).

**5.3 Dead ranges.** The standard table (`F3DEX2_DEAD_RANGES`). Cruis'n World's RDP ring (RDRAM 0x353380 ...) overlaps the last 0x120 bytes of its ucode data (0x352ca0 + 0x800): the lists a task writes there come back as data at the start of the next task, into DMEM [0x6e0, 0x800) (vertex slots 17 to 22, written
before they are read), and the lists differ from the JIT's in the stale second words of the sync commands. Those bytes of the next task's DMEM differ too, so [0x6e0, 0x800) is dead for `5dce` (the hash stream of the equivalence run is identical with it; `ARMLET_DMEM_POISON=mask` and `ring` PASS in Cruis'n World and Buck Bumble). Super Smash Bros.
and Buck Bumble do not overlap.

**5.4 The identity hash does not cover the lighting overlay.** The ucode id is the FNV of the first 4 KiB; the lighting overlay is stored behind it (`desc_light` points at text + 0x1188, 0x208 bytes), so it is neither hashed nor in the survey's dumps. The 2.04 overlay was read from the task snapshots (the overlay DMA's rows) and compared with Ocarina of
Time's and Donkey Kong 64's (one instruction: difference 4 above, and the light scale lane of 2.07).

**5.5 Tests.** Captured tasks (`ARMLET_HLE_CAPTURE`): 150 + 337 (every task of the first 900 frames) + 150 of Buck Bumble, Cruis'n World and Super Smash Bros. equal on x86_64, aarch64 NEON and aarch64 scalar. Synthetic tasks (`tools/hle/mksyn_ex2.py`: random matrices of scales down to 1/1024, vertices in batches, triangles
crossing the clip planes with short edges, negative screen z, lit vertices with 1 to 5 lights / look-at / fog / both texture generations, and G_CULLDL, G_BRANCH_Z, G_MODIFYVTX, G_QUAD, G_SPECIAL_1, G_POPMTX, calls and branches), the JIT run from the same state (`--oracle`, `tools/hle/synth_ex2.sh`). Mutations 210 .. 216 (`tools/hle/mutcheck_204.sh`): each of the differences above,
the phantom vertex, the flat colour and the valid byte of the matrix concatenation (`G_SPECIAL_1`), all caught ([testing.md](testing.md), "F3DEX2 2.04 and 2.04H").

**5.6 Kirby 64.** Its tasks start with the 2.04H text (claimed) and `G_LOAD_UCODE` a different text in the middle: S2DEX, and back to the 2.04H text in the same task, several times in the longer ones. The loaded text (3912 bytes, its data, 1664 bytes, goes to DMEM 0x180) is the code of the registered
S2DEX 2.08 build (Worms, 2.08; it is the text that Resident Evil 2's banner calls 2.06: section 5.7): an alignment against it differs in the initialisation (one vector instruction), a nop, and four immediates, and its handlers from 0x184 on sit 8 bytes lower (loop head 0x1a4, `G_OBJ_LOADTXTR` 0x550, `G_BG_1CYC` 0xb74, `G_BG_COPY` 0x208, `G_OBJ_RECTANGLE` 0xb80,
`G_SETSCISSOR` 0x1d0); the data differs in the render-mode words of the tables (a flag bit) and the handler pcs of the jump table. It is a build record of its own in `hle_s2dex2.c` (`l_b_s2_kirby`: the same layout, constants and dead ranges, the pcs less 8, the `G_OBJ_LOADTXTR` continuation pcs derived from the
build's loop head) and `G_BG_COPY`, which the background of its title and menus uses, is a closed form ([ucode-s2dex2.md](ucode-s2dex2.md) section 3c). The loop switches builds at the command ([design.md](design.md#build-switching-g_load_ucode)); the dead ranges of S2DEX's buffers are in the 2.04H entry too,
since the equivalence shim masks by the ucode a task starts with. Kirby 64 is native: 1791 of 1792 graphics tasks of 3700 frames (the first task of a run never is), 5887 of 5888 in 12 000 frames, 0 declined (was 0 of 1792).
Fuzzing the switching tasks found two bugs of the 2.04 / 2.04H builds that the games do not reach and the other 2.04H games' sets had not: `G_BRANCH_Z` compared the clip w (F3DZEX's `lh 6(vertex)`, because `zex` is set for the 2.04 triangle constants) where these builds compare the screen z (`lw 28(vertex)`), and
the S2DEX builds' "no such command" markers in the pc table (0xfff) matched the 0x0fff that the jump table holds for the opcodes nobody defined (an undefined S2DEX opcode was run as `G_SETSCISSOR`; they are 0xffff now).

**5.7 What else loads a text.** Of the 62 games of the two sets, four have a `G_LOAD_UCODE` in a task of the F3DEX2 front-end: Conker (its own text again), F-Zero X (F3DLX.Rej 2.03 and the F3DFLX.Rej it ends with: both registered since 2026-10-17, [ucode-rej.md](ucode-rej.md)), Ocarina of Time and Kirby 64. Ocarina of Time loads an S2DEX text of
3912 bytes at the same place in every task that draws its background (key `af535d1683a57fcb`; 928 declines in 1500 frames before it was registered). Its banner (in the data of the F3DZEX tasks) says "Gfx[Safe] S2DEX fifo 2.05", the survey and the
earlier version of this page called it 2.06; Resident Evil 2's text, which does say 2.06, is another one (below). It is **Kirby 64's S2DEX text with three instructions and a nop inserted** and two constants changed (an alignment of the two, `tools/native/disasm.py`; the overlay
code A and B, which the descriptors at 0x314 / 0x31c place at text + 0x650 and + 0x1198, compared word for word with Resident Evil 2's, differs in nothing but pc-relative branch offsets and jump targets):

- the **entry of the flush routine** at 0x640 / 0x644 writes a `G_RDPPIPESYNC` (`addi t3, zero, 0xe7; sb t3, 0(s7); addi s7, s7, 8`) in front of the buffer check. Every handler that writes to the output buffer ends in that routine (the RDP command copies at 0x140 / 0x144 by `j 0x640`, `G_OBJ_LOADTXTR`
  and the background routines by `jal 0x644`, the rectangle by `j 0x640`), so each of them is followed by a sync: one byte stored, the other seven what the buffer held. The pipe sync is a field of the layout (`pipe_sync`) and `after_emit` writes it;
- the output buffers are **792 bytes** instead of 800 (`addi s6, zero, 0x7d8` at the start, the threshold and the byte count of the flush, `addi s7, s6, -792` after a buffer switch; `out_bytes` of the layout, 0xc00 apart as before);
- its initialisation is Kirby 64's apart from the `s6` constant (an earlier version of this page said it clears OSTask.flags; the alignment of the two texts does not show that, and the initialisation runs on the interpreter in any case: the front-end hands the load to it);
- a nop more at 0x6cc, so everything behind 0x650 sits 0xc, behind 0x6cc 0x10 higher than in Kirby 64's text: the handler pcs of `G_BG_1CYC` 0xb84, `G_OBJ_RECTANGLE` 0xb90, `G_OBJ_SPRITE` 0x6d0, and the continuation pcs of `G_OBJ_LOADTXTR` (sprite 0x6f0, rectangle 0xbb0).

It is a build record of its own in `hle_s2dex2.c` (`l_b_s2_oot`: the layout with 792 and `pipe_sync`, the pcs, `load_key`). **Ocarina of Time uses `G_BG_COPY` and nothing else of S2DEX** (12 000 frames: 526 tasks, each one `G_RDPHALF_1`, `G_LOAD_UCODE`, `G_SETOTHERMODE_L`,
one `G_BG_COPY`, syncs, `G_DL`, `G_LOAD_UCODE` back); `G_OBJ_RECTANGLE`, `G_BG_1CYC`, `G_OBJ_LOADTXTR` and the others are in the build for completeness, exact by the comparison above and by the synthetic and random tests of [testing.md](testing.md), "S2DEX 2.06 and 2.05 [Safe]".
Ocarina of Time: 1471 of 1472 graphics tasks of 3700 frames native (was 544), 4159 of 4160 in 12 000 frames.

**Resident Evil 2** starts 75 % of its graphics tasks with an S2DEX text (`5f33af89e713878b`, banner "S2DEX fifo 2.06"): the **same text as Kirby 64's** (the first 0xf48 bytes, the part that `G_LOAD_UCODE` copies, word for word: the same key `9748556461d85ab3`; the constants and tables of the data segment are the
same, too; so Kirby 64's S2DEX is 2.06, not 2.08 as this page and [ucode-s2dex2.md](ucode-s2dex2.md) called it before). The task-start entry `l_s2_re2` uses `l_b_s2_kirby`. It uses `G_BG_COPY` (backgrounds of its pre-rendered rooms), `G_SETSCISSOR`, `G_MOVEWORD`, the other-mode and combiner commands and
fill rectangles, and in one of three tasks `G_LOAD_UCODE` of its F3DEX.Rej text (`95129dc7d307dd43`, "F3DEX.Rej fifo 2.06": not a build of this front-end), which declines the task: 4267 of 6464 graphics tasks of 3700 frames native (was 0; the rest are the tasks that load the F3DEX.Rej, 2196, and the first
ones). Pokemon Puzzle League and SpaceStation Silicon Valley have a `G_LOAD_UCODE` too (F3DEX 1.x front-end, declines as before).

## 6. Builds derived offline: F3DEX.NoN 2.08, F3DEX 2.06, F3DEX.NoN 2.07 (2026-10-16)

[ucode-derive.md](ucode-derive.md) derived the records of three more texts from the registered builds (`tools/derive_build.py`: the aligned code, not a person's reading) and registered them as the survey's next F3DEX2 dialects. All three are the code of an
existing build with other pcs and a reject mask, so the `struct f3dex2_build` is all there is (no layout, no `f2_pcs`, no extension): `l_b_ex2_208n`, `l_b_ex2_206`, `l_b_ex2_207n` in `hle_f3dex2_dialects.c`, with the standard dead ranges.

| id | banner | games | records |
|---|---|---|---|
| `9875370e17e420ab` | F3DEX.NoN fifo 2.08 (Yoshitaka Yasumoto 1999) | Banjo-Tooie, LEGO Racers, Star Wars Episode I Racer | the pcs of the registered 2.08 (vertex 0x4f8, triangles 0x7bc / 0x7b4, MODIFYVTX 0xc80, CULLDL 0xc40, BRANCH_Z 0xc68), `reject_mask 0x70b0` (the `.NoN` mask), `load_key 0x6f36ef1549b31211` |
| `0bbec7c325e9cca8` | F3DEX fifo 2.06 | Blues Brothers 2000, Harvest Moon 64 (Gauntlet Legends: the status poll time-out, [ucode-derive.md](ucode-derive.md#gauntlet-legends)) | Donkey Kong 64's head / copy / sync / ... pcs, vertex 0x4f0, triangles 0x7b4 / 0x7ac, MODIFYVTX 0xc74, CULLDL 0xc34, BRANCH_Z 0xc5c (Ocarina of Time's), `zex = 1` (the F3DZEX triangle code), **`bz_z = 1`** (the branch compares the screen z: `lw 28(vertex)`, not the clip w), `reject_mask 0x7070` (near clipping), `load_key 0x549ebb163e63b994` |
| `d8bde2727be1cf28` | F3DEX.NoN fifo 2.07 | Tonic Trouble | Donkey Kong 64's pcs (vertex 0x4f0, MODIFYVTX 0xc78, CULLDL 0xc38, BRANCH_Z 0xc60), `reject_mask 0x70b0`, `load_key 0xa8d17cd78a5b4e14` |

Donkey Kong 64's own entry (`48c7e653a6adcda8`) is also Rocket's text: the id covers the whole 4 KiB, so Rocket's tasks (`ucode_size` 0xf80) find it.

Evidence: [ucode-derive.md](ucode-derive.md#registered-2026-10-16) (3700-frame gates against the reference pairing, `ARMLET_HLE_VERIFY=1` for 12 000 frames, poison runs, replays, synthetic and fuzzed tasks). The one thing a 3700-frame run did not see is `bz_z`: the F3DEX 2.06 text is the only build so far in which
the triangle code (`zex`) and the branch (`G_BRANCH_Z`) come from different generations, which the synthetic `misc` case found.

## 7. F3DEX fifo 2.05: the 2.04 reciprocal under the 2.06 vertex pipeline (2026-10-17)

Chameleon Twist 2's text (`97989ee9c10ef7ad`, "F3DEX fifo 2.05", the 2.04 pcs plus F3DZEX's triangle code) differs from F3DEX 2.06 in two words of the clip overlay only: `vrcph v29, v8, v11[11]` (0x394) and `vabs v29, v11, v25[11]` (0x3a0), the 2.04 form of the intersection's reciprocal (section 5.2 row 2: `VABS` of the integer part itself, a difference below 1.0 gives scale 0), where 2.06 has the `VOR` / `(int | 1)` form. Everything else the 2.04 clipper
differs in is the 2.06 form in this text: the new vertices' stores (`slv` / `ssv` at 0x46c / 0x47c, not `SDV`), the fan (`lhu` / `addi` at 0x4bc / 0x4dc) and the vertex pipeline. So the 2.04 differences are not one generation here, and the single `gen204` could not say it: the derivation was NONE and the probe failed the `clip` case (4 of 28 canned tasks).

The build record has a second flag, **`clip204`**: it selects the clipper's reciprocal (`fx2_clip_ctx.sign0`); `gen204` keeps the vertex pipeline's z, the clipper's new-vertex stores and the fan (`fan_l0`), the lighting's linear texgen. Every registered build has `clip204 == gen204` (the records of F3DEX2 2.03, 2.04, 2.04H and Rej set both). The text is not registered: the derivation produces `gen204 = 0, zex = 1, clip204 = 1`, EXACT, and the probe and latch take it from there.

## 8. F3DZEX.NoN fifo 2.08I: Paper Mario's 2.08 with the clip w in `G_BRANCH_Z` (2026-10-19)

Majora's Mask (`1c724a38139c0669`) is Paper Mario's F3DEX 2.08 text plus four words: the init `vor`, the NoN reject mask `0x70b0` (twice), and at IMEM 0xef4 `lh t9, 6(t9)` in `G_BRANCH_Z`. `zex` stays 0 (the triangle code is the 2.08's), but the branch compares the integer part of the clip w, which the front-end only did for `zex` without `gen204`. The build record has a third source flag, **`bz_w`** (`f3dex2_build`, `derive_rec`, cache entry; `UCACHE_FORMAT` 8): clip w when `(zex && !gen204 && !bz_z) || bz_w`. The tool derives it from the branch instruction (`lh 6` and not (zex without gen204)); mutation 321 (front-end) and 354 (probe) switch it.

| id | banner | games | record |
|---|---|---|---|
| `1c724a38139c0669` | F3DZEX.NoN fifo 2.08I | Majora's Mask | Paper Mario's pcs (head 0x194, vertex 0x780, triangles 0xa44 / 0xa3c, MODIFYVTX 0xf08, CULLDL 0xec8, BRANCH_Z 0xef0), **`bz_w = 1`**, `reject_mask 0x70b0`, `load_key 0xc9efea08ae04999b`; the S2DEX load is `l_b_s2_208` |

Before: derived NEAR and probed 25 of 28 equal (`bz/0`, `bz/1`, `misc/1` differ), so never latched. With `bz_w`: 28 of 28; `bz_w` forced to 0 in the probe record (354): 25 of 28, the same three tasks. No game run notices the branch (6000 frames of Majora's Mask: identical, 2431 of 2432 tasks native); the probe's `bz` case and the synthetic `misc` case do (321: 37 of 300 seeds).


## 9. F3DEX.NoN fifo 2.05: the Turok 2 engine's point lights (2026-11-01)

The text `7847866d95f40933` ("F3DEX.NoN fifo 2.05", one data image) runs Turok 2, Turok 3, Turok: Rage Wars, Armorines, South Park and the Japanese Turok (the priority analysis' biggest single near miss: 7 titles).
`derive_build.py` aligns 941 of 1154 words with F3DEX 2.06 and leaves 49 unexplained, all in `G_VTX`. They are one inserted block (0x624 .. 0x6dc), so the code behind it sits 0xb0 higher, and two `slv` stores.

**The block is a point-light pass**, used when geometry-mode bit 0x80 is set (a bit no Nintendo F3DEX2 defines).
- **The lights:** 8 of them at DMEM 0x250 + 16 k, the lights' base 0x1f0 + 0x60, which `G_MOVEMEM` writes. Each holds x y z, colour bytes at +6 .. +9, a radius at +10 (bit 15: off) and a scale at +12.
- **Per vertex and channel:**
  - start at C = colour << 7 (`luv`);
  - for every light that is on, d = |Lx - X| + |Ly - Y| + |Lz - Z| against the vertex's **integer clip coordinates** (each sum saturating);
  - f = |min(d - r, 0)| x scale (`VMUDN`, the low half);
  - C = min(C + (L << 7) x f >> 16, 0x7f80);
  - the result is C >> 7 (`suv`).
- **The colour it runs on** is the one `G_VTX` has made: the input's, or the lighting overlay's, which writes its colours over the input and rejoins the vertex code in front of the pass. The fog value replaces the alpha after it.
- **Without the bit** the block only moves the colours through DMEM 0x2d0 (`luv` / `suv` are exact for bytes), and the two `slv` stores swap their source halves to match. The result is 2.06's.

The record, `l_b_turok` (`hle_f3dex2_dialects.c`), is the derived one:
- 2.06's pcs moved by the block, NoN mask `0x70b0`, `zex`, `bz_z`;
- **`clip204 = 1`**: the 2.04 clipper reciprocal, as in Chameleon Twist 2's 2.05 (section 7);
- **`plight = 1`**: the front-end gives bit 0x80 a meaning (`geom_def(f)`) and runs `plight_pass` on the records after `fx2_vtx_xform`.

The triangle code ORs the geometry mode's low byte into a command byte that already has 0x80, so the bit changes nothing there. The pass's scratch (0x2d0 .. 0x2d7, a pair's colours, written before every read) is a dead range of the build.
The text is a reference of the C derivation (`derive_refs.c`); a derived build has no `plight` (the record does not carry it), so the bit declines there.

Without the pass (the bit declined), 8 % of Turok 2's tasks and 67 % of South Park's ran on the JIT. With it, all but the first task of each game run natively (testing.md, "Turok 2 engine").

## 10. Six more records, the texture-enable bit, the ring window (2026-11-28)

**Records.** Texts of the retail sweep whose derivation is EXACT (one NEAR) were waiting for a latch, or ran only the command kinds a latch had validated. Registered with the derivation's record:

| build | id (load key) | games | from |
|---|---|---|---|
| `l_b_ex2_205n` F3DEX.NoN 2.05 | `139348abec82dead` | Carmageddon 64, Extreme-G XG2, NFL Quarterback Club 2000 / 2001 | 2.06 with `clip204`, reject mask 0x70b0 |
| `l_b_ex2_205` F3DEX 2.05 | `97989ee9c10ef7ad` | Chameleon Twist 2, NBA Jam 2000, NFL Blitz, Nushi Zuri 64, V-Rally Edition 99, Doraemon 2 | the same, mask 0x7070 (section 7's text) |
| `l_b_ex2_206n` F3DEX.NoN 2.06 | `f8d3b2039771caa8` | Rally '99, Rally Challenge 2000, Big Mountain 2000, Snow Speeder | 2.06, mask 0x70b0 |
| `l_b_ex2_203n` F3DEX.NoN 2.03 | `4ecfff3f7a5e1dae` | Starshot | F-Zero X's 2.03, mask 0x70b0 (its probe had failed: registered, it is identical to ref) |
| `l_b_zex_208j` F3DZEX.NoN 2.08J | `c9d913532a419fbf` | Doubutsu no Mori | Paper Mario's with `bz_w`, mask 0x70b0 |
| `l_b_rej_205` F3DLX.Rej 2.05 (`hle_rej.c`) | `36a7d41b9a40a4ab` (`36f10dc3aeaafe57`) | Mario Party, All-Star Baseball 2000 / 2001, F-Zero X (Europe); loaded by the 2.05 / 2.06 .NoN games above | 2.03's layout without `REJ_LIT_LX` |

The hosts whose tasks end in a text they load carry that text's dead ranges too (`l_dead_ex2_ld`: the Rej display list buffer from 0x910; `l_dead_ex2_ld2`: S2DEX's state and buffers as well).

**Geometry mode bit 0x2.** Extreme-G XG2 sets the F3D-era G_TEXTURE_ENABLE in every list, and the guard declined 475 of 640 tasks ("geometry mode bits the build does not define"). The text reads the
geometry word in five places: G_GEOMETRYMODE itself; G_VTX (`lhu`: the upper half); the culling table index (byte 2); and the triangle setup, which tests bit 21 (`sll 10`), bit 2 and bit 0 and ORs the
low byte into the command id (`ori t3, a2, 0xc8 ; or t3, t3, t1`). The texture block goes by `t1`, the G_TEXTURE byte, alone. So bit 1 changes the command id and nothing else, and `fx2_tri_prepare`
builds the id the same way (`g | 0xc8 | tex`): `geom_def()` now includes it (mutation 584).

**The ring window.** Doubutsu no Mori's lists end a few commands in front of the RDP output ring (list 0x175470, ring from 0x1754a0), so the 168-byte refill reaches into it and the refill's check
declined 216 of 768 tasks, the heavy ones (74 % of its graphics RSP time). The check exists because a command read from inside the ring would be bytes the compare does not care about; the commands
behind the list's G_ENDDL are never run. Now a window that starts inside the ring declines as before; one that only reaches into it arms a check of each command's own address until the next refill
(`f3.ring_arm`, mutations 589 / 590).

## 11. L3DEX fifo 2.04 / 2.05 / 2.07 / 2.08, and G_MTX as a move (2026-11-28)

**The texts.** L3DEX 2.x is the line microcode of the series: F3DEX2's command loop, state commands and G_VTX on another DMEM layout, and line code where F3DEX2 has its triangle setup and clipper
(`hle_l3dex2.c`). Five games start tasks with it (Hey You, Pikachu!, Pikachuu Genki de Chuu, WinBack x3) and seven load it in the middle of an F3DEX task.

| build | id (load key) | pcs: lines (G_TRI1, G_TRI2 / G_QUAD, G_LINE3D) | games |
|---|---|---|---|
| `l_b_l3_204` | loaded only (`9804312a6a3af9a5`) | 0x5a8, 0x594, 0x5f8 | NASCAR 2000 |
| `l_b_l3_205` | `b3dfb88d4bd1c481` (`47cd6567485f69b9`) | 0x5c0, 0x5ac, 0x610 | Pikachuu Genki de Chuu |
| `l_b_l3_207` | loaded only (`02f2590193df69b9`) | 0x5c0, 0x5ac, 0x610 | NASCAR 99, Polaris SnoCross |
| `l_b_l3_208` | `cd32d8e5555c1bfc` (`d321d92949f193ae`) | 0x5c8, 0x5b4, 0x618 | Hey You, Pikachu!, WinBack; loaded by Battlezone, Bass Rush, Bomberman 64: The Second Attack, Baku Bomberman 2 |

The four share one layout (`l_lay_l3`): 32 vertex slots from 0x3e8 (F3DEX2: 0x420), the display list buffer at 0x8e8 .. 0x990, the line clipper's vertices from 0x990, output buffers of 488 bytes at
0xa80 and 0xd20 (toggle 0x360). There is no clipping or lighting overlay: the initialisation relocates only the descriptors of the overlays 0 and 1. The 2.04 text has the 2.04 generation's vertex
stores (`gen204`).

**What differs in the shared part** (`f3dex2_build.l3`):

- G_VTX has no lighting branch: the geometry mode's G_LIGHTING is not read, the colours go through as they are.
- G_SETSCISSOR also stores the four coordinates as halfwords at 0x3e0 .. 0x3e6 (the line clipper's bounds); the initialisation does the same from the remembered command at 0xc0.
- G_RDPHALF_2 emits 24 bytes: the remembered scissor command, then the rectangle.

**The line commands** run on the microcode's own handler (`f3_cmd_interp`, section 10's mechanism): the front-end has no line code. The handlers read the vertex slots, the scissor and the clip
planes from DMEM and write the RDP commands through the microcode's own flush; the clipper's new vertex goes through G_VTX's store code with its own inputs. No vector lane left by a native G_VTX
reaches DMEM or the RDP list: ref, native, verifier and poison runs are identical on all eleven titles (docs/testing.md).

**Cost** (desktop, second launch of the coverage run, graphics RSP time of the window): NASCAR 99 450 -> 139 ms, NASCAR 2000 851 -> 326 ms, Polaris SnoCross' F3DEX.NoN tasks 752 -> 192 ms (with
the G_MTX change below); WinBack's L3DEX tasks 4.1 -> 1.8 ms. The gain is mostly the F3DEX tasks that load L3DEX, which the loop declined whole before.

**Dead ranges.** `l_dead_l3`: 0x8e8 .. 0xfb8. The hosts end tasks in the text they loaded: F3DEX 2.08 `d2d1` carries 0x8e8 .. 0x920 (Bass Rush), F3DEX.NoN 2.08 `9875` S2DEX's buffers (Battlezone and
Bomberman 64: The Second Attack load S2DEX fifo 2.08 as well).

**G_MTX as a move.** The G_MTX handler pushes if asked, marks the MVP and the lights stale and falls into G_MOVEMEM's code: destination = table entry + (w0 >> 5), length from the command. Polaris
SnoCross loads 24 bytes of a projection matrix with it (`da100003`) and uses the offset in other commands, which the guards declined (722 of 1472 tasks). A load (flag 0x02) with any offset and a length up
to 64 bytes now runs as that move, under G_MOVEMEM's guards; a multiply with either still declines (its operand's tail would be the last multiply's scratch).

## 12. F3DAM fifo 2.05: a texture matrix, fog into the colour (2026-11-29)

Text `3f727d8637366f14` (Hey You, Pikachu!, Pikachuu Genki de Chuu; their other ucode is L3DEX fifo 2.05). F3DEX.NoN 2.05 (`l_b_ex2_205n`: the 2.04 reciprocal in the clipper, F3DZEX constants) with 61 words of its own and
108 changed operands, most of them one shift: the texture state is 8 bytes longer, so everything from the geometry mode up sits 8 bytes higher. The record is `l_b_am` / `l_lay_am` (`hle_f3dex2_dialects.c`).

| | F3DEX.NoN 2.05 | F3DAM |
|---|---|---|
| texture state | 0x1e4 the command word, 0x1e8 / 0x1ea the scales | the same, then 0x1ec / 0x1ee an offset (s, t), 0x1f0 / 0x1f2 a second row |
| geometry mode | 0x1ec | 0x1f4 |
| lights | 0x1f8 raw, 0x200 the slots | 0x200, 0x208 |
| move tables | `G_MOVEMEM` 0x2f0, `G_MOVEWORD` + 10238 | 0x2f8, + 10246 |
| jump table, vertex table, cull table, clip mask | 0x36e, 0x380, 0x3c2, 0x3cc | 0x376, 0x388, 0x3ca, 0x3d4 |
| clip masks, overlay descriptors | 0x3f8, 0x410 / 0x418 | 0x400, 0x418 / 0x420 |
| display list buffer | 0x920 .. 0x9c8 | 0x928 .. 0x9d0 |
| RDP buffers | toggle 0x208 | toggle 0x218 |
| reject mask | 0x70b0 | 0x7070 |

**G_VTX.** The geometry mode is read as `word >> 13` (lighting 0x10, fog 8, texture generation 0x20 / 0x40, and bit 0 = geometry bit 0x2000, new). Two differences from the standard pipeline (`fx2_vctx.am`, scalar; the NEON kernels hand
an F3DAM context to it):

- **s, t**: the two scales and the second row are a 2 x 2 matrix of signed fractions: `s' = sat(VMULF(row1[1], t) + VMACF(s, row1[0])) + offset_s`, `t'` likewise with the second row and `offset_t`, the last add saturating. (The standard code is `s x scale_s >> 16`, unsigned scales.) The texture generation's s, t go through it too.
- **fog with bit 0x2000**: the fog byte is stored to r, g and b and the alpha stays the vertex's (lighting's). Without fog the bit changes nothing that is kept.

**Triangles.** The cull table is indexed by the geometry byte `& 6`, because bit 0x20 of that byte is the new flag (`tri_consts`). The clipper and the lighting differ only by the shift.

The games' lists of the test window use fog and lighting but set neither the flag nor texture generation; `tools/hle/fuzz_f3dam.py` forces the modes on captured tasks (docs/testing.md "F3DAM").

## 13. F3DEX fifo 2.08 of Cruis'n Exotica (`483b2d21de556d52`, 2026-11-29)

The text is F3DEX fifo 2.08 (WinBack's `d2d1`) with insertions; an aligned disassembly of the two differs in 21 places in the text and a handful in the overlay code. What they amount to:

- **A command of its own, 0xd5** (handler 0x1e8; G_SPECIAL_1's opcode, a no-op in 2.08): `n = w0 & 0xffffff` commands are DMAed from the RDRAM address `w1 & 0xffffff` (not a segment address) to DMEM
  `0xa50 - 8 n .. 0xa50`, and register `gp` is set to `-8 n`. The loop head (0x194) tests `gp`: while it is negative the command is fetched from `0xa50 + gp`, `gp` moves up by 8 and `k1` (the display list
  window) stays; the yield request is not looked at there. At 0 the list goes on. The handlers that read fields of their command from the input buffer (G_VTX, G_MTX, G_MOVEMEM, G_MODIFYVTX, the DMA command 0xd6)
  read them at `0xa50 + gp` instead when `gp` is not 0: the same fields. 17 commands fit between the input buffer (0x920 .. 0x9c8) and 0xa50; the game's blocks have 3 to 16 (sampled captures).
- **No G_POPMTX**: 0xd8 is the no-op, its code is gone and the handlers behind it (G_MTX 0x0c4, G_MOVEMEM 0x0fc, the other-mode pair 0x120 / 0x124) sit lower.
- **The buffers behind the block's room are 0x88 higher**: the clipper's vertices and G_MTX's operand at 0xa50, the two output buffers at 0xc30 and 0xdf8 with 280 bytes each instead of 344 (thresholds 0xd48 / 0xf10,
  toggle 0x258).
- **The flush has the FIFO bounds as constants** (`lui 0x20` for the end, `lui 0x1f` for the start at the wrap) where 2.08 reads OSTask 0xfec / 0xfe8. The initialisation still reads OSTask, and the game's
  tasks have 0x1f0000 / 0x200000 there.

**In the front-end:** a record (`l_b_cx`, layout `l_lay_cx`, pcs `l_pcs_cx` in `hle_f3dex2_dialects.c`) and the block command (`K_BLOCK`, `f3dex2_build.blk` / `blk_end`, `struct f3.gp`): the DMA is made as the microcode's
(the bytes are in DMEM in the lean mode too), and the loop fetches from DMEM while `gp` is negative. Declined: a block of 0 or more than 17 commands, a store of G_MOVEMEM / G_MTX into the block's room, a task whose FIFO
bounds are not the constants, and in a block the commands that move the list position or leave the loop (G_DL, G_ENDDL, G_CULLDL, G_BRANCH_Z, G_LOAD_UCODE, a nested block, an unknown opcode): the microcode would
do them with `gp` still set, and no captured block has one. Dead at the end of a task: the standard ranges and 0xfb8 .. 0xfc0 (the second buffer's slack reaches 8 bytes further). Mutations 781 (the block starts at its
second command) and 782 (the block read 8 bytes further on); results in docs/testing.md.

## 14. F3DEX.NoN fifo 2.04 and the xbus texts of 2.05 / 2.06 / 2.07 (2026-11-30)

Records only ([ucode-derive.md](ucode-derive.md), last section): `l_b_ex2_204n` (`85b6239fe453f5ae`: 2.04 with the NoN reject mask 0x70b0) and, in `hle_rej.c` with the xbus layout, `l_b_ex2_205_xbus`
(`327950b53ebee4ca`: `clip204`, `zex`, `bz_z`), `l_b_ex2_206n_xbus` (`65ad6e1a2bf9e9ff`: `zex`, `bz_z`, the NoN mask) and `l_b_ex2_207_xbus` (`cbe9a9f21ad75f27`); `394d5569f5a0772c` is the registered F3DEX.NoN
xbus 2.08 text as a task's own. Command & Conquer's tasks end in the S2DEX xbus 2.06 text they load, so its entry carries that build's dead range (0x418 .. 0xf90) too.
