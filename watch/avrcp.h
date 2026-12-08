/* AVRCP volume control from the A2DP source (docs/music-avrcp.md, "Headphone volume"). Header-only, C99, no libc, no allocation,
   32-bit maths only. Pure: the glue opens AVCTP (L2CAP PSM 0x17) to the headphone and feeds received PDUs and channel events in.
   Roles (AVRCP 1.4+): for volume the band is the CONTROLLER (CT) and the headphone the TARGET (TG, category 2).
   - Absolute Volume: GetCapabilities(EventsSupported) -> if EVENT_VOLUME_CHANGED (0x0D) is listed, RegisterNotification(0x0D)
     (the INTERIM reply carries the headphone's current level, 0..127) and SetAbsoluteVolume (PDU 0x50) to change it; every
     CHANGED notification (the user pressed the headphone's own buttons) updates the level and is re-registered.
   - Fallback: PASS THROUGH VOLUME_UP / VOLUME_DOWN (0x41/0x42, press then release); the level stays unknown.
   Commands the headphone sends to us (it is also a CT, for play/pause): passthrough is accepted and reported through io->key
   (volume keys are applied locally in Absolute Volume mode); UNIT/SUBUNIT INFO are answered; everything else is NOT IMPLEMENTED. */
#ifndef AVRCP_H
#define AVRCP_H
#include <stdint.h>

#define AVCTP_PSM 0x17u
#define AVRCP_PID 0x110Eu
/* AV/C command and response types */
enum { AVC_CONTROL = 0x0, AVC_STATUS = 0x1, AVC_NOTIFY = 0x3,
       AVC_NOT_IMPLEMENTED = 0x8, AVC_ACCEPTED = 0x9, AVC_REJECTED = 0xA, AVC_IN_TRANSITION = 0xB, AVC_STABLE = 0xC,
       AVC_CHANGED = 0xD, AVC_INTERIM = 0xF };
#define AVC_PANEL 0x48u                     /* subunit type 9 (panel) << 3, id 0 */
enum { AVC_OP_VENDOR = 0x00, AVC_OP_UNIT_INFO = 0x30, AVC_OP_SUBUNIT_INFO = 0x31, AVC_OP_PASS = 0x7C };
enum { AVR_KEY_VOL_UP = 0x41, AVR_KEY_VOL_DOWN = 0x42, AVR_KEY_PLAY = 0x44, AVR_KEY_STOP = 0x45, AVR_KEY_PAUSE = 0x46,
       AVR_KEY_FORWARD = 0x4B, AVR_KEY_BACKWARD = 0x4C };
enum { AVR_PDU_GET_CAPS = 0x10, AVR_PDU_REGISTER = 0x31, AVR_PDU_SET_ABS_VOL = 0x50 };
#define AVR_CAP_EVENTS 0x03u
#define AVR_EV_VOLUME 0x0Du
#define AVR_VOL_MAX 127u
#define AVR_VOL_UNKNOWN 0xFFu
#define AVR_VOL_STEP 8u                     /* 16 steps over 0..127, about 6 % each */
#define AVR_OPEN_TIMEOUT_MS 10000u
#define AVR_CMD_TIMEOUT_MS 1500u            /* longer than the spec's TG response limits (control 200 ms, status/notify 1 s) */
#define AVR_RETRY_MS 1500u
#define AVR_OPEN_TRIES 2u
#define AVR_MAX_PDU 64u                     /* the glue drops longer received PDUs; replies never exceed this */

/* ---------- framing: AVCTP header (3) + AV/C header (3) + operands ---------- */
static unsigned avr_avctp(uint8_t *o, unsigned label, unsigned is_resp, unsigned ipid) {
    o[0] = (uint8_t)((label & 15u) << 4 | (is_resp ? 2u : 0u) | (ipid ? 1u : 0u)); o[1] = (uint8_t)(AVRCP_PID >> 8); o[2] = (uint8_t)AVRCP_PID;
    return 3;
}
static unsigned avr_avc(uint8_t *o, unsigned label, unsigned is_resp, unsigned ctype, unsigned subunit, unsigned opcode) {
    unsigned n = avr_avctp(o, label, is_resp, 0);
    o[n++] = (uint8_t)(ctype & 15u); o[n++] = (uint8_t)subunit; o[n++] = (uint8_t)opcode; return n;
}
static unsigned avr_pass(uint8_t *o, unsigned label, unsigned key, unsigned released) {
    unsigned n = avr_avc(o, label, 0, AVC_CONTROL, AVC_PANEL, AVC_OP_PASS);
    o[n++] = (uint8_t)((released ? 0x80u : 0u) | (key & 0x7Fu)); o[n++] = 0; return n;
}
/* Vendor-dependent (Bluetooth SIG company 0x001958) single-packet command. */
static unsigned avr_vendor(uint8_t *o, unsigned label, unsigned ctype, unsigned pdu, const uint8_t *par, unsigned plen) {
    unsigned n = avr_avc(o, label, 0, ctype, AVC_PANEL, AVC_OP_VENDOR), i;
    o[n++] = 0x00; o[n++] = 0x19; o[n++] = 0x58; o[n++] = (uint8_t)pdu; o[n++] = 0; o[n++] = (uint8_t)(plen >> 8); o[n++] = (uint8_t)plen;
    for (i = 0; i < plen; i++) o[n++] = par[i];
    return n;
}
static unsigned avr_get_caps(uint8_t *o, unsigned label) { uint8_t p[1]; p[0] = AVR_CAP_EVENTS; return avr_vendor(o, label, AVC_STATUS, AVR_PDU_GET_CAPS, p, 1); }
static unsigned avr_register_volume(uint8_t *o, unsigned label) { uint8_t p[5]; p[0] = AVR_EV_VOLUME; p[1] = p[2] = p[3] = p[4] = 0; return avr_vendor(o, label, AVC_NOTIFY, AVR_PDU_REGISTER, p, 5); }
static unsigned avr_set_abs_volume(uint8_t *o, unsigned label, unsigned vol) { uint8_t p[1]; p[0] = (uint8_t)(vol & 0x7Fu); return avr_vendor(o, label, AVC_CONTROL, AVR_PDU_SET_ABS_VOL, p, 1); }

typedef struct { uint8_t label, is_resp, bad_pid, ctype, subunit, opcode; const uint8_t *op; unsigned op_n; } AvrMsg;
/* 0 = parsed; -1 = too short; -2 = fragmented AVCTP (not used by AVRCP control below 512 bytes: dropped);
   -3 = not AVRCP (bad_pid set, a command must be answered with IPID). */
static int avr_parse(const uint8_t *p, unsigned n, AvrMsg *m) {
    if (n < 3) return -1;
    m->label = (uint8_t)(p[0] >> 4); m->is_resp = (uint8_t)((p[0] >> 1) & 1u); m->bad_pid = 0; m->op = 0; m->op_n = 0;
    if (p[0] & 0x0Cu) return -2;
    if (((unsigned)p[1] << 8 | p[2]) != AVRCP_PID) { m->bad_pid = 1; return -3; }
    if (p[0] & 1u) return -1;                                  /* IPID: the peer rejected our profile id; nothing to parse */
    if (n < 6) return -1;
    m->ctype = (uint8_t)(p[3] & 15u); m->subunit = p[4]; m->opcode = p[5]; m->op = p + 6; m->op_n = n - 6;
    return 0;
}
/* Vendor-dependent body: 0 = BT SIG single packet with a consistent length; *par points at the parameters. */
static int avr_vendor_body(const AvrMsg *m, unsigned *pdu, const uint8_t **par, unsigned *plen) {
    const uint8_t *b = m->op; unsigned len;
    if (m->opcode != AVC_OP_VENDOR || m->op_n < 7) return -1;
    if (b[0] != 0x00 || b[1] != 0x19 || b[2] != 0x58 || (b[4] & 3u)) return -1;
    len = (unsigned)b[5] << 8 | b[6];
    if (7u + len > m->op_n) return -1;
    *pdu = b[3]; *par = b + 7; *plen = len; return 0;
}
/* GetCapabilities(EventsSupported) response: 1 if EVENT_VOLUME_CHANGED is listed. */
static int avr_caps_has_volume(const uint8_t *par, unsigned plen) {
    unsigned i, cnt;
    if (plen < 2 || par[0] != AVR_CAP_EVENTS) return 0;
    cnt = par[1]; if (2u + cnt > plen) cnt = plen - 2u;
    for (i = 0; i < cnt; i++) if (par[2 + i] == AVR_EV_VOLUME) return 1;
    return 0;
}
static unsigned avr_pct(unsigned vol) { return vol > AVR_VOL_MAX ? 0u : (vol * 100u + AVR_VOL_MAX / 2u) / AVR_VOL_MAX; }

/* ---------- controller state machine ---------- */
typedef enum { AR_IDLE, AR_OPENING, AR_RETRY_WAIT, AR_CAPS, AR_REGISTER, AR_READY, AR_FAILED } ArState;
typedef enum { AR_MODE_NONE, AR_MODE_ABSOLUTE, AR_MODE_PASSTHROUGH } ArMode;
enum { ARE_NONE, ARE_OPEN_FAILED, ARE_TIMEOUT, ARE_LINK_LOST };
/* what the single outstanding command is */
enum { AC_NONE, AC_CAPS, AC_REGISTER, AC_SET_VOL, AC_PRESS, AC_RELEASE };

typedef struct {
    int (*open)(void *ctx);                                   /* open AVCTP; result arrives as avr_chan_up / avr_link_down */
    int (*send)(void *ctx, const uint8_t *p, unsigned n);    /* 0 = sent */
    void (*close)(void *ctx);
    void (*key)(void *ctx, unsigned key);                     /* a button pressed on the headphone (may be NULL) */
} ArIo;
typedef struct {
    ArState state; ArMode mode; int error;
    uint8_t volume, want, sent_vol; /* headphone level 0..127 or AVR_VOL_UNKNOWN; want = level still to send (or UNKNOWN); sent_vol = level in flight */
    uint8_t label, cmd, cmd_label, cmd_key, ntf_label, ntf_live, need_register, tries;
    int steps;                     /* passthrough presses still to send: > 0 up, < 0 down */
    uint32_t waited_ms, cmd_ms;
    const ArIo *io; void *ctx;
} AvRc;

static void avr_init(AvRc *a, const ArIo *io, void *ctx) {
    /* field by field: a zeroing loop may be turned into a memset call, and the band image has no libc */
    a->state = AR_IDLE; a->mode = AR_MODE_NONE; a->error = ARE_NONE; a->volume = a->want = a->sent_vol = AVR_VOL_UNKNOWN;
    a->label = a->cmd = a->cmd_label = a->cmd_key = a->ntf_label = a->ntf_live = a->need_register = a->tries = 0;
    a->steps = 0; a->waited_ms = a->cmd_ms = 0; a->io = io; a->ctx = ctx;
}
static void avr_reset_link(AvRc *a) {
    a->mode = AR_MODE_NONE; a->volume = a->want = AVR_VOL_UNKNOWN; a->cmd = AC_NONE; a->ntf_live = 0; a->need_register = 0; a->steps = 0;
}
static void avr_fail(AvRc *a, int err) { if (a->state == AR_FAILED) return; a->state = AR_FAILED; a->error = err; avr_reset_link(a); a->io->close(a->ctx); }
static unsigned avr_next_label(AvRc *a) { a->label = (uint8_t)((a->label + 1u) & 15u); return a->label; }
static void avr_send_cmd(AvRc *a, unsigned kind, uint8_t *b, unsigned n) {
    a->cmd = (uint8_t)kind; a->cmd_label = (uint8_t)(b[0] >> 4); a->cmd_ms = 0;
    if (a->io->send(a->ctx, b, n)) avr_fail(a, ARE_LINK_LOST);
}
/* send the next queued thing if nothing is outstanding: re-registration first, then the newest wanted level, then passthrough */
static void avr_kick(AvRc *a) {
    uint8_t b[24];
    if (a->state != AR_READY || a->cmd != AC_NONE) return;
    if (a->mode == AR_MODE_ABSOLUTE) {
        if (a->need_register) { a->need_register = 0; a->ntf_label = (uint8_t)avr_next_label(a); avr_send_cmd(a, AC_REGISTER, b, avr_register_volume(b, a->ntf_label)); return; }
        if (a->want != AVR_VOL_UNKNOWN) { unsigned v = a->want; a->want = AVR_VOL_UNKNOWN; if (v != a->volume) { a->sent_vol = (uint8_t)v; avr_send_cmd(a, AC_SET_VOL, b, avr_set_abs_volume(b, avr_next_label(a), v)); } }
    } else if (a->mode == AR_MODE_PASSTHROUGH && a->steps) {
        a->cmd_key = (uint8_t)(a->steps > 0 ? AVR_KEY_VOL_UP : AVR_KEY_VOL_DOWN); a->steps += a->steps > 0 ? -1 : 1;
        avr_send_cmd(a, AC_PRESS, b, avr_pass(b, avr_next_label(a), a->cmd_key, 0));
    }
}
/* the level the user is heading for: queued, else in flight, else the headphone's */
static unsigned avr_target(const AvRc *a) { return a->want != AVR_VOL_UNKNOWN ? a->want : a->cmd == AC_SET_VOL ? a->sent_vol : a->volume; }
static void avr_ready(AvRc *a, ArMode mode) { a->state = AR_READY; a->mode = mode; a->cmd = AC_NONE; a->waited_ms = 0; avr_kick(a); }

/* user / glue entry points */
static void avr_connect(AvRc *a) {
    if (a->state != AR_IDLE && a->state != AR_FAILED) return;
    avr_reset_link(a); a->error = ARE_NONE; a->tries = 1; a->state = AR_OPENING; a->waited_ms = 0;
    if (a->io->open(a->ctx)) avr_fail(a, ARE_OPEN_FAILED);
}
static void avr_chan_up(AvRc *a) {
    uint8_t b[24];
    if (a->state != AR_OPENING) return;
    a->state = AR_CAPS; a->waited_ms = 0; avr_send_cmd(a, AC_CAPS, b, avr_get_caps(b, avr_next_label(a)));
}
static void avr_link_down(AvRc *a) {
    if (a->state == AR_IDLE || a->state == AR_FAILED || a->state == AR_RETRY_WAIT) return;
    if (a->state == AR_OPENING && a->tries < AVR_OPEN_TRIES) { a->state = AR_RETRY_WAIT; a->waited_ms = 0; return; }   /* the headphone may be opening AVCTP itself */
    avr_fail(a, a->state == AR_OPENING ? ARE_OPEN_FAILED : ARE_LINK_LOST);
}
static void avr_close(AvRc *a) { if (a->state == AR_IDLE) return; a->state = AR_IDLE; avr_reset_link(a); a->io->close(a->ctx); }
/* Absolute level 0..127 (ignored until the headphone's own level is known). */
static void avr_set_volume(AvRc *a, unsigned vol) {
    if (a->mode != AR_MODE_ABSOLUTE || a->volume == AVR_VOL_UNKNOWN) return;
    a->want = (uint8_t)(vol > AVR_VOL_MAX ? AVR_VOL_MAX : vol); avr_kick(a);
}
/* One step up (dir > 0) or down (dir < 0): a level change in Absolute Volume mode, a key press otherwise. */
static void avr_step(AvRc *a, int dir) {
    if (!dir || a->state != AR_READY) return;
    if (a->mode == AR_MODE_ABSOLUTE) {
        unsigned cur = avr_target(a);
        if (cur == AVR_VOL_UNKNOWN) return;
        if (dir > 0) avr_set_volume(a, cur + AVR_VOL_STEP > AVR_VOL_MAX ? AVR_VOL_MAX : cur + AVR_VOL_STEP);
        else avr_set_volume(a, cur < AVR_VOL_STEP ? 0u : cur - AVR_VOL_STEP);
    } else if (a->mode == AR_MODE_PASSTHROUGH) {
        if (dir > 0 && a->steps < 4) a->steps++; else if (dir < 0 && a->steps > -4) a->steps--;
        avr_kick(a);
    }
}
/* the outstanding command ended (reply, or timeout with ok = 0) */
static void avr_cmd_done(AvRc *a, unsigned kind, int ok) {
    uint8_t b[16];
    a->cmd = AC_NONE;
    switch (kind) {
    case AC_CAPS: if (!ok) avr_ready(a, AR_MODE_PASSTHROUGH); return;
    case AC_REGISTER: if (a->state == AR_REGISTER) { if (!ok) avr_ready(a, AR_MODE_PASSTHROUGH); return; } if (!ok) a->ntf_live = 0; break;
    case AC_PRESS: avr_send_cmd(a, AC_RELEASE, b, avr_pass(b, avr_next_label(a), a->cmd_key, 1)); return;   /* always release */
    default: break;
    }
    avr_kick(a);
}
static void avr_tick(AvRc *a, unsigned ms) {
    if (a->state == AR_OPENING) { a->waited_ms += ms; if (a->waited_ms >= AVR_OPEN_TIMEOUT_MS) avr_fail(a, ARE_TIMEOUT); return; }
    if (a->state == AR_RETRY_WAIT) {
        a->waited_ms += ms;
        if (a->waited_ms >= AVR_RETRY_MS) { a->tries++; a->state = AR_OPENING; a->waited_ms = 0; if (a->io->open(a->ctx)) avr_fail(a, ARE_OPEN_FAILED); }
        return;
    }
    if (a->cmd != AC_NONE) { a->cmd_ms += ms; if (a->cmd_ms >= AVR_CMD_TIMEOUT_MS) avr_cmd_done(a, a->cmd, 0); }
}

static void avr_on_response(AvRc *a, const AvrMsg *m) {
    unsigned pdu = 0, plen = 0, kind = a->cmd; const uint8_t *par = 0; int vend = avr_vendor_body(m, &pdu, &par, &plen) == 0;
    /* a notification for the live registration (INTERIM answers the register command, CHANGED comes later) */
    if (vend && pdu == AVR_PDU_REGISTER && m->label == a->ntf_label && plen >= 2 && par[0] == AVR_EV_VOLUME &&
        (m->ctype == AVC_INTERIM || m->ctype == AVC_CHANGED)) {
        a->volume = (uint8_t)(par[1] & 0x7Fu);
        if (m->ctype == AVC_CHANGED) {
            a->ntf_live = 0; a->need_register = 1;
            if (kind == AC_REGISTER && m->label == a->cmd_label) a->cmd = AC_NONE;
            if (a->state == AR_REGISTER) avr_ready(a, AR_MODE_ABSOLUTE); else avr_kick(a);
            return;
        }
        a->ntf_live = 1;
        if (kind == AC_REGISTER && m->label == a->cmd_label) {
            if (a->state == AR_REGISTER) { avr_ready(a, AR_MODE_ABSOLUTE); return; }
            avr_cmd_done(a, AC_REGISTER, 1);
        }
        return;
    }
    if (kind == AC_NONE || m->label != a->cmd_label) return;          /* stale or foreign */
    switch (kind) {
    case AC_CAPS:
        if (vend && pdu == AVR_PDU_GET_CAPS && m->ctype == AVC_STABLE && avr_caps_has_volume(par, plen)) {
            uint8_t b[24]; a->state = AR_REGISTER; a->ntf_label = (uint8_t)avr_next_label(a);
            avr_send_cmd(a, AC_REGISTER, b, avr_register_volume(b, a->ntf_label)); return;
        }
        avr_cmd_done(a, AC_CAPS, 0); return;
    case AC_REGISTER: avr_cmd_done(a, AC_REGISTER, 0); return;      /* anything but INTERIM/CHANGED: not supported */
    case AC_SET_VOL:
        if (vend && pdu == AVR_PDU_SET_ABS_VOL && m->ctype == AVC_ACCEPTED && plen >= 1) a->volume = (uint8_t)(par[0] & 0x7Fu);
        avr_cmd_done(a, AC_SET_VOL, m->ctype == AVC_ACCEPTED); return;
    case AC_PRESS: case AC_RELEASE:
        if (m->ctype == AVC_INTERIM) return;                             /* a TG may send INTERIM before ACCEPTED */
        avr_cmd_done(a, kind, m->ctype == AVC_ACCEPTED); return;
    default: return;
    }
}
/* A command from the headphone (it acts as CT for its own buttons). */
static void avr_on_command(AvRc *a, const AvrMsg *m, const uint8_t *p, unsigned n) {
    uint8_t o[AVR_MAX_PDU]; unsigned k, i;
    if (m->opcode == AVC_OP_UNIT_INFO || m->opcode == AVC_OP_SUBUNIT_INFO) {
        k = avr_avc(o, m->label, 1, AVC_STABLE, 0xFF, m->opcode);
        o[k++] = 0x07; o[k++] = AVC_PANEL; o[k++] = 0xFF; o[k++] = 0xFF; o[k++] = 0xFF;
        a->io->send(a->ctx, o, k); return;
    }
    if (m->opcode == AVC_OP_PASS && m->op_n >= 2) {
        unsigned key = m->op[0] & 0x7Fu, pressed = !(m->op[0] & 0x80u);
        k = avr_avc(o, m->label, 1, AVC_ACCEPTED, m->subunit, AVC_OP_PASS); o[k++] = m->op[0]; o[k++] = 0;
        a->io->send(a->ctx, o, k);
        if (!pressed) return;
        if (a->mode == AR_MODE_ABSOLUTE && (key == AVR_KEY_VOL_UP || key == AVR_KEY_VOL_DOWN)) avr_step(a, key == AVR_KEY_VOL_UP ? 1 : -1);
        else if (a->io->key) a->io->key(a->ctx, key);
        return;
    }
    /* echo with NOT IMPLEMENTED (vendor-dependent PDUs we do not serve: our capabilities, play status, notifications) */
    if (n > AVR_MAX_PDU) n = 6;
    for (i = 0; i < n; i++) o[i] = p[i];
    o[0] = (uint8_t)((m->label & 15u) << 4 | 2u); o[3] = AVC_NOT_IMPLEMENTED;
    a->io->send(a->ctx, o, n);
}
/* One received AVCTP PDU (the whole L2CAP payload). */
static void avr_rx(AvRc *a, const uint8_t *p, unsigned n) {
    AvrMsg m; int r;
    if (a->state != AR_CAPS && a->state != AR_REGISTER && a->state != AR_READY) return;
    r = avr_parse(p, n, &m);
    if (r == -3) { if (!m.is_resp) { uint8_t o[3]; avr_avctp(o, m.label, 1, 1); o[1] = p[1]; o[2] = p[2]; a->io->send(a->ctx, o, 3); } return; }
    if (r) return;
    if (m.is_resp) avr_on_response(a, &m); else avr_on_command(a, &m, p, n);
}
/* UI helpers */
static int avr_level_pct(const AvRc *a) { return a->state == AR_READY && a->mode == AR_MODE_ABSOLUTE && a->volume != AVR_VOL_UNKNOWN ? (int)avr_pct(avr_target(a)) : -1; }
static int avr_can_step(const AvRc *a) { return a->state == AR_READY && (a->mode == AR_MODE_PASSTHROUGH || (a->mode == AR_MODE_ABSOLUTE && a->volume != AVR_VOL_UNKNOWN)); }
#endif
