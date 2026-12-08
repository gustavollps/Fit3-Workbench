#!/bin/sh
# Builds the companion's Opus encoder test driver (opus_enc_host) on the PC: the app's opusenc.c plus the libopus CELT float-encoder sources and
# the config in android/app/src/main/cpp/opus_enc_config (the same file list as CMakeLists.txt there). Usage: build_enc_host.sh OUT_DIR
set -eu
here=$(cd "$(dirname "$0")/.." && pwd); out=$1; mkdir -p "$out"
cpp=$here/../../android/app/src/main/cpp; O=$here/third_party/opus-1.6.1; C=$O/celt
src=""; for f in bands celt celt_encoder celt_lpc cwrs entcode entdec entenc kiss_fft laplace mathops mdct modes pitch quant_bands rate vq; do src="$src $C/$f.c"; done
${CC:-gcc} -O2 -std=gnu99 -Wall -DHAVE_CONFIG_H -I"$cpp/opus_enc_config" -I"$here/opus_config" -I"$C" -I"$O/include" -I"$cpp" \
  $src "$cpp/opusenc.c" "$here/host/opus_enc_host.c" -lm -o "$out/opus_enc_host"
