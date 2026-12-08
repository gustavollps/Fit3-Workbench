/* Hand-written libopus configuration for the Fit3 band plugin: CELT-only fixed-point decoder, no libc beyond memcpy/memmove/memset/memcmp.
   Used for the band build (plugin_build.py) and for the host build that proves the same configuration decodes correctly (host/). */
#ifndef FIT3_OPUS_CONFIG_H
#define FIT3_OPUS_CONFIG_H
#define OPUS_BUILD 1
#define FIXED_POINT 1
#define DISABLE_FLOAT_API 1
#define VAR_ARRAYS 1                 /* temporary buffers are C99 VLAs on the thread's stack: no writable global, no allocator */
/* not defined on purpose: CUSTOM_MODES (the static 48 kHz / 960 mode in celt/static_modes_fixed.h is used), ENABLE_ASSERTIONS and
   ENABLE_HARDENING (they would need celt_fatal and stdio), ENABLE_RES24, ENABLE_DRED, ENABLE_DEEP_PLC, ENABLE_QEXT, any OPUS_ARM_* /
   x86 SIMD macro (host builds), HAVE_LRINT / HAVE_LRINTF (float paths) */
#ifdef FIT3_BAND
#define OPUS_ARM_INLINE_EDSP 1       /* SMULBB/SMLAWB/... inline asm in celt/arm/fixed_armv5e.h: Thumb-2 with the DSP extension (Cortex-M4/M33) */
#endif
#endif
