#!/bin/sh
# Extract the disc image and the installer payload into work/ (git-ignored).
#   tools/extract.sh [YDP_WS_MAT.iso]
# Result: work/iso/ (disc contents, DIRECTX/ skipped) and work/install/Group1..4/ (installed files).
set -eu
cd "$(dirname "$0")/.."
iso=${1:-YDP_WS_MAT.iso}
rm -rf work/iso work/install
mkdir -p work/iso work/install
7z x -y -owork/iso "$iso" '-x!DIRECTX' >/dev/null
timeout 600 python3 -I tools/is3extract.py extract work/iso/_SETUP.1 work/install
