#!/usr/bin/env python3
"""List / extract an InstallShield 3 "Z" archive (the installer's _SETUP.1).

    python3 -I tools/is3extract.py list    work/iso/_SETUP.1
    python3 -I tools/is3extract.py extract work/iso/_SETUP.1 work/install

Layout (decoded from this disc's _SETUP.1; field names follow unshieldv3 where known):

  header (255 bytes, little-endian)
    0x00 u32  signature 0x8C655D13
    0x0C u16  file count
    0x12 u32  archive size
    0x29 u32  offset of directory table
    0x31 u16  directory count
    0x33 u32  offset of file table
  directory entry: u16 file count, u16 entry length, u16 name length, name, padding
  file entry:      u8 ?, u16 directory index, u32 size, u32 compressed size, u32 data offset,
                   u16 DOS date, u16 DOS time, u32 attributes, u16 entry length, u32 ?,
                   u8 name length, name, padding to entry length
  file data:       one PKWARE DCL "implode" stream per file (decoded by explode() below)

The DCL decoder is a fresh implementation of the algorithm documented in zlib's contrib/blast.
"""
import os
import struct
import sys

SIGNATURE = 0x8C655D13


class FormatError(Exception):
    pass


# ---------------------------------------------------------------- PKWARE DCL explode

def _lengths(rep):
    out = []
    for b in rep:
        out += [b & 15] * ((b >> 4) + 1)
    return out


class _Huff:
    def __init__(self, rep):
        lengths = _lengths(rep)
        self.count = [0] * 14
        for n in lengths:
            self.count[n] += 1
        offs = [0] * 14
        for i in range(1, 13):
            offs[i + 1] = offs[i] + self.count[i]
        self.symbol = [0] * len(lengths)
        for sym, n in enumerate(lengths):
            if n:
                self.symbol[offs[n]] = sym
                offs[n] += 1


_LIT = _Huff(bytes([
    11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8, 9, 7, 6, 7, 8, 7, 6, 55, 8,
    23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5, 7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11,
    8, 11, 9, 12, 8, 12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27, 44, 253, 253,
    253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45, 44, 173]))
_LEN = _Huff(bytes([2, 35, 36, 53, 38, 23]))
_DIST = _Huff(bytes([2, 20, 53, 230, 247, 151, 248]))
_BASE = [3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264]
_EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8]


class _Bits:
    def __init__(self, data, pos):
        self.data, self.pos, self.buf, self.cnt = data, pos, 0, 0

    def bits(self, n):
        while self.cnt < n:
            if self.pos >= len(self.data):
                raise FormatError("DCL stream truncated")
            self.buf |= self.data[self.pos] << self.cnt
            self.pos += 1
            self.cnt += 8
        v = self.buf & ((1 << n) - 1)
        self.buf >>= n
        self.cnt -= n
        return v

    def decode(self, h):
        code = first = index = 0
        for length in range(1, 14):
            code |= self.bits(1) ^ 1  # DCL Huffman codes are stored inverted
            count = h.count[length]
            if code < first + count:
                return h.symbol[index + code - first]
            index += count
            first = (first + count) << 1
            code <<= 1
        raise FormatError("bad Huffman code")


def explode(data):
    """Decode one PKWARE DCL stream; return (output bytes, input bytes consumed)."""
    if len(data) < 2:
        raise FormatError("DCL header truncated")
    lit, dictbits = data[0], data[1]
    if lit > 1 or dictbits not in (4, 5, 6):
        raise FormatError("bad DCL header %02x %02x" % (lit, dictbits))
    s = _Bits(data, 2)
    out = bytearray()
    while True:
        if s.bits(1):
            sym = s.decode(_LEN)
            length = _BASE[sym] + s.bits(_EXTRA[sym])
            if length == 519:
                return bytes(out), s.pos
            shift = 2 if length == 2 else dictbits
            dist = (s.decode(_DIST) << shift) + s.bits(shift) + 1
            if dist > len(out):
                raise FormatError("distance too far back")
            for _ in range(length):  # overlapping copy
                out.append(out[-dist])
        else:
            out.append(s.decode(_LIT) if lit else s.bits(8))


# ---------------------------------------------------------------- archive

def _dos_datetime(date, time):
    return "%04d-%02d-%02d %02d:%02d:%02d" % (1980 + (date >> 9), (date >> 5) & 15, date & 31,
                                             time >> 11, (time >> 5) & 63, (time & 31) * 2)


def read_archive(data):
    if struct.unpack_from("<I", data, 0)[0] != SIGNATURE:
        raise FormatError("not an InstallShield 3 archive")
    file_count = struct.unpack_from("<H", data, 0x0C)[0]
    if struct.unpack_from("<I", data, 0x12)[0] != len(data):
        raise FormatError("archive size field does not match file size (multi-volume?)")
    dir_off = struct.unpack_from("<I", data, 0x29)[0]
    dir_count = struct.unpack_from("<H", data, 0x31)[0]
    file_off = struct.unpack_from("<I", data, 0x33)[0]

    dirs, pos = [], dir_off
    for _ in range(dir_count):
        n, entry_len, name_len = struct.unpack_from("<HHH", data, pos)
        dirs.append((data[pos + 6:pos + 6 + name_len].decode("cp1250"), n))
        pos += entry_len
    if pos != file_off:
        raise FormatError("directory table does not end at file table")
    if sum(n for _, n in dirs) != file_count:
        raise FormatError("directory file counts do not add up")

    files, pos = [], file_off
    for _ in range(file_count):
        (_u0, d, size, csize, off, ddate, dtime, attr, entry_len, _u1,
         name_len) = struct.unpack_from("<BHIIIHHIHIB", data, pos)
        name = data[pos + 30:pos + 30 + name_len].decode("cp1250")
        files.append(dict(dir=dirs[d][0], name=name, size=size, csize=csize, offset=off,
                          date=_dos_datetime(ddate, dtime), attr=attr))
        pos += entry_len
    if pos != len(data):
        raise FormatError("file table does not end at end of archive")
    # The data blocks must tile the area between header and directory table exactly.
    end = 0xFF
    for f in sorted(files, key=lambda f: f["offset"]):
        if f["offset"] != end:
            raise FormatError("gap or overlap before " + f["name"])
        end += f["csize"]
    if end != dir_off:
        raise FormatError("data area does not end at directory table")
    return files


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("list", "extract") or \
            (sys.argv[1] == "extract") != (len(sys.argv) == 4):
        sys.exit(__doc__.strip().split("\n\n")[1])
    data = open(sys.argv[2], "rb").read()
    files = read_archive(data)
    for f in files:
        print("%-7s %-24s %8d %8d %s" % (f["dir"], f["name"], f["size"], f["csize"], f["date"]))
        if sys.argv[1] == "extract":
            out, used = explode(data[f["offset"]:f["offset"] + f["csize"]])
            if len(out) != f["size"] or used != f["csize"]:
                raise FormatError("%s: got %d bytes from %d, expected %d from %d"
                                  % (f["name"], len(out), used, f["size"], f["csize"]))
            d = os.path.join(sys.argv[3], f["dir"])
            os.makedirs(d, exist_ok=True)
            with open(os.path.join(d, f["name"]), "wb") as fh:
                fh.write(out)


if __name__ == "__main__":
    main()
