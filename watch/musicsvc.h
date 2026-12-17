/* musicsvc.h: what the resident Music player, its UI and the optional firmware hooks share (docs/music-app.md, "Background player").
   Header-only, C99, no libc (the hub loader includes it too), no allocation, no firmware calls: everything here is host-tested in
   watch/tests/musicsvc_test.c.

   - The slot word: one RAM word that holds the address of the running player (0 = none). It is the RAM copy of the zero flash word
     MSV_SLOT_FLASH in the reserved tail of the free flash, so every reset that re-runs the image's .data copy clears it
     (the same mechanism and the same window as the GPS-pin arming flag, docs/firmware-map.md). Readers validate it (msv_ptr_ok, magic, ABI).
   - MsvShared: the versioned part of the player that other code reads or writes. Every field has one writer:
       engine: status fields, band_source, native_ok, the read indices;  UI: ui.wr and its slots;  firmware hook: native.wr and its slots.
     A UI built from another version of the app may attach only when magic, ABI and size match.
   - The .f3x self-load check (f3x_relocate, f3x_same_build): the UI loads a second copy of its own image so the player's code outlives the
     UI's block, and proves the copy is the same build before running code in it. */
#ifndef MUSICSVC_H
#define MUSICSVC_H
#include <stdint.h>

#define MSV_SLOT_ADDR  0x200f6be8u     /* RAM = flash - 0x0c2b8d1c; 4 bytes after the arming flag ARM_FLAG_ADDR (watch/armflag.h) */
#define MSV_SLOT_FLASH 0x2c3af904u     /* must read 0 in the flashed image, or the player does not use the slot */
#define MSV_MAGIC 0x3156534du          /* "MSV1" */
/* MSV_ABI and MSV_SHARED_SIZE are plain integers (no suffix) so music_native.c can stringify them into its assembler ID words.
   Any change to the MsvShared layout must bump MSV_ABI and update MSV_SHARED_SIZE: the size check below then fails the build until both
   are edited, and a player and a firmware hook from different layouts refuse each other (msv_shared_ok, MSV_HOOK_WORD). */
#define MSV_ABI 3                      /* 1: up to commit d0dc14d (size 0x378); 2: AVRCP status fields (rc_state..vol_pct); 3: MO_VOL_SET */
#define MSV_SHARED_SIZE 0x37c          /* sizeof(MsvShared), asserted below */
#define MSV_HOOK_ID 0x4e54414eu        /* "NATN": the word before the loader's tx hook; the next word is MSV_HOOK_WORD */
#define MSV_HOOK_WORD ((uint32_t)MSV_ABI | (uint32_t)MSV_SHARED_SIZE << 16)   /* the hook's ABI and the MsvShared size it was built for */
#define MSV_HEAP_LO 0x3c000000u        /* app heap: PSRAM (measured 2026-12-04, docs/band-hardware.md) */
#define MSV_HEAP_HI 0x3cf23820u

/* a pointer that may be the player: 8-aligned (app_malloc), inside the PSRAM span, room for the shared part */
static inline int msv_ptr_ok(uint32_t p) { return (p & 7u) == 0 && p >= MSV_HEAP_LO && p < MSV_HEAP_HI - 0x400u; }

/* ---- single-writer / single-reader command queue (monotonic indices, power-of-two size) ---- */
#define MSV_Q 16u
typedef struct { volatile uint32_t wr, rd; volatile uint8_t op[MSV_Q], arg[MSV_Q]; } MsvQueue;
static inline int msvq_push(MsvQueue *q, unsigned op, unsigned arg) {
    uint32_t w = q->wr;
    if (w - q->rd >= MSV_Q) return 0;                          /* full: the command is dropped */
    q->op[w & (MSV_Q - 1u)] = (uint8_t)op; q->arg[w & (MSV_Q - 1u)] = (uint8_t)arg;
    q->wr = w + 1u;                                            /* published last */
    return 1;
}
static inline int msvq_pop(MsvQueue *q, unsigned *op, unsigned *arg) {
    uint32_t r = q->rd;
    if (r == q->wr) return 0;
    if (q->wr - r > MSV_Q) { q->rd = q->wr; return 0; }         /* a corrupt writer index: drop everything rather than read stale slots */
    *op = q->op[r & (MSV_Q - 1u)]; *arg = q->arg[r & (MSV_Q - 1u)];
    q->rd = r + 1u;
    return 1;
}
/* commands to the engine (UI queue and native queue) */
enum { MO_NONE, MO_PLAY_PAUSE, MO_NEXT, MO_PREV, MO_CONNECT, MO_SELECT, MO_MODE, MO_REFRESH, MO_RESCAN, MO_VOL_UP, MO_VOL_DOWN, MO_VOL_SET, MO_PAGE, MO_QUEUE, MO_ALL, MO_ARTIST, MO_PLAYLIST, MO_EQ, MO_EQ_ON, MO_SEEK_FORWARD, MO_SEEK_BACK, MO_HASH_PROBE, MO_HASH_CANCEL };
/* MO_REFRESH (native queue): republish the band's state to the stock UI. MO_RESCAN (UI queue): reread the track list and address while idle.
   MO_VOL_UP / MO_VOL_DOWN (UI queue): one headphone volume step over AVRCP (watch/avrcp.h avr_step).
   MO_VOL_SET (UI queue, arg = 0..100): set the level in Absolute Volume mode (avr_set_volume).
   MO_QUEUE (native queue): the stock list page asked for the queue (frame {09}); the engine answers with frames 0x19 and 0x20 (mqueue.h). MO_SELECT also arrives on the native queue from skip-to-item {10}.
   MO_PAGE (UI queue, arg = page): show that page of the track list in title/artist[1..] (watch/musicpage.h). MO_SELECT's arg is an absolute track index. */

/* ---- the shared part (MSV_ABI; the loader hook reads magic, abi, size, band_source and native) ---- */
#define MSV_TRACKS 12u
#define MSV_TXT 32u
enum { MF_FW_OK = 1, MF_NO_TRACKS = 2, MF_NO_ADDR = 4, MF_RESIDENT = 8, MF_CLOSING = 16, MF_WANT_PLAY = 32, MF_VOL_STEP = 64, MF_PAGED = 128 };   /* MF_VOL_STEP: avr_can_step; MF_PAGED: this engine publishes the paged track list (musicpage.h), a UI that expects it refuses an engine without the bit */
#define MSV_VOL_UNKNOWN 0xFFu
typedef struct {
    uint32_t magic; uint16_t abi, size;
    volatile uint8_t band_source;        /* 1: the stock Music UI shows and controls this player (engine) */
    volatile uint8_t native_ok;          /* bit 0: the firmware has the matching hooks (engine, from the flash bytes); bit 2: diagnostic hash-probe image; bits 3-6 (0x78): engine layout marker (0x08 deferred library refresh), 0x40 the paged lists, 0x20 the ten-band EQ with eq_on, 0x10 seeking; a UI attaches only to an engine that has all four */
    volatile uint8_t pad[2];             /* [0] map_live (Map), [1] opus_live (engine): watch/heapguard.h. Never read by the firmware hooks; same layout as the two reserved bytes (ABI 3, size 0x37c) */
    MsvQueue native;                     /* stock Music UI key presses, from the firmware hook */
    MsvQueue ui;                         /* our UI's taps */
    /* status, written by the engine */
    volatile uint8_t pl_state, av_state, av_error, mode, track, ntracks, flags, gen;   /* gen: +1 per track-list load */
    volatile uint32_t pos_ms, dur_ms, gap_max_ms, underruns, steps;
    volatile uint8_t rc_state, rc_mode, rc_error, vol_pct;   /* AVRCP (avrcp.h ArState, ArMode, ARE_*); vol_pct 0..100 or MSV_VOL_UNKNOWN */
    char title[MSV_TRACKS][MSV_TXT], artist[MSV_TRACKS][MSV_TXT];   /* [0] = the playing track, [1..] = one page of the list; mode carries the page (musicpage.h) */
} MsvShared;

typedef char msv_shared_size_check[sizeof(MsvShared) == MSV_SHARED_SIZE ? 1 : -1];   /* C99 static assert: layout changed -> bump MSV_ABI, update MSV_SHARED_SIZE */
static inline int msv_shared_ok(const MsvShared *s) { return s->magic == MSV_MAGIC && s->abi == MSV_ABI && s->size == (uint16_t)sizeof(MsvShared); }

/* ---- PROTO_MUSIC (sid 9) frames the stock UI sends to the phone, mapped to engine commands (static analysis, docs/research/stock-music-volume-queue.md) ----
   {04,01,a,02,b}: key a (2 play/pause, 3 prev, 4 next), b = 2 press, 1 release; every stock caller sends a press then a release, so only the press counts.
   {07,01,t,02,v32}: volume (the stock sender 0x2c114e58, 8 bytes, v32 little endian): t = 2 one step up, t = 3 one step down (v = 1 each, one frame per step,
     at most one per ~150 ms while the slider is held), t = 1 absolute level v on the scale 0..MAX_VOLUME the band published with frame 0x14 (MSV_STOCK_VOL_MAX).
   {01..} media state request, {03} status, {05} capability, {06} volume query: answered by republishing the band's state.
   {09,01,len,appid}: queue request of the stock list page, MO_QUEUE. {10,01,len,appid,02,len,item}: skip-to-item, MO_SELECT with the item id read as a decimal track number (msv_skip_index).
   Anything else (app select {08}) is consumed without an effect.
   msv_tx_decode_arg returns MO_NONE / MO_PLAY_PAUSE / MO_PREV / MO_NEXT / MO_REFRESH / MO_VOL_UP / MO_VOL_DOWN / MO_VOL_SET / MO_QUEUE / MO_SELECT; for MO_VOL_SET *arg is 0..100 (percent), for MO_SELECT the track index. */
#define MSV_QUEUE_MAX 250u             /* records of the stock queue file (mqueue.h MQ_MAX): skip-to-item ids at or above it are ignored */
#define MSV_STOCK_VOL_MAX 15u          /* MAX_VOLUME the engine publishes to the stock window (frame 0x14): the stock slider has 15 steps over 0..max */
static inline unsigned msv_vol_stock_to_pct(uint32_t v) { return v >= MSV_STOCK_VOL_MAX ? 100u : (v * 100u + MSV_STOCK_VOL_MAX / 2u) / MSV_STOCK_VOL_MAX; }
static inline unsigned msv_vol_pct_to_stock(unsigned pct) { return pct >= 100u ? MSV_STOCK_VOL_MAX : (pct * MSV_STOCK_VOL_MAX + 50u) / 100u; }
/* One stock slider step as an absolute level on the stock grid (engine side, Absolute Volume mode): `pct` = the headphone level now (0..100), up = 1 or 0.
   Returns the percent of the neighbouring stock step. An AVRCP step (avrcp.h AVR_VOL_STEP, 8/127) is smaller than a stock step (1/15), so a plain AVRCP
   step would sometimes publish the same stock level and the slider would snap back to it. */
static inline unsigned msv_vol_stock_step(unsigned pct, int up) {
    unsigned v = msv_vol_pct_to_stock(pct);
    v = up ? (v < MSV_STOCK_VOL_MAX ? v + 1u : v) : (v ? v - 1u : 0u);
    return msv_vol_stock_to_pct(v);
}
/* skip-to-item {10,01,alen,appid[alen],02,ilen,item[ilen]} (stock builder 0x2c11546c): the track number from a decimal item id of 1..3 digits below `limit` (the queue file's ids, mqueue.h);
   -1 for anything else, including a frame whose lengths run past `len`. */
static inline int msv_skip_index(const uint8_t *b, uint32_t len, unsigned limit) {
    uint32_t p, il, i; unsigned v = 0;
    if (!b || len < 7u || b[0] != 0x10u || b[1] != 1u) return -1;
    p = 3u + b[2];
    if (p + 2u > len || b[p] != 2u) return -1;
    il = b[p + 1u];
    if (il < 1u || il > 3u || p + 2u + il > len) return -1;
    for (i = 0; i < il; i++) { unsigned c = (unsigned)b[p + 2u + i] - '0'; if (c > 9u) return -1; v = v * 10u + c; }
    return v < limit ? (int)v : -1;
}
static inline unsigned msv_tx_decode_arg(const uint8_t *b, uint32_t len, unsigned *arg) {
    if (arg) *arg = 0;
    if (!b || len < 1u) return MO_NONE;
    switch (b[0] & 0x3fu) {
    case 4:
        if (len < 5u || b[1] != 1u || b[3] != 2u || b[4] != 2u) return MO_NONE;
        return b[2] == 2u ? MO_PLAY_PAUSE : b[2] == 3u ? MO_PREV : b[2] == 4u ? MO_NEXT : MO_NONE;
    case 7: {
        uint32_t v;
        if (len < 8u || b[1] != 1u || b[3] != 2u) return MO_NONE;
        v = (uint32_t)b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
        if (b[2] == 2u) return v ? MO_VOL_UP : MO_NONE;
        if (b[2] == 3u) return v ? MO_VOL_DOWN : MO_NONE;
        if (b[2] == 1u) { if (arg) *arg = msv_vol_stock_to_pct(v); return MO_VOL_SET; }
        return MO_NONE;
    }
    case 9: return len >= 3u && b[1] == 1u ? MO_QUEUE : MO_NONE;
    case 0x10: { int i = msv_skip_index(b, len, MSV_QUEUE_MAX); if (i < 0) return MO_NONE; if (arg) *arg = (unsigned)i; return MO_SELECT; }
    case 1: case 3: case 5: case 6: return MO_REFRESH;
    default: return MO_NONE;
    }
}
static inline unsigned msv_tx_decode(const uint8_t *b, uint32_t len) { return msv_tx_decode_arg(b, len, 0); }

/* ---- keys the headphone sends over AVRCP (PASS THROUGH operation ids, watch/avrcp.h AVR_KEY_*) to engine commands ----
   `playing`: the player streams or is connecting with the intent to play. PLAY only starts and PAUSE / STOP only pause, so a headphone that
   picks the key from its own idea of the state cannot toggle the wrong way; STOP pauses rather than closing the link. Volume keys: MO_NONE
   (in Absolute Volume mode avrcp.h applies them itself; in passthrough mode the band has no volume of its own). */
static inline unsigned msv_key_op(unsigned key, int playing) {
    switch (key) {
    case 0x44u: return playing ? MO_NONE : MO_PLAY_PAUSE;      /* PLAY */
    case 0x46u: case 0x45u: return playing ? MO_PLAY_PAUSE : MO_NONE;   /* PAUSE, STOP */
    case 0x4Bu: return MO_NEXT;                                /* FORWARD */
    case 0x4Cu: return MO_PREV;                                /* BACKWARD */
    default: return MO_NONE;
    }
}

/* ---- Thumb-2 B.W (encoding T4) at `at`, given its two half-words: the target, or 0 if it is not a B.W ---- */
static inline uint32_t msv_decode_bw(uint32_t at, uint32_t h1, uint32_t h2) {
    uint32_t s, i1, i2, imm;
    if ((h1 & 0xf800u) != 0xf000u || (h2 & 0xd000u) != 0x9000u) return 0;
    s = (h1 >> 10) & 1u; i1 = ~(((h2 >> 13) & 1u) ^ s) & 1u; i2 = ~(((h2 >> 11) & 1u) ^ s) & 1u;
    imm = s << 24 | i1 << 23 | i2 << 22 | (h1 & 0x3ffu) << 12 | (h2 & 0x7ffu) << 1;
    if (s) imm |= 0xfe000000u;                                 /* sign-extend the 25-bit offset */
    return at + 4u + imm;
}

/* ---- .f3x relocation (hub.c inst_load): delta varints of word gaps; returns 0, or -1 for a damaged list ---- */
static inline int f3x_next_reloc(const uint8_t *rel, uint32_t rel_len, uint32_t *i, uint32_t *pos, uint32_t size) {
    uint32_t v = 0, sh = 0;
    for (;;) { uint8_t b; if (*i >= rel_len || sh > 28u) return -1; b = rel[(*i)++]; v |= (uint32_t)(b & 0x7fu) << sh; sh += 7u; if (!(b & 0x80u)) break; }
    if (v > size / 4u) return -1;
    *pos += v * 4u; if (*pos + 4u > size) return -1;
    return 0;
}
static inline uint32_t f3x_rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void f3x_wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline int f3x_relocate(uint8_t *img, uint32_t size, const uint8_t *rel, uint32_t rel_len, uint32_t delta) {
    uint32_t i = 0, pos = 0;
    while (i < rel_len) { if (f3x_next_reloc(rel, rel_len, &i, &pos, size)) return -1; f3x_wr32(img + pos, f3x_rd32(img + pos) + delta); }
    return 0;
}
/* 1 if `copy` is the same build as `run`: equal everywhere except at the relocated words, which differ by exactly `diff`
   (times the number of times the list names that word). Both images must be fully relocated, `size` a multiple of 4. */
static inline int f3x_same_build(const uint8_t *run, const uint8_t *copy, uint32_t size, const uint8_t *rel, uint32_t rel_len, uint32_t diff) {
    uint32_t i = 0, pos = 0, w = 0, have = 0, mult;
    if (size & 3u) return 0;
    if (rel_len) { if (f3x_next_reloc(rel, rel_len, &i, &pos, size)) return 0; have = 1; }
    for (w = 0; w < size; w += 4u) {
        mult = 0;
        while (have && pos == w) { mult++; if (i < rel_len) { if (f3x_next_reloc(rel, rel_len, &i, &pos, size)) return 0; } else have = 0; }
        if (have && pos < w) return 0;                         /* unreachable with non-negative gaps; kept as a guard */
        if (f3x_rd32(copy + w) - f3x_rd32(run + w) != diff * mult) return 0;
    }
    return !have;
}
#endif
