#!/bin/sh
# Test clip recipe for the Opus benchmark (host tools only: ffmpeg with libopus, python3).
# Usage: make_clip.sh INPUT_AUDIO OUT_DIR [START_SECONDS]
# Makes OUT_DIR/clip96.opus (Ogg Opus, 48 kHz stereo, 96 kbps constrained VBR, 20 ms frames, CELT-only expected)
# and OUT_DIR/clip96.f3oc (raw packets in the benchmark container, see opuspack.py).
# Keep the clip out of the repository (it is somebody's music): OUT_DIR is normally the scratchpad.
set -eu
in=$1; out=$2; ss=${3:-30}
mkdir -p "$out"
ffmpeg -v error -y -ss "$ss" -t 10 -i "$in" -ar 48000 -ac 2 \
  -c:a libopus -b:a 96k -vbr constrained -application audio -frame_duration 20 -compression_level 10 \
  "$out/clip96.opus"
python3 -I "$(dirname "$0")/opuspack.py" "$out/clip96.opus" "$out/clip96.f3oc"
