# GRP — component group file

`DATA/*.GRP`, 8 files. Loaded by the script built-in `LoadGroup("x.grp")` **[code 0x412750]** →
`FUN_00408710` (opens `<data dir>x.grp`, `CArchive` load) → `FUN_00406580` **[code]**. Readers:
`tools/grp.py` (reference), `src/formats/grp.c` (port); both consume every byte of all 8 files and
their dumps are identical (`tools/check.sh`). Conventions as in [bdf.md](bdf.md).

## Layout

| Part | Content |
|---|---|
| `u32 n` | cursor count (doc+0x1e8) |
| n × cursor | 0x2c-byte record, `u32 len`, `len` bytes (written with `GlobalSize`) |
| component list | object at doc+0xa8: same class and format as the page's component list (doc+0xa4) — see [bdf.md](bdf.md#components-code-0x4257b0) |

No signature, no version. The group's components are kept beside the page's components; before
loading a group the engine notifies every page component (interface vtable +0x40) and after it calls
+0x3c with 1 **[code 0x412750]** — semantics for M3/M5.

## Cursor record **[data: all 62 cursors]**

| Offset | Field |
|---|---|
| +0x00 | frames (1 or 4) |
| +0x04 | transparent colour index (30 in most, 226, 180, 5) |
| +0x08 | frame width |
| +0x0c | height |
| +0x10, +0x14 | hotspot x, y |
| +0x18 | strip width (frames side by side; 4 × 41 = 164, but 131 for a 4 × 32 cursor) |
| +0x1c | name, 12 bytes NUL-padded (`Kursor10_`, `kursor06`, `wyjscie1`, …) |
| +0x28 | saved pointer (ignore) |

Pixels: 8-bit, `height` rows of `(strip width + 3) & ~3` bytes; row order not yet confirmed
(probably bottom-up like all other DIB-derived pictures). Then 0–64 bytes of allocation slack.
Drawing and animation rules: cursor code, M6.

## Groups on the disc **[data]**

| File | Cursors | Components |
|---|---|---|
| GRCURS | 8 | TransparentVideoHolder, HotSpotHolder, AudioHolder |
| GRDZIEN | 6 | BitmapHolder, HotSpotHolder — **never loaded by any script** |
| GRELEM | 10 | BitmapHolder, HotSpotHolder, TransparentVideoHolder, AudioHolder |
| GRLAD | 2 | TransparentVideoHolder, BitmapHolder, AudioHolder |
| GRP | 13 | SpriteHolder, TransparentVideoHolder, BitmapHolder, AudioHolder, HotSpotHolder |
| GRPAN | 11 | SpriteHolder, BitmapHolder, HotSpotHolder, AudioHolder, TransparentVideoHolder |
| GRSTART | 2 | TransparentVideoHolder, AudioHolder |
| GRWM | 10 | SpriteHolder, BitmapHolder, HotSpotHolder, AudioHolder, TransparentVideoHolder |
