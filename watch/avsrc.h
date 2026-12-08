/* AVDTP initiator driver (A2DP source) on top of avdtp.h: a pure state machine, no I/O. The glue (band L2CAP, or a fake
   sink in tests/btaudio_test.c) feeds events in and sends what the callbacks are given.
   Flow: signalling channel up -> Discover -> Get Capabilities -> Set Configuration -> Open -> media channel up -> READY;
   then avs_start -> Start -> STREAMING; avs_suspend -> Suspend -> READY; avs_close -> Close. Every command has a timeout. */
#ifndef AVSRC_H
#define AVSRC_H
#include "avdtp.h"

typedef enum { AS_IDLE, AS_SIG_OPENING, AS_DISCOVER, AS_GETCAPS, AS_SETCONF, AS_OPEN, AS_MEDIA_OPENING, AS_READY,
               AS_STARTING, AS_STREAMING, AS_SUSPENDING, AS_CLOSING, AS_FAILED } AvsState;
/* failure reasons in a->error */
enum { AE_NONE, AE_SIG_FAILED, AE_NO_SINK, AE_CAPS, AE_REJECTED, AE_TIMEOUT, AE_LINK_LOST, AE_MEDIA_FAILED, AE_PROTOCOL,
       AE_RATE /* a 48 kHz stream was asked for and the sink lacks it (or refused it): published as av_error, appended so the earlier values keep their numbers */ };

#define AVS_TIMEOUT_MS 5000
#define AVS_PAIRING_TIMEOUT_MS 30000   /* the first channel may pair with the headphone: the stack has no timeout of its own */
#define AVS_LOCAL_SEID 1

typedef struct AvSrc AvSrc;
typedef struct {
    int (*open_signalling)(void *ctx);                           /* start the signalling channel; result arrives as avs_sig_up/avs_link_down */
    int (*open_media)(void *ctx);                                 /* start the media channel */
    int (*send_sig)(void *ctx, const uint8_t *p, unsigned n);   /* 0 = sent */
    void (*close_channels)(void *ctx);
} AvsIo;
struct AvSrc {
    AvsState state; int error; unsigned bitpool, hz; uint8_t label, sent_cmd, remote_seid; uint32_t waited_ms;
    const AvsIo *io; void *ctx; unsigned last_reject;
};

static void avs_init(AvSrc *a, const AvsIo *io, void *ctx, unsigned bitpool) { memset(a, 0, sizeof *a); a->io = io; a->ctx = ctx; a->bitpool = bitpool; a->hz = 44100; }
/* the stream the next connection asks for (per connection: only while idle or failed) */
static void avs_set_stream(AvSrc *a, unsigned bitpool, unsigned hz) { a->bitpool = bitpool; a->hz = hz == 48000u ? 48000u : 44100u; }
static void avs_fail(AvSrc *a, int err) { if (a->state == AS_FAILED) return; a->state = AS_FAILED; a->error = err; a->io->close_channels(a->ctx); }
static int avs_cmd(AvSrc *a, unsigned len, uint8_t *buf) {
    a->sent_cmd = buf[1] & 0x3F; a->waited_ms = 0;
    if (a->io->send_sig(a->ctx, buf, len)) { avs_fail(a, AE_SIG_FAILED); return -1; }
    return 0;
}
static unsigned avs_next_label(AvSrc *a) { a->label = (uint8_t)((a->label + 1) & 15); return a->label; }

/* user asks to connect to the sink */
static void avs_connect(AvSrc *a) {
    if (a->state != AS_IDLE && a->state != AS_FAILED) return;
    a->error = AE_NONE; a->state = AS_SIG_OPENING; a->waited_ms = 0;
    if (a->io->open_signalling(a->ctx)) avs_fail(a, AE_SIG_FAILED);
}
static void avs_sig_up(AvSrc *a) {
    uint8_t b[16];
    if (a->state != AS_SIG_OPENING) return;
    a->state = AS_DISCOVER; avs_cmd(a, (unsigned)av_discover(b, avs_next_label(a)), b);
}
static void avs_media_up(AvSrc *a) { if (a->state == AS_MEDIA_OPENING) { a->state = AS_READY; a->waited_ms = 0; } }
static void avs_link_down(AvSrc *a) {
    if (a->state == AS_IDLE) return;
    if (a->state == AS_CLOSING) { a->state = AS_IDLE; return; }
    if (a->state == AS_MEDIA_OPENING) avs_fail(a, AE_MEDIA_FAILED); else avs_fail(a, a->state == AS_SIG_OPENING ? AE_SIG_FAILED : AE_LINK_LOST);
}
static void avs_start(AvSrc *a) { uint8_t b[8]; if (a->state != AS_READY) return; a->state = AS_STARTING; avs_cmd(a, (unsigned)av_start(b, avs_next_label(a), a->remote_seid), b); }
static void avs_suspend(AvSrc *a) { uint8_t b[8]; if (a->state != AS_STREAMING) return; a->state = AS_SUSPENDING; avs_cmd(a, (unsigned)av_suspend(b, avs_next_label(a), a->remote_seid), b); }
static void avs_close(AvSrc *a) {
    uint8_t b[8];
    if (a->state == AS_IDLE || a->state == AS_FAILED) return;
    if (a->state < AS_READY) { a->state = AS_IDLE; a->io->close_channels(a->ctx); return; }
    a->state = AS_CLOSING; avs_cmd(a, (unsigned)av_close(b, avs_next_label(a), a->remote_seid), b);
}
static void avs_tick(AvSrc *a, unsigned ms) {
    if (a->state == AS_IDLE || a->state == AS_FAILED || a->state == AS_READY || a->state == AS_STREAMING) return;
    a->waited_ms += ms;
    if (a->waited_ms >= (a->state == AS_SIG_OPENING ? AVS_PAIRING_TIMEOUT_MS : AVS_TIMEOUT_MS)) { if (a->state == AS_CLOSING) { a->state = AS_IDLE; a->io->close_channels(a->ctx); } else avs_fail(a, AE_TIMEOUT); }
}

static void avs_on_response(AvSrc *a, const AvHdr *h, const uint8_t *body, unsigned n) {
    uint8_t b[24]; AvEndpoint ep[8]; unsigned k, i; SbcCfg cfg;
    if (h->sig != a->sent_cmd || h->label != a->label) return;      /* stale or foreign */
    if (h->msg == AV_REJECT || h->msg == AV_GENERAL_REJECT) {
        a->last_reject = (unsigned)(av_reject_code(body, n) & 0xFF);
        if (a->state == AS_GETCAPS) { /* some sinks refuse Get Capabilities: our fixed SBC set is mandatory for every sink */ a->state = AS_SETCONF; cfg = av_our_cfg_hz(a->bitpool, a->hz);
            avs_cmd(a, (unsigned)av_set_config(b, avs_next_label(a), a->remote_seid, AVS_LOCAL_SEID, &cfg), b); return; }
        if (a->state == AS_CLOSING) { a->state = AS_IDLE; a->io->close_channels(a->ctx); return; }
        if (a->state == AS_STARTING) { a->state = AS_READY; return; }
        if (a->state == AS_SUSPENDING) { a->state = AS_STREAMING; return; }
        avs_fail(a, a->state == AS_SETCONF && a->hz == 48000u ? AE_RATE : AE_REJECTED); return;   /* a refused 48 kHz configuration: the sink lacks the rate */
    }
    if (h->msg != AV_ACCEPT) return;
    switch (a->state) {
    case AS_DISCOVER:
        k = av_parse_discover(body, n, ep, 8); a->remote_seid = 0;
        for (i = 0; i < k; i++) if (ep[i].is_sink && !ep[i].in_use) { a->remote_seid = ep[i].seid; break; }
        if (!a->remote_seid) { avs_fail(a, AE_NO_SINK); return; }
        a->state = AS_GETCAPS; avs_cmd(a, (unsigned)av_get_caps(b, avs_next_label(a), a->remote_seid), b); break;
    case AS_GETCAPS:
        { int rc = av_caps_accept_sbc_hz(body, n, a->bitpool, a->hz); if (rc) { avs_fail(a, rc == AV_CAPS_NO_48K ? AE_RATE : AE_CAPS); return; } }
        cfg = av_our_cfg_hz(a->bitpool, a->hz); a->state = AS_SETCONF;
        avs_cmd(a, (unsigned)av_set_config(b, avs_next_label(a), a->remote_seid, AVS_LOCAL_SEID, &cfg), b); break;
    case AS_SETCONF: a->state = AS_OPEN; avs_cmd(a, (unsigned)av_open(b, avs_next_label(a), a->remote_seid), b); break;
    case AS_OPEN: a->state = AS_MEDIA_OPENING; a->waited_ms = 0; if (a->io->open_media(a->ctx)) avs_fail(a, AE_MEDIA_FAILED); break;
    case AS_STARTING: a->state = AS_STREAMING; break;
    case AS_SUSPENDING: a->state = AS_READY; break;
    case AS_CLOSING: a->state = AS_IDLE; a->io->close_channels(a->ctx); break;
    default: break;
    }
}
/* Remote-initiated commands: accept what is harmless, reject the rest. */
static void avs_on_command(AvSrc *a, const AvHdr *h) {
    uint8_t b[4]; size_t n;
    switch (h->sig) {
    case AV_SUSPEND: if (a->state == AS_STREAMING) a->state = AS_READY; n = av_accept_empty(b, h); break;
    case AV_START: if (a->state == AS_READY) a->state = AS_STREAMING; n = av_accept_empty(b, h); break;
    case AV_CLOSE: case AV_ABORT: n = av_accept_empty(b, h); a->io->send_sig(a->ctx, b, (unsigned)n); a->state = AS_IDLE; a->io->close_channels(a->ctx); return;
    case AV_DELAY_REPORT: n = av_accept_empty(b, h); break;
    default: n = av_reject_cmd(b, h); break;
    }
    a->io->send_sig(a->ctx, b, (unsigned)n);
}
static void avs_sig_rx(AvSrc *a, const uint8_t *p, unsigned n) {
    AvHdr h;
    if (av_parse_hdr(p, n, &h)) { avs_fail(a, AE_PROTOCOL); return; }
    if (h.msg == AV_CMD) avs_on_command(a, &h); else avs_on_response(a, &h, p + 2, n - 2);
}
#endif
