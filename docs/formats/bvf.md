# Board Video File — TransparentVideoHolder media

Embedded as the `stream` of each TransparentVideoHolder video in BDF/GRP files (220 streams, 5 704
frames). Written by the editor's `CVideoPacker` from an AVI (frames converted to 8 bits, audio track
copied) **[code TransparentVideoHolder.dll 0x100020d0 import, 0x100099b0 start, 0x10009c10 per frame,
0x1000a370 frame chunk, 0x1000a710 RLE]**. Readers: `tools/bvf.py`, `src/formats/bvf.c`; every frame
of every stream decodes, frame 0 equals the record's stored bitmap in all 220 videos, and the per-frame
CRCs of both decoders are identical (`tools/check.sh`).

## Stream

| Part | Content |
|---|---|
| header | 0x4e8 bytes: copy of the component record at import time, starts `Board Video File Ver:0` |
| chunks | until the end of the stream, in order |

The header equals the component record except at +0x70..+0x77 (edited later on 54 videos) — the
loaded record is authoritative.

## Chunk

| Offset | Type | Field |
|---|---|---|
| +0x00 | u32 | chunk size including this header and 4 trailing bytes |
| +0x04 | u32 | type: 0xFF000001 video, 0xFF000002 audio |
| +0x08 | u32 | size of the next chunk (read-ahead; always correct) |
| +0x0c | u32 | key-frame flag (video; every rec+0x9c-th frame and the last) |
| +0x10 | u32 | frame number (video: 0, 1, …) / chunk counter (audio) |
| +0x14..+0x20 | i32 ×4 | video: changed rectangle left, top, right, bottom (exclusive) |
| +0x24 | u32 | video: 1 = frame identical to the previous one (no data) |
| +0x48 | … | data: video RLE or audio samples |
| end − 4 | 4 bytes | unused allocation (usually 0, sometimes heap garbage) |

Audio chunks hold exactly one second of audio each (rec+0xe0 bytes, PCM as in rec+0x90..+0x98).
The first audio chunk precedes the first frame; audio and video are interleaved by the packer's
rate ratio **[code 0x100099b0]**.

## Video RLE **[code 0x1000a710]**

Fills the changed rectangle row by row, top to bottom, left to right (the packer reads the bottom-up
source DIB upside down):

| Code | Meaning |
|---|---|
| `00 n v` | n copies of byte v (packer uses it for 4 ≤ n < 255) |
| `FF n_lo n_hi v` | n (u16) copies of v |
| `01`..`FD` | literal: that many bytes follow |

The data ends exactly where the rectangle is full. Pixels outside the rectangle keep the previous
frame's values; frame 0 always covers the whole picture **[data]**.

## Record fields used (TransparentVideoHolder 0x568-byte record) **[data, code]**

| Offset | Field |
|---|---|
| +0x00 | signature text (`Board Video File Ver:0`) |
| +0x68 | 0xADA77777 (magic) |
| +0x70 | flag (edited after import on 51 videos) — meaning to be traced |
| +0x74 | transparent colour index (frame 0's pixel (0,0) at import) |
| +0x7c | frame time in ms **[guess: 100 or 50]** |
| +0x80, +0x84 | width, height |
| +0x8c | frame count |
| +0x90, +0x94, +0x98 | audio rate, bits, channels (22 050 / 16 / 1 on 216 videos; 0 = no audio) |
| +0x9c | key-frame interval |
| +0xe0 | audio bytes per second |
| +0x540 | name (9 bytes) |
| +0x54c, +0x550 | position x, y (copied to +0x508/+0x50c on load) |
| +0x558, +0x55c | stream offsets in the temp file (saved pointers, ignore) |
