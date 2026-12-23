/* Photo (docs/photo-app.md): shows a phone camera picture on the band, and fires the phone camera's shutter through the stock
   Camera Remote protocol (camremote.h, docs/camera-remote.md).
   - Controls (grey boxes like the Map app's, drawn from boxes): timer (stopwatch icon and its value) top left, the picture icon top
     right (opens "Load cached" / "Load latest"), "-" and "+" left and right of the round shutter button at the bottom.
   - A size button between them cycles Auto (the companion's setting), Small, Normal, Large; the request ends in " 0".." 2" for the last three.
   - "Load latest" replies PF_REQUEST ("PHOTO") to the companion notice (transport.h). The companion picks the newest DCIM/Camera picture,
     turns a landscape one 90 degrees so it fills the portrait screen, fits it to the chosen size, JPEG-compresses it with an adaptive palette lookup and writes the next of the ten slot files photo0.bin .. photo9.bin, then the status photost.bin, all in PHOTO_DIR (watch/photodir.h: /user/appdata/photo, created at open; photofile.h has both layouts).
   - Opening Photo launches the phone camera (PROTO_CAM launch, as the stock Camera Remote does when it opens) and waits for the
     phone's "ready" on data topic 6; then a tap on Shoot starts the timer (Off, 3, 5, 10 s: the stock choices, "Timer" cycles them), counts down on the band, and then
     the stock shutter message goes out. The phone does not report the picture, so right after the shutter the app replies PF_REQUEST_NEW
     ("PHOTO NEW"): the companion answers only with a picture taken after that request (PF_E_NOT_NEW when none came in time).
     A tap on Shoot during the countdown cancels it. Leaving the app unsubscribes and sends the stock "close" message.
   - The band polls the 8-byte status four times a second while a request is open (like the Map app's route answer); a new sequence with
     PF_OK loads the newest slot file, checks its CRC and that it carries the same sequence, and draws it into one RGB565 frame shown by one lv_img.
     No answer within PH_REPLY_MS shows "No reply from phone".
   - Zoom: "-" and "+" (left and right of Shoot) step the shown picture through 1x (fitted to the screen), 2x and 4x around the screen
     centre; a drag pans it, clamped to its edges. Only the visible window is drawn into the frame, from the file's palette indices, which
     stay loaded while the picture is shown (no second frame). A large-box picture shows 2x2-averaged at 1x and its own pixels at 2x.
   - A tap on the picture (a release that moved less than TZ_TAP_SLOP, watch/tapzoom.h; a second tap within TZ_DTAP_MS zooms fully in, or back to 1x) hides or shows the controls. At 1x a right swipe leaves the app
     (the picture keeps GESTURE_BUBBLE); zoomed in, the picture keeps its swipes so a drag never closes the app.
   - Nothing is loaded on open. The picture button opens two buttons under it: "Load cached" shows the newest of the up to ten pictures kept from earlier requests; a tap anywhere outside the two buttons closes them. Two arrow buttons (previous below the timer, next below the picture button; only while a picture is shown) step through the kept pictures, older and newer,
     "Load latest" requests the newest picture from the phone (PF_REQUEST). Shoot starts the timer when the camera is ready;
     if launch failed, Shoot retries it.
   Memory: one RGB565 frame and one retained indexed image. During loading, one bounded compressed envelope and a decoder workspace
   are also live; the old indexed image is freed before the next image is loaded.
   Rules of an f3x app: no writable globals (all state in the app_malloc'd PhotoApp), no libc, no float. The topic callback has no user
   pointer, so it finds the state through the first child of the app window's screen (PhotoApp.magic checks it). */
#include "ui.h"
#include "transport.h"
#include "photofile.h"
#include "tapzoom.h"
#include "photocfg.h"
#include "photojpeg.h"
#include "camremote.h"

#define keep_screen_on()          F(0x2c224f2c, void, (void))()
#define lv_obj_invalidate(o)      F(0x2c2782a8, void, (lv_obj_t *))(o)          /* as watch/map_app.c */
#define lv_indev_get_point(i, p)  F(0x2c279310, void, (lv_indev_t *, void *))(i, p)   /* writes {i32 x, i32 y} */
#define lv_obj_get_child(o, i)    F(0x2c27afb0, lv_obj_t *, (lv_obj_t *, i32))(o, i)
#define FL_GESTURE_BUBBLE         (1u << 15)                                   /* as watch/map_app.c */
#define EV_PRESSING 2
#define EV_RELEASED 8
#define HOST_SCREEN (*(lv_obj_t **)(0x200fb4e4u + 0x10u * 0x30u + 0x10u))      /* the screen of the Hub's app window (id 0x10) */
#define OBJ_USER_DATA(o) (*(void **)((u8 *)(o) + 0x10))                        /* lv_obj_t.user_data, as the Hub uses it */

#define PH_MAGIC 0x50484f43u                    /* "PHOC" */
#define FRAME_BYTES (PF_W * PF_H * 2u)
#define GUARD_MS 800u                          /* the tap that opens the app can release on a button */
#define PH_REPLY_MS 90000u                     /* the companion may wait up to 15 s for a new picture, then sends up to 412 KB (BandLink allows 90 s) */
#define PH_POLL_MS 250u                        /* a local file read; the 1 s it had added up to a second to every transfer */
#define MSG_FAIL_MS 6000u
#define CAM_LAUNCH_MS 15000u                    /* no answer to the launch in this time: give up */
#define TICK_MS 40u
#define PACE_MS 50u                             /* a pan redraws at most this often */
#define BTN_GRAY 0x39c7                         /* the grey of the Map app's buttons */
#define MSG_Y 200
/* Touch areas: x0, y0, x1, y1 (screen pixels, x1 and y1 exclusive). Each reaches the screen edge or the middle of the gap to its neighbour; the lower two
   rows go down to the screen bottom, and the picture-stepping buttons extend 22 px (half their height) below their drawn box. */
#define NAV_Y 72                                /* the drawn top of the two picture-stepping buttons (44 px high) */
#define HIT_TMR   0, 0, 87, 62
#define HIT_RES   87, 0, 169, 62
#define HIT_BTN   169, 0, 256, 62
#define HIT_PREV  0, 62, 87, 138
#define HIT_NEXT  169, 62, 256, 138
#define MENU_TITLE_Y 62                         /* the load menu, laid out like the Map app's chooser: a title and two large rounded buttons, centred */
#define MENU_X 16
#define MENU_W 224
#define MENU_H 96
#define MENU_Y0 99                              /* drawn tops of "Load cached" and "Load latest" (12 px apart) */
#define MENU_Y1 (MENU_Y0 + MENU_H + 12)
#define HIT_CACHE 0, 88, 256, 202                /* reach the screen sides, 11 px above and into the middle of the gap */
#define HIT_NEW   0, 202, 256, 316
#define HIT_BOT_Y0 324
#define HIT_ZOUT  0, HIT_BOT_Y0, 84, SCREEN_H
#define HIT_ZIN   172, HIT_BOT_Y0, 256, SCREEN_H
#define HIT_SHOOT_X0 84
#define HIT_SHOOT_X1 172

enum { CAM_IDLE = 0, CAM_LAUNCHING, CAM_READY };

typedef struct {
    u32 magic;
    Icon dsc; Transport tr;
    u8 *pix, *file; PfImage im; PfView view;
    lv_obj_t *prev_v, *next_v, *zin_v, *zout_v, *anchor, *img, *btn, *res, *res_l, *prev, *next, *scrim, *m_title, *m_cache, *m_new, *shoot, *shoot_in, *zin, *zout, *tmr, *tmr_l, *box, *t1, *t2, *empty, *count;
    lv_timer_t *timer;
    u32 t_beat, t0, pending, t_req, t_poll, seq0, msg_until, msg_on, hidden, has_photo, has_src, dirty, t_draw;
    u32 newest, kept, cur;                                   /* the kept pictures (status file): newest slot, how many, shown one (0: newest) */
    u32 subscribed, launched, cam, cam_t, cam_ev, phone, menu, timer_i, counting, count_end, res_i;   /* res_i: 0 phone setting, 1 small, 2 normal, 3 large */
    i32 pt[2], down_x, down_y, last_x, last_y; u32 drift; TapState tap; u32 t_tap;
    char c1[TXT_MAX], c2[TXT_MAX], ct[TXT_MAX], ctm[TXT_MAX], cres[TXT_MAX], req[TXT_MAX];
} PhotoApp;

/* Buttons are drawn from boxes (no icon font on the band): a grey rounded box, with parts inside that pass touches to it. */
static lv_obj_t *part(lv_obj_t *parent, i32 x, i32 y, i32 w, i32 h, i32 radius, u32 color) {
    lv_obj_t *o = mk_box(parent, x, y, w, h, radius, color);
    lv_obj_clear_flag(o, FL_CLICKABLE);
    return o;
}
/* A button is an invisible clickable hit box (x0,y0)-(x1,y1) holding the drawn grey button (the visual box vx,vy,vw,vh, in screen coordinates). The hit
   boxes reach the screen edge or the middle of the gap to the next button, so a touch on the thin border around a button never falls through to the
   picture behind (a tap there hides the controls). *vis is the drawn button: icons and text go in it, and it is the one that is coloured. */
static lv_obj_t *hit_btn_r(lv_obj_t *root, i32 x0, i32 y0, i32 x1, i32 y1, i32 vx, i32 vy, i32 vw, i32 vh, i32 radius, void (*cb)(lv_event_t *), void *ud, lv_obj_t **vis) {
    lv_obj_t *hit = mk_box(root, x0, y0, x1 - x0, y1 - y0, 0, C_BLACK);
    set_bg_opa(hit, 0);
    lv_obj_add_event_cb(hit, cb, 0, ud);
    *vis = part(hit, vx - x0, vy - y0, vw, vh, radius, BTN_GRAY);
    return hit;
}
static lv_obj_t *hit_btn(lv_obj_t *root, i32 x0, i32 y0, i32 x1, i32 y1, i32 vx, i32 vy, i32 vw, i32 vh, void (*cb)(lv_event_t *), void *ud, lv_obj_t **vis) {
    return hit_btn_r(root, x0, y0, x1, y1, vx, vy, vw, vh, 100, cb, ud, vis);
}
/* a ring: a white disc with a grey disc inside it */
static void ring(lv_obj_t *parent, i32 x, i32 y, i32 d, i32 t) { part(parent, x, y, d, d, 100, C_WHITE); part(parent, x + t, y + t, d - 2 * t, d - 2 * t, 100, BTN_GRAY); }
/* stopwatch: ring, crown, hand */
static void icon_timer(lv_obj_t *b, i32 x, i32 y) {
    part(b, x + 7, y, 8, 3, 1, C_WHITE);
    ring(b, x, y + 4, 22, 2);
    part(b, x + 10, y + 9, 2, 8, 1, C_WHITE);
}
/* picture: frame, sun, hill (the hill is a disc cut by the frame's inside) */
static void icon_picture(lv_obj_t *b, i32 x, i32 y) {
    lv_obj_t *in;
    part(b, x, y, 28, 22, 5, C_WHITE);
    in = part(b, x + 2, y + 2, 24, 18, 3, BTN_GRAY);
    part(in, 14, 2, 5, 5, 100, C_WHITE);
    part(in, 1, 9, 16, 16, 100, C_WHITE);
    part(in, 11, 12, 16, 16, 100, C_WHITE);
}
/* arrow: a shaft and a head built from strips (no icon font); right: pointing right */
static void icon_arrow(lv_obj_t *b, i32 x, i32 y, int right) {
    i32 i;
    part(b, right ? x : x + 13, y + 8, 15, 4, 0, C_WHITE);
    for (i = 0; i < 5; i++) {
        i32 h = 2 + 4 * i;
        part(b, right ? x + 27 - 3 * i - 2 : x + 3 * i, y + 10 - h / 2, 3, h, 0, C_WHITE);
    }
}
static void sync_controls(PhotoApp *a) {
    lv_obj_t *const all[] = { a->btn, a->shoot, a->zin, a->zout, a->tmr, a->res };
    u32 i;
    for (i = 0; i < sizeof all / sizeof all[0]; i++) { if (a->hidden) lv_obj_add_flag(all[i], FL_HIDDEN); else lv_obj_clear_flag(all[i], FL_HIDDEN); }
    if (a->hidden) a->menu = 0;
    /* a control with nothing to do disappears: no older / newer picture kept, nothing to zoom or at the limit */
    if (!a->hidden && a->has_photo && a->cur + 1u < a->kept) lv_obj_clear_flag(a->prev, FL_HIDDEN); else lv_obj_add_flag(a->prev, FL_HIDDEN);
    if (!a->hidden && a->has_photo && !a->menu && a->cur > 0) lv_obj_clear_flag(a->next, FL_HIDDEN); else lv_obj_add_flag(a->next, FL_HIDDEN);
    if (a->hidden || !a->has_src || a->view.z <= 1u) lv_obj_add_flag(a->zout, FL_HIDDEN);
    if (a->hidden || !a->has_src || a->view.z >= PF_ZOOM_MAX) lv_obj_add_flag(a->zin, FL_HIDDEN);
    if (a->menu) lv_obj_clear_flag(a->scrim, FL_HIDDEN); else lv_obj_add_flag(a->scrim, FL_HIDDEN);
    if (a->menu) { lv_obj_clear_flag(a->m_title, FL_HIDDEN); lv_obj_clear_flag(a->m_cache, FL_HIDDEN); lv_obj_clear_flag(a->m_new, FL_HIDDEN); }
    else { lv_obj_add_flag(a->m_title, FL_HIDDEN); lv_obj_add_flag(a->m_cache, FL_HIDDEN); lv_obj_add_flag(a->m_new, FL_HIDDEN); }
    if (!a->hidden && a->msg_on) lv_obj_clear_flag(a->box, FL_HIDDEN); else lv_obj_add_flag(a->box, FL_HIDDEN);
}
/* ms 0: shown until replaced or cleared */
static void message(PhotoApp *a, const char *t1, const char *t2, u32 ms) {
    set_txt(a->t1, a->c1, t1); set_txt(a->t2, a->c2, t2);
    a->msg_on = 1; a->msg_until = ms ? lv_tick_get() + ms : 0; a->hidden = 0;
    sync_controls(a);
}
static void message_clear(PhotoApp *a) { a->msg_on = 0; a->msg_until = 0; sync_controls(a); }

/* ---- the picture: the view is drawn from the kept file; a zoomed picture keeps its swipes ---- */
static void redraw(PhotoApp *a) {
    if (!a->has_src) return;
    pf_draw_view(&a->im, &a->view, (pf_u16 *)a->pix);
    lv_obj_invalidate(a->img);
    a->dirty = 0; a->t_draw = lv_tick_get();
}
static void zoom_to(PhotoApp *a, u32 z) {
    if (!a->has_src || z < 1u || z > PF_ZOOM_MAX || z == a->view.z) return;
    pf_view_zoom(&a->view, z);
    if (z > 1u) lv_obj_clear_flag(a->img, FL_GESTURE_BUBBLE); else lv_obj_add_flag(a->img, FL_GESTURE_BUBBLE);
    redraw(a); sync_controls(a);
}
static void src_free(PhotoApp *a) {
    if (a->file) app_free(a->file);
    a->file = 0; a->has_src = 0; a->view.z = 1; lv_obj_add_flag(a->img, FL_GESTURE_BUBBLE);
}

/* the status file's sequence when it differs from seq0 (0 when unreadable or unchanged) and its code; every valid status also updates the kept-pictures fields */
static u32 status_read(PhotoApp *a, u32 seq0, u32 *code) {
    u8 raw[PF_STATUS_BYTES + 1u]; u32 n = 0, seq = 0, nw, ct; i32 fd = f_open(PF_STATUS_PATH, "r");
    if (fd >= 0) { i32 k = f_read(fd, raw, sizeof raw); if (k > 0) n = (u32)k; f_close(fd); }
    if (pf_status_slots(raw, n, &nw, &ct)) { a->newest = nw; a->kept = ct; if (a->cur >= ct) a->cur = ct ? ct - 1u : 0; }
    return n && pf_answer(raw, n, seq0, code, &seq) ? seq : 0;
}
/* a photo slot file, read in order (no seek): its 16-byte head gives the size, one block of exactly that size gets the rest, and one more byte must
   not follow. 1 when it is whole and (want != 0) carries sequence want; it is then shown fitted and kept as the zoom source. The picture
   shown before stays in the frame when the new one fails, but no longer zooms (its file was freed first). */
static int photo_load(PhotoApp *a, u32 want, u32 slot) {
    u8 head[PF_JPEG_HEADER]; u32 n = 0, size = 0; char path[PF_PATH_LEN]; i32 fd, k;
    u8 *b = 0, *out = 0, *work = 0; int ok = 0;
    pf_path(path, slot); fd = f_open(path, "r");
    if (fd < 0) return 0;
    while (n < sizeof head) { k = f_read(fd, head + n, sizeof head - n); if (k <= 0) break; n += (u32)k; }
    if (n == sizeof head) size = pf_jpeg_size(head, n);
    if (size && (!want || head[4] == want)) {
        src_free(a);
        b = (u8 *)app_malloc(size);
        if (b) {
            mcopy(b, head, sizeof head);
            while (n < size) { k = f_read(fd, b + n, size - n); if (k <= 0) break; n += (u32)k; }
            if (n == size && f_read(fd, head, 1u) > 0) n = 0;
        }
    }
    f_close(fd);
    if (b && n == size && pf_jpeg_ok(b, n)) {
        u32 decoded = PF_HEADER + pf_u16le(b + 6) * pf_u16le(b + 8);
        out = (u8 *)app_malloc(decoded);
        if (out) work = (u8 *)app_malloc(PF_JPEG_WORK_BYTES);
        if (out && work && pf_jpeg_decode_validated(b, n, out, work, &a->im)) { a->file = out; out = 0; ok = 1; }
    }
    if (work) app_free(work);
    if (out) app_free(out);
    if (b) app_free(b);
    if (ok) {
        a->has_src = 1; pf_view_fit(&a->view, &a->im, PF_W, PF_H); redraw(a);
        a->has_photo = 1; lv_obj_add_flag(a->empty, FL_HIDDEN);
    }
    sync_controls(a);
    return ok;
}

static void request(PhotoApp *a, u32 new_only) {
    u32 now = lv_tick_get(), c0 = 0, got;
    if (a->pending) return;
    if (!transport_open_ble(&a->tr, lv_tick_get()^(lv_tick_get()>>8))) { message(a, "Not enough memory", "Reopen the app", MSG_FAIL_MS); return; }
    got = status_read(a, 0, &c0); a->seq0 = got;                     /* the sequence now there: only a different one is the answer */
    { char *p = a->req; p = put(p, new_only ? PF_REQUEST_NEW : PF_REQUEST); if (a->res_i) { *p++ = ' '; *p++ = (char)('0' + a->res_i - 1u); *p = 0; } }   /* " 0".." 2": the picture size the band chose */
    if (transport_post_text(&a->tr, a->req)) {
        a->pending = 1; a->t_req = now; a->t_poll = now;
        if (!new_only) message(a, "Requesting photo...", "Waiting for phone", 0);
        else message(a, "Shutter sent", "Waiting for the photo", 0);
    }
    else if (a->tr.nt.why == NT_NO_PHONE) message(a, "Phone disconnected", "Reconnect the phone", MSG_FAIL_MS);
    else message(a, "Request failed", "Try again", MSG_FAIL_MS);
    transport_close(&a->tr);
}
static void poll(PhotoApp *a, u32 now) {
    u32 code = 0, seq;
    if (!a->pending || now - a->t_poll < PH_POLL_MS) return;
    a->t_poll = now;
    keep_screen_on();
    if (now - a->t_req >= PH_REPLY_MS) { a->pending = 0; message(a, pf_title(PF_E_TIMEOUT), pf_detail(PF_E_TIMEOUT), MSG_FAIL_MS); return; }
    seq = status_read(a, a->seq0, &code);
    if (!seq) return;
    a->pending = 0;
    if (code == PF_SAME) {                                        /* the newest camera picture is the newest kept one: show that slot */
        a->cur = 0;
        if (photo_load(a, 0, a->newest)) message_clear(a); else message(a, pf_title(PF_E_FILE), pf_detail(PF_E_FILE), MSG_FAIL_MS);
        return;
    }
    if (code != PF_OK) { message(a, pf_title(code), pf_detail(code), MSG_FAIL_MS); return; }
    a->cur = 0;
    if (photo_load(a, seq, a->newest)) message_clear(a);
    else message(a, pf_title(PF_E_FILE), pf_detail(PF_E_FILE), MSG_FAIL_MS);
}

/* ---- the phone camera (camremote.h) ---- */
static PhotoApp *anchor_app(lv_obj_t *o) {
    PhotoApp *a = o ? (PhotoApp *)OBJ_USER_DATA(o) : 0;
    return a && a->magic == PH_MAGIC ? a : 0;
}
/* data topic 6, on the UI task with the topic locked: decode, acknowledge as the stock window does, leave the rest to tick() */
static void cam_topic(const u8 *m) {
    lv_obj_t *scr = HOST_SCREEN, *c = scr ? lv_obj_get_child(scr, 0) : 0;
    PhotoApp *a = anchor_app(c);
    u32 ack = 0, ev;
    if (!a && c) a = anchor_app(lv_obj_get_child(c, 0));         /* the app inside a container of the Hub's own window */
    if (!a || !m) return;
    ev = cr_decode(m, &a->phone, &ack, a->cam == CAM_LAUNCHING);
    cr_send_ack(ack);
    if (ev) a->cam_ev = ev;
}
static void count_show(PhotoApp *a, u32 left_s) {
    char b[4]; putn(b, left_s, 1); set_txt(a->count, a->ct, b); lv_obj_clear_flag(a->count, FL_HIDDEN);
}
static void shoot(PhotoApp *a) {
    a->counting = 0; lv_obj_add_flag(a->count, FL_HIDDEN);
    if (!nt_fw_linked()) { a->cam = CAM_IDLE; message(a, "Phone disconnected", "Reconnect the phone", MSG_FAIL_MS); return; }
    cr_fw_take(); cr_fw_buzz();
    request(a, 1);
}
static void countdown(PhotoApp *a) {
    u32 s = cr_timer_s(a->timer_i);
    if (!s) { shoot(a); return; }
    a->counting = 1; a->count_end = lv_tick_get() + s * 1000u;
    message_clear(a); count_show(a, s);
}
static void cam_tick(PhotoApp *a, u32 now) {
    u32 ev = a->cam_ev; a->cam_ev = 0;
    if (ev == CR_EV_READY) {
        if (a->cam == CAM_LAUNCHING) message(a, "Camera ready", "Tap Shoot to take it", MSG_FAIL_MS);   /* the shutter is available once ready */
        a->cam = CAM_READY;
    } else if (ev) {
        a->cam = CAM_IDLE; a->counting = 0; lv_obj_add_flag(a->count, FL_HIDDEN);
        if (ev == CR_EV_LOCKED) message(a, "Unlock your phone", "to control its camera", MSG_FAIL_MS);
        else if (ev == CR_EV_CLOSED) message(a, "Camera closed", "on the phone", MSG_FAIL_MS);
        else message(a, "Can't open camera", "Check your phone", MSG_FAIL_MS);
    }
    if (a->cam == CAM_LAUNCHING) {
        keep_screen_on();
        if (now - a->cam_t >= CAM_LAUNCH_MS) { a->cam = CAM_IDLE; message(a, "No camera answer", "Check Camera Remote", MSG_FAIL_MS); }
    }
    if (a->counting) {
        i32 left = (i32)(a->count_end - now);
        keep_screen_on();
        if (left <= 0) shoot(a); else count_show(a, ((u32)left + 999u) / 1000u);
    }
}
/* PHOTO OPEN / PHOTO CLOSE / the heartbeat: tell the companion to keep (or drop) a warm band session for the transfers. Best effort, no answer.
   A notice that could not go out (no link, no companion notice) is tried again in 5 s. */
static void warm_notice(PhotoApp *a, const char *text) {
    Transport t; int ok = 0; fill8(&t, 0, sizeof t);
    if (nt_fw_linked()) { transport_open_ble(&t, lv_tick_get()^(lv_tick_get()>>8)); ok = transport_post_text(&t, text); transport_close(&t); }
    a->t_beat = lv_tick_get() - (ok ? 0u : PF_BEAT_MS - 5000u);
}
static void camera_launch(PhotoApp *a) {
    if (!nt_fw_linked()) { message(a, "Phone disconnected", "Reconnect the phone", MSG_FAIL_MS); return; }
    if (!a->subscribed) { cr_fw_subscribe(cam_topic); a->subscribed = 1; }
    a->phone = 0; a->cam = CAM_LAUNCHING; a->cam_t = lv_tick_get(); a->launched = 1;
    cr_fw_launch();
    message(a, "Opening camera...", "on the phone", 0);
}
/* The second tap of a double tap can land on a control the first tap just revealed: control clicks right after a picture tap are ignored. */
static int after_tap(const PhotoApp *a) { return a->t_tap && lv_tick_get() - a->t_tap < TZ_DTAP_MS; }
static void shoot_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - a->t0 < GUARD_MS || after_tap(a)) return;
    if (a->counting) { a->counting = 0; lv_obj_add_flag(a->count, FL_HIDDEN); message(a, "Timer cancelled", "", MSG_FAIL_MS); return; }
    if (a->pending || a->cam == CAM_LAUNCHING) return;
    if (!nt_fw_linked()) { message(a, "Phone disconnected", "Reconnect the phone", MSG_FAIL_MS); return; }
    if (a->cam == CAM_READY) { countdown(a); return; }
    camera_launch(a);
}
static void timer_label(PhotoApp *a) {
    char b[TXT_MAX], *p = b; u32 s = cr_timer_s(a->timer_i);
    if (s) { p = putn(p, s, 1); put(p, " s"); } else put(p, "Off");
    set_txt(a->tmr_l, a->ctm, b);
}
static void res_label(PhotoApp *a) {
    static const char *const names[] = { "Auto", "Small", "Normal", "Large" };
    set_txt(a->res_l, a->cres, names[a->res_i % 4u]);
}
/* The last timer and size choices, kept in PC_PATH (photocfg.h) so they survive closing the app. */
static void cfg_save(PhotoApp *a) {
    u8 raw[PC_BYTES]; i32 fd = f_open(PC_PATH, "w");
    if (fd < 0) return;
    pc_encode(raw, a->timer_i, a->res_i);
    f_write(fd, raw, PC_BYTES); f_close(fd);
}
static void cfg_load(PhotoApp *a) {
    u8 raw[PC_BYTES + 1u]; u32 n = 0, t, r; i32 fd = f_open(PC_PATH, "r");
    if (fd < 0) return;
    { i32 k = f_read(fd, raw, sizeof raw); if (k > 0) n = (u32)k; }
    f_close(fd);
    if (pc_parse(raw, n, CR_TIMERS, &t, &r)) { a->timer_i = t; a->res_i = r; }
}
static void res_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - a->t0 < GUARD_MS || after_tap(a) || a->counting) return;
    a->res_i = (a->res_i + 1u) % 4u; res_label(a); cfg_save(a);                 /* Auto (the companion's setting), Small, Normal, Large: sent with each request */
}
static void tmr_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - a->t0 < GUARD_MS || after_tap(a) || a->counting) return;
    a->timer_i = (a->timer_i + 1u) % CR_TIMERS; timer_label(a); cfg_save(a);
}
static void tick(lv_timer_t *t) {
    PhotoApp *a = (PhotoApp *)timer_user_data(t); u32 now = lv_tick_get();
    poll(a, now);
    cam_tick(a, now);
    if (now - a->t_beat >= PF_BEAT_MS && !a->pending) warm_notice(a, PF_OPEN);
    if (a->dirty && now - a->t_draw >= PACE_MS) redraw(a);
    if (a->msg_on && a->msg_until && (i32)(now - a->msg_until) >= 0) message_clear(a);
}
static void btn_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - a->t0 < GUARD_MS || after_tap(a) || a->counting) return;
    a->menu = !a->menu; sync_controls(a);                          /* the picture button opens or closes the two load buttons */
}
static void menu_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e); u32 c0 = 0;
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - a->t0 < GUARD_MS || after_tap(a) || a->counting) return;
    a->menu = 0;
    if (lv_event_get_target(e) == a->m_new) { sync_controls(a); request(a, 0); return; }
    if (a->pending) { sync_controls(a); return; }                  /* the answer to a request is on its way */
    status_read(a, 0, &c0);                                         /* the pictures kept by earlier requests */
    a->cur = 0;
    if (a->kept && photo_load(a, 0, a->newest)) message_clear(a);   /* the newest of them */
    else message(a, "No cached photo", "Tap Load latest", MSG_FAIL_MS);
}
static void scrim_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    a->menu = 0; sync_controls(a);                                 /* a tap anywhere outside the two load buttons closes them */
}
/* previous (older) and next (newer) of the kept pictures */
static void nav_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e); u32 to;
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - a->t0 < GUARD_MS || after_tap(a) || a->counting || a->pending) return;
    if (lv_event_get_target(e) == a->prev) { if (a->cur + 1u >= a->kept) return; to = a->cur + 1u; }
    else { if (!a->cur) return; to = a->cur - 1u; }
    a->cur = to; sync_controls(a);
    if (!photo_load(a, 0, pf_slot_at(a->newest, to))) message(a, pf_title(PF_E_FILE), pf_detail(PF_E_FILE), MSG_FAIL_MS);
}
static void zoom_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - a->t0 < GUARD_MS || after_tap(a)) return;
    if (lv_event_get_target(e) == a->zin) zoom_to(a, a->view.z * 2u); else zoom_to(a, a->view.z / 2u);
}
/* press, drag, release on the picture: a drag pans the zoomed picture, a release without movement toggles the controls */
static void img_ev(lv_event_t *e) {
    PhotoApp *a = (PhotoApp *)lv_event_get_user_data(e); u32 code = lv_event_get_code(e);
    if (code != EV_PRESSED && code != EV_PRESSING && code != EV_RELEASED) return;
    if (code == EV_RELEASED) {
        if (!a->drift && lv_tick_get() - a->t0 >= GUARD_MS && a->has_photo) {
            a->t_tap = lv_tick_get() | 1u; a->menu = 0; a->hidden = !a->hidden; sync_controls(a);      /* the first tap of a double tap toggles too; the second undoes it */
            if (tz_tap(&a->tap, lv_tick_get())) { a->hidden = !a->hidden; sync_controls(a); zoom_to(a, tz_target(a->view.z, PF_ZOOM_MAX)); }
        } else tz_break(&a->tap);
        if (a->dirty) redraw(a);                                  /* the last bit of a drag */
        return;
    }
    lv_indev_get_point(lv_indev_get_act(), a->pt);
    if (code == EV_PRESSED) { a->down_x = a->pt[0]; a->down_y = a->pt[1]; a->drift = 0; }
    else {
        i32 mx = a->pt[0] - a->down_x, my = a->pt[1] - a->down_y, dx = a->pt[0] - a->last_x, dy = a->pt[1] - a->last_y;
        if (tz_drag(mx, my)) a->drift = 1;
        if (a->drift && a->has_src && a->view.z > 1u && (dx || dy)) {
            i32 ox = a->view.ox, oy = a->view.oy;
            pf_view_pan(&a->view, dx, dy);
            if (ox != a->view.ox || oy != a->view.oy) a->dirty = 1;
        }
    }
    a->last_x = a->pt[0]; a->last_y = a->pt[1];
}

static void *photo_create(lv_obj_t *root) {
    PhotoApp *a = (PhotoApp *)app_malloc(sizeof(PhotoApp));
    lv_obj_t *vis;
    if (!a) return 0;
    fill8(a, 0, sizeof(PhotoApp));
    a->magic = PH_MAGIC; a->t0 = lv_tick_get(); a->timer_i = CR_TIMER_DEFAULT; a->view.z = 1;
    appdata_ensure(PHOTO_DIR);                                     /* before the first write; the companion cannot create the folder */
    cfg_load(a);
    a->anchor = lv_obj_create(root);                               /* first child of the root: how the topic callback finds this state */
    lv_obj_set_size(a->anchor, 1, 1); lv_obj_add_flag(a->anchor, FL_HIDDEN); OBJ_USER_DATA(a->anchor) = a;
    a->pix = (u8 *)app_malloc(FRAME_BYTES);
    if (!a->pix) { mk_text(root, 16, 180, SCREEN_W - 32, FT_SMALL, C_WHITE, ALIGN_CENTER, "Not enough memory"); return a; }
    fill8(a->pix, 0, FRAME_BYTES);
    a->dsc.hdr = 4u | (PF_W << 10) | (PF_H << 21); a->dsc.data_size = FRAME_BYTES; a->dsc.data = a->pix; a->dsc.pad = 0;   /* LV_IMG_CF_TRUE_COLOR */
    a->img = lv_img_create(root);
    lv_img_set_src(a->img, &a->dsc);
    lv_obj_set_pos(a->img, 0, 0);
    lv_obj_add_flag(a->img, FL_CLICKABLE); lv_obj_clear_flag(a->img, FL_SCROLLABLE);
    lv_obj_add_event_cb(a->img, img_ev, 0, a);
    a->empty = mk_text(root, 16, 120, SCREEN_W - 32, FT_SMALL, C_MUTED, ALIGN_CENTER, "No photo yet\nTap the picture button");
    a->count = mk_text(root, 0, 90, SCREEN_W, FT_HUGE, C_WHITE, ALIGN_CENTER, "0");
    lv_obj_add_flag(a->count, FL_HIDDEN);
    a->box = mk_box(root, 16, MSG_Y, SCREEN_W - 32, 66, 14, C_CARD);
    lv_obj_clear_flag(a->box, FL_CLICKABLE);
    a->t1 = mk_text(a->box, 0, 8, SCREEN_W - 32, FT_SMALL, C_WHITE, ALIGN_CENTER, "-");
    a->t2 = mk_text(a->box, 0, 38, SCREEN_W - 32, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_CENTER, "-");
    /* drawn button (x, y, w, h) and its touch area (x0, y0)-(x1, y1); docs/photo-app.md "Layout and touch areas" lists both, and capture_photo.py checks them */
    a->tmr = hit_btn(root, HIT_TMR, 8, 8, 76, 44, tmr_ev, a, &vis);            /* top left: timer */
    icon_timer(vis, 12, 10);
    a->tmr_l = mk_text(vis, 36, 13, 38, FT_SMALL, C_WHITE, ALIGN_LEFT, "3 s");
    a->res = hit_btn(root, HIT_RES, 90, 8, 76, 44, res_ev, a, &vis);           /* top centre: the picture size to request */
    a->res_l = mk_text(vis, 0, 13, 76, FT_SMALL, C_WHITE, ALIGN_CENTER, "Auto");
    a->btn = hit_btn(root, HIT_BTN, 172, 8, 76, 44, btn_ev, a, &vis);          /* top right: get the newest photo */
    icon_picture(vis, 24, 11);
    a->zout = hit_btn(root, HIT_ZOUT, 24, 340, 48, 48, zoom_ev, a, &a->zout_v);
    mk_text(a->zout_v, 0, 10, 48, FT_BTN, C_WHITE, ALIGN_CENTER, "-");
    a->shoot = mk_box(root, HIT_SHOOT_X0, HIT_BOT_Y0, HIT_SHOOT_X1 - HIT_SHOOT_X0, SCREEN_H - HIT_BOT_Y0, 0, C_BLACK);   /* bottom centre: a white disc inside a thin white ring */
    set_bg_opa(a->shoot, 0);
    lv_obj_add_event_cb(a->shoot, shoot_ev, 0, a);
    vis = part(a->shoot, 96 - HIT_SHOOT_X0, 332 - HIT_BOT_Y0, 64, 64, 100, C_WHITE);
    part(vis, 2, 2, 60, 60, 100, C_BLACK);
    a->shoot_in = part(vis, 6, 6, 52, 52, 100, C_WHITE);
    a->zin = hit_btn(root, HIT_ZIN, 184, 340, 48, 48, zoom_ev, a, &a->zin_v);
    mk_text(a->zin_v, 0, 10, 48, FT_BTN, C_WHITE, ALIGN_CENTER, "+");
    a->prev = hit_btn(root, HIT_PREV, 8, NAV_Y, 76, 44, nav_ev, a, &a->prev_v);        /* under the timer: the previous (older) picture */
    icon_arrow(a->prev_v, 24, 12, 0);
    a->next = hit_btn(root, HIT_NEXT, 172, NAV_Y, 76, 44, nav_ev, a, &a->next_v);      /* under the picture button: the next (newer) picture */
    icon_arrow(a->next_v, 24, 12, 1);
    a->scrim = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);            /* invisible, over everything but the load buttons while they are open */
    set_bg_opa(a->scrim, 170);                                                 /* dims the picture while the load menu is open */
    lv_obj_add_event_cb(a->scrim, scrim_ev, 0, a);
    a->m_cache = hit_btn_r(root, HIT_CACHE, MENU_X, MENU_Y0, MENU_W, MENU_H, 16, menu_ev, a, &vis);   /* opened by the picture button */
    mk_text(vis, 0, 34, MENU_W, FT_BTN, C_WHITE, ALIGN_CENTER, "Load cached");
    a->m_new = hit_btn_r(root, HIT_NEW, MENU_X, MENU_Y1, MENU_W, MENU_H, 16, menu_ev, a, &vis);
    mk_text(vis, 0, 34, MENU_W, FT_BTN, C_WHITE, ALIGN_CENTER, "Load latest");
    a->m_title = mk_text(root, 0, MENU_TITLE_Y, 256, FT_BTN, C_WHITE, ALIGN_CENTER, "Load photo");
    timer_label(a); res_label(a);
    sync_controls(a);
    a->timer = lv_timer_create(tick, TICK_MS, a);
    camera_launch(a);
    warm_notice(a, PF_OPEN);
    return a;
}
static int photo_back(void *state) { (void)state; return 0; }
static void photo_destroy(void *state) {
    PhotoApp *a = (PhotoApp *)state;
    if (!a) return;
    if (a->timer) lv_timer_del(a->timer);
    if (a->subscribed) cr_fw_unsubscribe(cam_topic);              /* before the code that holds cam_topic can be freed */
    if (a->launched) cr_fw_close();                               /* as the stock window's destroy (0x2c2047f0) */
    warm_notice(a, PF_CLOSE);                                     /* the companion drops its warm band session */
    a->magic = 0;
    if (a->file) app_free(a->file);
    if (a->pix) app_free(a->pix);                 /* the image object is deleted by the host */
    app_free(a);
}
APP_EXPORT(photo_app, "Photo", 0, photo_create, photo_back, photo_destroy)
