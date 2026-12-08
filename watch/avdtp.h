/* AVDTP signalling (initiator / A2DP source side) and RTP-SBC packetising. Header-only, C99, no allocation.
   Builders return the byte count written; parsers return 0 on success. Pure functions: the band glue sends
   the bytes over L2CAP PSM 0x19 (signalling) and the media channel. */
#ifndef AVDTP_H
#define AVDTP_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define AV_PSM 0x19
enum { AV_DISCOVER = 1, AV_GET_CAPS = 2, AV_SET_CONFIG = 3, AV_GET_CONFIG = 4, AV_OPEN = 6, AV_START = 7,
       AV_CLOSE = 8, AV_SUSPEND = 9, AV_ABORT = 0x0A, AV_DELAY_REPORT = 0x0D };
enum { AV_CMD = 0, AV_ACCEPT = 2, AV_REJECT = 3, AV_GENERAL_REJECT = 1 };
#define AV_CAP_TRANSPORT 0x01
#define AV_CAP_CODEC 0x07

/* SBC codec information elements, A2DP spec table. */
#define SBC_F44100 0x20
#define SBC_F48000 0x10
#define SBC_CM_JOINT 0x01
#define SBC_CM_STEREO 0x02
#define SBC_B16 0x10
#define SBC_SB8 0x04
#define SBC_AL_LOUD 0x01
#define SBC_AL_SNR 0x02

typedef struct { uint8_t label, msg, sig; } AvHdr;
static size_t av_hdr(uint8_t *o, unsigned label, unsigned msg, unsigned sig) { o[0] = (uint8_t)((label & 15) << 4 | (msg & 3)); o[1] = (uint8_t)(sig & 0x3F); return 2; }
static int av_parse_hdr(const uint8_t *p, size_t n, AvHdr *h) {
    if (n < 2 || (p[0] & 0x0C)) return -1;               /* only single-packet messages */
    h->label = p[0] >> 4; h->msg = p[0] & 3; h->sig = p[1] & 0x3F; return 0;
}

static size_t av_discover(uint8_t *o, unsigned label) { return av_hdr(o, label, AV_CMD, AV_DISCOVER); }
static size_t av_get_caps(uint8_t *o, unsigned label, unsigned seid) { size_t n = av_hdr(o, label, AV_CMD, AV_GET_CAPS); o[n++] = (uint8_t)(seid << 2); return n; }
static size_t av_seid_cmd(uint8_t *o, unsigned label, unsigned sig, unsigned seid) { size_t n = av_hdr(o, label, AV_CMD, sig); o[n++] = (uint8_t)(seid << 2); return n; }
static size_t av_open(uint8_t *o, unsigned l, unsigned seid) { return av_seid_cmd(o, l, AV_OPEN, seid); }
static size_t av_start(uint8_t *o, unsigned l, unsigned seid) { return av_seid_cmd(o, l, AV_START, seid); }
static size_t av_suspend(uint8_t *o, unsigned l, unsigned seid) { return av_seid_cmd(o, l, AV_SUSPEND, seid); }
static size_t av_close(uint8_t *o, unsigned l, unsigned seid) { return av_seid_cmd(o, l, AV_CLOSE, seid); }

typedef struct { uint8_t freq_cm, blk_sb_al, min_bp, max_bp; } SbcCfg;
/* Our fixed stream: 44.1 kHz, joint stereo, 16 blocks, 8 subbands, loudness allocation, one bitpool
   (frame header byte 1 = 0xBD, see sbc_file.h). */
static SbcCfg av_our_cfg_hz(unsigned bitpool, unsigned hz) { SbcCfg c = { (uint8_t)((hz == 48000u ? SBC_F48000 : SBC_F44100) | SBC_CM_JOINT), SBC_B16 | SBC_SB8 | SBC_AL_LOUD, (uint8_t)bitpool, (uint8_t)bitpool }; return c; }
/* The same stream at 48 kHz (frame header byte 1 = 0xFD) is what an Opus track is encoded to (docs/music-opus.md, "48 kHz"); a v1 track stays at 44.1 kHz. */
static SbcCfg av_our_cfg(unsigned bitpool) { return av_our_cfg_hz(bitpool, 44100); }

static size_t av_set_config(uint8_t *o, unsigned label, unsigned acp_seid, unsigned int_seid, const SbcCfg *c) {
    size_t n = av_hdr(o, label, AV_CMD, AV_SET_CONFIG);
    o[n++] = (uint8_t)(acp_seid << 2); o[n++] = (uint8_t)(int_seid << 2);
    o[n++] = AV_CAP_TRANSPORT; o[n++] = 0;
    o[n++] = AV_CAP_CODEC; o[n++] = 6; o[n++] = 0 /* audio */; o[n++] = 0 /* SBC */;
    o[n++] = c->freq_cm; o[n++] = c->blk_sb_al; o[n++] = c->min_bp; o[n++] = c->max_bp;
    return n;
}
/* Answer a command from the remote that we do not implement. */
static size_t av_reject_cmd(uint8_t *o, const AvHdr *h) { return av_hdr(o, h->label, AV_GENERAL_REJECT, h->sig); }
/* Accept a remote command that carries nothing back (Suspend/Start/Close/Abort/Delay_Report from the sink). */
static size_t av_accept_empty(uint8_t *o, const AvHdr *h) { return av_hdr(o, h->label, AV_ACCEPT, h->sig); }

typedef struct { uint8_t seid, in_use, is_sink; } AvEndpoint;
/* Discover response body (after the 2-byte header): 2 bytes per endpoint, media type 0 = audio only. */
static unsigned av_parse_discover(const uint8_t *body, size_t n, AvEndpoint *out, unsigned max) {
    unsigned k = 0; size_t i;
    for (i = 0; i + 1 < n && k < max; i += 2) {
        if ((body[i + 1] >> 4) != 0) continue;              /* not audio */
        out[k].seid = body[i] >> 2; out[k].in_use = (body[i] >> 1) & 1; out[k].is_sink = (body[i + 1] >> 3) & 1; k++;
    }
    return k;
}
/* Get Capabilities response body: find an SBC codec element and test it against what we send. 0 = usable. */
#define AV_CAPS_NO_48K (-6)       /* the sink lacks the 48 kHz bit (only returned when 48 kHz was asked for) */
static int av_caps_accept_sbc_hz(const uint8_t *body, size_t n, unsigned bitpool, unsigned hz) {
    size_t i = 0;
    while (i + 2 <= n) {
        unsigned cat = body[i], len = body[i + 1];
        if (i + 2 + len > n) return -1;
        if (cat == AV_CAP_CODEC && len >= 6 && body[i + 2] == 0 && body[i + 3] == 0) {
            const uint8_t *c = body + i + 4;
            if (!(c[0] & (hz == 48000u ? SBC_F48000 : SBC_F44100))) return hz == 48000u ? AV_CAPS_NO_48K : -2;
            if (!(c[0] & SBC_CM_JOINT)) return -2;
            if (!(c[1] & SBC_B16) || !(c[1] & SBC_SB8) || !(c[1] & SBC_AL_LOUD)) return -3;
            if (bitpool < c[2] || bitpool > c[3]) return -4;
            return 0;
        }
        i += 2 + len;
    }
    return -5;
}
static int av_caps_accept_sbc(const uint8_t *body, size_t n, unsigned bitpool) { return av_caps_accept_sbc_hz(body, n, bitpool, 44100); }
/* Reject codes: the error byte follows the header in a reject response. */
static int av_reject_code(const uint8_t *body, size_t n) { return n ? body[0] : -1; }

/* RTP media packet for A2DP SBC: 12-byte RTP header, 1-byte SBC payload header (frame count), frames. */
#define RTP_HDR 12
#define RTP_SBC_HDR 1
#define RTP_PT_SBC 0x60
#define SBC_MAX_FRAMES_PER_PACKET 15
typedef struct { uint16_t seq; uint32_t timestamp, ssrc; unsigned samples_per_frame; } RtpState;
static void rtp_init(RtpState *r, uint32_t ssrc, unsigned samples_per_frame) { r->seq = 0; r->timestamp = 0; r->ssrc = ssrc; r->samples_per_frame = samples_per_frame; }
static unsigned rtp_frames_fit(unsigned mtu, unsigned frame_len) {
    unsigned n = mtu > RTP_HDR + RTP_SBC_HDR ? (mtu - RTP_HDR - RTP_SBC_HDR) / frame_len : 0;
    return n > SBC_MAX_FRAMES_PER_PACKET ? SBC_MAX_FRAMES_PER_PACKET : n;
}
/* Build one packet from `count` consecutive frames (already in `frames`). Returns the packet size. */
static size_t rtp_packet(RtpState *r, uint8_t *o, const uint8_t *frames, unsigned count, unsigned frame_len) {
    o[0] = 0x80; o[1] = RTP_PT_SBC; o[2] = (uint8_t)(r->seq >> 8); o[3] = (uint8_t)r->seq;
    o[4] = (uint8_t)(r->timestamp >> 24); o[5] = (uint8_t)(r->timestamp >> 16); o[6] = (uint8_t)(r->timestamp >> 8); o[7] = (uint8_t)r->timestamp;
    o[8] = (uint8_t)(r->ssrc >> 24); o[9] = (uint8_t)(r->ssrc >> 16); o[10] = (uint8_t)(r->ssrc >> 8); o[11] = (uint8_t)r->ssrc;
    o[12] = (uint8_t)(count & 15);
    memcpy(o + 13, frames, (size_t)count * frame_len);
    r->seq++; r->timestamp += count * r->samples_per_frame;
    return RTP_HDR + RTP_SBC_HDR + (size_t)count * frame_len;
}

/* Pacer: each tick (any period) adds elapsed time; frames come due at the audio rate, with the fractional
   remainder carried so no drift builds up. `lead_frames` lets the sender run ahead to fill the sink buffer. */
typedef struct { uint64_t credit_us_x_rate; unsigned rate_hz, samples_per_frame; } AvPacer;
static void pacer_init(AvPacer *p, unsigned rate_hz, unsigned samples_per_frame) { p->credit_us_x_rate = 0; p->rate_hz = rate_hz; p->samples_per_frame = samples_per_frame; }
static unsigned pacer_due(AvPacer *p, unsigned elapsed_us) {
    uint64_t per = (uint64_t)p->samples_per_frame * 1000000u; unsigned n = 0;
    p->credit_us_x_rate += (uint64_t)elapsed_us * p->rate_hz;
    while (p->credit_us_x_rate >= per) { p->credit_us_x_rate -= per; n++; }
    return n;
}
#endif
