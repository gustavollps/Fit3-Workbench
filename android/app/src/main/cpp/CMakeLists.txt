cmake_minimum_required(VERSION 3.22.1)
project(fit3sbc C)
add_library(fit3sbc SHARED encoder.c libsbc/sbc.c libsbc/bits.c)
target_include_directories(fit3sbc PRIVATE libsbc)

# Opus 96 encoder for Music v2: libopus 1.6.1 CELT float encoder (the sources the band decoder is built from), no SILK, no opus_encoder.c.
# Host build of the same file list: watch/codec-study/host/build_enc_host.sh
set(OPUS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../watch/codec-study/third_party/opus-1.6.1)
set(OPUS_CELT bands celt celt_encoder celt_decoder celt_lpc cwrs entcode entdec entenc kiss_fft laplace mathops mdct modes pitch quant_bands rate vq)
set(OPUS_SOURCES opusenc.c opus_jni.c opus_preview_jni.c)
foreach(f ${OPUS_CELT})
  list(APPEND OPUS_SOURCES ${OPUS_DIR}/celt/${f}.c)
endforeach()
add_library(fit3opus SHARED ${OPUS_SOURCES})
# opus_enc_config/config.h first; vq.c's SigProc_FIX.h stub lives with the band decoder configuration
target_include_directories(fit3opus PRIVATE opus_enc_config ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../watch/codec-study/opus_config ${OPUS_DIR}/celt ${OPUS_DIR}/include .)
target_compile_definitions(fit3opus PRIVATE HAVE_CONFIG_H)
target_compile_options(fit3opus PRIVATE -O2 -w)
