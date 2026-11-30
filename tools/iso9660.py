"""Minimal read-only ISO 9660 reader (no Joliet / Rock Ridge needed for this disc).

Reference implementation for the port's VFS (PORTING_GUIDELINES.md §3 "Reading the CD image"):
names are upper-cased, the ';1' version suffix and a trailing '.' are stripped, '/' and '\\' both
accepted, lookup is case-insensitive.
"""
import struct

SECTOR = 2048


class IsoError(Exception):
    pass


class Entry:
    __slots__ = ("path", "lba", "size", "is_dir", "date")

    def __init__(self, path, lba, size, is_dir, date):
        self.path, self.lba, self.size, self.is_dir, self.date = path, lba, size, is_dir, date


def _clean_name(raw):
    name = raw.decode("ascii", "replace")
    if ";" in name:
        name = name.split(";", 1)[0]
    if name.endswith("."):
        name = name[:-1]
    return name.upper()


def _date(rec):
    y, mo, d, h, mi, s = rec[18:24]
    return "%04d-%02d-%02d %02d:%02d:%02d" % (1900 + y, mo, d, h, mi, s)


class Iso:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.f.seek(16 * SECTOR)
        pvd = self.f.read(SECTOR)
        if pvd[0] != 1 or pvd[1:6] != b"CD001":
            raise IsoError("no primary volume descriptor at sector 16")
        self.volume_id = pvd[40:72].decode("ascii", "replace").rstrip(" \x00")
        self.volume_blocks = struct.unpack_from("<I", pvd, 80)[0]
        if struct.unpack_from("<H", pvd, 128)[0] != SECTOR:
            raise IsoError("unsupported logical block size")
        self.entries = {}
        root = pvd[156:156 + 34]
        self._walk(root, "")

    def _read(self, lba, size):
        self.f.seek(lba * SECTOR)
        data = self.f.read(size)
        if len(data) != size:
            raise IsoError("read past end of image (lba %d size %d)" % (lba, size))
        return data

    def _walk(self, rec, prefix):
        lba, size = struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0]
        data = self._read(lba, size)
        pos = 0
        while pos < len(data):
            n = data[pos]
            if n == 0:  # records never span sectors: skip to next sector
                pos = (pos // SECTOR + 1) * SECTOR
                continue
            r = data[pos:pos + n]
            pos += n
            name_len = r[32]
            raw = r[33:33 + name_len]
            if raw in (b"\x00", b"\x01"):
                continue
            name = _clean_name(raw)
            path = prefix + name
            e = Entry(path, struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0],
                      bool(r[25] & 2), _date(r))
            if path in self.entries:
                raise IsoError("duplicate path " + path)
            self.entries[path] = e
            if e.is_dir:
                self._walk(r, path + "/")

    @staticmethod
    def norm(path):
        return _clean_name(path.replace("\\", "/").strip("/").encode("ascii"))

    def lookup(self, path):
        return self.entries.get(self.norm(path))

    def read(self, path):
        e = self.lookup(path)
        if e is None or e.is_dir:
            raise FileNotFoundError(path)
        return self._read(e.lba, e.size)

    def files(self):
        return sorted((e for e in self.entries.values() if not e.is_dir), key=lambda e: e.path)
