# SETA's Fast3D relative (as the native front-end handles it)

No banner. Eikou no Saint Andrews, Morita Shougi 64, Pachinko 365 Nichi and Tetris 64 (all SETA's) run one code base in three texts. It is Fast3D in what it does (the data segment's
constants, the 16 vertex slots of 40 bytes, the vertex record, the command bytes) and not in how it is written: aligned by opcode alone, about 100 of its 1000 instructions line up with
any Nintendo text, so the derivation has nothing to start from. The front-end `src/hle/hle_seta.c` is an **adapter**: its own loop and state commands on this layout, and the Fast3D
kernels (`f3d_fx.h`) for the vertices, the clipper and the triangles. Written from the text (`tools/native/disasm.py`); pcs are Tetris 64's, DMEM addresses are the same in all three.

## 1. The three texts

| text | games | loop (poll / fetch) | differs in |
|---|---|---|---|
| Tetris 64 (`62a69d74a4d9e6f1`) | Tetris 64 | 0x110 / 0x120 | `G_VTX` is `n << 10 \| v0 << 17`, `G_TRI1`'s vertex bytes are 2 x the slot (through the table at 0x3c0), command 0xb5 sets the perspective scale |
| Saint Andrews (`0d9f2668be9a09e3`) | Eikou no Saint Andrews, **Morita Shougi 64** | 0x110 / 0x120 | Fast3D's encodings: `(n - 1) << 20 \| v0 << 16`, vertex bytes 10 x the slot; no 0xb5 |
| Pachinko (`3256b256ccee49d1`) | Pachinko 365 Nichi | 0x150 / 0x15c | Saint Andrews' code without the yield path and the data load, loaded by rspboot at 0x80; the output buffer at 0xad0 instead of 0xb00 |

The first two are their own boot code: the OSTask's boot pointer is the text, which loads its data segment itself. Morita Shougi's OSTask names Pachinko's text as its microcode and
never runs it: what runs is its boot image, Saint Andrews' code. So the id does not say which text runs; the front-end tells them apart by the loop's place, the first table entry and
the vertex handler's first instruction, and checks the command tables against the variant's.

## 2. Layout and loop

| DMEM | |
|---|---|
| 0x000 | the viewport: scale, translation (used as given: there is no sign vector, the game's y scale carries the sign) |
| 0x010, 0x018 | fog (multiplier, offset, maximum); the screen limits |
| 0x050 .. 0x080, 0x080 | the clip planes; the masks of the microcode's clip flag word |
| 0x08c, 0x0e0 | the segment mask (0x00ffffff) and the 16 segment bases |
| 0x0a4 | the word of `G_RDPHALF_1` |
| 0x0b2, 0x0b4 | the perspective scale; the geometry mode |
| 0x0b8, 0x0bc | the other modes; 0x0c0: `G_TEXTURE`'s two words (scales at 0x0c4) |
| 0x0c8 | the FIFO write position (0xfe8 / 0xfec: the FIFO's bounds) |
| 0x0cc | lights: the top byte 0xff after a matrix command, the low bits 32 x (lights + 1) |
| 0x130 .. | light slots of 32 bytes: two look-at slots, the lights from 0x170, the ambient colour last; a slot is colour, colour, direction |
| 0x1f0, 0x28e | `G_MOVEMEM`'s and `G_MOVEWORD`'s address tables |
| 0x2c0, 0x300, 0x340, 0x380 | model-view, projection, their product, the model-view with normalised rows (the lighting's) |
| 0x3c0, 0x3e0 | the 16 vertex slot addresses; the command tables: 16 halfwords for each of the four classes (the command byte's top two bits), indexed by its low four bits |
| 0x470 .. 0x670 | the list stack: four frames of 0x80 (the saved command pointer, the RDRAM address of the next chunk, 15 commands) |
| 0x670 .. 0x8f0 | 16 vertex records, Fast3D's |
| 0x8f0, 0xa80, 0xb00 | the DMA buffer, the matrix multiply's scratch, the output buffer |

The loop fetches chunks of 15 commands into the current frame and dispatches through the tables; `G_VTX`, `G_TRI1` and the two commands that do nothing (`G_POPMTX`, `G_CULLDL`: there
is no matrix stack) pass a poll of `SP_STATUS` on the way back, where SIG0 makes the task yield.

| command | |
|---|---|
| 0x01 `G_MTX` | 64 bytes to 0x8f0; byte 1 bit 0: projection, bit 1: load (else new x current); the product is redone and the lights marked |
| 0x03 `G_MOVEMEM` | 16 bytes to the address the table has for byte 1 (viewport, look-at, lights, matrix rows) |
| 0x04 `G_VTX` | section 3 |
| 0x06 `G_DL` | byte 1 nonzero: branch; else push (a call from the fourth frame is dropped) |
| 0xb2, 0xb3 / 0xb4 | the RDPHALF word and w1 go to the RDP / the word is stored |
| 0xb5 | Tetris 64 only: the perspective scale |
| 0xb6, 0xb7 | clear / set geometry mode bits |
| 0xb8 `G_ENDDL` | pop, or at the first frame: flush, `SP_STATUS` := set SIG2, BREAK |
| 0xb9, 0xba | other mode low / high: w1 into the field of byte 2 (shift) and byte 3 (length); both words go to the RDP |
| 0xbb `G_TEXTURE` | the two words; its on bit becomes geometry mode bit 1 |
| 0xbc `G_MOVEWORD` | w1 to the table's base for byte 3 plus bytes 1 and 2 |
| 0xbf `G_TRI1` | section 3 |
| class 3 (0xc0 ..) | to the RDP as it is; 0xfd .. 0xff with the segment address resolved |

## 3. What the adapter does, and where it is not the microcode

- **Vertices** go through `f3d_vtx_xform` with a context filled from this layout (matrix product, viewport with a sign vector of ones, limits, fog, perspective and texture scales). The
  records it stores are the microcode's bit for bit in nearly every captured task, except the clip flag word, which is kept in Fast3D's form (only the kernels read it).
- **Lighting**: the microcode transforms the normals with the normalised model-view and lights in eye space; the kernel transforms the light directions to model space
  (`f3d_relight`) as Fast3D does. The same picture to a few levels, not the same bits. The kernel wants one slot below the lights, so a dark dummy is put there.
- **Triangles** go through `f3d_tri_setup` and `f3d_clip_tri`. The microcode's own setup orders vertices of equal y differently and rounds a slope differently; it also draws a few
  triangles in two thousand that Fast3D's rules reject.
- **Output** is collected in blocks of up to 4 KiB and written to the FIFO at 0x0c8.
- **Declines to the JIT:** texture generation (the microcode derives s and t from the eye-space normal, without look-at vectors), a yield request at the loop's poll, a yielded task's
  resume, a text or tables that are none of the three.
