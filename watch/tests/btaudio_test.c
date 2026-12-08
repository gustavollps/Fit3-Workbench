#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../sbc_file.h"
#include "../avdtp.h"
#include "../player.h"
#include "../avsrc.h"
#include "../avrcp.h"
#include "../musicsvc.h"

#define OUR_B1 0xBD   /* 44.1 kHz, 16 blocks, joint stereo, loudness, 8 subbands */

static void test_sbc(void) {
    SbcParams p;
    assert(sbc_params(OUR_B1, 35, &p) == 0);
    assert(p.freq_hz == 44100 && p.blocks == 16 && p.channels == 2 && p.joint && p.loudness && p.subbands == 8);
    assert(sbc_frame_len(OUR_B1, 35) == 83);        /* 4 + 8 + ceil((8 + 16*35) / 8) */
    assert(sbc_frame_len(OUR_B1, 53) == 119);       /* the well-known high-quality joint stereo frame */
    assert(sbc_frame_samples(OUR_B1) == 128);
    assert(sbc_params(OUR_B1, 1, &p) != 0);
}
static void test_file(void) {
    uint8_t buf[SBF_HEADER_SIZE]; SbfInfo in, out;
    memset(&in, 0, sizeof in); in.sbc_hdr1 = OUR_B1; in.bitpool = 35; in.frames = 1000; in.frame_len = 83;
    strcpy(in.title, "Song"); strcpy(in.artist, "Band");
    sbf_write_header(buf, &in);
    assert(sbf_parse_header(buf, SBF_HEADER_SIZE + 1000 * 83, &out) == 0);
    assert(!strcmp(out.title, "Song") && !strcmp(out.artist, "Band") && out.frames == 1000);
    assert(sbf_duration_ms(&out) == 1000u * 128 * 1000 / 44100);
    assert(sbf_frame_offset(&out, 2) == SBF_HEADER_SIZE + 166);
    assert(sbf_parse_header(buf, SBF_HEADER_SIZE + 999 * 83, &out) == -4);      /* truncated */
    buf[0] = 'X'; assert(sbf_parse_header(buf, 1 << 20, &out) == -1);
    buf[0] = 'F'; buf[12] = 84; assert(sbf_parse_header(buf, 1 << 20, &out) == -3);   /* wrong frame length */
    buf[12] = 83; sbf_put32(buf + 8, (SBF_SLOT_BYTES - SBF_HEADER_SIZE) / 83);
    assert(sbf_parse_header(buf, SBF_HEADER_SIZE + ((SBF_SLOT_BYTES - SBF_HEADER_SIZE) / 83) * 83, &out) == 0);
    sbf_put32(buf + 8, (SBF_SLOT_BYTES - SBF_HEADER_SIZE) / 83 + 1);
    assert(sbf_parse_header(buf, 1u << 30, &out) == -5);  /* over slot cap */
    /* v1 stays what it was with the v2 additions: codec SBC, 44.1 kHz group 0, the reserved byte 7 still ignored, version 2 files are a different format */
    sbf_put32(buf + 8, 1000); buf[7] = 0x5A; assert(sbf_parse_header(buf, SBF_HEADER_SIZE + 1000 * 83, &out) == 0 && out.codec == SBF_CODEC_SBC && sbf_group(&out) == 0 && sbf_rate_hz(&out) == 44100 && out.pkt_max == 0);
    buf[4] = 2; assert(sbf_parse_header(buf, SBF_HEADER_SIZE + 1000 * 83, &out) == -6);   /* version 2 with codec byte 0x5A */
    buf[4] = 3; assert(sbf_parse_header(buf, SBF_HEADER_SIZE + 1000 * 83, &out) == -2);
}
static void test_avdtp(void) {
    uint8_t o[32], disc[] = { 4 << 2, 0x08, 5 << 2 | 2, 0x00 }; AvHdr h; AvEndpoint ep[4]; SbcCfg c = av_our_cfg(35);
    assert(av_discover(o, 1) == 2 && o[0] == 0x10 && o[1] == 1);
    assert(av_get_caps(o, 2, 4) == 3 && o[0] == 0x20 && o[2] == 0x10);
    assert(av_set_config(o, 3, 4, 1, &c) == 14);
    assert(o[0] == 0x30 && o[1] == 3 && o[2] == 0x10 && o[3] == 0x04 && o[4] == 1 && o[6] == 7 && o[7] == 6);
    assert(o[10] == 0x21 && o[11] == 0x15 && o[12] == 35 && o[13] == 35);
    assert(av_start(o, 4, 4) == 3 && o[1] == AV_START && av_suspend(o, 0, 4) == 3 && o[1] == AV_SUSPEND);
    assert(av_parse_discover(disc, sizeof disc, ep, 4) == 2);
    assert(ep[0].seid == 4 && ep[0].is_sink == 1 && ep[0].in_use == 0 && ep[1].seid == 5 && ep[1].in_use == 1 && ep[1].is_sink == 0);
    { uint8_t cmd[] = { 0x50, 0x0D, 0x04 }; assert(av_parse_hdr(cmd, 3, &h) == 0 && h.label == 5 && h.msg == AV_CMD && h.sig == AV_DELAY_REPORT);
      assert(av_reject_cmd(o, &h) == 2 && o[0] == 0x51 && o[1] == 0x0D); }
    { uint8_t caps[] = { 1, 0, 7, 6, 0, 0, 0x3F, 0xFF, 2, 53 };       /* transport + SBC: all rates/modes, bitpool 2..53 */
      assert(av_caps_accept_sbc(caps, sizeof caps, 35) == 0);
      assert(av_caps_accept_sbc(caps, sizeof caps, 60) == -4);
      caps[6] = SBC_F48000 | SBC_CM_JOINT; assert(av_caps_accept_sbc(caps, sizeof caps, 35) == -2);
      assert(av_caps_accept_sbc(caps, 2, 35) == -5);
      assert(av_caps_accept_sbc(caps, 9, 35) == -1); }
    assert(av_open(o, 6, 4) == 3 && o[0] == 0x60 && o[1] == AV_OPEN && o[2] == 0x10);
    assert(av_close(o, 7, 4) == 3 && o[1] == AV_CLOSE);
    { uint8_t rej[] = { 0x31 }; assert(av_reject_code(rej, 1) == 0x31 && av_reject_code(rej, 0) == -1); }
    { uint8_t cmd[] = { 0x90, 0x09, 0x10 }; assert(av_parse_hdr(cmd, 3, &h) == 0 && av_accept_empty(o, &h) == 2 && o[0] == 0x92 && o[1] == 9); }
    { uint8_t frag[] = { 0x04, 1 }; assert(av_parse_hdr(frag, 2, &h) == -1); }
}
static void test_rtp(void) {
    RtpState r; uint8_t frames[83 * 3], pkt[300]; size_t n; AvPacer pc; unsigned total = 0, i;
    memset(frames, 0xAB, sizeof frames); rtp_init(&r, 0x01020304, 128);
    assert(rtp_frames_fit(672, 83) == 7);        /* (672 - 13) / 83 */
    assert(rtp_frames_fit(1000, 20) == 15);      /* capped by the 4-bit count */
    assert(rtp_frames_fit(50, 83) == 0);
    n = rtp_packet(&r, pkt, frames, 3, 83);
    assert(n == 13 + 249 && pkt[0] == 0x80 && pkt[1] == 0x60 && pkt[3] == 0 && pkt[12] == 3 && pkt[13] == 0xAB && pkt[8] == 1 && pkt[11] == 4);
    n = rtp_packet(&r, pkt, frames, 2, 83);
    assert(pkt[3] == 1 && pkt[7] == (3 * 128 & 0xFF) && pkt[6] == 1 && n == 13 + 166);
    pacer_init(&pc, 44100, 128);
    for (i = 0; i < 1000; i++) total += pacer_due(&pc, 20000);       /* 20 s in 20 ms ticks */
    assert(total == 6890 || total == 6891);                           /* 344.53 frames/s, no drift */
    assert(pacer_due(&pc, 0) == 0);
}
static void test_player(void) {
    Player p; unsigned a; uint8_t f[200]; size_t n;
    player_init(&p, 3);
    assert(player_cmd(&p, PC_NEXT) & PA_LOAD_TRACK && p.track == 1);
    p.track = 0;
    a = player_cmd(&p, PC_PLAY_PAUSE); assert(p.state == PL_CONNECTING && (a & PA_CONNECT));
    a = player_cmd(&p, PC_LINK_UP); assert(p.state == PL_STREAMING && (a & PA_START_STREAM));
    a = player_cmd(&p, PC_PLAY_PAUSE); assert(p.state == PL_PAUSED && (a & PA_SUSPEND));
    a = player_cmd(&p, PC_PLAY_PAUSE); assert(p.state == PL_STREAMING && (a & PA_START_STREAM));
    p.duration_ms = 1000; assert(player_advance(&p, 500) == -1 && player_advance(&p, 500) == PC_TRACK_END);
    a = player_cmd(&p, PC_TRACK_END); assert(p.track == 1 && p.pos_ms == 0 && (a & (PA_LOAD_TRACK | PA_START_STREAM)) == (PA_LOAD_TRACK | PA_START_STREAM));
    p.pos_ms = 5000; player_cmd(&p, PC_PREV); assert(p.track == 1 && p.pos_ms == 0);     /* restart before going back */
    player_cmd(&p, PC_PREV); assert(p.track == 0);
    p.track = 2; a = player_cmd(&p, PC_TRACK_END);                                  /* end of the list: it wraps to the first track and keeps streaming */
    assert(p.state == PL_STREAMING && p.track == 0 && p.pos_ms == 0 && (a & (PA_LOAD_TRACK | PA_START_STREAM)) == (PA_LOAD_TRACK | PA_START_STREAM) && !(a & PA_DISCONNECT));
    player_cmd(&p, PC_STOP); assert(p.state == PL_IDLE);
    assert(player_cmd(&p, PC_TRACK_END) == 0 && p.state == PL_IDLE);               /* a late end while idle changes nothing */
    a = player_cmd(&p, PC_PLAY_PAUSE); assert(p.state == PL_CONNECTING && (a & PA_LOAD_TRACK) && (a & PA_CONNECT));   /* Play starts the list again */
    a = player_cmd(&p, PC_LINK_FAIL); assert(p.state == PL_ERROR);
    player_cmd(&p, PC_STOP); a = player_cmd(&p, PC_PLAY_PAUSE); assert(p.state == PL_CONNECTING);
    a = player_cmd(&p, PC_LINK_FAIL); assert(p.state == PL_ERROR && (a & PA_PUSH_STATE));
    player_init(&p, 0); assert(player_cmd(&p, PC_PLAY_PAUSE) == 0 && p.state == PL_IDLE);

    player_init(&p, 3); a = player_cmd(&p, PC_CONNECT);
    assert((a & PA_CONNECT) && !p.want_play && p.state == PL_CONNECTING);
    player_cmd(&p, PC_PLAY_PAUSE); assert(p.want_play);
    player_cmd(&p, PC_PLAY_PAUSE); assert(!p.want_play);
    a = player_cmd(&p, PC_LINK_UP); assert(p.state == PL_PAUSED && !(a & PA_START_STREAM));
    p.state = PL_STREAMING; p.mode = PL_REPEAT_ONE; p.track = 2;
    a = player_cmd(&p, PC_TRACK_END); assert(p.track == 2 && (a & PA_LOAD_TRACK) && (a & PA_START_STREAM));
    p.mode = PL_SHUFFLE; { unsigned i, last; for (i = 0; i < 100; i++) { last = p.track; player_cmd(&p, PC_NEXT); assert(p.track < p.tracks && p.track != last); } }
    { unsigned last = p.track; assert(player_select(&p, 3) == 0 && p.track == last); }

    player_init(&p, 1); p.state = PL_STREAMING; p.pos_ms = 0x0102;
    n = pm_state(f, &p);
    assert(f[0] == 0x12 && f[1] == 3 && f[2] == 1 && f[3] == 3 && f[4] == 2 && f[5] == 0x02 && f[6] == 0x01 && f[13] == 3 && f[14] == 11 && n == 15 + 11);
    n = pm_meta(f, "Song", "Band", 61000);
    assert(f[0] == 0x11 && f[1] == 4 && f[2] == 1 && f[3] == (61000 & 0xFF) && f[11] == 2 && f[12] == 4 && !memcmp(f + 13, "Song", 4) && n > 17);
    { uint8_t k[] = { 4, 1, 2, 2, 1 }, bad[] = { 4, 1, 9, 2, 1 }, nx[] = { 4, 1, 4, 2, 1 };
      assert(pm_decode_key(k, 5) == PC_PLAY_PAUSE && pm_decode_key(nx, 5) == PC_NEXT && pm_decode_key(bad, 5) == -1 && pm_decode_key(k, 4) == -1); }
}
/* Ways out of a playing or paused player: link loss, Stop. Each ends in PL_IDLE (no stream, no 100 ms wake-ups, no stock
   controller ownership in the engine); link loss keeps the place so Play resumes without reloading the file. */
static void test_player_idle(void) {
    Player p; unsigned a; uint8_t f[64];
    /* link loss while streaming */
    player_init(&p, 3); player_select(&p, 1);
    player_cmd(&p, PC_PLAY_PAUSE); player_cmd(&p, PC_LINK_UP); assert(p.state == PL_STREAMING);
    p.pos_ms = 42000;
    a = player_cmd(&p, PC_LINK_DOWN);
    assert(p.state == PL_IDLE && p.track == 1 && p.pos_ms == 42000 && p.resume && !p.want_play && a == PA_PUSH_STATE);
    pm_state(f, &p); assert(f[3] == 1);                                           /* reported as stopped */
    assert(player_cmd(&p, PC_LINK_DOWN) == 0 && p.state == PL_IDLE);   /* idle stays idle */
    a = player_cmd(&p, PC_PLAY_PAUSE);                                            /* Play reconnects and resumes: no reload */
    assert(p.state == PL_CONNECTING && p.want_play && (a & PA_CONNECT) && !(a & PA_LOAD_TRACK) && p.pos_ms == 42000 && p.track == 1);
    a = player_cmd(&p, PC_LINK_FAIL); assert(p.state == PL_ERROR && p.resume);   /* a failed reconnect keeps the place too */
    a = player_cmd(&p, PC_CONNECT); assert(!(a & PA_LOAD_TRACK) && (a & PA_CONNECT));
    a = player_cmd(&p, PC_LINK_UP); assert(p.state == PL_PAUSED && !p.resume);
    /* link loss while paused */
    a = player_cmd(&p, PC_LINK_DOWN); assert(p.state == PL_IDLE && p.resume && p.pos_ms == 42000);
    /* choosing another track drops the place */
    a = player_select(&p, 2); assert((a & PA_LOAD_TRACK) && !p.resume && p.pos_ms == 0);
    p.resume = 1; a = player_cmd(&p, PC_NEXT); assert((a & PA_LOAD_TRACK) && !p.resume);
    /* Stop drops it as well */
    player_cmd(&p, PC_PLAY_PAUSE); player_cmd(&p, PC_LINK_UP); p.pos_ms = 9000;
    a = player_cmd(&p, PC_STOP); assert(p.state == PL_IDLE && !p.resume && p.pos_ms == 0 && (a & PA_DISCONNECT));

    /* a pause keeps the link and the state: nothing times it out */
    player_init(&p, 2);
    player_cmd(&p, PC_PLAY_PAUSE); player_cmd(&p, PC_LINK_UP); player_cmd(&p, PC_PLAY_PAUSE); assert(p.state == PL_PAUSED);
    player_cmd(&p, PC_CONNECT); assert(p.state == PL_PAUSED);
}
static void test_player_order(void) {
    Player p; uint8_t order[]={2,0}, bad[]={2,2}; unsigned i;
    player_init(&p,4); assert(!player_set_order(&p,bad,2)); assert(player_set_order(&p,order,2));
    player_select(&p,2); player_cmd(&p,PC_NEXT); assert(p.track==0);
    player_cmd(&p,PC_PREV); assert(p.track==2);
    p.mode=PL_SHUFFLE; for (i=0;i<50;i++) { player_cmd(&p,PC_NEXT); assert(p.track==0 || p.track==2); }
    p.mode=PL_REPEAT_ONE; p.state=PL_STREAMING; player_cmd(&p,PC_TRACK_END); assert(p.track==0 || p.track==2);
    assert(player_set_order(&p,0,0)); player_select(&p,0); player_cmd(&p,PC_NEXT); assert(p.track==1);
}
/* A fake sink: answers the initiator's commands. */
typedef struct { AvSrc *a; int sig_open, media_open, closed; uint8_t last[40]; unsigned last_n; int refuse_caps, no_sink, bad_caps; } Sink;
static int s_open_sig(void *c) { ((Sink *)c)->sig_open++; return 0; }
static int s_open_media(void *c) { ((Sink *)c)->media_open++; return 0; }
static void s_close(void *c) { ((Sink *)c)->closed++; }
static int s_send(void *c, const uint8_t *p, unsigned n) {
    Sink *s = (Sink *)c; uint8_t r[40]; AvHdr h; unsigned rn;
    memcpy(s->last, p, n); s->last_n = n;
    assert(av_parse_hdr(p, n, &h) == 0);
    if (h.msg != AV_CMD) return 0;                      /* our replies to its commands: no answer */
    r[0] = (uint8_t)(h.label << 4 | AV_ACCEPT); r[1] = h.sig; rn = 2;
    switch (h.sig) {
    case AV_DISCOVER: if (!s->no_sink) { r[rn++] = 4 << 2; r[rn++] = 0x08; } break;
    case AV_GET_CAPS:
        if (s->refuse_caps) { r[0] = (uint8_t)(h.label << 4 | AV_REJECT); r[rn++] = 0x31; break; }
        r[rn++] = 1; r[rn++] = 0; r[rn++] = 7; r[rn++] = 6; r[rn++] = 0; r[rn++] = 0;
        r[rn++] = s->bad_caps ? SBC_F48000 | SBC_CM_JOINT : 0x3F; r[rn++] = 0xFF; r[rn++] = 2; r[rn++] = 53; break;
    default: break;
    }
    avs_sig_rx(s->a, r, rn);
    return 0;
}
static const AvsIo sink_io = { s_open_sig, s_open_media, s_send, s_close };
static void sink_reset(Sink *s, AvSrc *a) { memset(s, 0, sizeof *s); avs_init(a, &sink_io, s, 35); s->a = a; }
static void test_avsrc(void) {
    Sink s; AvSrc a; uint8_t sus[] = { 0x50, AV_SUSPEND, 0x10 }, dr[] = { 0x60, AV_DELAY_REPORT, 0x10, 0, 100 }, gc[] = { 0x70, AV_GET_CAPS, 0x10 };
    sink_reset(&s, &a);
    avs_connect(&a); assert(a.state == AS_SIG_OPENING && s.sig_open == 1);
    avs_sig_up(&a); assert(a.state == AS_MEDIA_OPENING && s.media_open == 1 && a.remote_seid == 4);
    avs_media_up(&a); assert(a.state == AS_READY);
    avs_start(&a); assert(a.state == AS_STREAMING);
    avs_sig_rx(&a, dr, 5); assert(a.state == AS_STREAMING && s.last[0] == 0x62);        /* delay report accepted */
    avs_sig_rx(&a, gc, 3); assert(s.last[0] == 0x71 && s.last[1] == AV_GET_CAPS);       /* unknown command: general reject */
    avs_sig_rx(&a, sus, 3); assert(a.state == AS_READY);                                  /* sink-initiated suspend */
    avs_start(&a); assert(a.state == AS_STREAMING);
    avs_suspend(&a); assert(a.state == AS_READY);
    avs_close(&a); assert(a.state == AS_IDLE && s.closed >= 1);
    sink_reset(&s, &a); s.refuse_caps = 1;                                                /* refused Get Capabilities: carry on */
    avs_connect(&a); avs_sig_up(&a); assert(a.state == AS_MEDIA_OPENING);
    sink_reset(&s, &a); s.bad_caps = 1;                                                   /* wrong sample rate */
    avs_connect(&a); avs_sig_up(&a); assert(a.state == AS_FAILED && a.error == AE_CAPS && s.closed == 1);
    avs_set_stream(&a, 35, 48000); a.state = AS_IDLE;                                     /* an Opus session on the same 48 kHz-only sink goes through (opusengine_test.c has the rest) */
    avs_connect(&a); avs_sig_up(&a); assert(a.state == AS_MEDIA_OPENING);
    sink_reset(&s, &a); s.no_sink = 1;
    avs_connect(&a); avs_sig_up(&a); assert(a.state == AS_FAILED && a.error == AE_NO_SINK);
    sink_reset(&s, &a);                                                                   /* timeout, retry, link loss */
    avs_connect(&a); avs_tick(&a, 29000); assert(a.state == AS_SIG_OPENING); avs_tick(&a, 1000); assert(a.state == AS_FAILED && a.error == AE_TIMEOUT);
    avs_connect(&a); assert(a.state == AS_SIG_OPENING && a.error == AE_NONE);
    avs_link_down(&a); assert(a.state == AS_FAILED && a.error == AE_SIG_FAILED);
    sink_reset(&s, &a);
    avs_connect(&a); avs_sig_up(&a); avs_media_up(&a); avs_link_down(&a); assert(a.state == AS_FAILED && a.error == AE_LINK_LOST);
}
/* Fake headphone (AVRCP target): records what the band sends; hp_answer replies to the last command like a real TG would. */
typedef struct { int opened, closed, sent, abs, silent, keys, last_key; unsigned vol; uint8_t last[AVR_MAX_PDU], prev[AVR_MAX_PDU]; unsigned last_n; } Hp;
static int h_open(void *c) { ((Hp *)c)->opened++; return 0; }
static void h_close(void *c) { ((Hp *)c)->closed++; }
static int h_send(void *c, const uint8_t *p, unsigned n) {
    Hp *h = (Hp *)c; assert(n <= AVR_MAX_PDU);
    memcpy(h->prev, h->last, sizeof h->prev); memcpy(h->last, p, n); h->last_n = n; h->sent++; return 0;
}
static void h_key(void *c, unsigned k) { ((Hp *)c)->keys++; ((Hp *)c)->last_key = (int)k; }
static const ArIo hp_io = { h_open, h_send, h_close, h_key };
static unsigned hp_vendor_resp(uint8_t *o, unsigned label, unsigned ctype, unsigned pdu, const uint8_t *par, unsigned plen) {
    unsigned n = avr_vendor(o, label, ctype, pdu, par, plen); o[0] |= 2; return n;
}
static void hp_answer(Hp *h, AvRc *a) {
    uint8_t o[AVR_MAX_PDU]; AvrMsg m; unsigned pdu, plen, n = 0; const uint8_t *par;
    assert(avr_parse(h->last, h->last_n, &m) == 0 && !m.is_resp);
    if (h->silent) return;
    if (m.opcode == AVC_OP_PASS) { n = avr_avc(o, m.label, 1, AVC_ACCEPTED, AVC_PANEL, AVC_OP_PASS); o[n++] = m.op[0]; o[n++] = 0; }
    else {
        assert(avr_vendor_body(&m, &pdu, &par, &plen) == 0);
        if (!h->abs) { memcpy(o, h->last, h->last_n); n = h->last_n; o[0] |= 2; o[3] = AVC_NOT_IMPLEMENTED; }
        else if (pdu == AVR_PDU_GET_CAPS) { uint8_t r[] = { AVR_CAP_EVENTS, 3, 0x01, 0x02, AVR_EV_VOLUME }; n = hp_vendor_resp(o, m.label, AVC_STABLE, pdu, r, 5); }
        else if (pdu == AVR_PDU_REGISTER) { uint8_t r[2]; r[0] = AVR_EV_VOLUME; r[1] = (uint8_t)h->vol; n = hp_vendor_resp(o, m.label, AVC_INTERIM, pdu, r, 2); }
        else if (pdu == AVR_PDU_SET_ABS_VOL) { uint8_t r[1]; h->vol = par[0] & 0x7F; r[0] = (uint8_t)h->vol; n = hp_vendor_resp(o, m.label, AVC_ACCEPTED, pdu, r, 1); }
    }
    avr_rx(a, o, n);
}
static void test_avrcp_frames(void) {
    uint8_t o[AVR_MAX_PDU]; AvrMsg m; unsigned pdu, plen; const uint8_t *par;
    uint8_t caps[] = { 3, 2, 0x01, AVR_EV_VOLUME }, nocaps[] = { 3, 2, 0x01, 0x02 };
    assert(avr_pass(o, 5, AVR_KEY_VOL_UP, 0) == 8);
    assert(o[0] == 0x50 && o[1] == 0x11 && o[2] == 0x0E && o[3] == AVC_CONTROL && o[4] == 0x48 && o[5] == 0x7C && o[6] == 0x41 && o[7] == 0);
    assert(avr_pass(o, 5, AVR_KEY_VOL_DOWN, 1) == 8 && o[6] == 0xC2);
    assert(avr_get_caps(o, 1) == 14 && o[3] == AVC_STATUS && o[5] == 0 && o[6] == 0x00 && o[7] == 0x19 && o[8] == 0x58);
    assert(o[9] == 0x10 && o[10] == 0 && o[11] == 0 && o[12] == 1 && o[13] == 3);
    assert(avr_register_volume(o, 2) == 18 && o[3] == AVC_NOTIFY && o[9] == 0x31 && o[12] == 5 && o[13] == 0x0D && o[17] == 0);
    assert(avr_set_abs_volume(o, 3, 0x80 | 100) == 14 && o[3] == AVC_CONTROL && o[9] == 0x50 && o[13] == 100);
    assert(avr_parse(o, 14, &m) == 0 && m.label == 3 && !m.is_resp && m.opcode == AVC_OP_VENDOR && m.op_n == 8);
    assert(avr_vendor_body(&m, &pdu, &par, &plen) == 0 && pdu == 0x50 && plen == 1 && par[0] == 100);
    m.op_n = 7; assert(avr_vendor_body(&m, &pdu, &par, &plen) == -1);        /* the length says 1 parameter byte, none present */
    o[1] = 0x11; o[2] = 0x0F; assert(avr_parse(o, 14, &m) == -3 && m.bad_pid);
    o[0] = 0x34; assert(avr_parse(o, 14, &m) == -2);                          /* start packet of a fragmented message */
    assert(avr_parse(o, 2, &m) == -1);
    assert(avr_caps_has_volume(caps, 4) && !avr_caps_has_volume(nocaps, 4) && !avr_caps_has_volume(caps, 1));
    caps[1] = 9; assert(avr_caps_has_volume(caps, 4));                        /* count larger than the data: clamped */
    assert(avr_pct(0) == 0 && avr_pct(127) == 100 && avr_pct(64) == 50 && avr_pct(0xFF) == 0);
}
static void hp_reset(Hp *h, AvRc *a, int abs, unsigned vol) { memset(h, 0, sizeof *h); h->abs = abs; h->vol = vol; avr_init(a, &hp_io, h); }
static void test_avrcp_absolute(void) {
    Hp h; AvRc a; uint8_t o[AVR_MAX_PDU], k[8]; unsigned n; int before;
    hp_reset(&h, &a, 1, 64);
    assert(avr_level_pct(&a) == -1 && !avr_can_step(&a));
    avr_connect(&a); assert(a.state == AR_OPENING && h.opened == 1);
    avr_chan_up(&a); assert(a.state == AR_CAPS && h.last[9] == AVR_PDU_GET_CAPS);
    hp_answer(&h, &a); assert(a.state == AR_REGISTER && h.last[9] == AVR_PDU_REGISTER);
    hp_answer(&h, &a); assert(a.state == AR_READY && a.mode == AR_MODE_ABSOLUTE && a.volume == 64 && a.ntf_live);
    assert(avr_level_pct(&a) == 50 && avr_can_step(&a));
    avr_step(&a, 1); assert(h.last[9] == AVR_PDU_SET_ABS_VOL && h.last[13] == 72 && a.cmd == AC_SET_VOL);
    avr_step(&a, 1); avr_step(&a, 1); assert(h.sent == 3 && a.want == 88 && avr_level_pct(&a) == 69);   /* coalesced while one is outstanding */
    hp_answer(&h, &a); assert(a.volume == 72 && h.sent == 4 && h.last[13] == 88);
    hp_answer(&h, &a); assert(a.volume == 88 && a.cmd == AC_NONE && h.sent == 4);
    avr_set_volume(&a, 200); hp_answer(&h, &a); assert(a.volume == 127 && h.sent == 5);
    avr_step(&a, 1); assert(h.sent == 5);                                       /* already at the top: nothing sent */
    avr_set_volume(&a, 3); hp_answer(&h, &a); avr_step(&a, -1); hp_answer(&h, &a); assert(a.volume == 0 && h.sent == 7);
    /* the user pressed the headphone's own button: CHANGED, then the band re-registers */
    { uint8_t r[] = { AVR_EV_VOLUME, 40 }; n = hp_vendor_resp(o, a.ntf_label, AVC_CHANGED, AVR_PDU_REGISTER, r, 2); }
    avr_rx(&a, o, n); assert(a.volume == 40 && h.last[9] == AVR_PDU_REGISTER && a.cmd == AC_REGISTER && !a.ntf_live);
    h.vol = 40; hp_answer(&h, &a); assert(a.ntf_live && a.cmd == AC_NONE && a.volume == 40);
    /* a stale response (wrong label) is ignored; no answer at all drops the command */
    avr_step(&a, 1); { uint8_t r[] = { 5 }; n = hp_vendor_resp(o, (a.cmd_label + 1u) & 15u, AVC_ACCEPTED, AVR_PDU_SET_ABS_VOL, r, 1); }
    avr_rx(&a, o, n); assert(a.volume == 40 && a.cmd == AC_SET_VOL);
    avr_tick(&a, AVR_CMD_TIMEOUT_MS); assert(a.cmd == AC_NONE && a.state == AR_READY && a.volume == 40);
    /* the headphone's volume key arriving as passthrough is accepted and applied as an absolute level */
    before = h.sent; avr_pass(k, 9, AVR_KEY_VOL_UP, 0); avr_rx(&a, k, 8);
    assert(h.sent == before + 2 && h.prev[0] == 0x92 && h.prev[3] == AVC_ACCEPTED && h.prev[6] == 0x41);
    assert(h.last[9] == AVR_PDU_SET_ABS_VOL && h.last[13] == 48 && h.keys == 0);
    hp_answer(&h, &a); assert(a.volume == 48);
    avr_pass(k, 10, AVR_KEY_PLAY, 0); avr_rx(&a, k, 8); assert(h.keys == 1 && h.last_key == AVR_KEY_PLAY);
    avr_pass(k, 11, AVR_KEY_PLAY, 1); avr_rx(&a, k, 8); assert(h.keys == 1 && h.last[6] == 0xC4);   /* release: answered, not reported */
    avr_link_down(&a); assert(a.state == AR_FAILED && a.error == ARE_LINK_LOST && a.volume == AVR_VOL_UNKNOWN && h.closed == 1);
    assert(avr_level_pct(&a) == -1 && !avr_can_step(&a));
}
static void test_avrcp_passthrough(void) {
    Hp h; AvRc a; int i;
    hp_reset(&h, &a, 0, 0);                                                     /* no Absolute Volume: NOT IMPLEMENTED to GetCapabilities */
    avr_connect(&a); avr_chan_up(&a); hp_answer(&h, &a);
    assert(a.state == AR_READY && a.mode == AR_MODE_PASSTHROUGH && avr_can_step(&a) && avr_level_pct(&a) == -1);
    avr_set_volume(&a, 50); assert(h.sent == 1);                                /* an absolute level needs Absolute Volume */
    avr_step(&a, 1); assert(h.sent == 2 && h.last[5] == 0x7C && h.last[6] == 0x41);
    avr_step(&a, -1); avr_step(&a, -1); assert(h.sent == 2 && a.steps == -2);
    hp_answer(&h, &a); assert(h.last[6] == 0xC1 && a.cmd == AC_RELEASE);       /* the release follows the press */
    hp_answer(&h, &a); assert(h.last[6] == 0x42);
    avr_tick(&a, AVR_CMD_TIMEOUT_MS); assert(h.last[6] == 0xC2);              /* no answer to the press: release anyway */
    hp_answer(&h, &a); assert(h.last[6] == 0x42); hp_answer(&h, &a); hp_answer(&h, &a);
    assert(a.steps == 0 && a.cmd == AC_NONE && h.sent == 7);
    for (i = 0; i < 9; i++) avr_step(&a, 1);
    assert(a.steps == 4 && h.sent == 8);                                        /* capped queue; the first press is already out */
    /* silent headphone: GetCapabilities times out into passthrough */
    hp_reset(&h, &a, 1, 30); h.silent = 1;
    avr_connect(&a); avr_chan_up(&a); avr_tick(&a, AVR_CMD_TIMEOUT_MS - 1); assert(a.state == AR_CAPS);
    avr_tick(&a, 1); assert(a.state == AR_READY && a.mode == AR_MODE_PASSTHROUGH);
    /* RegisterNotification rejected: passthrough */
    hp_reset(&h, &a, 1, 30); avr_connect(&a); avr_chan_up(&a); hp_answer(&h, &a); assert(a.state == AR_REGISTER);
    { uint8_t o[AVR_MAX_PDU]; memcpy(o, h.last, h.last_n); o[0] |= 2; o[3] = AVC_REJECTED; avr_rx(&a, o, h.last_n); }
    assert(a.state == AR_READY && a.mode == AR_MODE_PASSTHROUGH);
}
static void test_avrcp_link(void) {
    Hp h; AvRc a; uint8_t o[AVR_MAX_PDU], big[100]; unsigned n;
    hp_reset(&h, &a, 1, 30);
    avr_connect(&a); avr_link_down(&a); assert(a.state == AR_RETRY_WAIT && h.closed == 0);   /* refused once: retry */
    avr_tick(&a, AVR_RETRY_MS); assert(a.state == AR_OPENING && h.opened == 2);
    avr_link_down(&a); assert(a.state == AR_FAILED && a.error == ARE_OPEN_FAILED && h.closed == 1);
    avr_connect(&a); assert(a.state == AR_OPENING && h.opened == 3 && a.error == ARE_NONE);
    avr_tick(&a, AVR_OPEN_TIMEOUT_MS); assert(a.state == AR_FAILED && a.error == ARE_TIMEOUT);
    avr_connect(&a); avr_chan_up(&a); hp_answer(&h, &a); hp_answer(&h, &a); assert(a.state == AR_READY);
    /* commands from the headphone that we do not serve, a foreign profile, unit info */
    n = avr_get_caps(o, 7); avr_rx(&a, o, n); assert(h.last[0] == 0x72 && h.last[3] == AVC_NOT_IMPLEMENTED && h.last_n == n && h.last[9] == 0x10);
    o[1] = 0x11; o[2] = 0x0C; avr_rx(&a, o, n); assert(h.last_n == 3 && h.last[0] == 0x73 && h.last[2] == 0x0C);
    n = avr_avc(o, 4, 0, AVC_STATUS, 0xFF, AVC_OP_UNIT_INFO); o[n++] = 0xFF; avr_rx(&a, o, n);
    assert(h.last[0] == 0x42 && h.last[3] == AVC_STABLE && h.last[5] == 0x30 && h.last[7] == 0x48 && h.last_n == 11);
    memset(big, 0, sizeof big); avr_avc(big, 1, 0, AVC_CONTROL, AVC_PANEL, 0x55); avr_rx(&a, big, sizeof big);
    assert(h.last_n == 6 && h.last[3] == AVC_NOT_IMPLEMENTED);
    avr_rx(&a, o, 2);                                                            /* runt: ignored */
    avr_close(&a); assert(a.state == AR_IDLE && a.mode == AR_MODE_NONE);
    n = h.sent; avr_rx(&a, o, 11); avr_step(&a, 1); avr_link_down(&a); assert(a.state == AR_IDLE && (unsigned)h.sent == n);   /* inert while closed */
}
/* The music_app.c glue, modelled: one AvSrc (fake sink) and one AvRc (fake headphone) side by side, the headphone's keys pushed into an
   MsvQueue (Engine.keys) and mapped with msv_key_op, volume taps as MO_VOL_* reaching avr_step. AVRCP failures must leave the stream alone. */
typedef struct { Hp h; MsvQueue keys; int fail_send; } Glue;
static int g_open(void *c) { return h_open(&((Glue *)c)->h); }
static void g_close(void *c) { h_close(&((Glue *)c)->h); }
static int g_send(void *c, const uint8_t *p, unsigned n) { Glue *g = (Glue *)c; return g->fail_send ? 1 : h_send(&g->h, p, n); }
static void g_key(void *c, unsigned k) { msvq_push(&((Glue *)c)->keys, k, 0); }
static const ArIo glue_io = { g_open, g_send, g_close, g_key };
static void glue_vol(AvRc *a, unsigned op) { if (a->state == AR_READY) avr_step(a, op == MO_VOL_UP ? 1 : -1); }   /* eng_cmd + bt_vol */
static void test_avrcp_glue(void) {
    Sink s; AvSrc av; Glue g; AvRc a; uint8_t k[8]; unsigned op, arg, i;
    /* the key codes msv_key_op names are the AVRCP ones */
    assert(msv_key_op(AVR_KEY_PLAY, 0) == MO_PLAY_PAUSE && msv_key_op(AVR_KEY_PLAY, 1) == MO_NONE);
    assert(msv_key_op(AVR_KEY_PAUSE, 1) == MO_PLAY_PAUSE && msv_key_op(AVR_KEY_PAUSE, 0) == MO_NONE);
    assert(msv_key_op(AVR_KEY_STOP, 1) == MO_PLAY_PAUSE && msv_key_op(AVR_KEY_STOP, 0) == MO_NONE);
    assert(msv_key_op(AVR_KEY_FORWARD, 0) == MO_NEXT && msv_key_op(AVR_KEY_BACKWARD, 1) == MO_PREV);
    assert(msv_key_op(AVR_KEY_VOL_UP, 1) == MO_NONE && msv_key_op(AVR_KEY_VOL_DOWN, 0) == MO_NONE && msv_key_op(0x7F, 1) == MO_NONE);
    /* stream up, then AVRCP after the media channel */
    sink_reset(&s, &av); av.state = AS_STREAMING;                              /* the AVDTP path is covered by test_avsrc */
    memset(&g, 0, sizeof g); g.h.abs = 1; g.h.vol = 100; avr_init(&a, &glue_io, &g);
    glue_vol(&a, MO_VOL_UP); assert(a.state == AR_IDLE && g.h.sent == 0);       /* before the channel: the tap is dropped */
    avr_connect(&a); avr_chan_up(&a); hp_answer(&g.h, &a); hp_answer(&g.h, &a);
    assert(a.state == AR_READY && a.mode == AR_MODE_ABSOLUTE && avr_level_pct(&a) == 79);
    glue_vol(&a, MO_VOL_DOWN); assert(g.h.last[13] == 92); hp_answer(&g.h, &a); assert(a.volume == 92);
    /* headphone buttons reach the engine queue in order; releases do not */
    avr_pass(k, 1, AVR_KEY_PAUSE, 0); avr_rx(&a, k, 8); avr_pass(k, 2, AVR_KEY_PAUSE, 1); avr_rx(&a, k, 8);
    avr_pass(k, 3, AVR_KEY_FORWARD, 0); avr_rx(&a, k, 8);
    assert(msvq_pop(&g.keys, &op, &arg) && msv_key_op(op, 1) == MO_PLAY_PAUSE);
    assert(msvq_pop(&g.keys, &op, &arg) && msv_key_op(op, 0) == MO_NEXT && !msvq_pop(&g.keys, &op, &arg));
    for (i = 0; i < MSV_Q + 3u; i++) { avr_pass(k, i & 15u, AVR_KEY_FORWARD, 0); avr_rx(&a, k, 8); }   /* a full queue drops, never blocks */
    for (i = 0; msvq_pop(&g.keys, &op, &arg); i++) { }
    assert(i == MSV_Q);
    /* a failed send (rc_h already gone) fails AVRCP only */
    g.fail_send = 1; glue_vol(&a, MO_VOL_UP);
    assert(a.state == AR_FAILED && a.error == ARE_LINK_LOST && g.h.closed == 1 && avr_level_pct(&a) == -1 && !avr_can_step(&a));
    assert(av.state == AS_STREAMING && s.closed == 0);
    /* channel refused twice (open retried once): the stream is untouched, a later media open may try again */
    g.fail_send = 0; avr_connect(&a); avr_link_down(&a); avr_tick(&a, AVR_RETRY_MS); avr_link_down(&a);
    assert(a.state == AR_FAILED && a.error == ARE_OPEN_FAILED && av.state == AS_STREAMING && s.closed == 0);
    /* the stream's teardown (io_close) closes AVRCP too */
    avr_connect(&a); avr_chan_up(&a); assert(a.state == AR_CAPS);
    avs_close(&av); avr_close(&a); assert(a.state == AR_IDLE && g.h.closed == 3);
}
int main(void) { test_sbc(); test_file(); test_avdtp(); test_rtp(); test_player(); test_player_idle(); test_player_order(); test_avsrc(); test_avrcp_frames(); test_avrcp_absolute(); test_avrcp_passthrough(); test_avrcp_link(); test_avrcp_glue(); puts("btaudio_test ok"); return 0; }
