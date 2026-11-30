#!/bin/sh
# Run the original headless under Xvfb and take screenshots.
#   tools/wine/run.sh [seconds=20] [WINEDEBUG channels, e.g. +file,+process]
# Writes shots/run-<n>s.png every 2 s and traces/run.log (git-ignored). Needs tools/wine/setup.sh first.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
secs=${1:-20}
export WINEPREFIX="$root/wineprefix"
export WINEDEBUG=${2:--all}
export WINEDLLOVERRIDES="mscoree,mshtml="
mkdir -p "$root/shots" "$root/traces"
disp=:${WSM_DISPLAY:-77}
Xvfb "$disp" -screen 0 ${WSM_SCREEN:-800x600x24} -nolisten tcp >/dev/null 2>&1 &
xpid=$!
trap 'kill $xpid 2>/dev/null; WINEPREFIX="$WINEPREFIX" wineserver -k 2>/dev/null || true' EXIT
sleep 1
export DISPLAY="$disp"
cd "${WSM_CWD:-$WINEPREFIX/drive_c/WSMatem}"
timeout $((secs + 10)) wine explorer /desktop=wsm,${WSM_DESKTOP:-640x480} "C:\\WSMatem\\WSMatem.exe" > "$root/traces/run.log" 2>&1 &
t=0
while [ $t -lt "$secs" ]; do
    sleep 2; t=$((t + 2))
    import -window root "$root/shots/run-$(printf %03d $t)s.png" 2>/dev/null || true
done
xwininfo -root -tree 2>/dev/null | grep -E '"[^"]+"' | head -20 || true
