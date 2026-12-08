#!/bin/sh
# Builds the plugin's benchmark thread for the host (-DCB_HOST) with the same libopus configuration. Usage: build_host_bench.sh OUT_DIR
set -eu
here=$(cd "$(dirname "$0")/.." && pwd); out=$1; mkdir -p "$out"
O=$here/third_party/opus-1.6.1; SBC=$here/../../android/app/src/main/cpp/libsbc
src=""; for f in bands celt celt_decoder celt_lpc cwrs entcode entdec entenc kiss_fft laplace mathops mdct modes pitch quant_bands rate vq; do src="$src $O/celt/$f.c"; done
${CC:-gcc} -O2 -std=gnu99 -Wall -DHAVE_CONFIG_H -DCB_HOST -I"$here/opus_config" -I"$O/celt" -I"$O/include" -I"$SBC" -I"$here" \
  $src "$SBC/sbc.c" "$SBC/bits.c" "$here/opus_plugin.c" "$here/host/bench_host.c" -o "$out/bench_host"
