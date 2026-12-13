/* Opus -> SBC feed of the Music engine (docs/music-opus.md "Opus playback"): reads length-prefixed Opus packets of a v2 .f3sb through a small cache, decodes each to 960 stereo
   samples, cuts the sample stream into 128-sample blocks and encodes each to one SBC frame. The frames go into the engine's ring, which stays the only hand-over to bt_pump.
   Pure logic: the file, the decoder and the SBC encoder are callbacks, so the host test (watch/tests/opusengine_test.c) runs the very code the band runs. Header-only,
   C99, no allocation, no libc beyond memcpy/memmove, 32-bit maths only. Include after <string.h> (the band image maps memcpy/memmove to its own routines). */
#ifndef OPUSFEED_H
#define OPUSFEED_H
#include <stdint.h>
#include <string.h>

#define OF_FRAME 960u                    /* samples per channel in one 20 ms packet at 48 kHz */
#define OF_BLOCK 128u                    /* samples per SBC frame: 16 blocks x 8 subbands */
#define OF_CACHE 4096u                   /* read cache: the band file API has no seek, the file is read in order */
#define OF_SLOT 120u                     /* one staged SBC frame (the engine's RING_SLOT) */
#define OF_MAX_OUT 8u                    /* frames from one packet: (127 left over + 960) / 128 = 8 */
#define OF_TOC 0xFCu                     /* CELT-only, fullband, 20 ms, one frame, stereo: the only packet type the plugin decodes */
#define OF_FILL 400u                     /* decode ahead while the ring holds fewer SBC frames than this: 400 x 128 samples = 1.07 s at 48 kHz */
#define OF_PKTS_PER_STEP 2u              /* and at most this many 20 ms packets per engine step: 40 ms of audio per 10 ms step is the catch-up rate after a stall */
#define OF_ERR_RUN_MAX 8u                /* concealed packets in a row before the track is given up */
#define OF_ERR_TOTAL_MAX 100u            /* concealed packets in one track before it is given up */
enum { OF_END = -1, OF_FATAL = -2 };     /* of_packet results; >= 0 is a frame count */
enum { OFE_NONE = 0, OFE_FILE, OFE_DECODE, OFE_ENCODE, OFE_INIT };   /* OpusFeed.err: why the track was given up */

typedef struct OfIo {
    int (*read)(void *ctx, uint8_t *dst, uint32_t n);                        /* the next bytes of the file: count, 0 = end of file, < 0 = error */
    int (*init)(void *ctx);                                                  /* reset decoder and encoder state: 0 = ok */
    int (*decode)(void *ctx, const uint8_t *pkt, uint32_t len, int16_t *pcm);  /* 960 stereo samples, or < 0; len 0 asks for a concealed frame */
    int (*encode)(void *ctx, const int16_t *pcm, uint8_t *out);              /* 128 stereo samples -> one SBC frame, its length, or < 0 */
    void *ctx;
} OfIo;

typedef struct OpusFeed {
    uint32_t packets_left, pkt_max, skip_left, frame_len, c_pos, c_len, fifo_n;
    uint32_t conceal_run, conceal_total, packets_done, frames_out;
    uint8_t file_eof, err;
    int16_t fifo[(OF_FRAME + OF_BLOCK) * 2];                                 /* decode target and the samples left over from the previous packet */
    uint8_t out[OF_MAX_OUT][OF_SLOT];                                        /* the frames of the last packet */
    uint8_t cache[OF_CACHE];
} OpusFeed;

/* Start a track; the file position must be at the first packet. 0 = ok, OF_FATAL = the decoder state could not be reset. */
static int of_begin(OpusFeed *f, const OfIo *io, uint32_t packets, uint32_t pkt_max, uint32_t pre_skip, uint32_t frame_len) {
    f->packets_left = packets; f->pkt_max = pkt_max > OF_CACHE - 2u ? OF_CACHE - 2u : pkt_max; f->skip_left = pre_skip; f->frame_len = frame_len;
    f->c_pos = f->c_len = f->fifo_n = 0; f->conceal_run = f->conceal_total = f->packets_done = f->frames_out = 0; f->file_eof = 0; f->err = OFE_NONE;
    if (frame_len == 0 || frame_len > OF_SLOT || io->init(io->ctx)) { f->err = OFE_INIT; return OF_FATAL; }
    return 0;
}
/* The next record out of the cache: 1 = *pkt / *len set, 0 = end of data (a file that ends early), -1 = a length no packet can have (the stream cannot be resynchronised). */
static int of_fetch(OpusFeed *f, const OfIo *io, const uint8_t **pkt, uint32_t *len) {
    for (;;) {
        uint32_t have = f->c_len - f->c_pos;
        if (have >= 2u) {
            uint32_t l = f->cache[f->c_pos] | (uint32_t)f->cache[f->c_pos + 1u] << 8;
            if (l > f->pkt_max) return -1;
            if (have >= 2u + l) { *pkt = f->cache + f->c_pos + 2u; *len = l; f->c_pos += 2u + l; return 1; }
        }
        if (f->file_eof) return 0;
        if (f->c_pos) { memmove(f->cache, f->cache + f->c_pos, have); f->c_pos = 0; f->c_len = have; }
        { int r = io->read(io->ctx, f->cache + f->c_len, OF_CACHE - f->c_len); if (r <= 0) f->file_eof = 1; else f->c_len += (uint32_t)r; }
    }
}
/* One packet: its frames are left in f->out[0..n-1] (each f->frame_len bytes). Returns n, OF_END (no packets left) or OF_FATAL (f->err says why).
   A packet that is empty or not CELT 20 ms, or that the decoder refuses, is concealed by the decoder (its packet-loss concealment); that many in a row (OF_ERR_RUN_MAX) or in all
   (OF_ERR_TOTAL_MAX) gives the track up. The first packet's pre-skip samples are dropped. */
static int of_packet(OpusFeed *f, const OfIo *io) {
    const uint8_t *pkt = 0; uint32_t len = 0, rd = 0, n = OF_FRAME; unsigned k = 0; int r; int16_t *dst;
    if (f->err) return OF_FATAL;
    if (f->packets_left == 0) return OF_END;
    r = of_fetch(f, io, &pkt, &len);
    if (r == 0) { f->packets_left = 0; return OF_END; }
    if (r < 0) { f->err = OFE_FILE; return OF_FATAL; }
    f->packets_left--; f->packets_done++;
    dst = f->fifo + f->fifo_n * 2u;
    if (len >= 2u && pkt[0] == OF_TOC && io->decode(io->ctx, pkt, len, dst) == (int)OF_FRAME) f->conceal_run = 0;
    else {
        if (len >= 2u) { f->conceal_run++; f->conceal_total++; }                  /* a real packet that could not be used (an empty one is a plain loss: not counted) */
        if (f->conceal_run > OF_ERR_RUN_MAX || f->conceal_total > OF_ERR_TOTAL_MAX || io->decode(io->ctx, pkt, 0, dst) != (int)OF_FRAME) { f->err = OFE_DECODE; return OF_FATAL; }
    }
    if (f->skip_left) {
        uint32_t s = f->skip_left < OF_FRAME ? f->skip_left : OF_FRAME;
        memmove(dst, dst + s * 2u, (OF_FRAME - s) * 4u); n = OF_FRAME - s; f->skip_left -= s;
    }
    f->fifo_n += n;
    while (f->fifo_n - rd >= OF_BLOCK) {
        int l;
        if (k >= OF_MAX_OUT) { f->err = OFE_ENCODE; return OF_FATAL; }              /* checked before the write: out[k] must exist */
        l = io->encode(io->ctx, f->fifo + rd * 2u, f->out[k]);
        if (l <= 0 || (uint32_t)l != f->frame_len) { f->err = OFE_ENCODE; return OF_FATAL; }
        k++; rd += OF_BLOCK;
    }
    f->fifo_n -= rd; if (f->fifo_n) memmove(f->fifo, f->fifo + rd * 2u, f->fifo_n * 4u);
    f->frames_out += k;
    return (int)k;
}

/* Skip toward a packet boundary, decoding the final four packets to warm the codec. */
static int of_seek_packets(OpusFeed *f, const OfIo *io, uint32_t *left, unsigned limit) {
    while (*left && limit--) {
        if (*left > 4u) { const uint8_t *pkt; uint32_t len; int r = of_fetch(f, io, &pkt, &len);
            if (r != 1 || !f->packets_left) return OF_FATAL;
            f->packets_left--; f->packets_done++; f->skip_left = 0;
        } else if (of_packet(f, io) < 0) return OF_FATAL;
        (*left)--;
    }
    if (!*left) f->fifo_n = 0;
    return 0;
}

/* The engine's frame ring as the feed sees it: `count` slots of `slot` bytes (count a power of two), counters that only ever grow. */
typedef struct OfRing { uint8_t *base; uint32_t slot, count; volatile uint32_t *wr; const volatile uint32_t *rd; } OfRing;
/* Decode at most `max_packets` packets while the ring holds fewer than `target` frames (and has room for a whole packet's frames). Returns the number decoded;
   *state is OF_END or OF_FATAL when the track is over, else left alone. wr is written after the frames of a packet are in their slots. */
static unsigned of_refill(OpusFeed *f, const OfIo *io, const OfRing *r, uint32_t target, unsigned max_packets, int *state) {
    unsigned done = 0;
    while (done < max_packets) {
        uint32_t w = *r->wr, fill = w - *r->rd; int n;
        if (fill >= target || fill + OF_MAX_OUT > r->count) break;
        n = of_packet(f, io);
        if (n < 0) { *state = n; break; }
        { int k; for (k = 0; k < n; k++) memcpy(r->base + ((w + (uint32_t)k) & (r->count - 1u)) * r->slot, f->out[k], f->frame_len); }
        *r->wr = w + (uint32_t)n; done++;
    }
    return done;
}
#endif
