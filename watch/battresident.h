/* battresident.h: the Battery app's resident sampler (docs/battery-app.md, docs/resident-services.md).
   - Shared state: one BatteryResident block on the app heap, found again through the slot word BR_SLOT_ADDR (the RAM copy of the zero
     flash word BR_SLOT_FLASH, docs/firmware-map.md "Free flash and its allocation"; cleared by every reset).
   - Code: only the worker function is copied (watch/battery_app.c br_thread, alone in section .text.battres between the markers
     br_code_a and br_code_b, at most BR_CODE_MAX bytes), as the Map's alert worker (watch/mapresident.h).
   - Sharing: the worker is the only writer of `log`; it bumps `seq` to odd before changing it and to even after (a seqlock). The app copies
     `log` and retries while `seq` is odd or moved.
   Firmware-only (needs ui.h types). */
#ifndef FIT3_BATTRESIDENT_H
#define FIT3_BATTRESIDENT_H
#include "appdata.h"
#include "battlog.h"

#define BATT_DIR APPDATA_DIR "/battery"
#define BATT_LOG BATT_DIR "/log.bin"             /* 29 characters; at most BL_FILE_MAX bytes, rewritten whole after each sample */

#define BR_MAGIC 0x31524142u                     /* "BAR1" */
#define BR_ABI 1u
#define BR_SLOT_ADDR 0x200f6bd8u                 /* RAM = flash - 0x0c2b8d1c (reset copy) */
#define BR_SLOT_FLASH 0x2c3af8f4u                /* must read 0 in the flashed image, or the worker is not used (asserted by watch/build_tile_package.py) */
typedef char br_slot_mapping[(BR_SLOT_FLASH - 0x0c2b8d1cu == BR_SLOT_ADDR) ? 1 : -1];
#define BR_CODE_MAX 0x800u                       /* the copied worker code (a build output, checked at attach) */
#define BR_STACK 4096u                           /* the worker's RTOS stack (it calls the firmware's file functions) */
#define BR_PRIORITY 10
#define BR_PERIOD_MS (BL_PERIOD_MIN * 60000u)    /* one sample per period */
#define BR_CHUNK_MS 300000u                      /* the period is slept in chunks of at most 5 min, each measured with lv_tick_get */
#define BR_TICK_WRAP 262144000u                  /* lv_tick_get wraps here (inference from the firmware's tick math; a u32 wrap is handled too) */

/* power_ctrl(type, out, n): type 1 copies the battery percent the firmware keeps (firmware decompilation; docs/battery-app.md "Reading
   the percent"). Other types refresh or write power state: never call them. The guard words are the function's first 16 bytes. */
#define BR_POWER_CTRL 0x2c0a9e24u
#define BR_POWER_PCT 1u

typedef struct {
    uint32_t magic, abi, size;
    volatile uint32_t seq;                       /* odd while the worker changes `log` */
    volatile uint32_t samples;                   /* samples taken by this worker (since the band started) */
    volatile uint32_t last_tick;                 /* lv_tick_get of the last sample */
    volatile uint32_t wfail;                     /* file writes that failed to open */
    volatile uint32_t gap_next;                  /* 1: the next sample follows a restart (log loaded from the file) */
    BlLog log;
    uint32_t guard[4];                           /* power_ctrl's guard words, compared by the worker before each read (battery_app.c br_read_pct) */
    char path[40], mode[4], name[12];            /* the worker's strings: the copied code holds no pointer into the app image */
    void *code, *thread; uint32_t code_size;
    struct { const char *name; uint32_t attr_bits; void *cb_mem; uint32_t cb_size; void *stack_mem; uint32_t stack_size; int priority; uint32_t tz_module, reserved; } attr;
} BatteryResident;

#define BR_FOOTPRINT (sizeof(BatteryResident) + BR_CODE_MAX + 4u + BR_STACK)
#endif
