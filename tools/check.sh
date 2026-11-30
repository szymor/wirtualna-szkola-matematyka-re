#!/bin/sh
# Format conformance (PORTING_GUIDELINES.md §8 layer 1), from the disc image:
#   tools/check.sh [IMAGE=YDP_WS_MAT.iso]
# Needs: tools/extract.sh run once (work/iso), and a build in build/ (cmake -S . -B build && cmake --build build).
#  1. VFS: ISO back end vs the 7-Zip extraction (DIRECTX/ is not extracted, so it is excluded)
#  2. VFS: C listing vs tools/iso9660.py listing
#  3. BDF: Python reader consumes every byte of every page
#  4. BDF: C reader consumes every byte of every page
#  5. BDF: canonical dumps of all pages, C vs Python, byte-identical
#  6. Script interpreter: unit tests, and a dry run of every page/component handler on the disc
#  7. Engine: headless intro timeline (PAGE1 movie → PAGE2 movie → PAGE3, as in the Wine run) and
#     a click on the first movie (→ PAGE3 directly)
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
echo "6. Script interpreter: unit tests and dry run of all handlers"
"$root/build/interp_test" | sed 's/^/   /' || fail=1
# the one expected failure is the data fault in PAGE9M1 (docs/script.md §6, §7)
"$tool" scriptrun "$img" > "$tmp/run" || true
grep '^FAIL' "$tmp/run" | grep -v '^FAIL DATA/PAGE9M1.BDF Group.Transparent_Video_Holder.MouseClickOnDown: Unrecognize command' \
    > "$tmp/runfail" || true
if [ -s "$tmp/runfail" ]; then cat "$tmp/runfail"; fail=1; else tail -1 "$tmp/run" | cut -d';' -f1 | sed 's/^/   /'; fi
echo "7. Engine: intro timeline (headless, virtual clock)"
if [ -x "$root/build/wsm" ]; then
    mkdir "$tmp/eng"
    "$root/build/wsm" --headless "$img" --out "$tmp/eng" --until 92 --every 2 > "$tmp/eng.log" 2> "$tmp/eng.err" || true
    "$root/build/wsm" --headless "$img" --out "$tmp/eng" --until 34 --every 2 --click 30 320 240 > "$tmp/clk.log" 2>&1 || true
    got=$(awk '$1=="64.00s"||$1=="66.00s"||$1=="88.00s"||$1=="90.00s" {printf "%s %s ", $1, $2}' "$tmp/eng.log")
    clk=$(awk '$1=="34.00s" {print $2}' "$tmp/clk.log")
    want="64.00s page1.bdf 66.00s Page2.bdf 88.00s Page2.bdf 90.00s Page3.bdf "
    if [ "$got" = "$want" ] && [ "$clk" = "Page3.bdf" ]; then
        echo "   ok (PAGE2 at 66 s, PAGE3 at 90 s; click → PAGE3)"
    else
        echo "   DIFFERENT: $got / click: $clk"; cat "$tmp/eng.err"; fail=1
    fi
else
    echo "   skipped (no build/wsm)"
fi
[ $fail = 0 ] && echo "ALL OK" || { echo "FAILURES"; exit 1; }
