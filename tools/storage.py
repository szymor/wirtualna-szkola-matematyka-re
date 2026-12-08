#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The user data file (CVarStorage, docs/components.md §CVarStorage): list it, or change numbers
in it to prepare a player's state for a scenario (PORTING_PLAN.md M9.4).

    python3 -I tools/storage.py dump FILE
    python3 -I tools/storage.py set FILE OUT SECTION NAME[INDEX]=VALUE ...

Sections are "[SectionOpen]<name>" ... records ... "[SectionClose]"; a record is u32 name length,
name, u32 size (itself and the rest), u32 type, u32 count (0 = scalar), data (numbers 4 bytes each, strings
u32 length + bytes, rectangles 4 x u32). `set` replaces numbers in place (sizes do not change), so
the file stays one the original writes.
"""
import struct
import sys

OPEN = b'[SectionOpen]'
CLOSE = b'[SectionClose]'


def parse(b):
    """[(kind, offset, data)]: ('open', off, name) / ('close', off, None) / ('rec', off, dict)."""
    out, p = [], 0
    while p < len(b):
        if b.startswith(OPEN, p):
            q = p + len(OPEN)
            e = q
            while e < len(b) and not b.startswith(CLOSE, e) and not b.startswith(OPEN, e) and b[e] >= 0x20:
                e += 1
            # the name runs up to the first record (its u32 length) or marker
            name = b[q:e]
            out.append(('open', p, name))
            p = e
        elif b.startswith(CLOSE, p):
            out.append(('close', p, None))
            p += len(CLOSE)
        else:
            if p + 4 > len(b) or not any(b[p:]):  # zeros at the end: SaveVar's 8-byte quirk
                break
            n = struct.unpack_from('<I', b, p)[0]
            name = b[p + 4:p + 4 + n]
            size, typ, count = struct.unpack_from('<III', b, p + 4 + n)
            data = p + 4 + n + 12
            out.append(('rec', p, {'name': name.decode('cp1250', 'replace'), 'type': typ, 'count': count,
                                   'data': data, 'end': p + 4 + n + size}))
            p = p + 4 + n + size  # the size counts its own 4 bytes
    return out


def dump(path):
    b = open(path, 'rb').read()
    for kind, off, d in parse(b):
        if kind == 'open':
            print('%6d [SectionOpen]%s' % (off, d.decode('cp1250', 'replace')))
        elif kind == 'close':
            print('%6d [SectionClose]' % off)
        else:
            n = max(1, d['count'])
            words = (d['end'] - d['data']) // 4
            nums = struct.unpack_from('<%di' % min(words, 16), b, d['data']) if words else ()
            print('%6d   %s type %d count %d: %s%s' % (off, d['name'], d['type'], d['count'], list(nums),
                                                       ' …' if words > 16 else ''))


def set_values(path, out, section, assigns):
    b = bytearray(open(path, 'rb').read())
    cur = None
    recs = {}
    for kind, off, d in parse(bytes(b)):
        if kind == 'open':
            cur = d.decode('cp1250', 'replace')
        elif kind == 'close':
            cur = None
        elif cur == section:
            recs[d['name']] = d
    for a in assigns:
        lhs, val = a.split('=')
        name, _, idx = lhs.partition('[')
        i = int(idx.rstrip(']')) if idx else 0
        d = recs.get(name)
        if d is None:
            sys.exit('%s: no %s in section %s' % (path, name, section))
        if i >= max(1, d['count']):
            sys.exit('%s: %s has %d elements' % (path, name, d['count']))
        struct.pack_into('<i', b, d['data'] + 4 * i, int(val))
    open(out, 'wb').write(bytes(b))


def main(argv):
    if len(argv) >= 3 and argv[1] == 'dump':
        dump(argv[2])
    elif len(argv) >= 6 and argv[1] == 'set':
        set_values(argv[2], argv[3], argv[4], argv[5:])
    else:
        sys.exit(__doc__)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
