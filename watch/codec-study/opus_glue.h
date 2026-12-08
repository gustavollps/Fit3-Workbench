/* Decoder glue shared by the band plugin (opus_plugin.c) and the host tests (host/): the F3OC clip check and the one CELT call per packet.
   Freestanding, no libc beyond what celt.h pulls in, 32-bit maths only. Include after "config.h" and libopus "celt.h". */
#ifndef OPUS_GLUE_H
#define OPUS_GLUE_H
#include <stdint.h>

#define CG_FRAME 960u                   /* samples per channel per packet: 20 ms at 48 kHz */
#define CG_CLIP_HDR 32u                 /* F3OC header size, layout in opuspack.py */

typedef struct CgClip { uint32_t packets, pre_skip; uint8_t toc, channels; const uint8_t *data; } CgClip;

static uint32_t cg_le16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t cg_le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* Validates a whole F3OC file in memory: header, stereo CELT fullband 20 ms (TOC 0xFC), and that exactly `packets` records of u16 length + packet
   fill the file (every record inside the buffer, every TOC byte equal to the header's). 0 = ok, otherwise a nonzero reason. Fills *c. */
static int cg_clip_parse(const uint8_t *clip, uint32_t len, CgClip *c) {
    uint32_t n, bytes, i, pos = 0;
    if (len < CG_CLIP_HDR || clip[0] != 'F' || clip[1] != '3' || clip[2] != 'O' || clip[3] != 'C') return 1;
    if (clip[4] != 1 || clip[5] != 2 || clip[6] != 0xFC) return 2;                 /* version 1, stereo, CELT-only fullband 20 ms single frame */
    if (cg_le32(clip + 8) != 48000u || cg_le16(clip + 12) != CG_FRAME) return 3;
    n = cg_le32(clip + 16); bytes = cg_le32(clip + 20);
    if (bytes != len - CG_CLIP_HDR || n == 0 || n > bytes / 2u) return 4;
    for (i = 0; i < n; i++) {
        uint32_t l;
        if (bytes - pos < 2u) return 5;
        l = cg_le16(clip + CG_CLIP_HDR + pos); pos += 2u;
        if (l > bytes - pos || (l && clip[CG_CLIP_HDR + pos] != clip[6])) return 6;
        pos += l;
    }
    if (pos != bytes) return 7;
    c->packets = n; c->pre_skip = cg_le16(clip + 14); c->toc = clip[6]; c->channels = clip[5]; c->data = clip + CG_CLIP_HDR;
    return 0;
}

/* One packet (TOC byte first, as stored) -> 960 stereo s16 samples interleaved. A packet with no payload after the TOC byte is a lost frame:
   the decoder conceals it, as opus_decode does for DTX/empty packets. Returns 960 or a negative libopus error. */
static int cg_decode(CELTDecoder *dec, const uint8_t *pkt, uint32_t len, int16_t *pcm) {
    if (len < 2u) return celt_decode_with_ec(dec, 0, 0, pcm, (int)CG_FRAME, 0, 0);
    return celt_decode_with_ec(dec, pkt + 1, (int)len - 1, pcm, (int)CG_FRAME, 0, 0);          /* the CELT payload follows the one-byte TOC */
}
#endif
