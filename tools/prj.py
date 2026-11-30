#!/usr/bin/env python3
"""Reference reader for the project file DATA/START.PRJ [code 0x408520 -> 0x4060e0].

    python3 -I tools/prj.py dump work/iso/DATA/START.PRJ

Layout: docs/formats/prj.md. Canonical dump format as in tools/bdf.py.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bdf  # noqa: E402


def read_prj(data):
    r = bdf.Reader(data)
    out = {'version': r.u32()}          # written as 1; 0 = no product key below
    out['first_page'] = r.cstring()     # doc+0x1f0, opened after the project [code 0x408520]
    out['page_1f4'] = r.cstring()       # doc+0x1f4
    out['u_bc20'] = r.u32()             # object at doc+0xbc, +0x20
    out['pages'] = [r.cstring() for _ in range(r.u32())]    # doc+0x1fc/0x200
    out['groups'] = [r.cstring() for _ in range(r.u32())]   # doc+0x204/0x208
    if out['version']:
        key = r.cstring()               # every byte + 0x21; the loader quits unless it decodes
        out['key'] = key                # to "Matematyka" (product check, dropped in the port)
        out['key_decoded'] = bytes((b - 0x21) & 0xff for b in key)
    # Project script: object at doc+0xa0, same class as the page script [code 0x422e50].
    out['script_version'] = r.u32()
    out['script'] = r.cstring()
    if r.pos != len(data):
        raise bdf.FormatError(f'{len(data) - r.pos} trailing bytes at 0x{r.pos:x}')
    return out


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == 'dumpall':   # DATA_DIR OUTDIR -> OUTDIR/START.PRJ.txt
        d = read_prj(open(os.path.join(sys.argv[2], 'START.PRJ'), 'rb').read())
        with open(os.path.join(sys.argv[3], 'START.PRJ.txt'), 'w', newline='\n') as f:
            f.write('\n'.join(bdf.dump(d)) + '\n')
        sys.exit(0)
    if len(sys.argv) == 3 and sys.argv[1] == 'dump':
        print('\n'.join(bdf.dump(read_prj(open(sys.argv[2], 'rb').read()))))
        sys.exit(0)
    print(__doc__)
    sys.exit(2)
