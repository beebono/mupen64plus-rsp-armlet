# Indiana Jones and the Infernal Machine's microcode

One build with no version banner (`a6c64e8d82ca6346`; the id was then the hash of the first `ucode_size` = 0xec bytes of the text, which are a loader; ids cover the whole 4 KiB since 2026-10-16), no data segment, 1682 graphics tasks in the survey's 55 s, every
graphics task of the game. A Fast3D-style microcode (vertex transform with clip flags, an RDP triangle builder, a display list stack, the F3D opcodes 0xb4 .. 0xbf and the RDP commands as they are) with a
command encoding of its own and a code image that changes while the game runs. Written from the disassembly (`tools/native/disasm.py`) and checked against the JIT (docs/native-custom.md) on captured tasks and in the game. The native implementation is src/hle/hle_indy.c (this document's sections 6 and 7 are its specification); sections 1 to 5 describe the microcode.

## 1. A task and its code

OSTask: type 1, `ucode_size` 0xec, `ucode_data_size` 0. The boot code loads the 0xec bytes of the text at IMEM 0: **a loader** (pc 0 .. 0xec) that DMAs the rest of the microcode from the OSTask `ucode`
address (`DMEM[0xfd0]`) to IMEM (the image is 4 KiB), and continues into the command loop at pc 0x2c. The text in RDRAM is longer than the image: behind the 4 KiB it holds
overlay code. The state is kept in DMEM from 0x110 (the pointer block `s2`), the command buffer is at 0x270 .. 0x378 and the RDP output buffer at 0xe80 .. 0xf70 (`s0` is its write pointer).

**The window.** IMEM 0xd60 .. 0x1000 is overwritten while the game runs: the initialisation code at 0xd60 is replaced by the **exit stub** (32 bytes from text offset 0x1fc0: `jal 0xdc` to flush,
`SP_STATUS` write, `break`) before the task ends, and for some scenes a DMA of 0x2a0 bytes puts an **overlay** there (from an address in the game's data, `mem 0x1d60`): the survey's pad meets at least three,
whose code parts are 0x248 bytes long (the last 0x58 bytes of the transfer are not code). hle_indy.c knows the images by hash (`HLE_INDY_OVL=1` prints the hashes of the images the game loads); the overlay manager (pc 0x164) pages them by number, and the ones it implements natively are the clipper (3), the two lightings (27, 33), the second transform (24), the texture generation (42), the indexed vertex fetch (45), on the plain path the particles and their sprites (39, 36; section 9), and the exit code; any other image declines the task.

## 2. The command loop

pc 0x2c: `w0 = lw 0(s1)`, `w1 = lw 4(s1)`, `class = w0 >> 30`, `s1 += 8`.

| class | meaning |
|---|---|
| 3 (0xc0 .. 0xff) | an RDP command, written at `s0` as it is; a texture rectangle (`w0 >> 25 == 0x72`: 0xe4 / 0xe5) takes the next 8 bytes too (`jal 0x7b0`, 16 bytes in all) |
| 0 (0x00 .. 0x3f) | `jr` through the halfword table at DMEM 0xb6 + 2 (w0 >> 24) |
| 1, 2 (0x40 .. 0xbf) | `jr` through the same memory at `2 (w0 >> 24) - 0x9c`: the F3D opcodes 0xb1 .. 0xbf are the entries of the class-0 opcodes 0x0b .. 0x19 |

An entry is the IMEM address of the handler with bit 12 set. The command buffer is refilled when `s1` reaches 0x378 (pc 0x60 / 0x6c: a DMA of 0x108 bytes from `DMEM[0x5a0]`, the list address, which becomes
the chunk address `DMEM[0x5a4]`). A set `SIG0` (bit 7 of `SP_STATUS`, polled at pc 0x20) takes the yield path at 0x160.

**The flush** (pc 0xdc, when `s0 - 0xf70 > 0`, and at the end): the bytes `[0xe80, s0)` are DMAed to the RDRAM FIFO at the write pointer `lw 8(s2)` (OSTask output buffer: start `lw 0(s2)`, end `lw 4(s2)`); if the
chunk does not fit before the end the code waits for `DPC_STATUS.START_VALID` to clear and for the RDP not to be at the start, writes `DPC_START = start` and wraps; it then writes `DPC_END` and stores the new write pointer.

## 3. The commands (the survey's scripted pad, 1.64 M commands)

| opcode | handler | share | what it does |
|---|---|---|---|
| RDP commands | 0x98 | 40 % | `SETTILE` (0xf5), `TEXRECT` (0xe4), `LOADSYNC` (0xe6), `SETTIMG` (0xfd), `SETCOMBINE` (0xfc), `SETTILESIZE` (0xf2), `LOADBLOCK` (0xf3), ... written to the output buffer as they are |
| 0xba | 0x7dc | 21 % | **set other mode**: a field of the mode word at `0x120 + (w0 >> 16 & 7)` replaced (mask: `0x80000000` shifted arithmetically right by `w0 & 31`, then logically by `w0 >> 8 & 31`, inverted) by w1; the pair of mode words at `s2 + 16` is written as a `SET_OTHER_MODES` command, replacing the one at the end of the output buffer if that is one (0xef) |
| 0xb4 | 0xb40 | 10 % | **two triangles** (a quad): the vertex numbers in the halfwords of w0 and w1; the triangle routine at 0xa90 runs twice |
| 0xbc | 0xa74 | 6 % | `G_MOVEWORD`: `sw w1, 0(s3)`, s3 from w0 |
| 0xb8 | 0x774 | 5 % | **end of list**: pop the stack of (chunk pointer, command pointer) pairs at DMEM 0xfe0 + depth (depth in the byte at 0x142); with an empty stack the end of the task |
| 0x00, 0xb5 | 0x20, 0x68 | 4.7 %, 2.8 % | no operation |
| 0x01 | 0xc90 | 3.6 % | **load vertices (by inspection)**: `(w0 & 0xff) + 1` words from the address in w1 into the vertex buffer at `(w0 >> 8) & 0xfff`; the transfer goes through a stream whose state is in the OSTask words 0xfd4 .. 0xfdc and continues across DMAs (pc 0xd28 does the DMA) |
| 0xbf | 0xb20 | 2.6 % | **one triangle**: vertex lookup (`jal 0xb88`), then the triangle routine |
| 0xb7 / 0xb6 | 0xa64 / 0xa6c | 0.7 % / 0.4 % | geometry mode (register `s5`): set / clear the bits of w1 |
| 0xbb | 0xa7c | 0.4 % | texture: bit 1 of `s5` from w0, w1 kept in the pointer block (`sw s3, 56(s2)`) |
| 0xb9 | 0x7cc | 0.4 % | the same as 0xba on the other mode word |
| 0x06 | 0x750 | 0.2 % | **display list**: push (`DMEM[0x5a4]`, `s1`) and continue at the address in w1 |
| 0x02 | 0xd18 | 0.1 % | `DMEM[0xfdc] = w0 & 0x1ff` and a DMA of 8 bytes from the address in w1 (the stream's chunk size and start) |
| the others | 0x60 / 0x20 | | no operation |

## 4. Vertices and triangles

The vertex code (pc 0x834 ..) has the structure of the Rare microcode's: the position times the 4 x 4 S15.16 matrix (`VMUDN` / `VMADH` chains with the matrix rows in `v8` .. `v15`), the clip flags
against `+- W` (`VCH` / `VCL`, read with `cfc2`, packed into the halfword at +0x24 of the 40-byte vertex record), the reciprocal of W (`VRCP` / `VRCPH`) and the screen position. The triangle code (pc
0xa90 ..) sorts the vertices by Y, computes the area, culls by the geometry mode and builds the RDP triangle command (shade, texture and depth blocks) in the output buffer, up to 176 bytes; triangles with
vertices outside the near / far planes go to the clipper (pc 0x9ec ..), which works on a polygon in a scratch area and calls the triangle code for the fan.

## 5. The end of a task

The outermost `0xb8` (or a set `SIG0`) flushes what is in the output buffer (pc 0xdc), writes `DPC_END`, and runs the exit stub: `SP_STATUS` gets the halt and broke bits and the code executes `break`.

## 6. The arithmetic, as hle_indy.c implements it

**Vertices** (op 0x01 with type 1; pc 0x834). `n = w1 >> 24` (at least one) positions of 8 bytes at DMEM 0x170 are transformed to the 40-byte records at 0x600 (the microcode takes pairs: an odd count
also does the next position, of which only the fog byte (+19) and the clip flags (t3) survive). Per vertex: p = (x, y, z) + the offset vector at 0x128 (16-bit wrapping sums); the clip coordinates
c = (p, 1) M with the S15.16 matrix at 0x5c0 (integer rows, then fraction rows; accumulate in 48 bits: `acc = sum f[j][k] p[j] + (i[j][k] p[j] << 16)`, `acc += f[3][k]`, low = uclamp, high = sclamp(acc + i[3][k] << 16));
the clip flags of F3D (x, y, z against W and against K W, K = DMEM[6]); W' = W persp (DMEM[0x14e]), R = refined 1/W', screen = trans + scale (c R persp) with scale / trans at 0x130 / 0x138 and **only the
lower clamps** (x, y at 0x52, z at 0x56). With geometry mode bit 16 the alpha byte is the fog: z' (32 bits) x (fog[0] : fog[1]) + (fog[2] : fog[3]), x fog[4], integer half limited to [0, fog[4]] (halfwords at 0x160).
These are f3d_vtx_xform (NEON-capable) with `fog_wide`.

**Triangles** (0xbf pc 0xb20, 0xb4 pc 0xb40 = (a, b, c) and (a, c, d)). Skip counter (DMEM 0x58a): above zero the command is skipped (and counted down); otherwise it is set to w0 & 0xff and a drawn or rejected
triangle resets it. Colours: the table at 0xd40 (4 bytes) gives each vertex its colour word (+16) by the bytes of the command (fog first overwrites the entries' alpha from the vertices' alpha); bit 9 of w0: the
next 16 bytes are the texture words of the vertices (+20), bit 11: overlay 42 computes them (position times the matrix at 0xe40, minus the vector at 0xf0, normalised (1/sqrt * 171), scaled by DMEM[0xec], [0xee]).
Setup (pc 0x1a8) is F3D's (f3d_tri_setup, variant F3D_TRIV_INDY): reject when the three flags share a bit of 0x7070, clip when any has a bit of 0x4343; area from the command order; culling only by bit 13
(negative area); the vertex order from a table of three comparisons of the screen Y (DMEM 0x9a .., 0xa1 .., 0xa8 .., parity 0xaf ..); then F3D's shade, texture (scaled by K), z blocks. The deferred list
(DMEM[0x58c]) runs after the decision and before the blocks are built. The clipper (overlay 3) is f3d_clip_tri_seq: the polygon walked in input order, fan (p0, p[i+1], p[i+2]), rounding constant 1.
Lighting (overlay 27, op 0x19 with a non-negative factor): section 3 of hle_indy.c's comment; colours expand 5-6-5 to 32 bits; the scale path multiplies by the eight bytes at 0x158.

## 7. What stays on the JIT

Unknown overlay images (hashes in hle_indy.c), ops other than the table above, a triangle without the shade block, the clipper with fog on, with `HLE_INDY_TRACKED=1` a triangle the clipper discards (the plain path draws nothing for it and goes on),
and, with `HLE_INDY_TRACKED=1` only, the cases of section 8 in which the lanes a command reads from the vector unit are not known.

## 8. What the vector unit carries between commands

The microcode keeps values in vector registers between commands and two commands read them:

- **A textured triangle with geometry mode bit 12** (pc 0x3fc jumps to 0x470 and skips the scaling at 0x400 .. 0x46c): s and t are the vertex records' words, their fractions and the three w are lanes of
  v9, v10, v22, v23 as earlier code left them, and the w term of the magnitude measure is the scratch word pair at 0xfc4 / 0xfcc that the last scaled triangle stored.
- **A quad without texture words** (bit 9 clear): the fourth vertex's st word is the last two lanes of v0 (the SLV at 0xb5c).
- An **untextured triangle** builds its texture rows (which go into its leftovers, not into its output) from the scratch rows the last textured one stored.

**X.** Followed back through the code that computes them, these read a closed set of lanes, in groups:

| group | |
|---|---|
| V78 | v7 and v8, lanes 0, 2, 4, 6, 7 (the reciprocal pair's lanes the triangle code does not write) |
| V13 | v13, v14, v15, lanes 2 and 6 |
| V26 | v26 and v27, lanes 0 .. 2 (the reciprocal routine at 0xa08 works on all lanes) |
| VCO | the VCO carry of lane 1 |
| V0 | v0, lanes 6 and 7 |
| MEM | DMEM 0xfc4, 0xfcc (the OSTask's words at the start of a task) |
| SCR | DMEM 0xf94, 0xf9c, 0xfa4, 0xfac, 0xfb4, 0xfbc: the w words of the three texture rows in the scratch |

The native path keeps X (`struct indy_vx`) with a known / unknown bit per group and computes it wherever the microcode's code changes it:

| code | what it does to X |
|---|---|
| a drawn triangle (pc 0x1d8 .. 0x744) | X from X and the three vertices: `indy_carry_<path>()`, generated (below). Paths: parity of the sort (0x294), textured or not (0x3f0), bit 12 (0x404), the z block (0x6dc). A scaled textured triangle makes V13, V26, MEM and SCR known whatever they were, given VCO |
| a culled or zero-area triangle | VCO clear, nothing else |
| a vertex load (pc 0x834) | v8, v13 .. v15 are matrix rows, v0 the viewport scale, VCO clear; v7 is the last pair's, and v26 / v27 go through every pair: `indy_carry_vtx[_odd]()` per pair |
| the texture generation (overlay 42) | v7 / v8 lanes 0 and 2 are four matrix words, VCO clear (`indy_carry_texgen()`), v0's last lanes the fourth vertex's coordinates |
| the lighting (overlay 27) | v7 lane 0 = 0x100, v14 a constant of v30, VCO clear, v8 the last pair's old table colours, v0 its new ones; a point light leaves in v15 the positions of the pair behind the last (read from wherever the byte at 0x383 + 8 pairs points: the command buffer included); v13, v26, v27 untouched |
| the indexed vertex fetch (overlay 45) | writes none of the registers; a vertex load follows |
| the clipper (overlay 3) and anything else | X unknown |

What an overlay may write is from a scan of its whole image (`tools/indy/ovlscan.py`; the images are fixed, by hash), not only from the paths seen.

A command that needs a group that is not known declines the task. A vertex load and one scaled textured triangle make everything known again, so an unknown stretch is short.

**Across tasks.** X lives in the register file between tasks (the scratch words in DMEM): the native path reads it at the start of a task and writes the known groups back at the end
(`hle_ucode.live_vregs`: the register poison leaves those registers and VCO alone; with the DMEM poison on, SCR is not taken across tasks). `g_vx_ok` says which groups of the file are the
microcode's. A task that declines runs on the JIT from the file: when the first reader of X in it was a vertex load (the native run got that far), everything but V26 and SCR is set whatever it was and
the rest is the microcode's if it was before; otherwise a group that was not known makes all of it unknown. A state loaded by the harness makes the file the microcode's (`hle_vregs_serial`).

**The generated code** (`src/hle/indy_carry.inc`, `tools/indy/gencarry.py`). `tools/native/rspemu.py` is a small RSP emulator in Python (the scalar unit and the vector instructions this code uses) whose values
carry labels: the entry lanes they were computed from and the (instruction, lane) instances that produced them. The interpreter's trace and register dumps of a task (`HLE_RSP_TRACE=1`, `HLE_RSP_VDUMP=<pcs>`:
all vector registers, the accumulator, flags, divide unit, scalar registers and DMEM before the instruction at a pc) give it the instruction words and the state at every triangle, vertex pair and overlay entry. The
generator runs each, takes the instances the carried lanes at its end (and a bit-12 triangle's texture lanes at 0x470) depend on, and emits one scalar C statement per (instruction, lane) in path order: 136 to 241 of a
triangle's 258 to 368 instructions, 290 to 680 lane operations; 49 instructions of a vertex pair's 92; 4 of the texture generation's 191. It stops when a slice reads something that is neither X nor a DMEM value it
knows the address of, and it emits for every path which groups each result needs (`indy_carry_<path>_need`): the labels follow every operand, so the dependence is conservative (x - x and x ^ x excepted).
The emulator reproduces the interpreter's vector registers, accumulator and flags at the end of every triangle and vertex load of the traced tasks.

**Checks**: docs/testing.md, "Indiana Jones: the carried lanes". The lane check (`HLE_INDY_VXLOG=1`, `tools/indy/vxcheck.py`) compares X at every triangle with the interpreter's registers: it found a wrong lane
(the point light's unaligned, command-buffer read) that no RDP output showed.

**Cost**: 1.4 to 2.2 times the JIT's speed on four heavy tasks on the desktop (`--bench`; on the A55 this path turned out dearer than the JIT, the last section), the generated code not optimised (it runs for every drawn triangle).

## 9. The overlays of the later scenes (2026-11-29)

A scene behind the game's first minute uses three more pieces of code. Two are native:

- **Overlay 33**, the second lighting overlay (the colour command with bit 22 of w0; `cmd_lights33`). The table is counted in pairs, np = (entries + 1) / 2. A light of type 0 is overlay 27's ambient
  one. Every other type is a point light on positions: the two vertices of pair p are at 0x170 + the bytes at 0x380 + 2 p and + 2 p + 1, the light's position is its first or, per vertex by the 2 bits per pair
  of the words at 0x5b0 / 0x5b4, its second; the attenuation is overlay 27's (the squared distance as a 32-bit product, times the light's 16.16 factor, kept when the high word is -1). Type 4 adds the
  light's colour times the attenuation to the table (no base colour), the others base x colour x attenuation. When the word at 0x5a8 is not -1 the whole table is then multiplied by its four bytes. X behind
  it as for overlay 27 (v0 is the tint when there is one; v15 the positions loaded for the pair behind the last, t3 the index pointer). The point lights were written once before and taken out, because no
  error in them changed a result of the first later-scene captures (they contribute nothing there); the minecart preview's tasks (`test-output/indy3`) have lights in range and check them.
- **Op 0x05** (pc 0xa5c) runs the overlay whose number is the low 6 bits of w1. **Overlay 24** (`cmd_ovl`) transforms the vertices whose bit is set in the mask (w0's low half and w1's high half: 32 vertices; the high half was missed until the minecart captures used it) again, by the matrix at 0xe40
  and without the offset vector, one at a time through the vertex code (pc 0x8bc with a count of 1). The vertex code works on pairs: the second vertex of each is what the second half of v2 holds, the
  positions a vertex load fetched for the pair behind its last (and, behind an odd vertex k, the positions of vertex k + 2: the vertex code's own load at 0x958). Of it the flags stay in t3 and, with fog,
  its fog byte goes to the next record. X: `IVX_V2` (v2 lanes 4 .. 6, known behind a vertex load and this transform only), `indy_carry_vtx24()` per vertex, v8 / v13 .. v15 rows of the second matrix.

**Overlays 39 and 36** (op 0x05; the scene calls each about as often as it draws) are the particles and their sprites, C on the plain path (`cmd_particles`, `cmd_sprites`, from the disassembly; the
tracked path leaves them to the microcode's own code, which keeps every lane):

- 39 (24 bytes of command) moves up to 32 particles: the live mask (8 bytes DMAed from the fourth word to 0xc10), the positions (256 bytes from the third word to 0x170) and the records at 0xb00 (age, rate,
  two table indices). Unless bit 13 of the flags (the last halfword): age += rate x step / 4096 (step: w0's low half); at 4096 the particle ends (its bit leaves the mask) or, with bit 14, starts again at
  a position made from `DPC_CLOCK` (mfc0 12; the clock, the clock >> 3 and >> 9 under the masks at 0xc18 plus the offsets at 0xc20); bits 6 / 5 put the age's top bits into the position's two flag bytes.
  Then position += (the command's velocity + the entries of the tables at 0x380 / 0x480 that bits 7 .. 9 / 10 .. 12 select by index, age or record byte) x step / 4096, wrapped into the box at 0xc00
  with bit 3. The positions go back to RDRAM and, without bit 2, the mask and the records (to w1 >> 8).
- 36 (40 bytes) draws them: the deferred list first, then per block of 32 positions (w0's second byte blocks) the mask (ninth word) loses the particles inside the boxes at 0xc28 (the tenth word's low
  byte of them), the vertex code transforms all 32 and each one left without a clip flag gets a primitive depth, a primitive colour and a texture rectangle (32 bytes, flushed every ten): half sizes
  from the eighth word x 1 / w x the normalisation x half the viewport scale x the 16.16 factors (words 5, 6) x the entry at 0x480 of the first flag byte, limited by w0's low and w1's high half and to 4 at
  least; texture steps from the seventh word (with a fraction that is the matrix word the vertex code leaves in v9 for the first sprite of a block and what the last sprite left afterwards) x 128 / size;
  the colour is the entry at 0x380 of the second flag byte times the fourth word's bytes. Two of its 32 x 32 products use the middle word where the low one belongs; the C code does the same.

Battle for Naboo's image of 36 differs in its two calls into the text. An interpreted overlay command used to send every later load command of the task to the interpreter as well: the check of the
second window (IMEM from DMEM[104], 0xc70 here) compared the whole 0x2c0 bytes, which reach into the first window, so a change of the first window's overlay looked like a change of the text. It compares
the text's part now (up to 0xd60).

**The clipper's lists.** Overlay 3 keeps two lists of record addresses at 0x560 and 0x574 (the triangle, then the polygon behind each plane in turn, a zero behind the last entry). A colour table of
more than 56 entries is loaded over them, and the lighting reads its last pair's entries from there, so they are not dead: with `ARMLET_DMEM_POISON=mask` a 10800-frame run differed from the reference
(call 9261) while 0x560 .. 0x58a was a dead range. The native clipper writes them now (`f3d_clip_out.pass`) and the range is compared.

## 10. Battle for Naboo: the same text, 4 bytes further on (2026-11-29)

Battle for Naboo's text (`5c725a6a9b8aff7a`) aligns with this one in 991 of 1024 words. The differences: the call at 0x324 (`jal 0x7b0`, the deferred list) is made through a pointer (`lh v0, 0x152; jalr v0`; the
initialisation stores 0x17b4 there, the same routine), so the code from 0x320 to 0xde0 lies 4 bytes further on; the return addresses the code keeps move with it. The data image has the same handler table with those
pcs (two entries differ: 0xde, a no-op here, is 0xc24, and 0xe0 is 0xb08 for 0xaf8) and another overlay table: overlays 3, 42 and 45 are this text's with their jumps into the text moved (three, one and one words),
27, 33, 24, 30, 36 and 39 are the same images, and the three of the second IMEM window (9, 12, 15, at 0xaa0) are Naboo's own: its terrain.

**In the front-end** (`hle_indy.c`): the record `l_f5_naboo` sets a shift (`g_sh`, `PCX`): the handler table's pcs are taken back by it, the return addresses the triangle commands pass on are moved by it, the three moved overlay
images are known by their hashes, and a task whose pointer at 0x152 is not the default declines at the deferred list. Everything else is the code of sections 1 to 9, bit for bit. Mutation 784 (the return addresses not
moved).

**Command 0x05 with an overlay the C code has no form of** (`ovl_interp`; both games): the command runs on the microcode's own code, on the interpreter, to the next command fetch of the same list level (a deferred list the
overlay starts runs in the command loop above that level and comes back into the overlay: the interpreter goes on until the display list stack is back at the command's depth; mutation 788). The interpreter gets the
command buffer (the lean mode does not keep it in DMEM: the chunk is copied in; mutation 786) and the lanes of X in the register file, which must all be known; X is read back from the file afterwards. Mutation 787
switches the bridge off. Two guards that no capture needs stay as declines: the lanes of X unknown at such a command (without the guard the same tasks came out equal), and, once an overlay has replaced the code of the
second window, every command whose handler lies in that window going to the interpreter as well.

**Battle for Naboo's terrain.** The overlay table's three windows are IMEM 0xd60 (index 0), 0xaa0 (index 2: the text's triangle, colour and load commands) and 0xcf0 (index 4, which reaches into the first). The terrain uses
four overlays of its own: 15 (at 0xcf0; command 0x05: the set-up, scalar copies from the command into the tables at 0xdd0 / 0xc68 / 0xd58, the load of overlay 18, the pointer at 0x152 set to 0x1cc8; its other entry puts the
text's code and the pointer back), 9 and 12 (at 0xcf0: they make the vertices of a patch, vector code, and jump into the vertex transform behind its two address constants, pc 0x840, with their own source and destination),
and 18 (at 0xaa0, in place of the text's triangle commands: the walk). The walk, the routine the triangle code calls through the pointer and the command that ends the terrain's deferred list are scalar code and are C here
(`naboo_walk`, `naboo_tri`, `naboo_be`, `naboo_hook`, `naboo_sub_end`, read from the disassembly of overlay 18; the comments give the pcs):

- the walk (pc 0xaa0; command 0xbe enters at 0xb08): two masks at 0xdac / 0xdae are shifted up in turn; bit 7 gives a cell's pair of triangles, bit 7 with bit 15 ends the command. A triangle takes three corner indices
  from the cell (through the record table at 0xd58), copies their colour words from 0xb78, sets the triangle's kind at 0x103 from the colours' alphas (0, 16, or 32 with the alphas of 0xb03) and goes to the triangle code;
- the hook (pc 0xcc8, from the triangle code's call at 0x2a8): the kind is ORed into 0x100; without a deferred list the buffer is flushed and a sync plus the 16 bytes at 0xe50 + kind are appended; with one, the list runs
  in the command loop until its command 0xde (pc 0xc24), which pops the list level by hand, makes the 16 bytes at 0xe50 from the other-mode command of the state and the command in front of it, flushes, stores the two
  variants of the other-mode word at 0xe70 / 0xe60 and appends the 16 bytes of the kind.

`f->terr` says that IMEM 0xaa0 .. 0xcf0 holds overlay 18 (by the hash of the window, taken after every overlay command). Then command 0xbe and 0xde are the C code's, every other command whose handler lies there goes to
the microcode's own code, and inside an overlay command the interpreter stops at three pcs that the C code takes over: 0x1a8 (the triangle code: `tri_setup`), 0x840 (the transform: `vertices_at`, the command's
transform with the source and destination as arguments; only in terrain mode, because the particles' overlay reads registers the transform leaves) and 0xaa0 (the walk). What is left on the interpreter is the set-up
and the vertex generation of overlays 15, 9 and 12 (the particles' overlay 36 is C on the plain path since 2026-11-30). For Naboo the lanes of X need not be known at an overlay command (no captured task's overlay reads one before writing it); Indiana Jones
keeps that guard. `HLE_INDY_NOTERRAIN=1` leaves a terrain task to the JIT (a measurement aid). Mutations 790 / 795 / 796 switch the three take-overs off, 791, 792 and 794 are in the hook, the list's end and
command 0xbe. Open: the terrain's vertex generation (overlays 15, 9, 12) natively; the particles' sprites (36) and overlay 33's lights are C since 2026-11-30 (section 9); results in docs/testing.md.

## 11. The shared layer and Rogue Squadron (under construction, 2026-11-29)

Rogue Squadron's microcode (`bfbf54965f2e9bc4`; the text at IMEM 0x80, loop head 0x090) is the older sibling of this one. An aligned disassembly shares the triangle code (pc 0x1ec .. 0x748 here, 0x840 .. 0xdac there, without
the call of the deferred list) and the skeleton of the loop: s1 the command pointer in a buffer of one list chunk (0x170 .. 0x278; a chunk load reads 272 bytes), s0 the output pointer (buffer 0xd60, flushed after every
command), s2 the pointer block (FIFO start, end, write pointer; + 48 the next chunk, + 92 this one, + 52 the geometry mode, + 82 the list depth, stack at 0x650), handler tables at DMEM 214 (class 0) and 100, vertex
records of the same 40 bytes (from 0x670), the sort tables at 0xaa .., the staging words at 0x280.

`hle_fac5.h` holds what both can use, over a layout record: the chunk access, the list switch and call, the flush, the bridge that runs one command on the microcode's own code, and the triangle code in its plain form
(`fac5_tri_kernel`: no carried lanes; a textured triangle with geometry mode bit 12 gets s and t unscaled with zero fractions and w = 1, where the microcode has leftover lanes: the integer parts of the coefficients agree,
their fractions and the w terms do not). `hle_indy.c` uses the list, call and flush functions, and since 2026-11-29 the plain kernel by default: on the rgdsplus the tracked triangles (section 8) cost more RSP time than the JIT and the plain ones 22 % less, with pictures the eye
does not tell apart (docs/testing.md). `HLE_INDY_TRACKED=1` selects the tracked, bit-exact path again; the equivalence gates, `ARMLET_HLE_VERIFY` and the captures' replay need it for these two games.

`hle_rogue.c` (native by default since 2026-11-30; `HLE_ROGUE_JIT=1` leaves the tasks to the JIT): the loop, the RDP commands, the lists (call 0x06, branch 0x07, return 0xb8, next chunk 0xb5), the other modes (0xb3 / 0xbe with a mask word, 0xb9 / 0xba by
field), the geometry mode, the texture state, the moveword (0xbc), the matrix (0x01: the load and, behind a model matrix, the product at 0x610), the colour table (0x02), the state vector (0x03) and the vertices (0x04:
`fac5_vertices`, Indiana Jones' transform without its offset) in C; the triangle commands 0xbf / 0xb4 in C unless a triangle needs the clipper (then the whole command runs on the microcode's code); the patches (0x05) and the sprites (0xbd) in C (below); the clipper on the microcode's code, with the triangles it reaches handed to the plain kernel (`tri_hook`). Three things the exactness of the rest needed: the loop polls SP_STATUS through the JIT's own counters for every command (its idle-poll tracker took a sub-list called again and again for a
wait loop when only the bridged commands polled), the return-address registers are left as the loop's code leaves them (a bridged command saves and uses them), and the DMA registers end as the microcode's last DMA.
The patches (0x05: a chain of the overlays 12 to 36 that builds a 5 x 5 or 3 x 3 height grid or a quad, transforms it with the vertex command's code and draws its triangles) are C since 2026-11-30 (`rogue_patch`), adapted
from armN64's reading of them, not from the code: the heights, their edge options and weights, the lattice, the colours, and the triangles through the plain kernel. The order in which a patch's triangles are drawn is the microcode's, read from overlays 28 and 32 (`rg_finish`: a sorted list keyed on a third of the corners' summed screen z, the edge options' triangles put in
with their own rule; a quad's pair by its far corners' z). Against the microcode's output a sampled task's triangles are byte-identical and in its order. State (docs/testing.md): on the rgdsplus 15 % less RSP time than the
JIT (measured before the order was fixed), pictures identical to the reference. The sprite (0xbd, overlay 44) is C as well (`rogue_sprite`): the overlay's multiplies one by one; against the microcode's output a rectangle's corners and origin are its bits and a texture step is one unit off in
about one of fourteen. Nothing of a captured task runs on the microcode's code any more except the start, the end and a triangle that needs the clipper. It is the default since 2026-11-30. Still owed: a hand-guided run into a
mission (the automated runs reach the title, the intro and the hangar only).

