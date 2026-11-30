#!/bin/sh
# Build work/oracle/: the disc tree the Wine oracle sees as D:.
#   tools/wine/oracle_data.sh
# Wine has no Indeo 3 (IV32) VfW codec, so MCI fails to open DATA/V*.AVI ("There is an undetectable
# problem in loading the specified device driver") and PAGE1 never finishes. Here every AVI is
# re-encoded locally as uncompressed 24-bit DIB with the same frame rate, frame count and PCM audio;
# all other files are hard links to work/iso.
# Consequence (recorded as a known harness difference): video pixels on the oracle come from
# ffmpeg's Indeo 3 decoder, not Intel's codec, so video frames are not a pixel reference.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
src="$root/work/iso"
dst="$root/work/oracle"
[ -d "$src/DATA" ] || { echo "run tools/extract.sh first" >&2; exit 1; }
rm -rf "$dst"
cp -al "$src" "$dst"
for f in "$dst"/DATA/*.AVI; do
    rm -f "$f"
    timeout 600 ffmpeg -nostdin -v error -i "$src/DATA/$(basename "$f")" \
        -map 0 -c:v rawvideo -pix_fmt bgr24 -c:a copy "$f"
    n_in=$(ffprobe -v error -count_frames -select_streams v -show_entries stream=nb_read_frames -of csv=p=0 "$src/DATA/$(basename "$f")")
    n_out=$(ffprobe -v error -count_frames -select_streams v -show_entries stream=nb_read_frames -of csv=p=0 "$f")
    [ "$n_in" = "$n_out" ] || { echo "frame count differs for $f: $n_in vs $n_out" >&2; exit 1; }
    echo "$(basename "$f"): $n_out frames"
done
