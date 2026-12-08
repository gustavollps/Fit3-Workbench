#!/bin/sh
# Builds the host decoder (opus_host) from the libopus celt/ sources with the band's configuration. Usage: build_host.sh OUT_DIR [int32]
# `int32`: build from a COPY of celt/ in OUT_DIR/celt-int32 whose arch.h has OPUS_FAST_INT64 forced to 0, i.e. the 32-bit code paths the 32-bit band build takes
# (the sources in third_party/ stay untouched). Without it the x86-64 host takes the 64-bit paths, which are conformant but not bit-identical to the 32-bit ones.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd); out=$1; mode=${2:-}; mkdir -p "$out"
O=$here/third_party/opus-1.6.1; C=$O/celt
if [ "$mode" = int32 ]; then
  rm -rf "$out/celt-int32"; cp -r "$C" "$out/celt-int32"; C=$out/celt-int32
  sed -i 's/^#define OPUS_FAST_INT64 1$/#define OPUS_FAST_INT64 0/' "$C/arch.h"
  grep -q '^#define OPUS_FAST_INT64 1$' "$C/arch.h" && { echo "patch failed" >&2; exit 1; }
fi
src=""; for f in bands celt celt_decoder celt_lpc cwrs entcode entdec entenc kiss_fft laplace mathops mdct modes pitch quant_bands rate vq; do src="$src $C/$f.c"; done
${CC:-gcc} -O2 -std=gnu99 -Wall -DHAVE_CONFIG_H -I"$here/opus_config" -I"$C" -I"$O/include" -I"$here" \
  $src "$here/host/opus_host.c" -o "$out/opus_host${mode:+-$mode}"
