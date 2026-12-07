# BDF — "YDP Board data file" (one page)

`DATA/*.BDF`, 250 pages (+ `PAGE7A.BDF`, which is not a page: a byte copy of `DIRS.EXE`, see
[RE_NOTES](../RE_NOTES.md)). Readers: `tools/bdf.py` + `tools/components.py` (reference) and
`src/formats/bdf.c` + `src/formats/components.c` (port). Both consume every byte of all 250 pages
and their canonical dumps are byte-identical (`tools/check.sh`).

Evidence labels as in [PORTING_PLAN.md](../PORTING_PLAN.md). Addresses: `WSMatem.exe` (image base
0x400000) unless a DLL is named (component DLLs: image base 0x10000000). Unknown fields keep
positional names (`h_100` = document member at +0x100) and are not interpreted.

## Container

One MFC 4.2 `CArchive` stream, little-endian, no padding. Types: `u8/u16/u32/i32`;
`CString` = MFC string: `u8 n`, if `n == 0xFF` then `u16 n`, if that is `0xFFFF` then `u32 n`; then
`n` bytes (CP1250 text) **[code: MFC]**; `GUID` = 16 bytes, Windows layout (Data1..3 little-endian).

The document's `Serialize` **[code 0x4067c0]** writes, in order:

| Part | Writer | Content |
|---|---|---|
| Header | doc | signature, page geometry, palette, optional background DIB |
| Components | object at doc+0xa4 **[code 0x4257b0]** | list of ActiveX components with their data |
| Script | object at doc+0x9c **[code 0x422e50]** | `u32` 1, `CString` script source |
| Store | object at doc+0xb4 **[code 0x41aa10]** | script/variable tables, version 4 |
| OLE tail | `COleDocument::Serialize` (MFC) | `u32` 0 on every page **[data]** |

## Header **[code 0x4067c0]**

| Offset | Type | Field | Notes |
|---|---|---|---|
| 0x00 | char[100] | signature | `sprintf("YDP Board data file. Ver:%d 1996.07.    File modification: %s", 1, date)`, NUL-padded (padding is zero on all pages **[data]**) |
| 0x64 | u32 | version | always 1 |
| 0x68 | i32 ×4 | origin_x, origin_y, width, height | origin 0,0 on all pages; size 640×480 (246 pages), 638×478 (3), 641×480 (1) **[data]**. Used to centre the page in the client area |
| 0x78 | u32 | h_100 | constructor default 10000; 0xFFFFFFFF (231) or 0 (19) |
| 0x7c | u32 | h_104 | 0–10 |
| 0x80 | u32 | h_118 | 0/1 |
| 0x84 | u8 | h_11c | 0/1/3 |
| 0x85 | u32 | palette size | 0 or 0x400 |
| 0x89 | PALETTEENTRY[256] | palette | R, G, B, flags; `CreatePalette` with version 0x300. Flags 0 everywhere |
| … | u32 | DIB size | 0 = no background picture |
| … | packed DIB | background | `BITMAPINFOHEADER` + colour table + bits; size = 40 + colours×4 + image (writer's formula) |

Facts **[data]**: 106 different palettes on 250 pages (per-page palette; only entry 0 = black is
common to all). 158 pages have a background DIB: 8-bit, uncompressed, bottom-up, `biClrUsed = 236`
and its 236 colours equal palette entries 0–235 (236 = 256 − the 20 Windows static colours). The
background render with the page palette matches the original's screen pixel-for-pixel outside the
areas covered by components **[obs: `PAGE3` vs Wine screenshot]**.

## Components **[code 0x4257b0]**

`u32` 1 (not checked), `u32 count`, then per component:

1. `GUID clsid` — the engine finds an existing component with this CLSID or creates one with
   `CoCreateInstance` **[code 0x424ce0]**.
2. Descriptor **[code 0x42b620]**: `u32` 1, `u32 n_events`, `CString name` (script name, e.g.
   `Video_Holder`), `u32 n_methods`, `GUID clsid` (equals 1. on all pages), then
   - `n_events` × { `u32 e0`, `u32 n`, `u8[n+1]` argument type codes (NUL-terminated), `CString`
     return type, `CString` name, `CString` signature text, `u16 e18` } — the outgoing (event)
     interface, starting with the 7 `IDispatch` methods;
   - `n_methods` × { `u32 n`, `u8[n+1]` type codes, `u32 m8`, `CString` name, `u16 m10` } — the
     dispatch methods callable from scripts.
3. The component's own data, written by the component DLL's `Serialize`, called through the
   board-component interface (IID `{96209A61-C39B-11CF-A5EF-000080804848}`, vtable +0x44).

Several components save **raw heap pointers** inside records; loaders only test them for zero. Data
blocks saved with `GlobalSize` include allocator slack; on these pages the slack contains Windows NT
debug-heap fill (`0xBAADF00D`, `0xFEEE`) from the authoring machine **[data]**.

"Stream" below = `u32 len` + `len` bytes copied verbatim from a media file. On load the component
copies it to a temp file, or (archive schema ≠ 0) seeks over it and later reads it from the page
file directly. Either way the bytes are inline in the page.

### Component classes used on the disc

| CLSID | DLL | Pages | Data (after `u32 version`) |
|---|---|---|---|
| `B64F3336-5368-11D0-B445-008048EB5D40` | SpriteHolder | 170 | `u32 n_images`, `u32 n_sprites`; images: `u32 len` + image block (below); sprites: 0x8c-byte records (below) **[code 0x10006ea0]** |
| `C20E8BB5-96E5-11D1-9C61-008048EB5D40` | Sound | 185 | `u32 n`; per sound: `u32 len` + raw samples, 0x6c-byte record, `u32 len` + `WAVEFORMATEX` (len = cbSize + 18). Formats: PCM 16-bit mono 22 050 Hz (816 sounds), MS-ADPCM 4-bit 22 050 Hz, block 512 (519), PCM 16-bit stereo (3) **[code 0x10002590, data]** |
| `0D8A5736-5337-11D0-B444-008048EB5D40` | BitmapHolder | 128 | `u32 n`; items: `u32 len` + item block (below) **[code 0x100022c0]** |
| `DA768116-5341-11D0-B444-008048EB5D40` | HotSpotHolder | 128 | `u8 r, g, b`; `u32 n`; per hotspot: 0x64-byte record + `CString`; `u32 h1f0`, `u32 h1c8` (version written as 0) **[code 0x100033fa]** |
| `AD45ADB6-5290-11D0-B442-008048EB5D40` | TextHolder | 60 | `u32 n`, `u8[4]`; items (below); then a FontControl block **[code 0x100075a0]** |
| `A407D8B1-D0F5-11D0-B2E5-008048EB5D40` | EditBox | 52 | `u8`; `u32 n`; per box 0x288-byte record + 2 `CString`; 0x74-byte block (its +0x14 = k); `CString`; k × 12 bytes; 0x34-byte block; `u32`, `u32`; FontControl block **[code 0x1000415a]** |
| `2F3C5846-5413-11D0-B447-008048EB5D40` | TransparentVideoHolder | 42 | `u32 n`; per video: stream ([Board Video File](bvf.md)), 0x568-byte record, frame 0 as an 8-bit bottom-up bitmap of rec+0x80 × rec+0x84 pixels (4-byte rows). Version 3 **[code 0x10006e60]** |
| `1720D306-6932-11D0-B468-008048EB5D40` | AudioHolder (`Sound_Holder`) | 24 | `u32 n`; per sound: stream = a complete RIFF WAVE file (PCM, 22 050 Hz, 16-bit stereo on the inspected files), 0x5c-byte record. Version 2 **[code 0x100021a0, data]** |
| `9DBD6EF1-C6D0-11D0-B2D7-008048EB5D40` | RegionHolder | 24 | `u32 n`; per region: 0x74-byte record, `u32 k`, k × (`i32 x`, `i32 y`) → `CreatePolygonRgn(…, WINDING)` **[code 0x10002993]** |
| `8B446B11-0746-11D1-9B09-008048EB5D40` | Panorama | 15 | `u32 n`; per panorama: 0x224-byte record, rec+4 × rec+8 bytes image, rec+0x150 × (0x78-byte record + sub+0x24 × sub+0x2c bytes), rec+0x21c × 0x34 bytes **[code 0x10003a22]** |
| `F7794041-1EB4-11D1-9B25-008048EB5D40` | MultiBmp (`MultiBitmap`) | 12 | `u32 n`; per item: stream = raw 8-bit picture of rec+0x10 × rec+0x14 pixels, rows padded to 4 bytes (e.g. 640 × 478 → 305 920 bytes); 0xc0-byte record (+0x04 colour index, +0x28 name) **[code 0x100031fe, data]** |
| `778A8F56-5757-11D0-B44C-008048EB5D40` | VirtualRealityHolder | 10 | `u32 n`; per world: `u32 len` + world stream (below), 0x50-byte record (stale file offsets), `CString` name. Version 2 **[code 0x1000fe20]** |
| `B2CDC8DE-5359-11D0-B445-008048EB5D40` | VideoHolder | 9 | `u32 n`; per video: 0x6c-byte record + `CString` file name (e.g. `V1.avi`) **[code 0x1000336e]** |
| `4F718875-87F9-11D1-9C3D-008048EB5D40` | SynchroText | 9 | `u32 n`; items (below) **[code 0x10006cef]** |

Not used on the disc: ColorFill, PanoramaHolder, Puzzle, Recorder, SetColor; FontControl only as a
part of TextHolder/EditBox.

### BitmapHolder item block

Layout from the editor's import function **[code BitmapHolder 0x100043d0]**: allocated as
`((u16 width + 3) & ~3) × height + 0x8e`.

| Offset | Field |
|---|---|
| +0x00 | u32 (0/1) |
| +0x04 | BYTE set from the imported DIB's pixel (0,0); equals the item's most frequent pixel value on all inspected items → transparent colour **[guess, consistent with data]** |
| +0x08..+0x14 | i32 left, top, right, bottom (width = right − left, height = bottom − top) |
| +0x18..+0x30 | flags (7 × u32) — to be traced (M2) |
| +0x34 | name, ≤ 9 characters, NUL-padded |
| +0x40, +0x44 | current x, y (copied from left/top on load) |
| +0x80 | 8-bit pixels: the BMP's rows copied unchanged → bottom-up, rows padded to 4 bytes |
| end | 0x0e unused bytes + allocator slack: 1361 of 1749 items are exactly (pixels + 0x8e) rounded up to 8; tails are 16–48 bytes **[data]** |

Items have no palette; they use the page palette. Items may lie off-screen (e.g. x = 640) and be
moved by scripts.

### SpriteHolder image block **[code SpriteHolder 0x100024b0]**

Built by the editor from a `.ydo` animation file (an OLE compound file with a `Contents` stream).
`k` = phase count.

| Offset | Field |
|---|---|
| +0x00 | u32 k |
| +0x04 | name, ≤ 9 characters |
| +0x6c | k phase records of 0x4c bytes: +0x00 frames, +0x04 transparent colour index, +0x10 strip width (= frames × frame width on 2919 of 2924 phases), +0x14 frame width, +0x18 height, +0x20 frame time **[guess]**, +0x48 offset of the strip from block+0xb8 |
| +0x6c + 0x4c·k | the strips, contiguous, in phase order: 8-bit, `height` rows of `((strip width & 0xffff) + 3) & ~3` bytes, **bottom-up**, frames side by side |
| end | 80 unused bytes (the allocation reserves 0xbc + 0x4c·k header bytes) plus slack; 19 blocks end 4–16 bytes after the strips **[data]** |

### SpriteHolder sprite record (0x8c bytes)

| Offset | Field |
|---|---|
| +0x00 | image index (in this component's image list) |
| +0x04 | depth (0, 4, 5 on `PAGE3`) — drawing order, ascending **[obs, weak: order changes 11 pixels]** |
| +0x08, +0x0c | x, y |
| +0x10 | visible (1/0) |

**[obs]** On `PAGE3`, the 10 visible sprites drawn at (x, y), phase 0 frame 0, key colour transparent,
bottom-up, match the original's screen (Wine) on 100 % of their opaque pixels for 8 sprites, 97.6 %
and 82.4 % for the two partly covered by other components; the 2 sprites with visible = 0 are not on
screen.

### TextHolder item **[code 0x10007180]**

0xc4-byte record; if rec+0x70 ≠ 0 a sound part follows: if rec+0x90 = 0, `u32 len` + inline
samples; 0x68-byte record `sub`; if sub+0xc ≠ 0 and sub+0x10 ≠ 0, sub+0x10 × u32; if rec+0x90 ≠ 0, a
`CString` (sound file name). Then `CString` text.

### SynchroText item **[code 0x100066ad]**

0x298-byte record (LOGFONTA at +0x1f0), `CString` text; if rec+0x244 ≠ 0 a sound part: if rec+0x240
= 0, `u32 len` + inline samples; 0x74-byte record `sub`; `u32 len` + `WAVEFORMATEX`; if sub+0x10
and sub+0x14: sub+0x14 × u32; if sub+0x34 and sub+0x14: sub+0x14 × u32; if rec+0x240 ≠ 0, `CString`
sound file name.

### VirtualRealityHolder world stream **[code VirtualRealityHolder 0x10010390]**

Header (0x584 bytes; pointer fields are stale): +0x04 depth, +0x08/+0x0c/+0x10/+0x14 view left,
top, width, height (37, 56, 568, 376 on all pages), +0x18/+0x1c map width, height (20–32), +0x20/
+0x24 start position (1/64 cell), +0x28 start angle (view steps), +0x2c/+0x30/+0x34/+0x38 counts of
static objects (≤ 100), animated objects (≤ 50), textures (≤ 50), cell types (≤ 100), +0x3c/+0x40
sky width, height, +0x48 ground colour, +0x4c flat-wall colour, +0x50 projection constant K
(30 000–45 000), +0x54 enabled, +0x58 world map shown (0 on all pages), +0x5c map on top, +0x60…
+0x70 map rectangle and depth, +0x74…+0x84 map colours. Then, in this order:

- map rows (header +0x1c of them): `u32 len` + bytes, one byte per cell (only the first map-width
  bytes count; the rest is allocation slack): 0 empty, 1–99 cell type, 100–199 static object,
  200–253 animated object, 255 HotPoint cell;
- textures: 0x28-byte record (+0x00 rows, +0x04 transparent colour, +0x0c name) + `u32 len` +
  64 × rows bytes, bottom row first;
- cell types (0x44 bytes): +0x00…+0x0c transparency per side, +0x10…+0x1c texture per side,
  +0x30 passable;
- static objects (0x40 bytes): +0x00 width (64), +0x04 height, +0x08 kind (0–4), +0x0c
  transparent, +0x10 transparent colour, +0x14 passable, +0x18 name, +0x24 uses texture +0x28
  (else `u32 len` + own pixels follow);
- animated objects (0x4c bytes): the same, plus +0x30 rows of all frames, +0x34 frame count,
  +0x38 current frame;
- sky: `u32 len` + 8-bit picture (rows padded to 4 bytes, bottom-up), or 0.

### FontControl block **[code FontControl 0x10002930 save, 0x100029d1 load]**

No version. 50 slots: `u32 present`; if present a 0xc84-byte font record — +0x000 256 glyph
pointers (0 = no glyph), +0x800 256 × 4-byte entries whose low u16 is the glyph width, +0xc00 u32
glyph height, +0xc28 "glyphs follow" (always written as 1) — then for each present glyph an 8-bit
bitmap of `((width + 3) & ~3) × height` bytes. **Fonts are stored pre-rendered**, so text drawn by
these components does not depend on GDI font rendering.

## Script **[code 0x422e50]**

`u32` 1 (skipped on load), `CString` — the page's script source, CRLF, CP1250. Interpreted at page
load (M3).

## Store **[code 0x41aa10]**

The editor's copy of the script precompiler's output ([script.md](../script.md) §3); the player
recomputes it on every page load. Fields in file order:

| Field | Meaning |
|---|---|
| `u32 version` | 4 (249 pages), 2 (one) — later fields are version-gated on load |
| `u32 n` | switch count |
| `s38, s3c, s30, s34` | handler offsets: OnTimer, OnKeyDown, OnClosePage, OnOpenPage (0 = none) |
| n × switch | `u32` table key (written twice), `u32 k`, `u32` end offset, `u32` default offset, k × (`u32` case value, `u32` case offset) |
| `u32 m`, `u32[m]`, `u32[m]` | user functions: name offsets, type indices |
| version > 1: `s44, s48, s4c, s50` | OnLButtonDown, OnLButtonUp, OnRButtonDown, OnRButtonUp |
| version > 2: `s54`; > 3: `s58` | OnMouseMoveStart, OnMouseMoveStop |

The OnKeyUp offset is not stored. Component event `e0` fields in the descriptors are the pass-1 event
offsets. **[data]** All of it is reproduced by `tools/script_pre.py` for all 250 pages.

## Port notes

- Indexed 640×480 framebuffer; the palette changes with the page.
- Component data blocks are kept as references into the file buffer (no copies).
- Records with saved pointers: test for zero only, exactly like the loaders.
