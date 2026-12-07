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
#  8. Engine: PAGE3 at 100 s against the Wine screenshot shots/run-100s.png (not committed; skipped
#     without it), cursor and edit-box caret masked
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
"$root/build/storage_test" "$tmp" | sed 's/^/   /' || fail=1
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
echo "8. Engine: PAGE3 against the Wine screenshot"
if [ -x "$root/build/wsm" ] && [ -f "$root/shots/run-100s.png" ]; then
    mkdir -p "$tmp/p3"
    "$root/build/wsm" --headless "$img" --out "$tmp/p3" --until 100 --every 100 --mouse 400 300 > /dev/null 2>&1 || true
    if python3 -I - "$tmp/p3/t-100s.bmp" "$root/shots/run-100s.png" > "$tmp/p3.out" <<'PY'
import sys
from PIL import Image, ImageChops
a = Image.open(sys.argv[1]).convert('RGB')
b = Image.open(sys.argv[2]).convert('RGB').crop((0, 0, 640, 480))
d = ImageChops.difference(a, b).convert('L')
for box in ((385, 285, 420, 320), (188, 214, 194, 240)):  # cursor (animated), caret (EditBox, M6)
    d.paste(0, box)
n = sum(1 for v in d.get_flattened_data() if v)
print(n)
sys.exit(1 if n else 0)
PY
    then echo "   ok (identical outside the cursor and the caret)"; else echo "   DIFFERENT: $(cat "$tmp/p3.out") pixels"; fail=1; fi
else
    echo "   skipped (no build/wsm or no Wine screenshot)"
fi
echo "9. Glyph renderer against the glyphs the pages store (Arial and Times New Roman widths must agree)"
if [ -x "$root/build/wsm-tool" ]; then
    "$root/build/wsm-tool" fontcheck "$img" > "$tmp/fc.out" 2>&1 || true
    tot=$(tail -1 "$tmp/fc.out")
    # Liberation Sans/Serif are metric-compatible with Arial/Times New Roman: every width must agree
    bad=$(awk '($1=="Arial" && $2 ~ /^-/) || ($1=="Times") {
               for (i = 1; i <= NF; i++) { if ($i=="glyphs") g=$(i-1); if ($i=="widths") w=$(i-1) }
               if (g != w) print }' "$tmp/fc.out")
    if grep -q '^total' "$tmp/fc.out" && [ -z "$bad" ]; then
        echo "   ok ($tot)"
    elif grep -q 'no glyph renderer' "$tmp/fc.out"; then
        echo "   skipped (built without FreeType)"
    else
        echo "   DIFFERENT widths:"; echo "$bad"; fail=1
    fi
else
    echo "   skipped (no build/wsm-tool)"
fi
echo "10. Engine: a name typed on PAGE3, Enter → PAGE4 → PAGE5, user data file"
if [ -x "$root/build/wsm" ]; then
    mkdir -p "$tmp/ed" "$tmp/edsave"
    "$root/build/wsm" --headless "$img" --out "$tmp/ed" --until 116 --every 2 --mouse 400 300 --save "$tmp/edsave" \
        --type 100 'Ala' --type 102 '\n' > "$tmp/ed.log" 2>&1 || true
    got=$(awk '$1=="102.00s"||$1=="104.00s"||$1=="116.00s" {printf "%s %s ", $1, $2}' "$tmp/ed.log")
    want="102.00s Page3.bdf 104.00s Page4.bdf 116.00s Page5.bdf "
    same=1
    if [ -f "$root/shots/edit-save.xxx" ]; then cmp -s "$tmp/edsave/xxx.xxx" "$root/shots/edit-save.xxx" || same=0; fi
    if [ "$got" = "$want" ] && [ $same = 1 ] && grep -q Ala "$tmp/edsave/xxx.xxx"; then
        echo "   ok (PAGE4 at 104 s, PAGE5 at 116 s; user data file as the original writes it)"
    else
        echo "   DIFFERENT: $got / save file same as Wine: $same"; fail=1
    fi
else
    echo "   skipped (no build/wsm)"
fi
echo "11. Engine: every page opened and run for 40 s (page survey)"
if [ -x "$root/build/wsm-tool" ]; then
    "$root/build/wsm-tool" survey "$img" 40 > "$tmp/survey.out" 2>&1 && rc=0 || rc=$?
    sum=$(grep 'pages surveyed' "$tmp/survey.out")
    if [ $rc = 0 ] && [ -n "$sum" ]; then
        echo "   ok ($sum)"
    else
        echo "   DIFFERENT: $sum"; grep ERROR "$tmp/survey.out" | head -20; fail=1
    fi
else
    echo "   skipped (no build/wsm-tool)"
fi
echo "12. Engine: PAGE14 (TextHolder text) against the Wine screenshot (both started at the page)"
if [ -x "$root/build/wsm" ] && [ -f "$root/shots/page14-008s.png" ]; then
    mkdir -p "$tmp/p14"
    "$root/build/wsm" --headless "$img" --out "$tmp/p14" --goto PAGE14.bdf --until 8 --every 8 --mouse 400 300 > /dev/null 2>&1 || true
    if python3 -I - "$tmp/p14/t-008s.bmp" "$root/shots/page14-008s.png" > "$tmp/p14.out" <<'PY'
import sys
from PIL import Image, ImageChops
a = Image.open(sys.argv[1]).convert('RGB')
b = Image.open(sys.argv[2]).convert('RGB').crop((0, 0, 640, 480))
d = ImageChops.difference(a, b).convert('L')
d.paste(0, (385, 285, 420, 320))  # the pointer
n = sum(1 for v in d.get_flattened_data() if v)
print(n)
sys.exit(1 if n else 0)
PY
    then echo "   ok (identical outside the pointer)"; else echo "   DIFFERENT: $(cat "$tmp/p14.out") pixels"; fail=1; fi
else
    echo "   skipped (no build/wsm or no Wine screenshot: WSM_FIRST_PAGE=PAGE14.bdf tools/wine/run.sh 8)"
fi
echo "13. Engine: PAN_W1 (Panorama) at open and zoomed in to the limit, against Wine screenshots"
if [ -x "$root/build/wsm" ] && [ -f "$root/shots/pan_w1-004s.png" ] && [ -f "$root/shots/pan_w1-zoom-006s.png" ]; then
    mkdir -p "$tmp/pan0" "$tmp/panz"
    "$root/build/wsm" --headless "$img" --out "$tmp/pan0" --goto PAN_W1.BDF --until 4 --every 4 --mouse 400 300 > /dev/null 2>&1 || true
    hold=$(python3 -c "print(' '.join(['400,300'] * 125))")
    "$root/build/wsm" --headless "$img" --out "$tmp/panz" --goto PAN_W1.BDF --until 6 --every 6 --mouse 400 300 \
        --drag 2 "$hold" > /dev/null 2>&1 || true
    if python3 -I - "$tmp/pan0/t-004s.bmp" "$root/shots/pan_w1-004s.png" "$tmp/panz/t-006s.bmp" \
        "$root/shots/pan_w1-zoom-006s.png" > "$tmp/pan.out" <<'PY'
import sys
from PIL import Image, ImageChops
bad = []
for a, b in ((sys.argv[1], sys.argv[2]), (sys.argv[3], sys.argv[4])):
    d = ImageChops.difference(Image.open(a).convert('RGB'),
                              Image.open(b).convert('RGB').crop((0, 0, 640, 480))).convert('L')
    d.paste(0, (385, 285, 420, 320))  # the pointer
    bad.append(sum(1 for v in d.get_flattened_data() if v))
print(*bad)
sys.exit(1 if any(bad) else 0)
PY
    then echo "   ok (identical outside the pointer)"; else echo "   DIFFERENT: $(cat "$tmp/pan.out") pixels"; fail=1; fi
else
    echo "   skipped (no build/wsm or no Wine screenshots: WSM_FIRST_PAGE=PAN_W1.BDF tools/wine/run.sh 4, and"
    echo "   WSM_XDO='4:mousemove 400 300 mousedown 1 sleep 0.3 mouseup 1' ... run.sh 6 for the zoom)"
fi
echo "14. Engine: SynchroText on 15E1 (reached from PAN_W1): open, reading, scrolled down/up, against Wine"
if [ -x "$root/build/wsm" ] && [ -f "$root/shots/synchro-open.png" ] && [ -f "$root/shots/synchro-top.png" ]; then
    mkdir -p "$tmp/syn"
    "$root/build/wsm" --headless "$img" --out "$tmp/syn" --goto PAN_W1.BDF --until 100 --every 1 --mouse 320 240 \
        --move 2.0 590 240 --move 2.93 320 240 --move 4.0 370 263 --click 4.5 370 263 --move 7.5 450 200 \
        --click 8.0 450 200 --move 70 450 395 --move 90 450 75 > /dev/null 2>&1 || true
    if python3 -I - "$tmp/syn" "$root/shots" > "$tmp/syn.out" <<'PY'
import sys
from PIL import Image, ImageChops
bad = []
for t, w in ((7, 'synchro-open'), (28, 'synchro-reading'), (80, 'synchro-bottom'), (100, 'synchro-top')):
    a = Image.open('%s/t-%03ds.bmp' % (sys.argv[1], t)).convert('RGB')
    b = Image.open('%s/%s.png' % (sys.argv[2], w)).convert('RGB').crop((0, 0, 640, 480))
    d = ImageChops.difference(a, b).convert('L')
    d.paste(0, (355, 250, 385, 280))  # the animated pointer while the page opens
    bad.append(sum(1 for v in d.get_flattened_data() if v))
print(*bad)
sys.exit(1 if any(bad) else 0)
PY
    then echo "   ok (identical outside the pointer)"; else echo "   DIFFERENT: $(cat "$tmp/syn.out") pixels"; fail=1; fi
else
    echo "   skipped (no build/wsm or no Wine screenshots shots/synchro-*.png; see docs/components.md §SynchroText)"
fi
echo "15. Engine: VirtualRealityHolder: PAGE10M5 view, walking on PAGE10M1, turning on PAGE10M3, against Wine"
if [ -x "$root/build/wsm" ] && [ -f "$root/shots/vr-open.png" ] && [ -f "$root/shots/vr-walk.png" ] &&
    [ -f "$root/shots/vr-turn.png" ]; then
    mkdir -p "$tmp/vro" "$tmp/vrw" "$tmp/vrt"
    hold=$(python3 -I -c "print(' '.join(['320,240'] * 100))")
    "$root/build/wsm" --headless "$img" --out "$tmp/vro" --goto PAGE10M5.BDF --until 15.5 --every 15.5 \
        --mouse 620 470 > /dev/null 2>&1 || true
    "$root/build/wsm" --headless "$img" --out "$tmp/vrw" --goto PAGE10M1.BDF --until 17.1 --every 17.1 \
        --mouse 620 470 --move 13 320 240 --drag 15.5 "$hold" > /dev/null 2>&1 || true
    "$root/build/wsm" --headless "$img" --out "$tmp/vrt" --goto PAGE10M3.BDF --until 16.6 --every 16.6 \
        --mouse 620 470 --move 15.3 140 240 > /dev/null 2>&1 || true
    if python3 -I - "$tmp" "$root/shots" > "$tmp/vr.out" <<'PY'
import sys
from PIL import Image, ImageChops
bad = []
for f, w, mask in (('vro/t-015500ms', 'vr-open', (600, 450, 640, 480)), ('vrw/t-017100ms', 'vr-walk', (290, 210, 360, 280)),
                   ('vrt/t-016600ms', 'vr-turn', (110, 210, 180, 280))):
    a = Image.open('%s/%s.bmp' % (sys.argv[1], f)).convert('RGB')
    b = Image.open('%s/%s.png' % (sys.argv[2], w)).convert('RGB').crop((0, 0, 640, 480))
    d = ImageChops.difference(a, b).convert('L')
    d.paste(0, mask)  # the pointer
    bad.append(sum(1 for v in d.get_flattened_data() if v))
print(*bad)
sys.exit(1 if any(bad) else 0)
PY
    then echo "   ok (identical outside the pointer)"; else echo "   DIFFERENT: $(cat "$tmp/vr.out") pixels"; fail=1; fi
else
    echo "   skipped (no build/wsm or no Wine screenshots shots/vr-*.png; see docs/components.md §VirtualRealityHolder)"
fi
echo "16. Engine: PAGE7 city map: a city's text, then the pointer in the text box's scroll zone, against Wine"
if [ -x "$root/build/wsm" ] && [ -f "$root/shots/page7-city.png" ] && [ -f "$root/shots/page7-zone.png" ]; then
    mkdir -p "$tmp/p7"
    "$root/build/wsm" --headless "$img" --out "$tmp/p7" --goto PAGE7.BDF --until 28 --every 1 --mouse 620 300 \
        --click 16 590 30 --move 24 255 175 --move 26 300 478 > /dev/null 2>&1 || true
    if python3 -I - "$tmp/p7" "$root/shots" > "$tmp/p7.out" <<'PY'
import sys
from PIL import Image, ImageChops
bad = []
for t, w in ((25, 'page7-city'), (28, 'page7-zone')):
    a = Image.open('%s/t-%03ds.bmp' % (sys.argv[1], t)).convert('RGB')
    b = Image.open('%s/%s.png' % (sys.argv[2], w)).convert('RGB').crop((0, 0, 640, 480))
    d = ImageChops.difference(a, b).convert('L')
    bad.append(sum(1 for v in d.get_flattened_data() if v))
print(*bad)
sys.exit(1 if any(bad) else 0)
PY
    then echo "   ok (identical)"; else echo "   DIFFERENT: $(cat "$tmp/p7.out") pixels"; fail=1; fi
else
    echo "   skipped (no build/wsm or no Wine screenshots shots/page7-*.png; see docs/components.md §TextHolder)"
fi
echo "17. Engine: page pass: every page opened cold, against Wine shots (tools/wine/pagepass.py, ~15 min)"
if [ -x "$root/build/wsm" ] && [ -d "$root/shots/pagepass/wine" ] && [ -n "${WSM_PAGEPASS:-}" ]; then
    python3 -I "$root/tools/wine/pagepass.py" port "$root/shots/pagepass" > /dev/null 2>&1 || true
    python3 -I "$root/tools/wine/pagepass.py" report "$root/shots/pagepass" > "$tmp/pp.out"
    if tail -1 "$tmp/pp.out" | awk '{ n = $1; ok = $3; v = $8; exit !(ok + v == n) }'; then
        echo "   ok ($(tail -1 "$tmp/pp.out"))"
    else
        grep -v -e ' 0       0       0       0  $' -e 'video page' "$tmp/pp.out" | head -20; fail=1
    fi
else
    echo "   skipped (set WSM_PAGEPASS=1; needs the Wine shots shots/pagepass/wine from tools/wine/pagepass.py wine)"
fi
echo "18. Engine: named screens with input (tools/wine/scenarios: drags, clicks, typing, navigation) against Wine"
if [ -x "$root/build/wsm" ] && [ -d "$root/shots/scenario/wine" ]; then
    python3 -I "$root/tools/wine/scenario.py" port "$root/shots/scenario" > /dev/null 2>&1 || true
    python3 -I "$root/tools/wine/scenario.py" report "$root/shots/scenario" > "$tmp/sc.out"
    if tail -1 "$tmp/sc.out" | awk '{ exit !($1 > 0 && $1 == $3) }'; then
        echo "   ok ($(tail -1 "$tmp/sc.out"))"
    else
        cat "$tmp/sc.out"; fail=1
    fi
else
    echo "   skipped (needs the Wine shots shots/scenario/wine from tools/wine/scenario.py wine)"
fi
[ $fail = 0 ] && echo "ALL OK" || { echo "FAILURES"; exit 1; }
