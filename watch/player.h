/* Background player state machine and the PROTO_MUSIC frames that feed the band's stock Music UI.
   Header-only, C99, no allocation, no I/O: the service thread calls player_* and acts on the returned flags. */
#ifndef PLAYER_H
#define PLAYER_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef enum { PL_IDLE, PL_CONNECTING, PL_STREAMING, PL_PAUSED, PL_ERROR } PlState;
typedef enum { PC_PLAY_PAUSE, PC_NEXT, PC_PREV, PC_STOP, PC_LINK_UP, PC_LINK_DOWN, PC_LINK_FAIL, PC_TRACK_END, PC_CONNECT } PlCmd;
typedef enum { PL_NORMAL, PL_SHUFFLE, PL_REPEAT_ONE } PlMode;
/* Actions the caller must carry out after player_cmd, as bit flags. */
enum { PA_CONNECT = 1, PA_START_STREAM = 2, PA_SUSPEND = 4, PA_LOAD_TRACK = 8, PA_DISCONNECT = 16, PA_PUSH_META = 32, PA_PUSH_STATE = 64 };
/* Volume is not a player field: the headphone owns the level and the Music app changes it over AVRCP (watch/avrcp.h, docs/music-avrcp.md). */
/* A pause keeps the link: the headphones stay connected (noise cancelling on) until Stop, a link loss or the headphones closing it. */
typedef struct {
    PlState state; unsigned track, tracks; uint32_t pos_ms, duration_ms;
    int want_play;                       /* the user's intent, kept across connect */
    int resume;                          /* 1: the caller's open file still sits at pos_ms of `track`, so the next connect must not reload it */
    PlMode mode; uint32_t random_state;
    uint8_t order[255]; unsigned order_count; /* empty means the complete library, otherwise absolute track indices */
} Player;

static void player_init(Player *p, unsigned tracks) { memset(p, 0, sizeof *p); p->tracks = tracks; p->random_state = 0x913b1a7du; }

static unsigned player_select(Player *p, unsigned track) { if (track >= p->tracks) return 0; p->track = track; p->pos_ms = 0; p->resume = 0; return PA_LOAD_TRACK | PA_PUSH_META | PA_PUSH_STATE; }
/* Set an active playback group. Never keep an invalid or duplicate index. */
static int player_set_order(Player *p, const uint8_t *order, unsigned count) {
    unsigned i, j;
    if (count > 255u || (count && !order)) return 0;
    for (i = 0; i < count; i++) {
        if (order[i] >= p->tracks) return 0;
        for (j = 0; j < i; j++) if (order[j] == order[i]) return 0;
    }
    if (count) memcpy(p->order, order, count);
    p->order_count = count; return 1;
}
static unsigned player_order_pos(const Player *p) {
    unsigned i; for (i = 0; i < p->order_count; i++) if (p->order[i] == p->track) return i;
    return 0;
}
static unsigned player_next_track(Player *p) {
    unsigned count = p->order_count ? p->order_count : p->tracks;
    unsigned pos = p->order_count ? player_order_pos(p) : p->track;
    if (p->mode == PL_SHUFFLE && count > 1) {
        unsigned step; p->random_state ^= p->random_state << 13; p->random_state ^= p->random_state >> 17; p->random_state ^= p->random_state << 5;
        step = 1u + p->random_state % (count - 1u); pos = (pos + step) % count;
    } else {
        pos = (pos + 1u) % count;
    }
    return p->order_count ? p->order[pos] : pos;
}

static unsigned player_cmd(Player *p, PlCmd c) {
    unsigned a = 0;
    switch (c) {
    case PC_CONNECT:
        if (p->tracks && (p->state == PL_IDLE || p->state == PL_ERROR)) { p->want_play = 0; p->state = PL_CONNECTING; a = (p->resume ? 0 : PA_LOAD_TRACK) | PA_CONNECT | PA_PUSH_META | PA_PUSH_STATE; }
        break;
    case PC_PLAY_PAUSE:
        if (!p->tracks) return 0;
        if (p->state == PL_STREAMING) { p->want_play = 0; p->state = PL_PAUSED; a = PA_SUSPEND | PA_PUSH_STATE; }
        else if (p->state == PL_PAUSED) { p->want_play = 1; p->state = PL_STREAMING; a = PA_START_STREAM | PA_PUSH_STATE; }
        else if (p->state == PL_IDLE || p->state == PL_ERROR) { p->want_play = 1; p->state = PL_CONNECTING; a = (p->resume ? 0 : PA_LOAD_TRACK) | PA_CONNECT | PA_PUSH_META | PA_PUSH_STATE; }
        else if (p->state == PL_CONNECTING) { p->want_play = !p->want_play; a = PA_PUSH_STATE; }
        break;
    case PC_NEXT: case PC_TRACK_END:
        if (!p->tracks || (c == PC_TRACK_END && p->state != PL_STREAMING)) return 0;   /* a file only ends while it plays */
        if (c == PC_TRACK_END && p->mode == PL_REPEAT_ONE) a = player_select(p, p->track);
        else a = player_select(p, player_next_track(p));   /* the list wraps: after the last track the first one plays (no stop, the link stays) */
        break;
    case PC_PREV:
        if (!p->tracks) return 0;
        if (p->pos_ms > 3000) a = player_select(p, p->track);
        else if (p->order_count) a = player_select(p, p->order[(player_order_pos(p) + p->order_count - 1u) % p->order_count]);
        else a = player_select(p, (p->track + p->tracks - 1) % p->tracks);
        break;
    case PC_STOP: if (p->state != PL_IDLE) { p->state = PL_IDLE; p->want_play = 0; p->pos_ms = 0; p->resume = 0; a = PA_DISCONNECT | PA_PUSH_STATE; } break;
    case PC_LINK_UP: if (p->state == PL_CONNECTING) { p->resume = 0; p->state = p->want_play ? PL_STREAMING : PL_PAUSED; a = p->want_play ? PA_START_STREAM | PA_PUSH_STATE : PA_PUSH_STATE; } break;
    /* the headphones went away (link loss, or they closed the stream): idle, keeping the track and the file position for the next Play */
    case PC_LINK_DOWN: if (p->state == PL_STREAMING || p->state == PL_PAUSED) { p->state = PL_IDLE; p->want_play = 0; p->resume = 1; a = PA_PUSH_STATE; } break;
    case PC_LINK_FAIL: if (p->state == PL_CONNECTING) { p->state = PL_ERROR; p->want_play = 0; a = PA_PUSH_STATE; } break;
    }
    if (c == PC_NEXT || c == PC_PREV || c == PC_TRACK_END) { if (p->state == PL_STREAMING) a |= PA_START_STREAM; }
    if (a & PA_LOAD_TRACK) p->resume = 0;
    return a;
}
/* Advance the clock by frames actually sent; returns PC_TRACK_END when the file is finished, else -1. */
static int player_advance(Player *p, uint32_t sent_ms) {
    if (p->state != PL_STREAMING) return -1;
    p->pos_ms += sent_ms;
    if (p->duration_ms && p->pos_ms >= p->duration_ms) return PC_TRACK_END;
    return -1;
}

/* ---- PROTO_MUSIC frames (sid 9): type byte, TLV count, then tag + payload per TLV. Types and tags are from the
   stock handler table (static analysis). The width of the string length byte is an inference (u8), checked in the
   emulator before a band run. Android PlaybackState numbering: 2 paused, 3 playing, 1 stopped. */
enum { PM_META = 0x11, PM_STATE = 0x12, PM_VOL_CAP = 0x14, PM_VOL_STATE = 0x15 };
/* a u64 TLV from a 32-bit millisecond value (no 64-bit shifts: the band image has no libgcc) */
static size_t pm_u64(uint8_t *o, unsigned tag, uint32_t v) { unsigned i; o[0] = (uint8_t)tag; for (i = 0; i < 4; i++) { o[1 + i] = (uint8_t)(v >> (8 * i)); o[5 + i] = 0; } return 9; }
static size_t pm_str(uint8_t *o, unsigned tag, const char *s, size_t max) {
    size_t n = strlen(s); if (n > max) n = max;
    o[0] = (uint8_t)tag; o[1] = (uint8_t)n; memcpy(o + 2, s, n); return 2 + n;
}
#define PM_TITLE_MAX 63
#define PM_APPID "fit3.player"
static size_t pm_meta(uint8_t *o, const char *title, const char *artist, uint32_t duration_ms) {
    size_t n = 2;
    n += pm_u64(o + n, 1, duration_ms); n += pm_str(o + n, 2, title, PM_TITLE_MAX); n += pm_str(o + n, 3, artist, PM_TITLE_MAX); n += pm_str(o + n, 5, PM_APPID, 31);
    o[0] = PM_META; o[1] = 4; return n;
}
static size_t pm_state(uint8_t *o, const Player *p) {
    size_t n = 2; unsigned st = p->state == PL_STREAMING ? 3 : (p->state == PL_PAUSED ? 2 : (p->state == PL_CONNECTING ? 6 /* buffering */ : 1));
    o[n++] = 1; o[n++] = (uint8_t)st;
    n += pm_u64(o + n, 2, p->pos_ms); n += pm_str(o + n, 3, PM_APPID, 31);
    o[0] = PM_STATE; o[1] = 3; return n;
}
/* Headphone volume for the stock window (static analysis of handlers 0x2c114850 and 0x2c114770, docs/research/stock-music-volume-queue.md): 0x14 capability with tag 1 = MAX_VOLUME
   (u32, stored at state + 0x9c, the slider range 0..max) and 0x15 volume state with tag 1 = volume (u32, state + 0xa4, the slider's start value). A u32 TLV is the tag and 4 little-endian bytes. */
static inline size_t pm_u32(uint8_t *o, unsigned tag, uint32_t v) { unsigned i; o[0] = (uint8_t)tag; for (i = 0; i < 4; i++) o[1 + i] = (uint8_t)(v >> (8 * i)); return 5; }
static inline size_t pm_vol_cap(uint8_t *o, uint32_t max) { size_t n = 2; n += pm_u32(o + n, 1, max); o[0] = PM_VOL_CAP; o[1] = 1; return n; }
static inline size_t pm_vol_state(uint8_t *o, uint32_t level) { size_t n = 2; n += pm_u32(o + n, 1, level); o[0] = PM_VOL_STATE; o[1] = 1; return n; }
/* Commands from the stock Music UI (frame {04,01,a,02,b}, a = 2 play/pause, 3 prev, 4 next) to player commands.
   Returns -1 for anything else. */
static int pm_decode_key(const uint8_t *buf, size_t len) {
    if (len < 5 || buf[0] != 4 || buf[1] != 1 || buf[3] != 2) return -1;
    switch (buf[2]) { case 2: return PC_PLAY_PAUSE; case 3: return PC_PREV; case 4: return PC_NEXT; default: return -1; }
}
#endif
