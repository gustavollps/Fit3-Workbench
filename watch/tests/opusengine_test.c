/* Host test of the Music engine's Opus path (docs/music-opus.md "Opus playback"): the v2 file, the feed (opusfeed.h), the plugin loader (opusrt.h) and the plugin itself
   (opuscodec.c with the real libopus CELT sources in the band's configuration and the companion's libsbc), exactly the code the band runs, except for the firmware calls.
   - end to end: a v2 file made by sbcpack.py is read in odd-sized chunks, decoded, re-encoded to SBC frames and put into a ring; every frame is checked with libsbc's decoder
     (sync, size, CRC, parameters) and the decoded audio is compared with the decode of the same packets (SNR after the SBC codec delay);
   - failure paths: damaged packets (concealed), too many of them, a bad length, a truncated file, a decoder or encoder that fails, a plugin file that is missing, short, damaged,
     of the wrong ABI or id, an allocator that returns NULL or a misaligned block (nothing may stay allocated);
   - stalls: a simulated engine thread (virtual clock, decode times of the band benchmark) with the ring drained at real time by the pacer, preempted for 35 ms bursts.
   Run from watch/: opusengine_test ../build/watch/opus_v2.f3sb   (the fixture comes from tests/sbcpack_test.py --write-fixture) */
#pragma GCC diagnostic ignored "-Wunused-function"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "config.h"
#include "celt.h"
#include "sbc.h"
#include "../sbc_file.h"
#include "../opuscodec.c"                    /* the plugin, built with -DOC_HOST: oc_host_api() */
#include "../opusrt.h"                       /* includes opusfeed.h, heapguard.h and the shared F3LB loader */
#include "../enginepolicy.h"
#include "../musicsilence.h"
#include "../musiclog.h"
#include "../avdtp.h"
#include "../avsrc.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
#define RING 512u

/* ---------- a memory "file" the feed reads in awkward chunk sizes ---------- */
typedef struct { const uint8_t *d; uint32_t n, pos, chunk, reads; int fail_after; } MemFile;
static int mf_read(void *c, uint8_t *dst, uint32_t n) {
    MemFile *m = (MemFile *)c; uint32_t k = m->n - m->pos; m->reads++;
    if (m->fail_after >= 0 && (int)m->reads > m->fail_after) return -1;
    if (k > n) k = n;
    if (m->chunk && k > m->chunk) k = m->chunk;
    memcpy(dst, m->d + m->pos, k); m->pos += k; return (int)k;
}
/* ---------- the plugin behind the feed's callbacks, with switches that make it fail ---------- */
typedef struct { const OpusCodecApi *api; void *dec, *sbc; MemFile *file; unsigned bitpool; int init_fail, dec_fail_all, dec_fail_pkt, enc_wrong_len, enc_fail; unsigned dec_calls, enc_calls; } Codec;
static int cx_init(void *c) { Codec *x = (Codec *)c; return x->init_fail ? -1 : x->api->init(x->dec, x->sbc); }
static int cx_dec(void *c, const uint8_t *p, uint32_t n, int16_t *pcm) {
    Codec *x = (Codec *)c; x->dec_calls++;
    if (x->dec_fail_all || (n >= 2u && x->dec_fail_pkt && p[1] == 0xEE)) return -4;
    return x->api->decode(x->dec, p, n, pcm);
}
static int cx_enc(void *c, const int16_t *pcm, uint8_t *out) {
    Codec *x = (Codec *)c; x->enc_calls++;
    if (x->enc_fail) return -1;
    if (x->enc_wrong_len) return 84;
    return x->api->encode(x->sbc, pcm, x->bitpool, out, OF_SLOT);
}
static int cx_read(void *c, uint8_t *d, uint32_t n) { return mf_read(((Codec *)c)->file, d, n); }
static OfIo codec_io(Codec *x) { OfIo io; io.read = cx_read; io.init = cx_init; io.decode = cx_dec; io.encode = cx_enc; io.ctx = x; return io; }
static void codec_open(Codec *x, MemFile *f) {
    memset(x, 0, sizeof *x); x->api = oc_host_api(); x->file = f; x->bitpool = 35;
    x->dec = malloc(x->api->decoder_bytes()); x->sbc = malloc(x->api->sbc_bytes()); CHECK(x->dec && x->sbc);
}
static void codec_close(Codec *x) { free(x->dec); free(x->sbc); }

static uint8_t *slurp(const char *path, uint32_t *n) {
    FILE *f = fopen(path, "rb"); long len; uint8_t *b; CHECK(f);
    fseek(f, 0, SEEK_END); len = ftell(f); rewind(f); b = (uint8_t *)malloc((size_t)len); CHECK(b && fread(b, 1, (size_t)len, f) == (size_t)len); fclose(f); *n = (uint32_t)len; return b;
}
/* ---------- the v2 file as the engine sees it ---------- */
typedef struct { uint8_t *file; uint32_t bytes; SbfInfo in; } V2;
static V2 v2_open(const char *path) {
    V2 v; v.file = slurp(path, &v.bytes);
    CHECK(sbf_parse_header(v.file, v.bytes, &v.in) == 0);
    return v;
}
static void test_header(const V2 *v) {
    uint8_t h[SBF_HEADER_SIZE]; SbfInfo o;
    CHECK(v->in.codec == SBF_CODEC_OPUS && v->in.sbc_hdr1 == 0xFD && v->in.bitpool == 35 && v->in.frame_len == 83 && v->in.frames == 480 && v->in.pre_skip == 312);
    CHECK(sbf_group(&v->in) == 1 && sbf_rate_hz(&v->in) == 48000 && sbf_duration_ms(&v->in) == 9600u);
    CHECK(!strcmp(v->in.title, "Opus loop") && !strcmp(v->in.artist, "vec12"));
    memcpy(h, v->file, sizeof h);
    CHECK(sbf_parse_header(h, SBF_HEADER_SIZE + 480u * 3u - 1u, &o) == -4);              /* cannot hold even the smallest records */
    h[7] = 0; CHECK(sbf_parse_header(h, v->bytes, &o) == -6);                             /* v2 with the SBC codec byte */
    h[7] = 1; h[5] = 0xBD; CHECK(sbf_parse_header(h, v->bytes, &o) == -6);                /* 44.1 kHz output config: not an Opus file */
    h[5] = 0xFD; h[6] = 1; CHECK(sbf_parse_header(h, v->bytes, &o) == -3);                /* bitpool */
    h[6] = 35; h[12] = 0; h[13] = 0; CHECK(sbf_parse_header(h, v->bytes, &o) == -6);      /* largest packet */
    h[12] = 0xFF; h[13] = 0xFF; CHECK(sbf_parse_header(h, v->bytes, &o) == -6);
    memcpy(h, v->file, sizeof h); h[14] = 0xC0; h[15] = 0x03; CHECK(sbf_parse_header(h, v->bytes, &o) == -6);   /* pre-skip of 960 */
    memcpy(h, v->file, sizeof h); sbf_put32(h + 8, 0); CHECK(sbf_parse_header(h, v->bytes, &o) == -6);
    sbf_put32(h + 8, (SBF_SLOT_BYTES - SBF_HEADER_SIZE) / 3u + 1u); CHECK(sbf_parse_header(h, 1u << 30, &o) == -5);
    h[4] = 3; CHECK(sbf_parse_header(h, v->bytes, &o) == -2);                             /* an unknown version */
    { SbfInfo w; uint8_t b[SBF_HEADER_SIZE]; memset(&w, 0, sizeof w); w.codec = SBF_CODEC_OPUS; w.sbc_hdr1 = 0xFD; w.bitpool = 35; w.frames = 7; w.pkt_max = 300; w.pre_skip = 312; strcpy(w.title, "T");
      sbf_write_header(b, &w); CHECK(sbf_parse_header(b, 1000, &o) == 0 && o.frames == 7 && o.pkt_max == 300 && o.pre_skip == 312 && o.frame_len == 83 && !strcmp(o.title, "T")); }
}

/* ---------- reference: the same packets through the decoder alone ---------- */
typedef struct { int16_t *pcm; uint32_t n; } Pcm;      /* stereo interleaved, n samples per channel, pre-skip already dropped */
static Pcm reference(const V2 *v, const OpusCodecApi *api, const uint8_t *skip_lost_after) {
    Pcm r; void *dec = malloc(api->decoder_bytes()), *sbc = malloc(api->sbc_bytes()); const uint8_t *p = v->file + SBF_HEADER_SIZE; uint32_t i;
    (void)skip_lost_after;
    r.pcm = (int16_t *)malloc((size_t)v->in.frames * OF_FRAME * 4u); r.n = 0;
    CHECK(api->init(dec, sbc) == 0);
    for (i = 0; i < v->in.frames; i++) {
        uint32_t l = p[0] | (uint32_t)p[1] << 8; CHECK(api->decode(dec, p + 2, l, r.pcm + r.n * 2u) == (int)OF_FRAME);
        p += 2u + l; r.n += OF_FRAME;
    }
    memmove(r.pcm, r.pcm + v->in.pre_skip * 2u, (size_t)(r.n - v->in.pre_skip) * 4u); r.n -= v->in.pre_skip;
    free(dec); free(sbc); return r;
}
/* decode a stream of SBC frames with libsbc; every frame must be a valid 48 kHz joint-stereo 16 x 8 frame of the right size */
static Pcm sbc_decode_all(const uint8_t *frames, uint32_t count, uint32_t flen, unsigned bitpool) {
    Pcm r; sbc_t st; struct sbc_frame fr; uint32_t i; int16_t l[128], rr[128];
    r.pcm = (int16_t *)malloc((size_t)count * 128u * 4u); r.n = 0; sbc_reset(&st);
    for (i = 0; i < count; i++) {
        const uint8_t *f = frames + (size_t)i * flen; uint32_t k;
        CHECK(f[0] == 0x9C && f[1] == 0xFD && f[2] == bitpool);                                   /* sync, 48 kHz joint stereo 16 x 8 loudness, bitpool */
        CHECK(sbc_probe(f, &fr) == 0 && fr.freq == SBC_FREQ_48K && fr.mode == SBC_MODE_JOINT_STEREO && fr.nblocks == 16 && fr.nsubbands == 8 && fr.bam == SBC_BAM_LOUDNESS && fr.bitpool == (int)bitpool);
        CHECK(sbc_get_frame_size(&fr) == flen);
        CHECK(sbc_decode(&st, f, flen, &fr, l, 1, rr, 1) == 0);                                   /* libsbc checks the CRC */
        for (k = 0; k < 128; k++) { r.pcm[(r.n + k) * 2u] = l[k]; r.pcm[(r.n + k) * 2u + 1u] = rr[k]; }
        r.n += 128;
    }
    return r;
}
/* SNR in dB x10 of `got` against `want`, best lag in 0..160 samples (the SBC codec delay is 80), both channels, over the middle of the clip */
static int snr_db10(const Pcm *want, const Pcm *got, int *best_lag) {
    int lag, best = -1000; uint32_t a = 4000, b = got->n - 4000u;
    for (lag = 0; lag <= 160; lag++) {
        double sig = 0, err = 0; uint32_t i;
        for (i = a; i < b && i + (uint32_t)lag < got->n; i++) {
            int c; for (c = 0; c < 2; c++) { double w = want->pcm[(i) * 2u + (uint32_t)c], g = got->pcm[(i + (uint32_t)lag) * 2u + (uint32_t)c]; sig += w * w; err += (w - g) * (w - g); }
        }
        { int db = err > 0 ? (int)(100.0 * __builtin_log10(sig / err) + 0.5) : 10000; if (db > best) { best = db; *best_lag = lag; } }
    }
    return best;
}

static OfRing mkring(uint8_t *base, volatile uint32_t *wr, volatile uint32_t *rd) { OfRing r; r.base = base; r.slot = OF_SLOT; r.count = RING; r.wr = wr; r.rd = rd; return r; }

static void test_seek(const V2 *v) {
    MemFile mf = {0}; Codec x; OfIo io; static OpusFeed f; uint32_t left = 250u; int n;
    mf.d = v->file + SBF_HEADER_SIZE; mf.n = v->bytes - SBF_HEADER_SIZE; mf.chunk = 37; mf.fail_after = -1;
    codec_open(&x, &mf); io = codec_io(&x);
    CHECK(of_begin(&f, &io, v->in.frames, v->in.pkt_max, v->in.pre_skip, v->in.frame_len) == 0);
    CHECK(of_seek_packets(&f, &io, &left, 100u) == 0 && left == 150u && x.dec_calls == 0);
    CHECK(of_seek_packets(&f, &io, &left, 200u) == 0 && left == 0 && x.dec_calls == 4 && f.packets_done == 250u);
    n = of_packet(&f, &io); CHECK(n > 0 && f.packets_done == 251u && f.out[0][0] == 0x9c);
    codec_close(&x);
    mf.pos = 0; mf.n = 5; codec_open(&x, &mf); io = codec_io(&x); left = 100u;
    CHECK(of_begin(&f, &io, v->in.frames, v->in.pkt_max, v->in.pre_skip, v->in.frame_len) == 0);
    CHECK(of_seek_packets(&f, &io, &left, 100u) == OF_FATAL); codec_close(&x);
}

static void test_end_to_end(const V2 *v) {
    MemFile mf; Codec x; OfIo io; static OpusFeed feed; static uint8_t ring[RING][OF_SLOT], out[4000][OF_SLOT]; volatile uint32_t wr = 0, rd = 0; OfRing r = mkring(&ring[0][0], &wr, &rd);
    uint32_t total = 0, expect; int st = 0; unsigned chunk;
    expect = (v->in.frames * OF_FRAME - v->in.pre_skip) / OF_BLOCK;
    for (chunk = 0; chunk < 3; chunk++) {                                   /* whole reads, odd reads, tiny reads: the cache must not care */
        uint32_t i;
        memset(&mf, 0, sizeof mf); mf.d = v->file + SBF_HEADER_SIZE; mf.n = v->bytes - SBF_HEADER_SIZE; mf.chunk = chunk == 0 ? 0 : chunk == 1 ? 977 : 3; mf.fail_after = -1;
        codec_open(&x, &mf); io = codec_io(&x); wr = rd = 0; total = 0; st = 0;
        CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, v->in.pre_skip, v->in.frame_len) == 0);
        while (!st) {
            of_refill(&feed, &io, &r, OF_FILL, 2, &st);
            CHECK(wr - rd <= RING);                                          /* never more than the ring holds */
            while (rd != wr) { memcpy(out[total], ring[rd & (RING - 1u)], 83); rd++; total++; CHECK(total <= 4000u); }   /* the pacer, at once */
        }
        CHECK(st == OF_END && feed.err == OFE_NONE && feed.conceal_total == 0);
        CHECK(total == expect && feed.frames_out == expect);                 /* every sample but the pre-skip and the last partial block */
        for (i = 0; i < total; i++) CHECK(out[i][0] == 0x9C);
        if (chunk != 0) CHECK(mf.reads > 100u);
        if (chunk == 1) {
            Pcm ref = reference(v, x.api, 0), dec = sbc_decode_all(&out[0][0], 0, 83, 35); int lag = 0, snr;
            free(dec.pcm);
            { static uint8_t flat[4000 * 83]; uint32_t k; for (k = 0; k < total; k++) memcpy(flat + k * 83u, out[k], 83); dec = sbc_decode_all(flat, total, 83, 35); }
            CHECK(dec.n == total * 128u && ref.n >= dec.n);
            { /* the frames must be byte for byte what the SBC encoder makes of the decoded PCM stream (pre-skip dropped) when it is fed in one piece: the 960 / 128 sample FIFO loses and repeats nothing */
              sbc_t e; struct sbc_frame fr = { .freq = SBC_FREQ_48K, .mode = SBC_MODE_JOINT_STEREO, .bam = SBC_BAM_LOUDNESS, .nblocks = 16, .nsubbands = 8, .bitpool = 35 }; uint32_t k; static uint8_t fl[4000 * 83];
              sbc_reset(&e); for (k = 0; k < total; k++) CHECK(sbc_encode(&e, ref.pcm + k * 256u, 2, ref.pcm + k * 256u + 1, 2, &fr, fl + k * 83u, 83) == 0);
              for (k = 0; k < total; k++) CHECK(!memcmp(fl + k * 83u, out[k], 83)); }
            snr = snr_db10(&ref, &dec, &lag);
            printf("  SBC frames vs the decoded Opus (libsbc decoder, CRC checked): SNR %d.%d dB at lag %d samples, %u frames of bitpool 35, byte-identical to a one-piece encode\n", snr / 10, snr % 10, lag, total);
            CHECK(lag >= 70 && lag <= 90);                                   /* the SBC analysis/synthesis delay, 80 samples */
            CHECK(snr >= 180);                                               /* at least 18 dB: a lossy 229 kbps codec on music, not a broken stream */
            free(ref.pcm); free(dec.pcm);
        }
        codec_close(&x);
    }
}

static void test_failures(const V2 *v) {
    MemFile mf; Codec x; OfIo io; static OpusFeed feed; uint8_t *bad; int k, n; uint32_t body = v->bytes - SBF_HEADER_SIZE;
    bad = (uint8_t *)malloc(body);
    /* a packet that is not CELT 20 ms (TOC changed), one empty packet and one the decoder refuses: concealed, the track goes on */
    memcpy(bad, v->file + SBF_HEADER_SIZE, body);
    { uint32_t pos = 0, i; uint32_t first_len = bad[0] | (uint32_t)bad[1] << 8;
      bad[2] = 0xF8;                                                         /* packet 0: wrong TOC */
      pos = 2u + first_len; { uint32_t l = bad[pos] | (uint32_t)bad[pos + 1] << 8; (void)l; }
      for (i = 0; i < 5; i++) { uint32_t l = bad[pos] | (uint32_t)bad[pos + 1] << 8; pos += 2u + l; }
      bad[pos + 3] = 0xEE; }                                                 /* packet 6: the fake decoder refuses it */
    memset(&mf, 0, sizeof mf); mf.d = bad; mf.n = body; mf.fail_after = -1; codec_open(&x, &mf); x.dec_fail_pkt = 1; io = codec_io(&x);
    { static uint8_t ring[RING][OF_SLOT]; volatile uint32_t wr = 0, rd = 0; OfRing r = mkring(&ring[0][0], &wr, &rd); int st = 0; uint32_t total = 0;
      CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, v->in.pre_skip, v->in.frame_len) == 0);
      while (!st) { of_refill(&feed, &io, &r, OF_FILL, 2, &st); total += wr - rd; rd = wr; }
      CHECK(st == OF_END && feed.err == OFE_NONE && feed.conceal_total == 2 && feed.conceal_run == 0);
      CHECK(total == (v->in.frames * OF_FRAME - v->in.pre_skip) / OF_BLOCK); }   /* concealment keeps the timeline: no frame lost */
    codec_close(&x);
    /* more than OF_ERR_RUN_MAX bad packets in a row: given up with the decode error, and it stays given up */
    memcpy(bad, v->file + SBF_HEADER_SIZE, body);
    { uint32_t pos = 0; for (k = 0; k < 12; k++) { uint32_t l = bad[pos] | (uint32_t)bad[pos + 1] << 8; if (k >= 2) bad[pos + 2] = 0x00; pos += 2u + l; } }
    memset(&mf, 0, sizeof mf); mf.d = bad; mf.n = body; mf.fail_after = -1; codec_open(&x, &mf); io = codec_io(&x);
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, v->in.pre_skip, v->in.frame_len) == 0);
    for (k = 0, n = 0; k < 12 && n >= 0; k++) n = of_packet(&feed, &io);
    CHECK(n == OF_FATAL && feed.err == OFE_DECODE && feed.conceal_run == OF_ERR_RUN_MAX + 1u && of_packet(&feed, &io) == OF_FATAL);
    codec_close(&x);
    /* many bad packets spread out (every other one): the total limit, with the run never long enough to trip the other */
    { uint32_t pos = 0, c = 0, i, one = 0; uint8_t *all;
      for (i = 0; i < 12; i++) { const uint8_t *q = v->file + SBF_HEADER_SIZE + one; one += 2u + (q[0] | (uint32_t)q[1] << 8); }     /* the first 12 records */
      all = (uint8_t *)malloc((size_t)one * 20u); for (i = 0; i < 20; i++) memcpy(all + (size_t)i * one, v->file + SBF_HEADER_SIZE, one);
      for (i = 0; i < 240; i++) { uint32_t l = all[pos] | (uint32_t)all[pos + 1] << 8; if (i % 2u == 1u) { all[pos + 2] = 0x00; c++; } pos += 2u + l; }
      memset(&mf, 0, sizeof mf); mf.d = all; mf.n = one * 20u; mf.fail_after = -1; codec_open(&x, &mf); io = codec_io(&x);
      CHECK(of_begin(&feed, &io, 240, v->in.pkt_max, 0, 83) == 0);
      for (i = 0, n = 0; i < 240 && n >= 0; i++) n = of_packet(&feed, &io);
      CHECK(c > OF_ERR_TOTAL_MAX && n == OF_FATAL && feed.err == OFE_DECODE && feed.conceal_total == OF_ERR_TOTAL_MAX + 1u && feed.conceal_run == 1u);
      codec_close(&x); free(all); }
    /* a length no packet can have: the stream cannot be resynchronised, the track is given up as a damaged file */
    memcpy(bad, v->file + SBF_HEADER_SIZE, body); bad[0] = 0xFF; bad[1] = 0x7F;
    memset(&mf, 0, sizeof mf); mf.d = bad; mf.n = body; mf.fail_after = -1; codec_open(&x, &mf); io = codec_io(&x);
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 83) == 0 && of_packet(&feed, &io) == OF_FATAL && feed.err == OFE_FILE);
    codec_close(&x);
    /* a file cut inside a packet: the track simply ends (the header promised more packets) */
    memset(&mf, 0, sizeof mf); mf.d = v->file + SBF_HEADER_SIZE; mf.n = 100000; mf.fail_after = -1; codec_open(&x, &mf); io = codec_io(&x);
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 83) == 0);
    for (k = 0, n = 0; n >= 0 && k < 1000; k++) n = of_packet(&feed, &io);
    CHECK(n == OF_END && feed.packets_done > 100u && feed.packets_done < 480u && feed.err == OFE_NONE);
    codec_close(&x);
    /* a read error is the end of the data as well (never a hang) */
    memset(&mf, 0, sizeof mf); mf.d = v->file + SBF_HEADER_SIZE; mf.n = v->bytes - SBF_HEADER_SIZE; mf.fail_after = 3; codec_open(&x, &mf); io = codec_io(&x);
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 83) == 0);
    for (k = 0, n = 0; n >= 0 && k < 1000; k++) n = of_packet(&feed, &io);
    CHECK(n == OF_END);
    codec_close(&x);
    /* a decoder that fails even to conceal, an encoder that fails, one that returns another frame length, a state that cannot be reset */
    memset(&mf, 0, sizeof mf); mf.d = v->file + SBF_HEADER_SIZE; mf.n = v->bytes - SBF_HEADER_SIZE; mf.fail_after = -1; codec_open(&x, &mf); x.dec_fail_all = 1; io = codec_io(&x);
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 83) == 0 && of_packet(&feed, &io) == OF_FATAL && feed.err == OFE_DECODE);
    x.dec_fail_all = 0; x.enc_fail = 1; mf.pos = 0;
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 83) == 0 && of_packet(&feed, &io) == OF_FATAL && feed.err == OFE_ENCODE);
    x.enc_fail = 0; x.enc_wrong_len = 1; mf.pos = 0;
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 83) == 0 && of_packet(&feed, &io) == OF_FATAL && feed.err == OFE_ENCODE);
    x.enc_wrong_len = 0; x.init_fail = 1; CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 83) == OF_FATAL && feed.err == OFE_INIT);
    x.init_fail = 0; CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, 0) == OF_FATAL);                      /* frame length 0 */
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, 0, OF_SLOT + 1u) == OF_FATAL);                            /* does not fit a ring slot */
    codec_close(&x);
    free(bad);
}

/* ---------- the plugin file and its loader ---------- */
static void put32(uint8_t *p, uint32_t v) { lb_wr32(p, v); }
/* an F3LB file with an anchor (magic, abi) at app_off in a 64-byte image and no relocations: enough for every check of or_map except calling the plugin */
static uint32_t make_lib(uint8_t *f, const char *id, uint32_t abi, uint32_t anchor_magic, uint32_t anchor_abi, uint32_t app_off, const uint8_t *rel, uint32_t rel_len) {
    uint32_t isize = 64, psize = isize + rel_len, i;
    memset(f, 0, 64u + psize);
    f[0] = 'F'; f[1] = '3'; f[2] = 'L'; f[3] = 'B'; f[4] = 1; f[6] = (uint8_t)abi; f[7] = (uint8_t)(abi >> 8);
    for (i = 0; id[i]; i++) f[8 + i] = (uint8_t)id[i];
    put32(f + 24, psize); put32(f + 32, isize); put32(f + 36, app_off); put32(f + 40, rel_len);
    put32(f + 64 + app_off, anchor_magic); put32(f + 64 + app_off + 4, anchor_abi);
    if (rel_len) memcpy(f + 64 + isize, rel, rel_len);
    put32(f + 28, lb_crc32(f + 64, psize)); put32(f + 60, lb_crc32(f, 60));
    return 64u + psize;
}
static void refix(uint8_t *f, uint32_t len) { put32(f + 28, lb_crc32(f + 64, len - 64u)); put32(f + 60, lb_crc32(f, 60)); }
/* fake file system and heap */
typedef struct { const uint8_t *d; uint32_t n, pos; int open; } FsFile;
static struct { FsFile f; int have; uint32_t chunk; } g_fs;
static struct { int live, fail_at, calls, misalign; } g_heap;
static int32_t fs_open(const char *path) { if (strcmp(path, OR_PLUGIN_PATH) || !g_fs.have) return -1; g_fs.f.pos = 0; g_fs.f.open = 1; return 3; }
static int32_t fs_read(int32_t fd, void *p, uint32_t n) { uint32_t k = g_fs.f.n - g_fs.f.pos; (void)fd; if (k > n) k = n; if (g_fs.chunk && k > g_fs.chunk) k = g_fs.chunk; memcpy(p, g_fs.f.d + g_fs.f.pos, k); g_fs.f.pos += k; return (int32_t)k; }
static void fs_close(int32_t fd) { (void)fd; g_fs.f.open = 0; }
static void *hp_alloc(uint32_t n) {
    uint8_t *p; g_heap.calls++;
    if (g_heap.fail_at && g_heap.calls == g_heap.fail_at) return 0;
    p = (uint8_t *)malloc(n + 16u); CHECK(p); g_heap.live++;
    return g_heap.misalign ? p + 12u : p + 0u;                     /* malloc is 16-aligned: +12 is 4-aligned only */
}
static void hp_release(void *q) { uint8_t *p = (uint8_t *)q; if (g_heap.misalign) p -= 12u; free(p); g_heap.live--; }
static OrIo fake_io(void) { OrIo io; memset(&io, 0, sizeof io); io.open = fs_open; io.read = fs_read; io.close = fs_close; io.alloc = hp_alloc; io.release = hp_release; return io; }
static int try_map(uint8_t *f, uint32_t n, uint32_t chunk) {
    OrIo io = fake_io(); void *blk = 0; const OpusCodecApi *api = 0; uint32_t bytes = 0; int r;
    memset(&g_heap, 0, sizeof g_heap); g_fs.f.d = f; g_fs.f.n = n; g_fs.have = 1; g_fs.chunk = chunk;
    r = or_map(&io, OR_PLUGIN_PATH, &blk, &api, &bytes);
    if (r == OR_OK) { CHECK(g_heap.live == 1 && blk && api->magic == OC_MAGIC && bytes == n); io.release(blk); }
    CHECK(g_heap.live == 0);                                       /* nothing stays allocated after a failure (or after the release above) */
    return r;
}
static void test_loader(void) {
    uint8_t f[4096], tmp[4096]; uint32_t n; OrIo io = fake_io(); void *blk = 0; const OpusCodecApi *api = 0; uint32_t bytes = 0;
    n = make_lib(f, OC_ID, OC_ABI, OC_MAGIC, OC_ABI, 16, 0, 0);
    CHECK(try_map(f, n, 0) == OR_OK && try_map(f, n, 7) == OR_OK);                      /* even when read() returns a few bytes at a time */
    CHECK(OC_ABI == 2u && OC_ABI == 2);
    { uint8_t rel[2] = { 0x00, 0x00 }; uint32_t m = make_lib(tmp, OC_ID, OC_ABI, OC_MAGIC, OC_ABI, 16, rel, 2); CHECK(try_map(tmp, m, 0) == OR_OK); }   /* a relocation of the first word: applied in place */
    /* no file */
    memset(&g_heap, 0, sizeof g_heap); g_fs.have = 0; CHECK(or_map(&io, OR_PLUGIN_PATH, &blk, &api, &bytes) == OR_NO_FILE && opusrt_load(&io, (OpusRt **)&blk) == OR_NO_FILE && g_heap.live == 0);
    /* shorter than a header, a size field out of range, a payload that ends early, a file longer than its header says */
    CHECK(try_map(f, 40, 0) == OR_SIZE);
    /* a damaged size field is refused from the header alone: no allocation (g_heap.calls counts every allocator call) */
    memcpy(tmp, f, n); put32(tmp + 24, OR_PLUGIN_MAX + 1u); CHECK(try_map(tmp, n, 0) == OR_DAMAGED && g_heap.calls == 0);                       /* the header CRC no longer matches */
    memcpy(tmp, f, n); put32(tmp + 24, OR_PLUGIN_MAX + 1u); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_SIZE && g_heap.calls == 0);          /* CRC fixed: over the cap */
    memcpy(tmp, f, n); put32(tmp + 24, OR_PLUGIN_MAX - LB_HDR + 1u); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_SIZE && g_heap.calls == 0); /* one byte over the file cap (header included) */
    memcpy(tmp, f, n); put32(tmp + 24, 0xFFFFFFF0u); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_SIZE && g_heap.calls == 0);
    memcpy(tmp, f, n); put32(tmp + 24, 8); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_SIZE && g_heap.calls == 0);
    memcpy(tmp, f, n); put32(tmp + 32, 1u << 20); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED && g_heap.calls == 0);              /* image larger than the payload */
    memcpy(tmp, f, n); put32(tmp + 40, 7); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED && g_heap.calls == 0);                      /* relocation length that does not add up */
    memcpy(tmp, f, n); tmp[0] = 'X'; refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED && g_heap.calls == 0);
    memcpy(tmp, f, n); tmp[50] = 1; refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED && g_heap.calls == 0);
    { uint32_t big = OR_PLUGIN_MAX - LB_HDR; static uint8_t *bf; if (!bf) bf = (uint8_t *)malloc(OR_PLUGIN_MAX + 64u);                            /* exactly at the cap: allowed through the header */
      memset(bf, 0, OR_PLUGIN_MAX); memcpy(bf, f, 64); put32(bf + 24, big); put32(bf + 32, big); put32(bf + 40, 0); refix(bf, OR_PLUGIN_MAX);
      CHECK(or_hdr(bf) == OR_OK); }
    memcpy(tmp, f, n); CHECK(try_map(tmp, n - 1u, 0) == OR_READ);
    memcpy(tmp, f, n); tmp[n] = 0; CHECK(try_map(tmp, n + 1u, 0) == OR_READ);
    /* damaged: magic, header CRC, payload CRC, reserved bytes, sizes, anchor outside the image, relocation outside the image */
    memcpy(tmp, f, n); tmp[0] = 'X'; refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED);
    memcpy(tmp, f, n); tmp[12] ^= 1;     memcpy(tmp, f, n); tmp[12] ^= 1; CHECK(try_map(tmp, n, 0) == OR_DAMAGED);              /* the id changed without a new header CRC */
    memcpy(tmp, f, n); tmp[64 + 40] ^= 0x55; CHECK(try_map(tmp, n, 0) == OR_DAMAGED);            /* payload bit flip */
    memcpy(tmp, f, n); tmp[50] = 1; refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED);      /* reserved */
    memcpy(tmp, f, n); put32(tmp + 36, 60); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED);   /* the anchor would not fit */
    memcpy(tmp, f, n); put32(tmp + 36, 3); refix(tmp, n); CHECK(try_map(tmp, n, 0) == OR_DAMAGED);    /* not word aligned */
    { uint8_t rel[1] = { 0x7F }; uint32_t m = make_lib(tmp, OC_ID, OC_ABI, OC_MAGIC, OC_ABI, 16, rel, 1); CHECK(try_map(tmp, m, 0) == OR_DAMAGED); }
    /* the wrong ABI (the benchmark plugin is ABI 1), a wrong id, an anchor that is not ours: a clear "wrong version" */
    n = make_lib(tmp, OC_ID, 1, OC_MAGIC, 1, 16, 0, 0); CHECK(try_map(tmp, n, 0) == OR_VERSION && g_heap.calls == 0);            /* the benchmark plugin (ABI 1): refused before any allocation */
    n = make_lib(tmp, "opusbench", OC_ABI, OC_MAGIC, OC_ABI, 16, 0, 0); CHECK(try_map(tmp, n, 0) == OR_VERSION && g_heap.calls == 0);
    n = make_lib(tmp, OC_ID, OC_ABI, 0x12345678u, OC_ABI, 16, 0, 0); CHECK(try_map(tmp, n, 0) == OR_VERSION);
    n = make_lib(tmp, OC_ID, OC_ABI, OC_MAGIC, 7, 16, 0, 0); CHECK(try_map(tmp, n, 0) == OR_VERSION);
    /* heap: NULL for the file block, a block that is not 8-aligned */
    n = make_lib(f, OC_ID, OC_ABI, OC_MAGIC, OC_ABI, 16, 0, 0);
    memset(&g_heap, 0, sizeof g_heap); g_heap.fail_at = 1; g_fs.f.d = f; g_fs.f.n = n; g_fs.have = 1; g_fs.chunk = 0;
    CHECK(or_map(&io, OR_PLUGIN_PATH, &blk, &api, &bytes) == OR_NO_MEM && g_heap.live == 0);
    memset(&g_heap, 0, sizeof g_heap); g_heap.misalign = 1;
    CHECK(or_map(&io, OR_PLUGIN_PATH, &blk, &api, &bytes) == OR_NO_MEM && g_heap.live == 0);
    /* the state block: the real plugin's sizes, a NULL or misaligned second block frees the first, a decoder that cannot be reset frees both, sizes out of range are refused */
    {
        const OpusCodecApi *real = oc_host_api(); OpusRt *rt = 0; void *plug; int r;
        memset(&g_heap, 0, sizeof g_heap); plug = hp_alloc(100);
        r = or_state(&io, plug, real, 100, &rt); CHECK(r == OR_OK && rt && g_heap.live == 2 && rt->dec && rt->sbc && rt->feed && ((uintptr_t)rt->dec & 7u) == 0 && ((uintptr_t)rt->feed & 3u) == 0);
        CHECK((uint8_t *)rt->sbc >= (uint8_t *)rt->dec + real->decoder_bytes() && (uint8_t *)rt->feed >= (uint8_t *)rt->sbc + real->sbc_bytes());
        CHECK(rt->state_bytes >= real->decoder_bytes() + real->sbc_bytes() + sizeof(OpusFeed));
        printf("  plugin state on the host: decoder %u B, SBC encoder %u B, feed %u B, state block %u B\n", real->decoder_bytes(), real->sbc_bytes(), (unsigned)sizeof(OpusFeed), rt->state_bytes);
        opusrt_free(&io, rt); CHECK(g_heap.live == 0);
        memset(&g_heap, 0, sizeof g_heap); plug = hp_alloc(100); g_heap.fail_at = 2; CHECK(or_state(&io, plug, real, 100, &rt) == OR_NO_MEM && g_heap.live == 0);
        memset(&g_heap, 0, sizeof g_heap); g_heap.misalign = 1; plug = hp_alloc(100); CHECK(or_state(&io, plug, real, 100, &rt) == OR_NO_MEM);
        CHECK(g_heap.live == 0);
    }
}
/* ---------- the two-sided heap guard, engine side (heapguard.h, opusrt.h or_guarded) ---------- */
static int g_stub_calls, g_stub_result;
static int stub_load(const OrIo *io, OpusRt **out) {                /* the real or_state with the real plugin's sizes, in place of the file read */
    void *plug; g_stub_calls++;
    if (g_stub_result) return g_stub_result;
    plug = io->alloc(100); CHECK(plug);
    return or_state(io, plug, oc_host_api(), 100, out);
}
static void test_heap_guard(void) {
    OrIo io = fake_io(); OpusRt *rt = 0; MsvShared sh; int r;
    memset(&sh, 0, sizeof sh); io.map_live = &sh.pad[HG_MAP_LIVE]; io.opus_live = &sh.pad[HG_OPUS_LIVE];
    CHECK(HG_MAP_LIVE != HG_OPUS_LIVE && HG_OPUS_LIVE < sizeof sh.pad);
    /* the Map is open: refused, the loader is never called, nothing is allocated, the Opus mark stays clear */
    memset(&g_heap, 0, sizeof g_heap); g_stub_calls = 0; g_stub_result = 0; sh.pad[HG_MAP_LIVE] = 1;
    r = or_guarded(&io, &rt, stub_load); CHECK(r == OR_MAP_OPEN && g_stub_calls == 0 && g_heap.calls == 0 && g_heap.live == 0 && sh.pad[HG_OPUS_LIVE] == 0 && rt == 0);
    /* the Map is not open: the mark is set while the blocks live and clears with them */
    sh.pad[HG_MAP_LIVE] = 0;
    r = or_guarded(&io, &rt, stub_load); CHECK(r == OR_OK && rt && g_stub_calls == 1 && g_heap.live == 2 && sh.pad[HG_OPUS_LIVE] == 1);
    sh.pad[HG_MAP_LIVE] = 1;                                         /* a Map that opens now sees the mark; the engine's blocks are not touched */
    CHECK(hg_map_budget(&sh) == HG_MAP_BUDGET_OPUS && g_heap.live == 2);
    opusrt_free(&io, rt); CHECK(g_heap.live == 0 && sh.pad[HG_OPUS_LIVE] == 0 && hg_map_budget(&sh) == HG_MAP_BUDGET_MUSIC);
    sh.pad[HG_MAP_LIVE] = 0;
    /* every failure clears the mark again (a plugin refused, an allocation that fails) */
    g_stub_result = OR_DAMAGED; r = or_guarded(&io, &rt, stub_load); CHECK(r == OR_DAMAGED && sh.pad[HG_OPUS_LIVE] == 0 && g_heap.live == 0);
    g_stub_result = 0; memset(&g_heap, 0, sizeof g_heap); g_heap.fail_at = 2; r = or_guarded(&io, &rt, stub_load); CHECK(r == OR_NO_MEM && sh.pad[HG_OPUS_LIVE] == 0 && g_heap.live == 0);
    /* no guard pointers (the benchmark app, the other tests): loads as before */
    { OrIo bare = fake_io(); memset(&g_heap, 0, sizeof g_heap); r = or_guarded(&bare, &rt, stub_load); CHECK(r == OR_OK && g_heap.live == 2); opusrt_free(&bare, rt); CHECK(g_heap.live == 0); }
    /* the real entry point: opus_live is not left set after a load that fails at the file (no plugin on the band) */
    g_fs.have = 0; memset(&g_heap, 0, sizeof g_heap); CHECK(opusrt_load(&io, &rt) == OR_NO_FILE && sh.pad[HG_OPUS_LIVE] == 0 && g_heap.calls == 0);
    sh.pad[HG_MAP_LIVE] = 1; CHECK(opusrt_load(&io, &rt) == OR_MAP_OPEN && sh.pad[HG_OPUS_LIVE] == 0); sh.pad[HG_MAP_LIVE] = 0;
    /* the blocks together stay within HG_OPUS_BLOCKS, which the Map's budget assumes: the build's plugin file (58,370 B, music-opus.md "Memory") plus the host state block, and a plugin that would not */
    {
        const OpusCodecApi *real = oc_host_api(); void *plug; int rr;
        memset(&g_heap, 0, sizeof g_heap); plug = hp_alloc(100);
        rr = or_state(&io, plug, real, 58370u, &rt); CHECK(rr == OR_OK && or_up8(58370u) + rt->state_bytes <= HG_OPUS_BLOCKS);
        printf("  Opus blocks on the host: plugin 58,370 B + state %u B = %u B of %u B (HG_OPUS_BLOCKS)\n", rt->state_bytes, or_up8(58370u) + rt->state_bytes, (unsigned)HG_OPUS_BLOCKS);
        opusrt_free(&io, rt); CHECK(g_heap.live == 0);
        plug = hp_alloc(100); CHECK(or_state(&io, plug, real, HG_OPUS_BLOCKS, &rt) == OR_VERSION && g_heap.live == 0);   /* too big together: refused before the state block is allocated (the plugin block is released) */
    }
    /* the Map's side of the numbers */
    CHECK(HG_MAP_BUDGET_OPUS == HG_SAFE_TOTAL - HG_MUSIC_RESIDENT - HG_OPUS_BLOCKS - HG_MAP_RESIDENT - HG_BATTERY_RESIDENT && HG_SAFE_TOTAL + 96u * 1024u == 1120u * 1024u);
}
static void test_engine_policy(void) {
    uint32_t w = 0, run = 0, i;
    CHECK(ep_stack_for(1) == THREAD_STACK_OPUS && ep_stack_for(0) == THREAD_STACK_SBC && THREAD_STACK_SBC == 6u * 1024u && THREAD_STACK_OPUS == 24u * 1024u);
    CHECK(ep_may_decode(THREAD_STACK_OPUS) && !ep_may_decode(THREAD_STACK_SBC) && !ep_may_decode(0));      /* foreground engine: 0 */
    /* S3: the reconnect waits EP_RECONN_DELAY_MS after the old session is down AND its deferred closes have run, and any interruption restarts the wait */
    CHECK(!ep_reconn_ready(&w, 1, 1, 10) && w == 10);
    for (i = 0; i < 38; i++) CHECK(!ep_reconn_ready(&w, 1, 1, 10));                                      /* 390 ms */
    CHECK(ep_reconn_ready(&w, 1, 1, 10));                                                                /* 400 ms */
    w = 0; CHECK(!ep_reconn_ready(&w, 1, 0, 10000) && w == 0);                                           /* a deferred close still queued: never */
    CHECK(!ep_reconn_ready(&w, 0, 1, 10000) && w == 0);                                                  /* old session not down yet */
    for (i = 0; i < 30; i++) ep_reconn_ready(&w, 1, 1, 10);
    CHECK(!ep_reconn_ready(&w, 1, 0, 10) && w == 0);                                                     /* interrupted at 300 ms: restarts */
    CHECK(!ep_reconn_ready(&w, 1, 1, 399) && ep_reconn_ready(&w, 1, 1, 1));
    CHECK(ep_reconn_ready(&w, 1, 1, 5000));                                                              /* a long step: still just ready */
    /* S2: the AVDTP state of the old session is not read as a failure until the BT thread has started the new one */
    /* the pump pacer (dedicated thread, priority 45): periods per state, when it posts, and pump_kick's delegation */
    CHECK(THREAD_PRIO_PACER > 41 && THREAD_PRIO_PACER < 46 && THREAD_STACK_PACER == 4096u);              /* above the stock GUI thread, below the BT thread */
    CHECK(ep_pacer_period_ms(1, 0, 0, 0, 0) == 10u && ep_pacer_period_ms(1, 1, 0, 0, 0) == 10u);              /* connecting / streaming */
    CHECK(ep_pacer_period_ms(0, 0, 1, 0, 0) == 10u && ep_pacer_period_ms(0, 1, 1, 0, 0) == 10u);              /* a close in progress, even while paused */
    CHECK(ep_pacer_period_ms(0, 0, 0, 1, 0) == EP_PACE_RUN_MS);   /* deferred closes to reap */
    CHECK(ep_pacer_adapt(13u, 0u, 10u) == 26u && ep_pacer_adapt(13u, 4u, 10u) == 26u);   /* sleep returned early or at once: double (never spin) */
    CHECK(ep_pacer_adapt(1000u, 10u, 10u) == 1000u && ep_pacer_adapt(1000u, 19u, 10u) == 1000u);   /* about right: keep */
    CHECK(ep_pacer_adapt(1000u, 25u, 10u) == 500u && ep_pacer_adapt(1u, 99u, 10u) == 1u);   /* far too long: halve, floor 1 */
    CHECK(ep_pacer_adapt(EP_PACER_UNITS_MAX, 0u, 10u) == EP_PACER_UNITS_MAX);   /* capped */
    CHECK(ep_pacer_period_ms(0, 1, 0, 0, 0) == 100u && EP_PACE_PAUSED_MS == 100u);                         /* paused */
    CHECK(ep_pacer_period_ms(0, 0, 0, 0, 0) == 100u && EP_PACE_IDLE_MS == 100u);                         /* idle / error */
    CHECK(ep_pacer_period_ms(0, 0, 0, 0, 1) == EP_PACE_DARK_MS && EP_PACE_DARK_MS == 1000u);             /* idle with the screen off */
    CHECK(ep_pacer_period_ms(0, 1, 0, 0, 1) == EP_PACE_PAUSED_MS && ep_pacer_period_ms(1, 0, 0, 0, 1) == EP_PACE_RUN_MS && ep_pacer_period_ms(0, 0, 1, 0, 1) == EP_PACE_RUN_MS);   /* dark changes only idle */
    CHECK(ep_engine_period_ms(1, 0, 1) == EP_PACE_RUN_MS && ep_engine_period_ms(1, 1, 0) == EP_PACE_RUN_MS);   /* busy wins */
    CHECK(ep_engine_period_ms(0, 1, 1) == EP_PACE_PAUSED_MS && ep_engine_period_ms(0, 1, 0) == EP_PACE_PAUSED_MS);   /* paused keeps 100 ms, screen or not */
    CHECK(ep_engine_period_ms(0, 0, 0) == EP_PACE_IDLE_MS && ep_engine_period_ms(0, 0, 1) == EP_PACE_DARK_MS);       /* idle: 100 ms lit, 1 s dark */
    /* parking: leases (wrap-safe), the park predicate, and the PARK log line */
    CHECK(!ep_lease_on(100u, 100u) && ep_lease_on(100u, 101u) && ep_lease_on(0xfffffff0u, 0x10u) && !ep_lease_on(0x10u, 0xfffffff0u));
    CHECK(ep_lease_renew(1000u, 0u, EP_LEASE_UI_MS) == 1000u + EP_LEASE_UI_MS);                           /* expired: a fresh lease */
    CHECK(ep_lease_renew(1000u, 1000u + EP_LEASE_XFER_MS, EP_LEASE_UI_MS) == 1000u + EP_LEASE_XFER_MS);    /* never shortens a longer one */
    CHECK(ep_lease_renew(1000u, 2000u, EP_LEASE_UI_MS) == 1000u + EP_LEASE_UI_MS);                        /* extends a shorter one */
    CHECK(ep_lease_renew(0xffffff00u, 0u, 0x200u) == 0x100u);                                              /* across the tick wrap */
    CHECK(ep_engine_park(1, 0, 0, EP_PARK_QUIET_MS) && !ep_engine_park(1, 0, 0, EP_PARK_QUIET_MS - 1u));
    CHECK(!ep_engine_park(0, 0, 0, 999999u) && !ep_engine_park(1, 1, 0, 999999u) && !ep_engine_park(1, 0, 1, 999999u));   /* busy, a screen open, a lease */
    CHECK(EP_PARK_BEAT_MS >= 10000u && EP_LEASE_UI_MS > 120000u && EP_LEASE_XFER_MS > EP_LEASE_UI_MS);   /* the UI lease outlives the firmware's 2-minute close */
    { static MlEnRing en; static MlBtRing bt; MlSummary m; char b[MLG_FILE_MAX + 16]; size_t n;
      memset(&bt, 0, sizeof bt); memset(&en, 0, sizeof en); memset(&m, 0, sizeof m);
      MLG_ADD(&en, MLG_EN_N, 9000u, LK_PARK, 0, 0, 125, 2, 0); MLG_ADD(&en, MLG_EN_N, 9500u, LK_PARK, 1, 0, 3, 0, 0);
      n = mlg_render(b, sizeof b, &m, &bt, &en, 1000u); b[n] = 0;
      CHECK(strstr(b, "PARK 125s beats 2 woke") != 0 && strstr(b, "PARK 3s beats 0 semfail") != 0); }
    { static MlBtRing bt; static MlEnRing en; MlSummary m; char b[MLG_FILE_MAX + 16]; size_t n; unsigned i;               /* diagnostic log: wraps, bounded, text */
      memset(&bt, 0, sizeof bt); memset(&en, 0, sizeof en); memset(&m, 0, sizeof m);
      for (i = 0; i < 100u; i++) MLG_ADD(&bt, MLG_BT_N, 5000u + i, LK_GAP, 0, 83, 420, 4, 300);
      MLG_ADD(&en, MLG_EN_N, 9000u, LK_STATE, 3, 90, 3, 7, 1);
      n = mlg_render(b, sizeof b, &m, &bt, &en, 1000u); b[n] = 0;
      CHECK(n > 100u && n <= MLG_FILE_MAX && strstr(b, "GAP 420ms pend 4 fill 300") && strstr(b, "ST pl 3 av 3 e 7 rc 1") && strstr(b, "8s p90"));
      n = mlg_render(b, 64u, &m, &bt, &en, 1000u); CHECK(n <= 64u); }
    CHECK(ep_pump_wanted(1, 0, 0) && ep_pump_wanted(0, 1, 0) && ep_pump_wanted(0, 0, 1) && !ep_pump_wanted(0, 0, 0));
    CHECK(ep_pump_post(1, 0) && !ep_pump_post(1, 1));                                                   /* never a second post while one is queued (bt_call asserts on a full queue) */
    CHECK(!ep_pump_post(ep_pump_wanted(0, 0, 0), 0));                                                   /* idle and nothing to reap: no post */
    CHECK(ep_pump_post(ep_pump_wanted(0, 0, 1), 0));                                                    /* idle but a deferred close waits: post */
    CHECK(ep_kick_posts(0, 1, 0) && !ep_kick_posts(0, 1, 1) && !ep_kick_posts(0, 0, 0));                /* no pacer: the engine posts as before */
    CHECK(!ep_kick_posts(1, 1, 0) && !ep_kick_posts(1, 0, 0) && !ep_kick_posts(1, 1, 1));               /* pacer running: pump_kick never posts */
    CHECK(ep_session_pending(5, 6) && !ep_session_pending(6, 6) && !ep_session_pending(7, 6) && !ep_session_pending(0, 0));
    CHECK(!ep_session_pending(0u, 0xFFFFFFFFu) && ep_session_pending(0xFFFFFFFFu, 0u));                   /* counters wrap: only the signed difference matters */
    /* S4: EP_EMPTY_RUN_MAX track ends in a row that sent nothing stop the player; a track that played resets the count */
    for (i = 0; i + 1 < EP_EMPTY_RUN_MAX; i++) CHECK(!ep_track_end(&run, 0));
    CHECK(ep_track_end(&run, 0));
    run = 0; for (i = 0; i + 1 < EP_EMPTY_RUN_MAX; i++) CHECK(!ep_track_end(&run, 0));
    CHECK(!ep_track_end(&run, 1) && run == 0);
    for (i = 0; i + 1 < EP_EMPTY_RUN_MAX; i++) CHECK(!ep_track_end(&run, 0));
    CHECK(ep_track_end(&run, 0));
    run = 0xFFFFu; CHECK(ep_track_end(&run, 0) && run == 0xFFFFu);                                       /* saturates */
}
static uint32_t fake_small(void) { return 8; }
static uint32_t fake_big(void) { return 1u << 20; }
static uint32_t fake_ok(void) { return 4096; }
static int fake_init_bad(void *d, void *s) { (void)d; (void)s; return -1; }
static int fake_init_ok(void *d, void *s) { (void)d; (void)s; return 0; }
static void test_state_failures(void) {
    OrIo io = fake_io(); OpusCodecApi api; OpusRt *rt = 0; void *plug;
    api = *oc_host_api();
    api.decoder_bytes = fake_small; memset(&g_heap, 0, sizeof g_heap); plug = hp_alloc(100); CHECK(or_state(&io, plug, &api, 100, &rt) == OR_VERSION && g_heap.live == 0);
    api.decoder_bytes = fake_big; plug = hp_alloc(100); CHECK(or_state(&io, plug, &api, 100, &rt) == OR_VERSION && g_heap.live == 0);
    api.decoder_bytes = fake_ok; api.sbc_bytes = fake_big; plug = hp_alloc(100); CHECK(or_state(&io, plug, &api, 100, &rt) == OR_VERSION && g_heap.live == 0);
    api.sbc_bytes = fake_ok; api.init = fake_init_bad; plug = hp_alloc(100); CHECK(or_state(&io, plug, &api, 100, &rt) == OR_STATE && g_heap.live == 0);
    api.init = fake_init_ok; plug = hp_alloc(100); CHECK(or_state(&io, plug, &api, 100, &rt) == OR_OK && g_heap.live == 2); opusrt_free(&io, rt); CHECK(g_heap.live == 0);
}

/* ---------- stalls: the engine thread (virtual time) against a pacer that drains the ring at the audio rate ---------- */
typedef struct { uint32_t seed; } Rng;
static uint32_t rnd(Rng *r) { r->seed = r->seed * 1664525u + 1013904223u; return r->seed >> 8; }
typedef struct { uint32_t min_fill, start_ms, underruns, packets, max_fill; int eof; } Sim;
typedef struct { Sim r; uint32_t t0, consumed, pub_wr, prebuffer; int started, steady; volatile uint32_t eng_wr, rd; } Pc;
/* The pacer: from the moment the ring first holds `prebuffer` frames it takes 48000 / 128 frames per second out of the ring (the headphone's own buffer is not counted); an empty ring when a
   frame is due is an underrun. Only frames published (pub_wr) can be taken: the frames of a packet appear when its decode has finished. */
static void pc_to(Pc *p, uint32_t t, int eof) {
    uint32_t due, fill;
    if (!p->started) { if (p->pub_wr - p->rd >= p->prebuffer) { p->started = 1; p->t0 = t; p->consumed = 0; p->r.start_ms = t / 1000u; } return; }
    due = (t - p->t0) * 3u / 8000u;
    if (due > p->consumed) { uint32_t need = due - p->consumed, avail = p->pub_wr - p->rd; if (need > avail) { if (!eof) p->r.underruns++; p->rd = p->pub_wr; } else p->rd += need; p->consumed = due; }
    fill = p->pub_wr - p->rd; if (fill >= OF_FILL - OF_MAX_OUT) p->steady = 1;      /* the ramp up to the target is not a stall result */
    if (!eof && p->steady && fill < p->r.min_fill) p->r.min_fill = fill;
}
/* Engine thread: every 10 ms of virtual time it runs of_refill, at most 2 packets, each costing 4.3 ms decode + 2.0 ms SBC encode plus up to 1.5 ms (the band benchmark's averages), and a 25 ms
   packet now and then (its worst frame); `stall(t)` returns the end of a preemption window the thread is inside at time t (0 = none), during which the thread does not run at all. */
typedef uint32_t (*StallFn)(uint32_t t_us);
static Sim run_sim(const V2 *v, StallFn stall, uint32_t prebuffer, uint32_t seconds_limit) {
    MemFile mf; Codec x; OfIo io; static OpusFeed feed; static uint8_t ring[RING][OF_SLOT]; Pc pc; OfRing r;
    Rng rng; uint32_t t = 0, limit = seconds_limit * 1000000u; int st = 0;
    memset(&pc, 0, sizeof pc); pc.r.min_fill = 1u << 30; pc.prebuffer = prebuffer; rng.seed = 12345u;
    r = mkring(&ring[0][0], &pc.eng_wr, &pc.rd);
    memset(&mf, 0, sizeof mf); mf.d = v->file + SBF_HEADER_SIZE; mf.n = v->bytes - SBF_HEADER_SIZE; mf.fail_after = -1; codec_open(&x, &mf); io = codec_io(&x);
    CHECK(of_begin(&feed, &io, v->in.frames, v->in.pkt_max, v->in.pre_skip, v->in.frame_len) == 0);
    while (t < limit && !st) {
        uint32_t i, end = stall ? stall(t) : 0;
        if (end > t) { pc_to(&pc, end, 0); t = end; }                           /* preempted: nothing of the engine runs, the pacer does */
        for (i = 0; i < OF_PKTS_PER_STEP && !st; i++) {
            unsigned d = of_refill(&feed, &io, &r, OF_FILL, 1, &st);
            uint32_t cost;
            if (!d) break;
            pc.r.packets++;
            cost = 4300u + 2000u + (rnd(&rng) % 1500u);
            if (pc.r.packets % 97u == 0) cost = 25000u;
            pc_to(&pc, t + cost, 0); t += cost;                                    /* the packet is being decoded: the pacer drains the old frames */
            end = stall ? stall(t) : 0; if (end > t) { pc_to(&pc, end, 0); t = end; }   /* a burst that struck during the decode delays its end */
            pc.pub_wr = pc.eng_wr;
            CHECK(pc.eng_wr - pc.rd <= RING);
            if (pc.eng_wr - pc.rd > pc.r.max_fill) pc.r.max_fill = pc.eng_wr - pc.rd;
            pc_to(&pc, t, 0);
        }
        if (st == OF_END) break;
        CHECK(st == 0);
        pc_to(&pc, t + 10000u, 0); t += 10000u;                                      /* osDelay(10 ms) */
    }
    pc.r.eof = st == OF_END;
    codec_close(&x);
    return pc.r;
}
static uint32_t stall_none(uint32_t t) { (void)t; return 0; }
/* the Map redraw or a recording burst at priority 41+: 35 ms every 400 ms, from 1.5 s on */
static uint32_t stall_35(uint32_t t) { uint32_t ms = t / 1000u; if (ms >= 1500u && ms % 400u < 35u) return (t / 1000u / 400u * 400u + 35u) * 1000u; return 0; }
/* a hard case: three 35 ms bursts 50 ms apart (a Map redraw, the GPS feed and a workout save), every 1.3 s */
static uint32_t stall_triple(uint32_t t) { uint32_t ms = t / 1000u, p = ms % 1300u, base = ms / 1300u * 1300u; if (ms < 1500u) return 0; if (p < 35u) return (base + 35u) * 1000u; if (p >= 85u && p < 120u) return (base + 120u) * 1000u; if (p >= 170u && p < 205u) return (base + 205u) * 1000u; return 0; }
static uint32_t g_long_at, g_long_len;
static uint32_t stall_long(uint32_t t) { uint32_t ms = t / 1000u; return ms >= g_long_at && ms < g_long_at + g_long_len ? (g_long_at + g_long_len) * 1000u : 0; }
static void test_stalls(const V2 *v) {
    Sim s; uint32_t frames_total = (v->in.frames * OF_FRAME - v->in.pre_skip) / OF_BLOCK;
    s = run_sim(v, stall_none, 150, 30);
    printf("  no stalls:          ring >= 150 frames (400 ms) after %u ms, min fill %u frames (%u ms), max %u, %u packets, underruns %u\n", s.start_ms, s.min_fill, s.min_fill * 8u / 3u, s.max_fill, s.packets, s.underruns);
    CHECK(s.eof && s.underruns == 0 && s.start_ms <= 600u && s.packets == v->in.frames);
    CHECK(s.max_fill >= OF_FILL && s.max_fill <= OF_FILL + OF_MAX_OUT);       /* decodes ahead to the target and not beyond */
    s = run_sim(v, stall_35, 150, 30);
    printf("  35 ms every 400 ms:  min fill %u frames (%u ms), underruns %u\n", s.min_fill, s.min_fill * 8u / 3u, s.underruns);
    CHECK(s.eof && s.underruns == 0 && s.min_fill >= 400u - 40u);              /* the stall costs 35 ms = 13 frames: the ring refills before the next one */
    s = run_sim(v, stall_triple, 150, 30);
    printf("  3 x 35 ms bursts:    min fill %u frames (%u ms), underruns %u\n", s.min_fill, s.min_fill * 8u / 3u, s.underruns);
    CHECK(s.eof && s.underruns == 0 && s.min_fill >= 400u - 80u);
    g_long_at = 4000; g_long_len = 900;                                        /* the engine thread starved for 900 ms (far beyond the Map's 150-250 ms redraw): the ring still holds it */
    s = run_sim(v, stall_long, 150, 30);
    printf("  900 ms starvation:   min fill %u frames (%u ms), underruns %u\n", s.min_fill, s.min_fill * 8u / 3u, s.underruns);
    CHECK(s.eof && s.underruns == 0);
    g_long_len = 1300;                                                         /* but not forever: the margin is the ring content, about 1.07 s */
    s = run_sim(v, stall_long, 150, 30);
    printf("  1300 ms starvation:  underruns %u (expected: the ring holds 1.07 s)\n", s.underruns);
    CHECK(s.underruns > 0);
    CHECK(frames_total > 3000u);
}

/* ---------- 48 kHz on the AVDTP side ---------- */
typedef struct { int caps_48, caps_44, reject_setconf; uint8_t cfg[4]; int closed, got_cfg; } Sink48;
static int k_open(void *c) { (void)c; return 0; }
static void k_close(void *c) { ((Sink48 *)c)->closed++; }
static AvSrc *g_src;
static int k_send(void *c, const uint8_t *p, unsigned n) {
    Sink48 *s = (Sink48 *)c; uint8_t r[40]; AvHdr h; unsigned rn;
    CHECK(av_parse_hdr(p, n, &h) == 0);
    if (h.msg != AV_CMD) return 0;
    r[0] = (uint8_t)(h.label << 4 | AV_ACCEPT); r[1] = h.sig; rn = 2;
    switch (h.sig) {
    case AV_DISCOVER: r[rn++] = 4 << 2; r[rn++] = 0x08; break;
    case AV_GET_CAPS: r[rn++] = 1; r[rn++] = 0; r[rn++] = 7; r[rn++] = 6; r[rn++] = 0; r[rn++] = 0;
        r[rn++] = (uint8_t)((s->caps_44 ? SBC_F44100 : 0) | (s->caps_48 ? SBC_F48000 : 0) | SBC_CM_JOINT); r[rn++] = 0xFF; r[rn++] = 2; r[rn++] = 53; break;
    case AV_SET_CONFIG: memcpy(s->cfg, p + 10, 4); s->got_cfg++; if (s->reject_setconf) { r[0] = (uint8_t)(h.label << 4 | AV_REJECT); r[rn++] = 0x13; } break;
    default: break;
    }
    avs_sig_rx(g_src, r, rn);
    return 0;
}
static const AvsIo k_io = { k_open, k_open, k_send, k_close };
static void test_avdtp_48k(void) {
    Sink48 s; AvSrc a; uint8_t b[24]; size_t n;
    CHECK(av_our_cfg(35).freq_cm == (SBC_F44100 | SBC_CM_JOINT) && av_our_cfg_hz(35, 44100).freq_cm == av_our_cfg(35).freq_cm);   /* v1 unchanged */
    CHECK(av_our_cfg_hz(35, 48000).freq_cm == (SBC_F48000 | SBC_CM_JOINT) && av_our_cfg_hz(35, 48000).blk_sb_al == (SBC_B16 | SBC_SB8 | SBC_AL_LOUD));
    n = av_set_config(b, 1, 4, 1, &(SbcCfg){ SBC_F48000 | SBC_CM_JOINT, SBC_B16 | SBC_SB8 | SBC_AL_LOUD, 35, 35 }); CHECK(n == 14 && b[10] == (SBC_F48000 | SBC_CM_JOINT));
    { uint8_t caps[] = { 1, 0, 7, 6, 0, 0, SBC_F44100 | SBC_CM_JOINT, 0xFF, 2, 53 };
      CHECK(av_caps_accept_sbc_hz(caps, sizeof caps, 35, 44100) == 0 && av_caps_accept_sbc_hz(caps, sizeof caps, 35, 48000) == AV_CAPS_NO_48K && av_caps_accept_sbc(caps, sizeof caps, 35) == 0);
      caps[6] = SBC_F48000 | SBC_CM_JOINT; CHECK(av_caps_accept_sbc_hz(caps, sizeof caps, 35, 48000) == 0 && av_caps_accept_sbc_hz(caps, sizeof caps, 35, 44100) == -2);
      caps[6] = SBC_F48000 | SBC_F44100; CHECK(av_caps_accept_sbc_hz(caps, sizeof caps, 35, 48000) == -2);             /* no joint stereo: the generic refusal, not a rate one */ }
    /* a 44.1 + 48 kHz headphone takes either, the configuration it is sent carries the track's rate */
    memset(&s, 0, sizeof s); s.caps_44 = s.caps_48 = 1; avs_init(&a, &k_io, &s, 35); g_src = &a;
    avs_connect(&a); avs_sig_up(&a); CHECK(a.state == AS_MEDIA_OPENING && s.cfg[0] == (SBC_F44100 | SBC_CM_JOINT) && s.cfg[2] == 35);
    avs_close(&a); avs_init(&a, &k_io, &s, 35); avs_set_stream(&a, 35, 48000); s.got_cfg = 0;
    avs_connect(&a); avs_sig_up(&a); CHECK(a.state == AS_MEDIA_OPENING && s.cfg[0] == (SBC_F48000 | SBC_CM_JOINT) && s.cfg[1] == (SBC_B16 | SBC_SB8 | SBC_AL_LOUD) && s.cfg[2] == 35 && s.cfg[3] == 35);
    /* a headphone with 44.1 kHz only: an Opus session fails with the rate error and nothing is configured; a v1 session on the same headphone works */
    memset(&s, 0, sizeof s); s.caps_44 = 1; avs_init(&a, &k_io, &s, 35); avs_set_stream(&a, 35, 48000);
    avs_connect(&a); avs_sig_up(&a); CHECK(a.state == AS_FAILED && a.error == AE_RATE && s.got_cfg == 0 && s.closed == 1);
    avs_connect(&a); CHECK(a.state == AS_SIG_OPENING && a.error == AE_NONE);                                            /* a later connect starts clean */
    avs_set_stream(&a, 35, 44100); avs_link_down(&a); avs_connect(&a); avs_sig_up(&a); CHECK(a.state == AS_MEDIA_OPENING);
    /* a headphone that answers Get Capabilities with a refusal but rejects the 48 kHz configuration: also the rate error */
    memset(&s, 0, sizeof s); s.caps_44 = s.caps_48 = 1; s.reject_setconf = 1; avs_init(&a, &k_io, &s, 35); avs_set_stream(&a, 35, 48000);
    avs_connect(&a); avs_sig_up(&a); CHECK(a.state == AS_FAILED && a.error == AE_RATE);
    avs_init(&a, &k_io, &s, 35); avs_connect(&a); avs_sig_up(&a); CHECK(a.state == AS_FAILED && a.error == AE_REJECTED);   /* at 44.1 kHz it stays the generic one */
    CHECK(AE_RATE == AE_PROTOCOL + 1 && AE_RATE < 32);                                                                  /* below the engine's note codes */
}
/* the clock arithmetic of music_app.c eng_step and the pacer at both rates */
static void test_rate_math(void) {
    AvPacer p; uint32_t i, due = 0;
    CHECK(375u * 8u / 3u == 1000u);                                                  /* pos_ms of music_app.c at 48 kHz: frames sent x 128 / 48 */
    CHECK(344u * 1280u / 441u >= 998u && 344u * 1280u / 441u <= 1000u);              /* the 44.1 kHz formula is unchanged (344.5 frames per second) */
    pacer_init(&p, 48000, 128); for (i = 0; i < 1000; i++) due += pacer_due(&p, 1000);   /* 1 s in 1 ms ticks: 375 frames */
    CHECK(due == 375u);
    pacer_init(&p, 44100, 128); due = 0; for (i = 0; i < 1000; i++) due += pacer_due(&p, 1000); CHECK(due == 344u);
    CHECK(sbc_frame_len(0xFD, 35) == 83 && sbc_frame_samples(0xFD) == 128 && sbc_frame_len(0xFD, 53) == 119);
    CHECK(rtp_frames_fit(668u, 83u) == 7u);                                          /* frames per packet at the usual MTU: 7 x 128 samples = 18.7 ms at 48 kHz */
}
static void test_silence(void) {
    int16_t pcm[256] = {0}; uint8_t frame[128], expected[128]; unsigned rate;
    for (rate = 0; rate < 2; rate++) {
        sbc_t encoder; struct sbc_frame cfg = { .freq = rate ? SBC_FREQ_48K : SBC_FREQ_44K1, .mode = SBC_MODE_JOINT_STEREO,
            .bam = SBC_BAM_LOUDNESS, .nblocks = 16, .nsubbands = 8, .bitpool = 35 };
        memset(&encoder, 0, sizeof encoder);
        CHECK(sbc_encode(&encoder, pcm, 2, pcm + 1, 2, &cfg, expected, sizeof expected) == 0);
        CHECK(music_silence_frame(frame, rate ? 48000u : 44100u, 35));
        CHECK(memcmp(frame, expected, MUSIC_SILENCE_BYTES) == 0);
    }
    CHECK(!music_silence_frame(frame, 44100, 53));
    CHECK(!music_silence_frame(frame, 32000, 35));
}
int main(int argc, char **argv) {
    V2 v;
    CHECK(argc == 2);
    v = v2_open(argv[1]);
    test_silence(); test_header(&v); test_rate_math(); test_avdtp_48k(); test_loader(); test_state_failures(); test_heap_guard(); test_engine_policy();
    test_seek(&v); test_end_to_end(&v); test_failures(&v); test_stalls(&v);
    free(v.file);
    puts("opusengine_test ok"); return 0;
}
