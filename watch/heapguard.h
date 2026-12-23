/* heapguard.h: the two-sided guard that keeps the Map and the Music engine's Opus memory from adding up past the band's heap ceiling
   (docs/music-opus.md "Memory", docs/band-hardware.md "Heap ceiling"). Going over the ceiling resets the band whichever app allocates last, and the
   two apps cannot be open together, so each side tells the other what it holds through two bytes of MsvShared.pad[] (watch/musicsvc.h):

     pad[HG_MAP_LIVE]   written by the Map (set when it opens, cleared when it closes):  the Map's large allocations are live or about to be
     pad[HG_OPUS_LIVE]  written by the engine (opusrt.h, around the plugin and state blocks): the Opus blocks are allocated or being allocated

   The firmware hooks (music_native.c) read only magic, ABI, size, band_source and the native queue, so these two bytes change neither the layout (MSV_ABI 3,
   size 0x37c) nor the slot word; musicsvc_test.c pins all three. Either byte is 0 whenever no resident player exists (RAM is cleared by every reset).
   - Engine side: it sets opus_live first, then reads map_live; if the Map is open it clears opus_live again and refuses to load Opus ("close the Map first").
   - Map side: it sets map_live first, then reads opus_live; with Opus live every allocation it makes must fit HG_MAP_BUDGET_OPUS, else it refuses
     ("stop Opus music first"). With the player resident but no Opus blocks it must fit HG_MAP_BUDGET_MUSIC, which every map does without its road index:
     a map that is over it with the index opens without one (slower to draw). Setting first and reading second means that when both start at once at least one of them sees the other.
   Header-only, C99, no libc, no allocation, no firmware calls: host-tested in watch/tests/heapguard_test.c and opusengine_test.c. */
#ifndef HEAPGUARD_H
#define HEAPGUARD_H
#include <stdint.h>
#include "musicsvc.h"

/* indices into MsvShared.pad */
enum { HG_MAP_LIVE = 0, HG_OPUS_LIVE = 1 };

/* ---- the budget. The one place the numbers live; docs/music-opus.md "Memory" explains and labels them. ---- */
#define HG_SAFE_TOTAL (1024u * 1024u)         /* the most all our allocations together may reach: 96 KiB under the total that worked on the band (1,120 KiB, as one block and as many; 1,152 KiB reset it). The open Map's own code image (about 48 KiB) is not counted by the budgets below: it uses half of that margin */
#define HG_MUSIC_RESIDENT (197u * 1024u)      /* Engine, discovery state, image, stacks and playlist catalog; asserted by music_app.c */
#define HG_OPUS_BLOCKS (88u * 1024u)          /* the Opus plugin block + state block together (86,770 B in the current build plus slack for the decoder size, measured on the host only); opusrt.h refuses a plugin whose blocks exceed it */
#define HG_MAP_RESIDENT (10u * 1024u)          /* the Map's resident alert worker that stays after its first open: MapResident + code slice + RTOS stack; map_app.c asserts MR_FOOTPRINT fits */
#define HG_BATTERY_RESIDENT (8u * 1024u)       /* the Battery app's resident sampler that stays after its first open: BatteryResident + code slice + RTOS stack; battery_app.c asserts BR_FOOTPRINT fits */
/* What the Map may allocate in total (its struct, framebuffer, map file, road boxes, route buffer) while the Opus blocks are live. */
#define HG_MAP_BUDGET_OPUS (HG_SAFE_TOTAL - HG_MUSIC_RESIDENT - HG_OPUS_BLOCKS - HG_MAP_RESIDENT - HG_BATTERY_RESIDENT)
/* The same with the resident player there but no Opus blocks. HG_OPUS_BLOCKS need not be reserved: the engine refuses to load Opus while the Map is open. */
#define HG_MAP_BUDGET_MUSIC (HG_MAP_BUDGET_OPUS + HG_OPUS_BLOCKS)

/* ---- Map side ---- */
/* The Map opens. `s` is the resident player's shared block (validated by the caller) or 0 when none exists. Returns the Map's allocation budget in bytes: 0 = no limit
   (no player), else HG_MAP_BUDGET_OPUS with Opus memory live and HG_MAP_BUDGET_MUSIC without. Marks the Map live first. Call again with the same `s` for a fresh budget (a slot change). */
static inline uint32_t hg_map_open(MsvShared *s) {
    if (!s) return 0;
    s->pad[HG_MAP_LIVE] = 1u;
    return s->pad[HG_OPUS_LIVE] ? HG_MAP_BUDGET_OPUS : HG_MAP_BUDGET_MUSIC;
}
/* A budget for a later allocation round without touching the mark (a slot change while open). */
static inline uint32_t hg_map_budget(const MsvShared *s) { return !s ? 0u : s->pad[HG_OPUS_LIVE] ? HG_MAP_BUDGET_OPUS : HG_MAP_BUDGET_MUSIC; }
static inline void hg_map_close(MsvShared *s) { if (s) s->pad[HG_MAP_LIVE] = 0u; }
/* Does an allocation total of `bytes` fit `budget` (0 = no limit)? */
static inline int hg_map_fits(uint32_t budget, uint32_t bytes) { return budget == 0u || bytes <= budget; }
/* The Map's total once a map of `file_bytes` is loaded: `fixed` (its struct, framebuffer, route buffer) + the file block (file_bytes + 1, as load() allocates it)
   + the road boxes (nroads * 8 + 8) + the route class bytes (nroute + 1). Pass nroads = nroute = 0 before the file is read (the boxes are then not yet known). */
static inline uint32_t hg_map_need(uint32_t fixed, uint32_t file_bytes, uint32_t nroads, uint32_t nroute) {
    return fixed + file_bytes + 1u + (nroads ? nroads * 8u + 8u : 0u) + (nroute ? nroute + 1u : 0u);
}

/* ---- engine side (called by opusrt.h around the Opus blocks; `map_live` / `opus_live` are the two pad bytes, or 0 when the engine has no guard) ---- */
/* 1 = the Opus blocks may be allocated (opus_live is now set), 0 = the Map is open (opus_live stays clear). */
static inline int hg_opus_acquire(volatile uint8_t *map_live, volatile uint8_t *opus_live) {
    if (!opus_live) return 1;
    *opus_live = 1u;
    if (map_live && *map_live) { *opus_live = 0u; return 0; }
    return 1;
}
static inline void hg_opus_release(volatile uint8_t *opus_live) { if (opus_live) *opus_live = 0u; }
/* Hold the same two-sided guard during a temporary catalog allocation. */
static inline int hg_catalog_begin(MsvShared *s, int *was_live) {
    *was_live = s->pad[HG_OPUS_LIVE] != 0;
    return *was_live || hg_opus_acquire(&s->pad[HG_MAP_LIVE], &s->pad[HG_OPUS_LIVE]);
}
static inline void hg_catalog_end(MsvShared *s, int was_live) { if (!was_live) hg_opus_release(&s->pad[HG_OPUS_LIVE]); }
static inline int hg_map_is_live(const MsvShared *s) { return s->pad[HG_MAP_LIVE] != 0; }
#endif
