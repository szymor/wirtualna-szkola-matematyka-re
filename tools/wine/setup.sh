#!/bin/sh
# Idempotent set-up of a dedicated Wine prefix running the original (PORTING_GUIDELINES.md §5).
#   tools/extract.sh            # once: fills work/iso and work/install
#   tools/wine/setup.sh
# Layout inside the prefix (replaces the InstallShield run, which is not scripted):
#   C:\WSMatem\     WSMatem.exe, WSMatem.INI, Przeczytaj.doc, component DLLs (Group4), MFC42.DLL, wing32.dll
#   D:\             work/oracle (= work/iso with re-encoded AVIs, see oracle_data.sh), CD-ROM, label YDP_WS_MAT
# Components are registered with Wine's regsvr32 (the disc's REGISTER.BAT does the same).
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
export WINEPREFIX="$root/wineprefix"
export WINEDEBUG=-all
export WINEDLLOVERRIDES="mscoree,mshtml="   # no Mono/Gecko install prompts
inst="$root/work/install"
[ -f "$inst/Group1/WSMatem.exe" ] || { echo "run tools/extract.sh first" >&2; exit 1; }

if [ ! -f "$WINEPREFIX/system.reg" ]; then
    timeout 300 wineboot -i
    timeout 120 wineserver -w
fi

app="$WINEPREFIX/drive_c/WSMatem"
mkdir -p "$app"
cp -f "$inst"/Group1/* "$inst"/Group3/* "$inst"/Group4/*.dll "$app"/
# Era runtime: MFC 4.2 is not built into Wine; WinG native copy kept next to the EXE.
# MSVCRT and OLEAUT32 stay Wine built-ins (record if a native copy turns out to be needed).
cp -f "$inst/Group2/MFC42.DLL" "$inst/Group2/wing32.dll" "$app"/

# D: = disc, as CD-ROM with the original volume label.
[ -d "$root/work/oracle" ] || "$root/tools/wine/oracle_data.sh"
printf 'YDP_WS_MAT\n' > "$root/work/oracle/.windows-label"
ln -sfn "$root/work/oracle" "$WINEPREFIX/dosdevices/d:"
timeout 60 wine reg add 'HKLM\Software\Wine\Drives' /v d: /d cdrom /f >/dev/null

# WSMatem.INI lives in the Windows directory (MFC profile file). The data directory comes from
# [SOURCE_DIRECTORY] dir= (traced at 0x4082d0; default is the EXE's folder), which the installer
# writes; the program then requires <dir>Start.prj and <dir>DirS.exe ("Insert CD ROM" otherwise).
{ tr -d '\r' < "$inst/Group3/WSMatem.INI"; printf '[SOURCE_DIRECTORY]\ndir=D:\\DATA\\\n'; } |
    sed 's/$/\r/' > "$WINEPREFIX/drive_c/windows/WSMatem.INI"

# Register the ActiveX components (same list as REGISTER.BAT).
cd "$app"
for dll in AudioHolder BitmapHolder FontControl HotSpotHolder PanoramaHolder SetColor SpriteHolder \
           TextHolder TransparentVideoHolder VideoHolder VirtualRealityHolder Puzzle Recorder ColorFill \
           RegionHolder EditBox MultiBmp Panorama SynchroText Sound; do
    timeout 60 wine regsvr32 /s "$dll.dll" || echo "regsvr32 $dll.dll failed" >&2
done
timeout 120 wineserver -w
echo "prefix ready: $WINEPREFIX"
