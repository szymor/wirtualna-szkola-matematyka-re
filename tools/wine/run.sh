#!/bin/sh
# Run the original headless under Xvfb and take screenshots.
#   tools/wine/run.sh [seconds=20] [WINEDEBUG channels, e.g. +file,+process]
# Writes shots/run-<n>s.png every 2 s and traces/run.log (git-ignored). Needs tools/wine/setup.sh first.
# WSM_XDO="T:xdotool args;T:..." runs xdotool at T seconds (even T), e.g. "100:type Ala;106:key Return".
# WSM_FIRST_PAGE=NAME starts the program at that page (after START.PRJ), like `wsm --goto`: the
# oracle's START.PRJ (a hard link to work/iso) is replaced by a patched copy for the run.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
secs=${1:-20}
export WINEPREFIX="$root/wineprefix"
export WINEDEBUG=${2:--all}
export WINEDLLOVERRIDES="mscoree,mshtml="
shots=${WSM_SHOTS:-$root/shots}
mkdir -p "$shots" "$root/traces"
disp=:${WSM_DISPLAY:-77}
Xvfb "$disp" -screen 0 ${WSM_SCREEN:-800x600x24} -nolisten tcp >/dev/null 2>&1 &
xpid=$!
prj="$root/work/oracle/DATA/START.PRJ"
restore() {
    if [ -n "${WSM_FIRST_PAGE:-}" ]; then rm -f "$prj"; ln "$root/work/iso/DATA/START.PRJ" "$prj"; fi
}
trap 'kill $xpid 2>/dev/null; WINEPREFIX="$WINEPREFIX" wineserver -k 2>/dev/null || true; restore' EXIT
if [ -n "${WSM_FIRST_PAGE:-}" ]; then
    python3 -I - "$root/work/iso/DATA/START.PRJ" "$prj.new" "$WSM_FIRST_PAGE" <<'PY'
import sys
d = open(sys.argv[1], 'rb').read()
n = d[4]                       # version u32, then the first page as a short CString
name = sys.argv[3].encode('cp1250')
open(sys.argv[2], 'wb').write(d[:4] + bytes([len(name)]) + name + d[5 + n:])
PY
    rm -f "$prj"; mv "$prj.new" "$prj"
fi
sleep 1
export DISPLAY="$disp"
cd "${WSM_CWD:-$WINEPREFIX/drive_c/WSMatem}"
timeout $((secs + 10)) wine explorer /desktop=wsm,${WSM_DESKTOP:-640x480} "C:\\WSMatem\\WSMatem.exe" > "$root/traces/run.log" 2>&1 &
t=0
while [ $t -lt "$secs" ]; do
    sleep 2; t=$((t + 2))
    if [ -n "${WSM_XDO:-}" ]; then
        echo "$WSM_XDO" | tr ';' '\n' | while IFS=: read -r at cmd; do
            [ "$at" = "$t" ] && xdotool $cmd || true
        done
    fi
    import -window root "$shots/run-$(printf %03d $t)s.png" 2>/dev/null || true
done
xwininfo -root -tree 2>/dev/null | grep -E '"[^"]+"' | head -20 || true
