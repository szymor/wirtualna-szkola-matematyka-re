"""Component payload readers: the data each ActiveX component writes with its own Serialize,
called by the engine through the board-component interface (vtable +0x44) after the descriptor
[code WSMatem.exe 0x42b620]. Addresses below are in the component DLLs (image base 0x10000000).
Unknown fields keep positional names. See docs/formats/bdf.md."""
import uuid

BY_CLSID = {}


def component(clsid):
    def reg(cls):
        BY_CLSID[uuid.UUID(clsid)] = cls
        return cls
    return reg


@component('B2CDC8DE-5359-11D0-B445-008048EB5D40')
class VideoHolder:
    """VideoHolder.dll Serialize load branch [code 0x1000336e-0x1000342b]."""
    NAME = 'VideoHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 1, skipped on load
        n = r.u32()                        # +0x118
        v['videos'] = [{'rec': r.bytes(0x6c), 'file': r.cstring()} for _ in range(n)]
        return v


@component('B64F3336-5368-11D0-B445-008048EB5D40')
class SpriteHolder:
    """SpriteHolder.dll Serialize [code 0x10006ea0]. Image blobs are written with their GlobalSize,
    so they may carry allocator slack after the picture."""
    NAME = 'SpriteHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 1, skipped on load
        n_images = r.u32()                 # +0xf4
        n_sprites = r.u32()                # +0x350
        v['images'] = [split_sprite_image(r.bytes(r.u32())) for _ in range(n_images)]
        v['sprites'] = [r.bytes(0x8c) for _ in range(n_sprites)]  # field 0 = image index on disk
        return v


def split_sprite_image(b):
    """SpriteHolder image block, built from a .ydo animation by the editor [code 0x100024b0]:
    +0x00 u32 phase count k, +0x04 name (9 bytes), then from +0x6c k phase records of 0x4c bytes
    (+0x00 frames, +0x04 transparent colour index, +0x10 strip width = frames x frame width,
    +0x14 frame width, +0x18 height, +0x20 frame time, +0x48 pixel offset from block+0xb8), then
    each phase's strip: 8-bit, height rows of ((strip width + 3) & ~3) bytes, bottom-up like the
    other DIB-derived pictures [guess]. The allocation reserves 0xbc + k*0x4c header bytes but uses
    0x6c + k*0x4c, so blocks end with 80 unused bytes plus slack [data: tails 4..104, strips
    contiguous in all 1768 blocks]."""
    k = u32at(b, 0)
    hdr_end = 0x6c + 0x4c * k
    if len(b) < hdr_end:
        raise ValueError('sprite image shorter than its phase table')
    phases, off = [], hdr_end
    for i in range(k):
        rec = b[0x6c + 0x4c * i:0x6c + 0x4c * (i + 1)]
        if 0xb8 + u32at(rec, 0x48) != off:
            raise ValueError('sprite phase strips are not contiguous')
        size = (((u32at(rec, 0x10) & 0xffff) + 3) & ~3) * u32at(rec, 0x18)
        phases.append({'rec': rec, 'pixels': b[off:off + size]})
        off += size
    if not 0 <= len(b) - off <= 128:
        raise ValueError(f'sprite image size {len(b)} vs used {off}')
    return {'header': b[:0x6c], 'phases': phases, 'tail': b[off:]}


@component('0D8A5736-5337-11D0-B444-008048EB5D40')
class BitmapHolder:
    """BitmapHolder.dll Serialize [code 0x100022c0]. Each item is one GlobalAlloc block (struct with
    the position at +8/+0xc, then the picture), written with its GlobalSize."""
    NAME = 'BitmapHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 1, skipped on load
        n = r.u32()                        # +0x1dc
        v['items'] = [split_bitmap_item(r.bytes(r.u32())) for _ in range(n)]
        return v


def split_bitmap_item(b):
    """BitmapHolder item block. Layout from the editor's import function [code 0x100043d0]:
    GlobalAlloc(((u16 width + 3) & ~3) * height + 0x8e); 0x80-byte header (+0x04 BYTE taken from
    the DIB's pixel (0,0) on import, +0x08..+0x14 rect left/top/right/bottom, +0x34 name, max 9
    chars, +0x40/+0x44 position copied on load); the BMP's pixel rows copied unchanged at +0x80
    (8-bit, rows padded to 4 bytes, bottom-up); then the 0x0e unused bytes of the allocation plus
    allocator rounding / old reallocation size (saved because the writer uses GlobalSize).
    [data: 1361 of 1749 items are exactly (pixels + 0x8e) rounded up to 8; tails 16..48 bytes]."""
    if len(b) < 0x80:
        raise ValueError('bitmap item shorter than its header')
    left, top, right, bottom = (int.from_bytes(b[o:o + 4], 'little', signed=True) for o in (8, 12, 16, 20))
    w, h = right - left, bottom - top
    end = 0x80 + (((w & 0xffff) + 3) & ~3) * h
    if w < 0 or h < 0 or not 0x0e <= len(b) - end <= 64:
        raise ValueError(f'bitmap item size {len(b)} vs {w}x{h}')
    return {'header': b[:0x80], 'width': w, 'height': h, 'pixels': b[0x80:end], 'tail': b[end:]}


@component('DA768116-5341-11D0-B444-008048EB5D40')
class HotSpotHolder:
    """HotSpotHolder.dll Serialize load branch [code 0x100033fa-0x10003590]."""
    NAME = 'HotSpotHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # skipped on load
        v['colour'] = (r.u8(), r.u8(), r.u8())   # +0x1d0..0x1d2
        n = r.u32()                        # +0x1c4
        v['hotspots'] = [{'rec': r.bytes(0x64), 'str': r.cstring()} for _ in range(n)]
        v['h1f0'] = r.u32()
        v['h1c8'] = r.u32()
        return v


@component('C20E8BB5-96E5-11D1-9C61-008048EB5D40')
class Sound:
    """Sound.dll Serialize [code 0x10002590]. Sample data precedes each record; on load the
    component either copies it to a temp file or (archive schema != 0) seeks over it and plays it
    from the page file later. WAVEFORMATEX length = cbSize + 18."""
    NAME = 'Sound'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # skipped on load
        n = r.u32()                        # +0x1d8
        v['sounds'] = []
        for _ in range(n):
            s = {'samples': r.bytes(r.u32())}
            s['rec'] = r.bytes(0x6c)
            fmt = r.bytes(r.u32())
            s['wave_format'] = fmt
            if len(fmt) < 18 or int.from_bytes(fmt[16:18], 'little') + 18 != len(fmt):
                raise ValueError('WAVEFORMATEX length mismatch')
            v['sounds'].append(s)
        return v


def u32at(b, off):
    return int.from_bytes(b[off:off + 4], 'little')


@component('AD45ADB6-5290-11D0-B442-008048EB5D40')
class TextHolder:
    """TextHolder.dll Serialize [code 0x100075a0], per item [code 0x10007180]. Saved records contain
    raw pointers; the loader only tests them for zero (+0x70: has a sound part, +0x90: sound part
    stored as a file name instead of inline samples; sub+0xc/+0x10: optional u32 table)."""
    NAME = 'TextHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 2, skipped on load
        n = r.u32()                        # +0x130
        v['b148'] = r.bytes(4)             # four BYTEs +0x148..0x14b
        v['items'] = []
        for _ in range(n):
            it = {'rec': r.bytes(0xc4)}
            if u32at(it['rec'], 0x70):
                inline = u32at(it['rec'], 0x90) == 0
                if inline:
                    it['samples'] = r.bytes(r.u32())
                sub = r.bytes(0x68)
                it['sub'] = sub
                if u32at(sub, 0xc) and u32at(sub, 0x10):
                    it['sub_table'] = r.bytes(4 * u32at(sub, 0x10))
                if not inline:
                    it['sub_name'] = r.cstring()
            it['text'] = r.cstring()
            v['items'].append(it)
        v['fonts'] = read_font_control(r)  # contained FontControl at +0x64 (vtable +0x2c)
        return v


def read_font_control(r):
    """FontControl.dll Serialize [code 0x10002930 save, 0x100029d1 load]: 50 font slots, no version.
    Slot: u32 present flag; then a 0xc84-byte font record: +0x000 256 glyph pointers (0 = no glyph),
    +0x800 256 x 4-byte entries whose low u16 is the glyph width, +0xc00 u32 glyph height,
    +0xc28 'glyphs follow' (always written as 1). Each present glyph is an 8-bit bitmap of
    ((width + 3) & ~3) * height bytes."""
    fonts = []
    for _ in range(50):
        if not r.u32():
            fonts.append(None)
            continue
        rec = r.bytes(0xc84)
        f = {'rec': rec, 'glyphs': {}}
        if u32at(rec, 0xc28):
            height = u32at(rec, 0xc00)
            for i in range(256):
                if u32at(rec, 4 * i):
                    w = int.from_bytes(rec[0x800 + 4 * i:0x802 + 4 * i], 'little')
                    f['glyphs'][i] = r.bytes(((w + 3) & ~3) * height)
        fonts.append(f)
    return fonts


@component('2F3C5846-5413-11D0-B447-008048EB5D40')
class TransparentVideoHolder:
    """TransparentVideoHolder.dll Serialize [code 0x10006e60]. Per video: embedded video stream
    (copied to a temp file or played from the page file), a 0x568-byte record, then an 8-bit
    bitmap of rec+0x80 x rec+0x84 pixels (DWORD-aligned rows). Version < 3: loader copies
    rec+0x554 to rec+0x510."""
    NAME = 'TransparentVideoHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 3
        n = r.u32()                        # +0x364
        v['videos'] = []
        for _ in range(n):
            t = {'stream': r.bytes(r.u32())}
            rec = r.bytes(0x568)
            t['rec'] = rec
            w, h = u32at(rec, 0x80), u32at(rec, 0x84)
            t['bitmap'] = r.bytes(((w * 8 + 31) >> 3 & ~3) * h)
            v['videos'].append(t)
        return v


@component('9DBD6EF1-C6D0-11D0-B2D7-008048EB5D40')
class RegionHolder:
    """RegionHolder.dll Serialize load branch [code 0x10002993-0x10002ba4]. Each region: 0x74-byte
    record and a polygon (CreatePolygonRgn, fill mode 2 = WINDING)."""
    NAME = 'RegionHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # skipped on load
        n = r.u32()                        # +0xdc
        v['regions'] = []
        for _ in range(n):
            g = {'rec': r.bytes(0x74)}
            k = r.u32()
            g['points'] = [(r.i32(), r.i32()) for _ in range(k)]
            v['regions'].append(g)
        return v


@component('8B446B11-0746-11D1-9B09-008048EB5D40')
class Panorama:
    """Panorama.dll Serialize [code 0x10003a22]. Per panorama: 0x224-byte record, an 8-bit image of
    rec+4 x rec+8 bytes, rec+0x150 layers (0x78-byte record + sub+0x24 x sub+0x2c bytes) and
    rec+0x21c 0x34-byte records."""
    NAME = 'Panorama'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 1
        n = r.u32()                        # +0x38
        v['panoramas'] = []
        for _ in range(n):
            rec = r.bytes(0x224)
            p = {'rec': rec, 'image': r.bytes(u32at(rec, 4) * u32at(rec, 8)), 'layers': []}
            for _ in range(u32at(rec, 0x150)):
                sub = r.bytes(0x78)
                p['layers'].append({'rec': sub, 'image': r.bytes(u32at(sub, 0x24) * u32at(sub, 0x2c))})
            p['spots'] = [r.bytes(0x34) for _ in range(u32at(rec, 0x21c))]
            v['panoramas'].append(p)
        return v


@component('F7794041-1EB4-11D1-9B25-008048EB5D40')
class MultiBmp:
    """MultiBmp.dll Serialize [code 0x100031fe]: per item a stream (temp file / page file) then a
    0xc0-byte record."""
    NAME = 'MultiBmp'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 1
        n = r.u32()                        # +0xfb4
        v['items'] = [{'stream': r.bytes(r.u32()), 'rec': r.bytes(0xc0)} for _ in range(n)]
        return v


@component('778A8F56-5757-11D0-B44C-008048EB5D40')
class VirtualRealityHolder:
    """VirtualRealityHolder.dll Serialize [code 0x1000fe20]: per world a stream (temp file / page
    file), a 0x50-byte record and a CString."""
    NAME = 'VirtualRealityHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 2
        n = r.u32()                        # +0x84
        v['worlds'] = [{'stream': r.bytes(r.u32()), 'rec': r.bytes(0x50), 'name': r.cstring()}
                       for _ in range(n)]
        return v


@component('4F718875-87F9-11D1-9C3D-008048EB5D40')
class SynchroText:
    """SynchroText.dll Serialize [code 0x10006cef], per item [code 0x100066ad]. Item: 0x298-byte
    record (+0x1f0 LOGFONTA) and its text; if rec+0x244 (saved pointer) is non-zero a sound part
    follows: inline samples (rec+0x240 == 0) or a file name (after the tables), a 0x74-byte record,
    a WAVEFORMATEX and up to two u32 tables of sub+0x14 entries (present if sub+0x10 / sub+0x34)."""
    NAME = 'SynchroText'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 1
        n = r.u32()                        # +0x8c
        v['items'] = []
        for _ in range(n):
            rec = r.bytes(0x298)
            it = {'rec': rec, 'text': r.cstring()}
            if u32at(rec, 0x244):
                inline = u32at(rec, 0x240) == 0
                if inline:
                    it['samples'] = r.bytes(r.u32())
                sub = r.bytes(0x74)
                it['sub'] = sub
                it['wave_format'] = r.bytes(r.u32())
                if u32at(sub, 0x10) and u32at(sub, 0x14):
                    it['table10'] = r.bytes(4 * u32at(sub, 0x14))
                if u32at(sub, 0x34) and u32at(sub, 0x14):
                    it['table34'] = r.bytes(4 * u32at(sub, 0x14))
                if not inline:
                    it['sound_file'] = r.cstring()
            v['items'].append(it)
        return v


@component('1720D306-6932-11D0-B468-008048EB5D40')
class AudioHolder:
    """AudioHolder.dll ('Sound_Holder') Serialize [code 0x100021a0]: per sound a stream (temp file /
    page file) then a 0x5c-byte record."""
    NAME = 'AudioHolder'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # written as 2
        n = r.u32()                        # +0x21c
        v['sounds'] = [{'stream': r.bytes(r.u32()), 'rec': r.bytes(0x5c)} for _ in range(n)]
        return v


@component('A407D8B1-D0F5-11D0-B2E5-008048EB5D40')
class EditBox:
    """EditBox.dll Serialize load branch [code 0x1000415a-0x10004408]."""
    NAME = 'EditBox'

    @staticmethod
    def read(r):
        v = {'version': r.u32()}           # skipped on load
        v['b3c'] = r.u8()
        n = r.u32()                        # +0x110
        v['boxes'] = [{'rec': r.bytes(0x288), 's230': r.cstring(), 's238': r.cstring()}
                      for _ in range(n)]
        blk = r.bytes(0x74)                # +0x158; its +0x14 (= +0x16c) counts the table below
        v['blk158'] = blk
        v['s164'] = r.cstring()
        v['table168'] = [r.bytes(12) for _ in range(u32at(blk, 0x14))]
        v['blk114'] = r.bytes(0x34)
        v['u148'] = r.u32()
        v['u14c'] = r.u32()
        v['fonts'] = read_font_control(r)  # contained FontControl at +0x14 (vtable +0x2c)
        return v
