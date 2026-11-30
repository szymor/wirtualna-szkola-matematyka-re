#!/usr/bin/env python3
"""Reference reader for YDP "Board data file" pages (DATA/*.BDF).

    python3 -I tools/bdf.py check work/iso/DATA        # every BDF must parse to its last byte
    python3 -I tools/bdf.py dump work/iso/DATA/PAGE1.BDF

Layout and field meanings: docs/formats/bdf.md. Every read below cites the code that writes/reads it.
The file is one MFC CArchive stream (little-endian, CString = MFC length-prefixed string).
"""
import zlib
import os
import struct
import sys
import uuid

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import components  # noqa: E402  (per-class component payload readers)


class FormatError(Exception):
    pass


class Reader:
    """Bounds-checked little-endian reader over one archive."""

    def __init__(self, data, pos=0):
        self.d = data
        self.pos = pos

    def need(self, n):
        if n < 0 or self.pos + n > len(self.d):
            raise FormatError(f"read of {n} bytes at 0x{self.pos:x} past end (0x{len(self.d):x})")

    def bytes(self, n):
        self.need(n)
        b = self.d[self.pos:self.pos + n]
        self.pos += n
        return b

    def u8(self):
        return self.bytes(1)[0]

    def u16(self):
        return struct.unpack('<H', self.bytes(2))[0]

    def u32(self):
        return struct.unpack('<I', self.bytes(4))[0]

    def i32(self):
        return struct.unpack('<i', self.bytes(4))[0]

    def guid(self):
        return uuid.UUID(bytes_le=self.bytes(16))

    def cstring(self):
        """MFC 4.2 CArchive >> CString (ANSI): u8 len; 0xFF -> u16 len; 0xFFFF -> u32 len."""
        n = self.u8()
        if n == 0xFF:
            n = self.u16()
            if n == 0xFFFF:
                n = self.u32()
        return self.bytes(n)

    def expect(self, value, got, what):
        if value != got:
            raise FormatError(f"{what}: expected {value!r}, got {got!r} (before 0x{self.pos:x})")


def text(b):
    """Byte string from the data as printable text for dumps (CP1250 per the Polish title)."""
    return b.decode('cp1250', errors='strict')


# --- page header: CGraphBrdDoc::Serialize, load branch [code 0x4067c0] ---------------------------

def read_header(r, out):
    sig = r.bytes(100)  # sprintf "YDP Board data file. Ver:%d 1996.07.    File modification: %s", NUL-padded
    if not sig.startswith(b'YDP Board data file. Ver:'):
        raise FormatError('not a YDP Board data file')
    end = sig.index(b'\0')
    if any(sig[end:]):
        raise FormatError('signature padding is not zero')
    out['signature'] = sig[:end]
    out['version'] = r.u32()            # always written as 1
    r.expect(1, out['version'], 'header version')
    out['origin_x'] = r.i32()           # doc+0x108
    out['origin_y'] = r.i32()           # doc+0x10c
    out['width'] = r.i32()              # doc+0x110
    out['height'] = r.i32()             # doc+0x114
    out['h_100'] = r.u32()              # doc+0x100 (constructor default 10000) - meaning not traced
    out['h_104'] = r.u32()              # doc+0x104
    out['h_118'] = r.u32()              # doc+0x118
    out['h_11c'] = r.u8()               # doc+0x11c (BYTE)
    n = r.u32()                         # palette byte count: 0 or 0x400
    if n not in (0, 0x400):
        raise FormatError(f'palette size {n}')
    out['palette'] = r.bytes(n) if n else None   # 256 x PALETTEENTRY (R, G, B, flags)
    n = r.u32()                         # packed DIB byte count, 0 = no background bitmap
    out['dib'] = read_dib(r.bytes(n)) if n else None


def read_dib(b):
    """Packed DIB as saved by the engine: BITMAPINFOHEADER + colour table + bits, size checked against
    the same formula the writer uses [code 0x4067c0, save branch]."""
    r = Reader(b)
    hdr = struct.unpack('<IiiHHIIiiII', r.bytes(40))
    bi_size, w, h, planes, bpp, comp, size_image, xppm, yppm, clr_used, clr_imp = hdr
    if bi_size != 40:
        raise FormatError(f'DIB header size {bi_size}')
    image = size_image or ((w * bpp + 31) >> 3 & ~3) * abs(h)
    colours = clr_used or (1 << bpp if bpp <= 8 else 0)
    if bi_size + colours * 4 + image != len(b):
        raise FormatError(f'DIB size {len(b)} != {bi_size}+{colours}*4+{image}')
    return {'width': w, 'height': h, 'planes': planes, 'bpp': bpp, 'compression': comp,
            'size_image': size_image, 'xppm': xppm, 'yppm': yppm, 'clr_used': clr_used,
            'clr_important': clr_imp, 'colours': b[40:40 + colours * 4], 'bits': b[40 + colours * 4:]}


# --- component list: object at doc+0xa4, Serialize [code 0x4257b0] -------------------------------

def read_components(r, out):
    out['components_version'] = r.u32()     # written as 1, not checked on load
    count = r.u32()
    out['components'] = []
    for _ in range(count):
        clsid = r.guid()                    # selects / creates the component (CoCreateInstance)
        comp = {'clsid': clsid}
        read_descriptor(r, comp)
        if comp['descriptor_clsid'] != clsid:
            raise FormatError(f'descriptor CLSID {comp["descriptor_clsid"]} != {clsid}')
        cls = components.BY_CLSID.get(clsid)
        if cls is None:
            raise FormatError(f'no reader for component CLSID {clsid} ({text(comp["name"])})')
        comp['class'] = cls.NAME
        comp['data'] = cls.read(r)          # component's own Serialize, called through its interface
        out['components'].append(comp)


def read_descriptor(r, c):
    """Per-component wrapper (event table + method table) [code 0x42b620]."""
    c['descriptor_version'] = r.u32()       # written as 1
    n_events = r.u32()                      # wrapper+0xe8
    c['name'] = r.cstring()                 # script-visible name, e.g. "Video_Holder"
    n_methods = r.u32()                     # wrapper+0x104
    c['descriptor_clsid'] = r.guid()        # wrapper+0xf4
    c['events'] = []
    for _ in range(n_events):
        e = {'e0': r.u32()}
        n = r.u32()
        e['arg_types'] = r.bytes(n + 1)     # n type codes + NUL
        e['ret'] = r.cstring()
        e['name'] = r.cstring()
        e['signature'] = r.cstring()
        e['e18'] = r.u16()
        c['events'].append(e)
    c['methods'] = []
    for _ in range(n_methods):
        n = r.u32()
        m = {'arg_types': r.bytes(n + 1)}
        m['m8'] = r.u32()
        m['name'] = r.cstring()
        m['m10'] = r.u16()
        c['methods'].append(m)


# --- script source: object at doc+0x9c, Serialize [code 0x422e50] --------------------------------

def read_script(r, out):
    out['script_version'] = r.u32()         # written as 1, skipped on load
    out['script'] = r.cstring()


# --- script/variable store: object at doc+0xb4, Serialize [code 0x41aa10] ------------------------

def read_store(r, out):
    s = {'version': r.u32()}                # written as 4; fields below are version-gated on load
    n = r.u32()                             # +0x11b0
    s['s38'], s['s3c'], s['s30'], s['s34'] = r.u32(), r.u32(), r.u32(), r.u32()
    s['entries'] = []
    for _ in range(n):
        e = {'dup': r.u32(), 'e0': r.u32()}  # the writer stores field 0 twice; the loader keeps the 2nd
        k = r.u32()
        e['e0c'], e['e10'] = r.u32(), r.u32()
        e['pairs'] = [(r.u32(), r.u32()) for _ in range(k)]
        s['entries'].append(e)
    m = r.u32()                             # +0x14d4
    s['table_a'] = r.bytes(4 * m)           # +0x11b4
    s['table_b'] = r.bytes(4 * m)           # +0x1344
    if s['version'] > 1:
        s['s44'], s['s48'], s['s4c'], s['s50'] = r.u32(), r.u32(), r.u32(), r.u32()
    if s['version'] > 2:
        s['s54'] = r.u32()
    if s['version'] > 3:
        s['s58'] = r.u32()
    out['store'] = s


def read_bdf(data):
    r = Reader(data)
    out = {}
    read_header(r, out)
    read_components(r, out)
    read_script(r, out)
    read_store(r, out)
    # COleDocument::Serialize (MFC) follows; on these pages it is a single u32 0 [obs: all pages].
    out['ole_tail'] = r.u32()
    r.expect(0, out['ole_tail'], 'COleDocument tail')
    if r.pos != len(data):
        raise FormatError(f'{len(data) - r.pos} trailing bytes at 0x{r.pos:x}')
    return out


# --- canonical dump (compared byte-for-byte with the C reader's dump) -----------------------------

# Format (kept simple so the C dump can match it exactly):
#   key: value | key:  (nested)    list items as [i]; two spaces per level
#   bytes <= 64 that are printable ASCII without '"' and '\' -> "text"; other bytes <= 64 -> hex;
#   longer bytes -> <len crc32:xxxxxxxx>; ints decimal; tuples space-separated; None -> none.
# Dict keys are emitted in insertion order, which follows the file order of the fields.

def dump(v, ind=''):
    lines = []
    items = v.items() if isinstance(v, dict) else ((f'[{i}]', x) for i, x in enumerate(v))
    for k, x in items:
        k = str(k)
        sep = '' if k.startswith('[') else ':'
        if isinstance(x, (dict, list)):
            lines.append(f'{ind}{k}{sep}')
            lines += dump(x, ind + '  ')
        else:
            lines.append(f'{ind}{k}{sep} {scalar(x)}')
    return lines


def scalar(x):
    if x is None:
        return 'none'
    if isinstance(x, bytes):
        if len(x) > 64:
            return f'<{len(x)} crc32:{zlib.crc32(x):08x}>'
        if all(0x20 <= c < 0x7f and c not in (0x22, 0x5c) for c in x):
            return '"' + x.decode('ascii') + '"'
        return x.hex() if x else '""'
    if isinstance(x, tuple):
        return ' '.join(str(i) for i in x)
    return str(x)


def main(argv):
    if len(argv) == 3 and argv[1] == 'dump':
        d = read_bdf(open(argv[2], 'rb').read())
        print('\n'.join(dump(d)))
        return 0
    if len(argv) == 4 and argv[1] == 'dumpall':
        for name in sorted(os.listdir(argv[2])):
            if not name.upper().endswith('.BDF'):
                continue
            data = open(os.path.join(argv[2], name), 'rb').read()
            if data[:2] == b'MZ':
                continue
            with open(os.path.join(argv[3], name.upper() + '.txt'), 'w', newline='\n') as f:
                f.write('\n'.join(dump(read_bdf(data))) + '\n')
        return 0
    if len(argv) == 3 and argv[1] == 'check':
        ok = bad = 0
        for name in sorted(os.listdir(argv[2])):
            if not name.upper().endswith('.BDF'):
                continue
            data = open(os.path.join(argv[2], name), 'rb').read()
            if data[:2] == b'MZ':
                print(f'skip {name}: executable (CD marker copy, see RE_NOTES)')
                continue
            try:
                read_bdf(data)
                ok += 1
            except (FormatError, UnicodeDecodeError, ValueError) as e:
                bad += 1
                print(f'FAIL {name}: {e}')
        print(f'{ok} ok, {bad} failed')
        return 1 if bad else 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
