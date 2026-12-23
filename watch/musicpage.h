/* musicpage.h: the Music track list without a fixed song count (docs/music-app.md "Track list and paging"). Header-only, C99, no libc, no allocation,
   no firmware calls: host-tested in watch/tests/musicsvc_test.c.

   - Slots: the band cannot delete files, so a song lives in MUSIC_DIR/tNNN.f3sb (/user/appdata/music/tNNN.f3sb, NNN = 000..254, MP_SLOTS names at most) and the companion reuses a
     slot whose file it overwrote with the 8-byte F3SB-GON marker. The engine scans from 000 and stops after MP_MISS_STOP missing files in a row
     (a marker is a file that exists, so it does not count) or at the last name. A bad or marker file is skipped, the track list keeps the slot order.
   - Tracks: the engine keeps one byte per track (its slot number) and re-reads a header when it needs one. The shared block (MsvShared, locked
     layout) has u8 track, ntracks, queue args and a fixed title[MSV_TRACKS] table, so a list is capped at MP_MAX_TRACKS = 255 tracks and shown through a window:
       title[0] / artist[0]   the track that is playing (the engine rewrites them when it changes)
       title[1 + r]           row r of the window page: track  page * MP_ROWS + r  (MP_ROWS = MSV_TRACKS - 1)
     The page number rides in the high bits of MsvShared.mode (bits 0..1 stay the play mode; no firmware hook reads mode). The UI asks for a page with MO_PAGE
     and selects a track with MO_SELECT and its absolute index. */
#ifndef MUSICPAGE_H
#define MUSICPAGE_H
#include "musicdir.h"

#define MP_SLOTS 255u          /* file names tNNN: 000..254. Equal to MP_MAX_TRACKS because track numbers, MO_SELECT and the status are single bytes. */
#define MP_MAX_TRACKS 255u
#define MP_MISS_STOP 4u        /* the scan stops after this many missing slot files in a row */
#define MP_ROWS 11u            /* window rows = MSV_TRACKS - 1 (row 0 of the title table is the playing track) */
#define MP_MODE_BITS 2u        /* MsvShared.mode: play mode in bits 0..1, window page above */

#define MP_PATH_BYTES 32u      /* slot path buffer: "/user/appdata/music/t254.f3sb" is 29 characters + NUL */
/* MUSIC_DIR "/t" + 3 digits + ".f3sb" into out (MP_PATH_BYTES); returns out */
static inline char *mp_slot_path(char *out, unsigned slot) {
    static const char pre[] = MUSIC_DIR "/t", suf[] = ".f3sb"; unsigned i = 0, k;
    for (k = 0; pre[k]; k++) out[i++] = pre[k];
    out[i++] = (char)('0' + slot / 100u % 10u); out[i++] = (char)('0' + slot / 10u % 10u); out[i++] = (char)('0' + slot % 10u);
    for (k = 0; suf[k]; k++) out[i++] = suf[k];
    out[i] = 0;
    return out;
}
/* one scan step: `present` = the slot file opened. Returns 0 when the scan is over (MP_MISS_STOP missing in a row). *miss starts at 0. */
static inline int mp_scan_step(unsigned *miss, int present) {
    if (present) { *miss = 0u; return 1; }
    return ++*miss < MP_MISS_STOP;
}
/* 1 while an empty track list is not yet an answer: the first quick scan stops at a gap, so "no songs" is true only once the full scan (`pending`) has ended.
   Two quiet looks in a row are needed, because the engine takes a request off its queue just before it marks the scan pending. *quiet starts at 0. */
static inline int mp_looking(unsigned *quiet, unsigned ntracks, int pending) {
    if (pending) *quiet = 0u; else if (*quiet < 2u) ++*quiet;
    return !ntracks && *quiet < 2u;
}
static inline unsigned mp_pages(unsigned n) { return (n + MP_ROWS - 1u) / MP_ROWS; }
static inline unsigned mp_page_of(unsigned track) { return track / MP_ROWS; }
/* the page a request may show: the last page at most (0 for an empty list) */
static inline unsigned mp_page_clamp(unsigned n, unsigned page) { unsigned last = n ? mp_pages(n) - 1u : 0u; return page > last ? last : page; }
static inline unsigned mp_rows_in(unsigned n, unsigned page) {
    unsigned first = page * MP_ROWS;
    return first >= n ? 0u : (n - first > MP_ROWS ? MP_ROWS : n - first);
}
static inline unsigned mp_mode_enc(unsigned mode, unsigned page) { return (mode & ((1u << MP_MODE_BITS) - 1u)) | page << MP_MODE_BITS; }
static inline unsigned mp_mode_of(unsigned mode_byte) { return mode_byte & ((1u << MP_MODE_BITS) - 1u); }
static inline unsigned mp_page_in(unsigned mode_byte) { return mode_byte >> MP_MODE_BITS; }
#endif
