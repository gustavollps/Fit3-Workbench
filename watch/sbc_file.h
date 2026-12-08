/* Music file (.f3sb) kept in a fixed slot on the band. Header-only, C99, no allocation.
   Layout (little endian, 80-byte header):
     0 "F3SB" | 4 ver u8 | 5 sbc_hdr1 u8 (byte 1 of every SBC frame header) | 6 bitpool u8 | 7 codec u8 (v2; reserved in v1)
     8 frames u32 | 12 frame_len u16 | 14 reserved u16 | 16 title[32] | 48 artist[32] (NUL padded ASCII)
   v1 (codec byte ignored, 0 by every writer): raw SBC frames of equal length (pass-through, 44.1 kHz in practice); frames = SBC frames, frame_len = their length.
   v2 codec 1 (Opus, docs/music-opus.md "File format v2"): 48 kHz stereo CELT-only 20 ms packets, each stored as u16 length + packet (TOC byte kept).
     sbc_hdr1 and bitpool describe the SBC stream the band ENCODES from the decoded audio (0xFD = 48 kHz, joint, 16 blocks, 8 subbands, loudness);
     frames = packet count (duration = frames x 20 ms), bytes 12..13 = largest packet, bytes 14..15 = Opus pre-skip in samples. */
#ifndef SBC_FILE_H
#define SBC_FILE_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define SBF_MAGIC "F3SB"
#define SBF_VERSION 1
#define SBF_VERSION_2 2
#define SBF_CODEC_SBC 0
#define SBF_CODEC_OPUS 1
#define SBF_OPUS_B1 0xFD            /* 48 kHz, 16 blocks, joint stereo, loudness, 8 subbands */
#define SBF_OPUS_PKT_MAX 2000u      /* largest stored packet (the band reads through a 4 KiB cache); 96 kbps CELT is about 240 bytes */
#define SBF_OPUS_FRAME_MS 20u
#define SBF_HEADER_SIZE 80
#define SBF_TITLE_MAX 32
#define SBF_ARTIST_MAX 32
#define SBF_SLOT_BYTES (32u * 1024u * 1024u)  /* cap per slot (file) */
#define SBC_SYNC 0x9C

typedef struct {
    unsigned freq_hz, blocks, channels, subbands, bitpool; int joint, loudness;
} SbcParams;

static const unsigned sbc_freqs[4] = {16000, 32000, 44100, 48000};
static const unsigned sbc_blocks[4] = {4, 8, 12, 16};

/* Decode byte 1 of an SBC frame header plus the bitpool byte. Returns 0 on success. */
static int sbc_params(uint8_t b1, uint8_t bitpool, SbcParams *p) {
    unsigned mode = (b1 >> 2) & 3;
    if (bitpool < 2) return -1;
    p->freq_hz = sbc_freqs[b1 >> 6]; p->blocks = sbc_blocks[(b1 >> 4) & 3];
    p->channels = mode == 0 ? 1 : 2; p->joint = mode == 3;
    p->loudness = !((b1 >> 1) & 1); p->subbands = (b1 & 1) ? 8 : 4; p->bitpool = bitpool;
    return 0;
}
/* Frame length in bytes (A2DP spec): 4 + subbands*channels/2 + ceil(bits/8), where bits is
   blocks*bitpool for stereo, blocks*bitpool for mono, 2*blocks*bitpool for dual, and
   subbands + blocks*bitpool for joint stereo. */
static unsigned sbc_frame_len(uint8_t b1, uint8_t bitpool) {
    SbcParams p; unsigned mode = (b1 >> 2) & 3, bits;
    if (sbc_params(b1, bitpool, &p)) return 0;
    if (mode == 1) bits = p.blocks * 2 * p.bitpool;
    else bits = (p.joint ? p.subbands : 0) + p.blocks * p.bitpool;
    return 4 + (p.subbands * p.channels) / 2 + (bits + 7) / 8;
}
static unsigned sbc_frame_samples(uint8_t b1) { return sbc_blocks[(b1 >> 4) & 3] * ((b1 & 1) ? 8 : 4); }

typedef struct {
    uint8_t sbc_hdr1, bitpool; uint32_t frames; uint16_t frame_len;
    uint8_t codec; uint16_t pkt_max, pre_skip;       /* v2 Opus: the largest packet and the pre-skip; frame_len is then the length of the SBC frame the band encodes */
    char title[SBF_TITLE_MAX + 1], artist[SBF_ARTIST_MAX + 1];
} SbfInfo;

static void sbf_put32(uint8_t *p, uint32_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }
static uint32_t sbf_get32(const uint8_t *p) { return p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }

static void sbf_write_header(uint8_t *out, const SbfInfo *i) {
    memset(out, 0, SBF_HEADER_SIZE); memcpy(out, SBF_MAGIC, 4);
    out[4] = i->codec == SBF_CODEC_OPUS ? SBF_VERSION_2 : SBF_VERSION; out[5] = i->sbc_hdr1; out[6] = i->bitpool; out[7] = i->codec;
    sbf_put32(out + 8, i->frames);
    if (i->codec == SBF_CODEC_OPUS) { out[12] = (uint8_t)i->pkt_max; out[13] = (uint8_t)(i->pkt_max >> 8); out[14] = (uint8_t)i->pre_skip; out[15] = (uint8_t)(i->pre_skip >> 8); }
    else { out[12] = (uint8_t)i->frame_len; out[13] = (uint8_t)(i->frame_len >> 8); }
    strncpy((char *)out + 16, i->title, SBF_TITLE_MAX); strncpy((char *)out + 48, i->artist, SBF_ARTIST_MAX);
}
/* Validate a header against the bytes actually present in the slot. 0 = ok, else a negative reason. */
static int sbf_parse_header(const uint8_t *h, size_t file_bytes, SbfInfo *i) {
    unsigned want;
    if (file_bytes < SBF_HEADER_SIZE || memcmp(h, SBF_MAGIC, 4)) return -1;
    if (h[4] == SBF_VERSION_2) {                                      /* Opus: the SBC fields describe the encoder output, the payload is length-prefixed packets */
        if (h[7] != SBF_CODEC_OPUS || h[5] != SBF_OPUS_B1) return -6;
        i->codec = SBF_CODEC_OPUS; i->sbc_hdr1 = h[5]; i->bitpool = h[6]; i->frames = sbf_get32(h + 8);
        i->pkt_max = (uint16_t)(h[12] | h[13] << 8); i->pre_skip = (uint16_t)(h[14] | h[15] << 8);
        i->frame_len = (uint16_t)sbc_frame_len(i->sbc_hdr1, i->bitpool);
        if (!i->frame_len) return -3;
        if (i->pkt_max < 2 || i->pkt_max > SBF_OPUS_PKT_MAX || i->pre_skip >= 960 || i->frames == 0) return -6;
        if (i->frames > (SBF_SLOT_BYTES - SBF_HEADER_SIZE) / 3u) return -5;     /* a record is at least 3 bytes: length and one byte */
        if (SBF_HEADER_SIZE + i->frames * 3u > file_bytes) return -4;           /* truncated (the payload is checked as it is read) */
        memcpy(i->title, h + 16, SBF_TITLE_MAX); i->title[SBF_TITLE_MAX] = 0;
        memcpy(i->artist, h + 48, SBF_ARTIST_MAX); i->artist[SBF_ARTIST_MAX] = 0;
        return 0;
    }
    if (h[4] != SBF_VERSION) return -2;
    i->codec = SBF_CODEC_SBC; i->pkt_max = 0; i->pre_skip = 0;
    i->sbc_hdr1 = h[5]; i->bitpool = h[6]; i->frames = sbf_get32(h + 8); i->frame_len = (uint16_t)(h[12] | h[13] << 8);
    want = sbc_frame_len(i->sbc_hdr1, i->bitpool);
    if (!want || want != i->frame_len) return -3;
    if (i->frames > (SBF_SLOT_BYTES - SBF_HEADER_SIZE) / i->frame_len) return -5;     /* over the slot cap (32-bit maths only: the band image has no libgcc) */
    if (SBF_HEADER_SIZE + i->frames * i->frame_len > file_bytes) return -4;           /* truncated */
    memcpy(i->title, h + 16, SBF_TITLE_MAX); i->title[SBF_TITLE_MAX] = 0;
    memcpy(i->artist, h + 48, SBF_ARTIST_MAX); i->artist[SBF_ARTIST_MAX] = 0;
    return 0;
}
static uint32_t sbf_duration_ms(const SbfInfo *i) {
    SbcParams p; uint32_t total;
    if (i->codec == SBF_CODEC_OPUS) return i->frames * SBF_OPUS_FRAME_MS;       /* 20 ms packets, VBR: no seek table because there is no seek */
    if (sbc_params(i->sbc_hdr1, i->bitpool, &p)) return 0;
    total = i->frames * sbc_frame_samples(i->sbc_hdr1);                 /* bounded slot size keeps the sample count within 32 bits */
    return total / p.freq_hz * 1000u + total % p.freq_hz * 1000u / p.freq_hz;
}
/* the SBC stream a track needs: group 0 = 44.1 kHz pass-through (v1), group 1 = 48 kHz from Opus (v2); a connection serves one group */
static unsigned sbf_group(const SbfInfo *i) { return i->codec == SBF_CODEC_OPUS ? 1u : 0u; }
static unsigned sbf_rate_hz(const SbfInfo *i) { SbcParams p; return sbc_params(i->sbc_hdr1, i->bitpool, &p) ? 0u : p.freq_hz; }
static uint32_t sbf_frame_offset(const SbfInfo *i, uint32_t frame) { return SBF_HEADER_SIZE + frame * i->frame_len; }
#endif
