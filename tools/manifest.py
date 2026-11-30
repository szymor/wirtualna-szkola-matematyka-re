#!/usr/bin/env python3
"""Write a manifest (path, size, date, SHA-256, first bytes) of every file in the disc image.

    python3 -I tools/manifest.py YDP_WS_MAT.iso > docs/manifest.tsv

The manifest is committed; the files are not (PORTING_GUIDELINES.md §2).
"""
import hashlib
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from iso9660 import Iso  # noqa: E402


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: manifest.py IMAGE.iso")
    iso = Iso(sys.argv[1])
    out = sys.stdout
    out.write("# volume=%s blocks=%d\n" % (iso.volume_id, iso.volume_blocks))
    out.write("path\tsize\tdate\tsha256\tmagic\n")
    for e in iso.files():
        data = iso.read(e.path)
        magic = data[:8].hex()
        out.write("%s\t%d\t%s\t%s\t%s\n" % (e.path, e.size, e.date, hashlib.sha256(data).hexdigest(), magic))


if __name__ == "__main__":
    main()
