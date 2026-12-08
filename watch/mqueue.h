/* mqueue.h: the queue the stock Music window's list page shows for the band player (docs/research/stock-music-volume-queue.md, "List file format").
   Header-only, C99, no libc, no allocation, no firmware calls: host-tested in watch/tests/musicsvc_test.c against a port of the stock parser.

   The stock list page (APP_MUSIC_LIST) gets its rows from music_queue_get 0x2c14209c, which on a cache miss runs service_music_queue_parser 0x2c1419b4: it reads
   MQ_PATH (the phone's sync file, "r"), converts it to /user/sync/song.txt (232-byte records) and serves the rows from there. This header writes the input file:

     d9  N                          N = number of TLVs that follow (4 header TLVs + one per record), at most 255
     01 len appid                   app id; must equal the app id of frame 0x11 (state + 0xe8) or the parse is thrown away
     02 len title                   queue title (cap 63)
     03 u32 count                   number of records; the window's bound for every row index
     04 len name                    file name; must equal the file name of frame 0x19 (state + 0x20c): it is the cache key
     (05 + i) 03 [len id] [len title] [len artist]    record i, i = 0..count-1 (the tag counts up from 5, one byte, so at most 251 records)
   Record fields: id (cap 31, the string the window sends back in skip-to-item 0x10), title (cap 99, shown, and compared with the playing title), artist (cap 99). */
#ifndef MQUEUE_H
#define MQUEUE_H
#include <stdint.h>
#include <stddef.h>
#include "player.h"

#define MQ_PATH "/user/sync/musictmp.txt"      /* the stock path when RAM byte 0x2010c9fc = 1 (the 256 MB part with a separate /user device) */
#define MQ_MAX 250u                            /* records: the TLV count byte (4 + n <= 255) and the record tag byte (5 + i <= 255) */
#define MQ_TITLE "Band music"
#define MQ_FIELD_MAX 63u                       /* title and artist: what the stock state holds (0x40 bytes, frame 0x11), so the playing row compares equal */
#define MQ_HDR_MAX 96u                         /* mq_hdr output: 2 + 13 + (2 + 31) + 5 + 11 = 64 at most */
#define MQ_REC_MAX 136u                        /* mq_rec output: 2 + 4 + 2 * (1 + 63) + 2 = 136 at most */
#define MQ_FILE_MAX (MQ_HDR_MAX + MQ_MAX * MQ_REC_MAX)   /* the file never grows beyond this: the storage-budget bound */

/* "q" + 8 hex digits of `sum` + NUL (10 bytes): the file name. It changes whenever the track list does, so the stock cache (compared on this name) re-reads the file. */
static inline void mq_name(char *o, uint32_t sum) {
    unsigned i; o[0] = 'q';
    for (i = 0; i < 8; i++) o[1 + i] = "0123456789abcdef"[(sum >> (28 - 4 * i)) & 15u];
    o[9] = 0;
}
static inline size_t mq_hdr(uint8_t *o, unsigned n, const char *name) {
    size_t k = 2;
    if (n > MQ_MAX) n = MQ_MAX;
    k += pm_str(o + k, 1, PM_APPID, 31); k += pm_str(o + k, 2, MQ_TITLE, MQ_FIELD_MAX); k += pm_u32(o + k, 3, n); k += pm_str(o + k, 4, name, 31);
    o[0] = 0xd9; o[1] = (uint8_t)(4u + n); return k;
}
/* record i (0..MQ_MAX-1): the id is the track number in decimal, which the skip-to-item frame brings back (msv_skip_index) */
static inline size_t mq_rec(uint8_t *o, unsigned i, const char *title, const char *artist) {
    size_t k = 2; char id[4]; unsigned d = 0;
    if (i >= 100u) id[d++] = (char)('0' + i / 100u);
    if (i >= 10u) id[d++] = (char)('0' + i / 10u % 10u);
    id[d++] = (char)('0' + i % 10u);
    o[0] = (uint8_t)(5u + i); o[1] = 3;
    o[k++] = (uint8_t)d; { unsigned j; for (j = 0; j < d; j++) o[k++] = (uint8_t)id[j]; }
    { size_t n = 0; while (title[n] && n < MQ_FIELD_MAX) n++; o[k++] = (uint8_t)n; { size_t j; for (j = 0; j < n; j++) o[k++] = (uint8_t)title[j]; } }
    { size_t n = 0; while (artist[n] && n < MQ_FIELD_MAX) n++; o[k++] = (uint8_t)n; { size_t j; for (j = 0; j < n; j++) o[k++] = (uint8_t)artist[j]; } }
    return k;
}
/* frame 0x19 (queue response: app id, title, count, file name) then frame 0x20 (queue info: app id, title, count). The stock handlers 0x2c1144e0 / 0x2c115270 (static analysis);
   0x20 posts the UI event that makes an open list page read the file, and with a non-zero count it sends a queue request ({09}) back, which the hook consumes (the engine skips that echo). */
static inline size_t mq_resp(uint8_t *o, unsigned n, const char *name) {
    size_t k = 2; k += pm_str(o + k, 1, PM_APPID, 31); k += pm_str(o + k, 2, MQ_TITLE, MQ_FIELD_MAX); k += pm_u32(o + k, 3, n); k += pm_str(o + k, 4, name, 31);
    o[0] = 0x19; o[1] = 4; return k;
}
static inline size_t mq_info(uint8_t *o, unsigned n) {
    size_t k = 2; k += pm_str(o + k, 1, PM_APPID, 31); k += pm_str(o + k, 2, MQ_TITLE, MQ_FIELD_MAX); k += pm_u32(o + k, 3, n);
    o[0] = 0x20; o[1] = 3; return k;
}
#endif
