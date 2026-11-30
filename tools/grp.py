#!/usr/bin/env python3
"""Reference reader for component group files (DATA/*.GRP), loaded by the script built-in
LoadGroup [code 0x412750 -> 0x408710 -> 0x406580].

    python3 -I tools/grp.py check work/iso/DATA
    python3 -I tools/grp.py dump work/iso/DATA/GRCURS.GRP
    python3 -I tools/grp.py dumpall work/iso/DATA OUTDIR

Layout: docs/formats/grp.md. Canonical dump format as in tools/bdf.py.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bdf  # noqa: E402


def read_cursor(r):
    """Cursor: 0x2c-byte record [code 0x406580] + u32 len + block (GlobalSize, may carry slack).
    Record fields [data, all 62 cursors]: +0x00 frames, +0x04 transparent colour index,
    +0x08 frame width, +0x0c height, +0x10/+0x14 hotspot x/y, +0x18 strip width (frames side by
    side), +0x1c name (12 bytes, NUL-padded), +0x28 saved pointer. Pixels: 8-bit, height rows of
    ((strip width + 3) & ~3) bytes."""
    rec = r.bytes(0x2c)
    c = {'rec': rec}
    blk = r.bytes(r.u32())
    strip, h = bdf.components.u32at(rec, 0x18), bdf.components.u32at(rec, 0x0c)
    end = ((strip + 3) & ~3) * h
    if not 0 <= len(blk) - end <= 64:
        raise bdf.FormatError(f'cursor block {len(blk)} vs strip {strip} x {h}')
    c['pixels'] = blk[:end]
    c['tail'] = blk[end:]
    return c


def read_grp(data):
    r = bdf.Reader(data)
    out = {}
    n = r.u32()                      # doc+0x1e8
    if n > 50:
        raise bdf.FormatError(f'implausible cursor count {n}')
    out['cursors'] = [read_cursor(r) for _ in range(n)]
    # Group component list: object at doc+0xa8, same class and format as the page's doc+0xa4
    # [code 0x4246d0 constructor, 0x4257b0 Serialize].
    bdf.read_components(r, out)
    if r.pos != len(data):
        raise bdf.FormatError(f'{len(data) - r.pos} trailing bytes at 0x{r.pos:x}')
    return out


def main(argv):
    if len(argv) == 3 and argv[1] == 'dump':
        print('\n'.join(bdf.dump(read_grp(open(argv[2], 'rb').read()))))
        return 0
    if argv[1:2] in (['check'], ['dumpall']):
        ok = bad = 0
        for name in sorted(os.listdir(argv[2])):
            if not name.upper().endswith('.GRP'):
                continue
            try:
                g = read_grp(open(os.path.join(argv[2], name), 'rb').read())
                ok += 1
            except (bdf.FormatError, ValueError) as e:
                bad += 1
                print(f'FAIL {name}: {e}')
                continue
            if argv[1] == 'dumpall':
                with open(os.path.join(argv[3], name.upper() + '.txt'), 'w', newline='\n') as f:
                    f.write('\n'.join(bdf.dump(g)) + '\n')
        if argv[1] == 'check':
            print(f'{ok} ok, {bad} failed')
        return 1 if bad else 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
