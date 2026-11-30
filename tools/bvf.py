#!/usr/bin/env python3
"""Reference reader/decoder for "Board Video File" streams (the media of TransparentVideoHolder,
embedded in BDF/GRP files). Written by the editor's CVideoPacker [code TransparentVideoHolder.dll
0x100099b0 start, 0x10009c10 per frame, 0x1000a370 frame chunk, 0x1000a710 RLE].

    python3 -I tools/bvf.py check work/iso/DATA      # decode every frame of every stream
    python3 -I tools/bvf.py dumpall work/iso/DATA OUT  # per container: frame/audio CRCs

Layout: docs/formats/bvf.md.
"""
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bdf  # noqa: E402
import grp  # noqa: E402

HEADER = 0x4e8          # stream starts with the first 0x4e8 bytes of the component record
CHUNK_HDR = 0x48
VIDEO, AUDIO = 0xff000001, 0xff000002


class BvfError(Exception):
    pass


def rle_decode(data, count):
    """RLE written by 0x1000a710: 0x00 n v (n < 255), 0xFF u16 n v, else literal of that many
    bytes. Returns (pixels, bytes used)."""
    out = bytearray()
    i = 0
    try:
        while len(out) < count:
            b = data[i]
            i += 1
            if b == 0:
                out += bytes([data[i + 1]]) * data[i]
                i += 2
            elif b == 0xff:
                n = data[i] | data[i + 1] << 8
                out += bytes([data[i + 2]]) * n
                i += 3
            else:
                if i + b > len(data):
                    raise IndexError
                out += data[i:i + b]
                i += b
    except IndexError:
        raise BvfError('RLE data ends early') from None
    if len(out) != count:
        raise BvfError('RLE run crosses the end of the rectangle')
    return bytes(out), i


def u32(b, o):
    return struct.unpack_from('<I', b, o)[0]


def decode(stream, rec):
    """Returns dict: width, height, frames (list of full top-down frames), audio (bytes), chunks."""
    # The stream header is a copy of the record at import time; +0x70 and +0x74 (transparent
    # colour) were edited later on 54 of 220 videos [data], so only the geometry must agree.
    for off in (0x80, 0x84, 0x8c):
        if u32(stream, off) != u32(rec, off):
            raise BvfError(f'stream header field 0x{off:x} differs from the component record')
    if any(stream[o] != rec[o] for o in range(HEADER) if not 0x70 <= o < 0x78):
        raise BvfError('stream header differs from the component record outside +0x70..+0x77')
    if not stream.startswith(b'Board Video File Ver:'):
        raise BvfError('not a Board Video File')
    w, h = u32(rec, 0x80), u32(rec, 0x84)
    canvas = bytearray(w * h)
    frames, audio, chunks = [], bytearray(), []
    pos = HEADER
    while pos < len(stream):
        if pos + CHUNK_HDR + 4 > len(stream):
            raise BvfError(f'truncated chunk header at 0x{pos:x}')
        size, typ, nxt, key, num = struct.unpack_from('<5I', stream, pos)
        if size < CHUNK_HDR + 4 or pos + size > len(stream):
            raise BvfError(f'bad chunk size {size} at 0x{pos:x}')
        if pos + size < len(stream) and nxt != u32(stream, pos + size):
            raise BvfError(f'next-size link broken at 0x{pos:x}')
        data = stream[pos + CHUNK_HDR:pos + size - 4]      # last 4 bytes: unused allocation
        if typ == VIDEO:
            left, top, right, bottom, same = struct.unpack_from('<5i', stream, pos + 0x14)
            if num != len(frames):
                raise BvfError(f'frame number {num} != {len(frames)}')
            if same:
                if data:
                    raise BvfError('unchanged frame with data')
            else:
                if not (0 <= left <= right <= w and 0 <= top <= bottom <= h):
                    raise BvfError('frame rectangle out of range')
                rw = right - left
                px, used = rle_decode(data, rw * (bottom - top))
                if used != len(data):
                    raise BvfError(f'{len(data) - used} bytes left after RLE')
                for y in range(top, bottom):
                    o = (y - top) * rw
                    canvas[y * w + left:y * w + right] = px[o:o + rw]
            frames.append(bytes(canvas))
            chunks.append(('V', num, key, same))
        elif typ == AUDIO:
            audio += data
            chunks.append(('A', num, key, 0))
        else:
            raise BvfError(f'unknown chunk type 0x{typ:x}')
        pos += size
    if len(frames) != u32(rec, 0x8c):
        raise BvfError(f'{len(frames)} frames, record says {u32(rec, 0x8c)}')
    return {'width': w, 'height': h, 'frames': frames, 'audio': bytes(audio), 'chunks': chunks}


def first_frame_matches(v, rec, bitmap):
    """The record's 8-bit bitmap is frame 0 as a bottom-up DIB [code 0x100020d0]."""
    w, h = v['width'], v['height']
    stride = (w + 3) & ~3
    f0 = v['frames'][0]
    return all(bitmap[(h - 1 - y) * stride:(h - 1 - y) * stride + w] == f0[y * w:(y + 1) * w]
               for y in range(h))


def containers(d):
    for name in sorted(os.listdir(d)):
        data = open(os.path.join(d, name), 'rb').read()
        if name.upper().endswith('.BDF') and data[:2] != b'MZ':
            yield name, bdf.read_bdf(data)['components']
        elif name.upper().endswith('.GRP'):
            yield name, grp.read_grp(data)['components']


def main(argv):
    if len(argv) < 3 or argv[1] not in ('check', 'dumpall'):
        print(__doc__)
        return 2
    ok = bad = nframes = 0
    for name, comps in containers(argv[2]):
        lines = []
        for ci, c in enumerate(comps):
            if c['class'] != 'TransparentVideoHolder':
                continue
            for vi, t in enumerate(c['data']['videos']):
                try:
                    v = decode(t['stream'], t['rec'])
                    if not first_frame_matches(v, t['rec'], t['bitmap']):
                        raise BvfError('frame 0 differs from the record bitmap')
                    ok += 1
                    nframes += len(v['frames'])
                except BvfError as e:
                    bad += 1
                    print(f'FAIL {name} component {ci} video {vi}: {e}')
                    continue
                lines.append(f'component {ci} video {vi}: {v["width"]}x{v["height"]} '
                             f'{len(v["frames"])} frames, audio {len(v["audio"])} bytes '
                             f'crc32:{zlib.crc32(v["audio"]):08x}')
                for i, f in enumerate(v['frames']):
                    lines.append(f'  frame {i} crc32:{zlib.crc32(f):08x}')
        if argv[1] == 'dumpall' and lines:
            with open(os.path.join(argv[3], name.upper() + '.bvf.txt'), 'w', newline='\n') as f:
                f.write('\n'.join(lines) + '\n')
    print(f'{ok} streams ok ({nframes} frames), {bad} failed')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
