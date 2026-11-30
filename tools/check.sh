#!/bin/sh
# Format conformance (PORTING_GUIDELINES.md §8 layer 1), from the disc image:
#   tools/check.sh [IMAGE=YDP_WS_MAT.iso]
# Needs: tools/extract.sh run once (work/iso), and a build in build/ (cmake -S . -B build && cmake --build build).
#  1. VFS: ISO back end vs the 7-Zip extraction (DIRECTX/ is not extracted, so it is excluded)
#  2. VFS: C listing vs tools/iso9660.py listing
#  3. BDF: Python reader consumes every byte of every page
#  4. BDF: C reader consumes every byte of every page
#  5. BDF: canonical dumps of all pages, C vs Python, byte-identical
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
img=${1:-$root/YDP_WS_MAT.iso}
tool=$root/build/wsm-tool
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail=0

echo "1. VFS image vs extracted directory"
"$tool" vfscmp "$img" "$root/work/iso" | grep -v -e '^missing in directory: DIRECTX/' -e '^file count differs' \
    -e '^DIFFERENT$' > "$tmp/vfs" || true
if [ -s "$tmp/vfs" ]; then cat "$tmp/vfs"; fail=1; else echo "   ok"; fi

echo "2. VFS listing C vs Python"
"$tool" ls "$img" > "$tmp/ls.c"
python3 -I -c "import sys; sys.path.insert(0, sys.argv[1]); import iso9660
for e in iso9660.Iso(sys.argv[2]).files(): print('%10d  %s' % (e.size, e.path))" "$root/tools" "$img" > "$tmp/ls.py"
if cmp -s "$tmp/ls.c" "$tmp/ls.py"; then echo "   ok ($(wc -l < "$tmp/ls.c") files)"; else echo "   DIFFERENT"; fail=1; fi

echo "3. BDF Python reader"
python3 -I "$root/tools/bdf.py" check "$root/work/iso/DATA" | tail -1 | sed 's/^/   /'
echo "3b. Script precompiler (Python) vs tables stored in the pages"
python3 -I "$root/tools/script_pre.py" check "$root/work/iso/DATA" | tail -1 | sed 's/^/   /'
echo "4. BDF C reader"
"$tool" check "$img" | tail -1 | sed 's/^/   /' || fail=1

echo "5. Dumps C vs Python: pages, groups, project, video frames/audio, precompiler tables"
mkdir "$tmp/py" "$tmp/c"
python3 -I "$root/tools/bdf.py" dumpall "$root/work/iso/DATA" "$tmp/py"
python3 -I "$root/tools/grp.py" dumpall "$root/work/iso/DATA" "$tmp/py"
python3 -I "$root/tools/prj.py" dumpall "$root/work/iso/DATA" "$tmp/py"
python3 -I "$root/tools/bvf.py" dumpall "$root/work/iso/DATA" "$tmp/py" > /dev/null
python3 -I "$root/tools/script_pre.py" dumpall "$root/work/iso/DATA" "$tmp/py"
"$tool" dumpall "$img" "$tmp/c"
if diff -rq "$tmp/py" "$tmp/c" > "$tmp/diff"; then
    echo "   ok ($(ls "$tmp/c" | wc -l) files, $(cat "$tmp/c"/* | wc -l) lines identical)"
else
    cat "$tmp/diff"; fail=1
fi
[ $fail = 0 ] && echo "ALL OK" || { echo "FAILURES"; exit 1; }
