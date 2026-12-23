/* Map: the band side of the map app (docs/map-app.md, docs/map-feasibility.md). Shows MAP_DIR "/map.bin" (watch/mapdir.h: every Map file is in /user/appdata/map, created at open; roads around a route,
   written by the companion's Map tab) as a north-up picture that can be dragged, zoomed and rotated.

   - The file is read whole at open (no seek on the band), checked by mf_parse (mapfile.h, host-tested) and kept in RAM.
     A missing, truncated or corrupt file shows a message instead of the map.
   - The roads are rasterized into one RGB565 256 x 256 bitmap shown by one lv_img (the cheapest set-up in the probe's
     band run: image draw 1.4 ms, rasterizer 9 to 15 ms). Paths and minor roads first, major roads, then the route on top.
     A redraw happens only when the view changed, at most every PACE_MS (10 Hz).
   - Controls overlay the map: the gear opens View, Track and Pace pages, with a back arrow; View and Track
     also close on a map tap. The closed screen keeps the progress box, exit, zoom and scale. Drag pans the map.
   - A tap on the ring cycles its text: route length, distance done, share done (the last two once the phone sent progress); the compass in the menu shows where north is.
   - Lessons from the band (docs/map-feasibility.md, second band run): the picture keeps its gestures (GESTURE_BUBBLE
     cleared) so a right swipe on it does not close the app; the way out is Exit (bottom row; an Exit at the top right
     made the band reset) or the side key; every button ignores clicks in the first EXIT_GUARD_MS after the app opened
     (the tap that opens the app releases on a button there); the screen is kept on while the app is open.
   - Live position: four times a second MAP_DIR "/mappos.bin" (mappos.h, written by the companion) is read; each new sequence number
     starts a glide of the dot from where it is shown to the new fix over about one fix interval (learned from the sequence
     numbers), redrawn at most at the 10 Hz pace and only when the dot moved a pixel (map_set_fix; the dot is drawn into the
     picture). The re-centre button of the menu fits the whole map, then the route, then the map again (fit_cycle; docs/map-app.md, "Re-centre button"); the first fix after the GPS was asked for on the band makes the map follow it (focus_fix: turned so the route ahead (40 m) runs up the screen, the move and turn eased; a drag ends it). With a fix, when it carries progress, fills the ring and its text. A short, empty or foreign read is ignored (a rewrite briefly empties the file). The first read after opening is
     only a baseline (a file left by an earlier session is not shown). With no new sequence for POS_STALE_MS the dot and the
     progress are hidden again.
   - GPS status (mapgps.h): the queued request shows "Requested GPS..." until the phone writes MAP_DIR "/mapgps.bin" with "Acquiring GPS...",
     "GPS unavailable" with the reason (permission, location off, timeout, no provider, no route), "No reply from phone" when nothing came
     within 30 s of the request. The label sits under the header and goes away when a position is shown.
   - Run alerts (mapalert.h) and the resident alert worker (mapresident.h, mr_thread below): the strip and the vibration follow one rule on
     one shared state; with the app closed or the screen off the worker vibrates (never waking the screen). docs/map-app.md, "Background alerts".
   - /user/mapapp.txt: a few lines of state (load result, view, frame counters), rewritten at open, on each button tap,
     at the end of a drag and at close (never per frame); the emulator capture reads it.
   Rules of an f3x app: no writable globals (all state in the app_malloc'd MapApp), no libc, no libgcc, no float. */
#include "ui.h"
#include "musicsvc.h"
#include "heapguard.h"
#include "mapfile.h"
#include "mapmode.h"
#include "mapui.h"
#include "mappos.h"
#include "mapslots.h"
#include "mapcfg.h"
#include "mapoffline.h"
#include "mapstepstate.h"
#include "step_observe.h"
#include "mapgps.h"
#include "mappin.h"
#include "transport.h"
#include "maproute.h"
#include "mapalert.h"
#include "mapresident.h"
#include "rtos.h"
#include "appwake.h"
#include "mapdir.h"
#ifdef F3X_BUILD
extern const App f3x_app;
#endif

#define keep_screen_on()          F(0x2c224f2c, void, (void))()
#define screen_off_disable(on)    F(0x2c224d60, void, (int))(on)
#define lv_obj_invalidate(o)      F(0x2c2782a8, void, (lv_obj_t *))(o)          /* symbols.csv "likely"; works on the band (probe) */
#define lv_indev_get_point(i, p)  F(0x2c279310, void, (lv_indev_t *, void *))(i, p)   /* writes {i32 x, i32 y} */
#define map_label_width(o) F(0x2c277d68, i32, (lv_obj_t *))(o)
#define map_label_height(o) F(0x2c277d90, i32, (lv_obj_t *))(o)
#define lv_label_set_long_mode(o, m) F(0x2c28eb48, void, (lv_obj_t *, u32))(o, m)
#define FL_GESTURE_BUBBLE         (1u << 15)                                   /* inferred; confirmed on the band by the probe's Own mode */

#define MAP_PATH MAP_DIR "/map.bin"
#define LOG_PATH "/user/mapapp.txt"
#define CFG_PATH MAP_DIR "/mapcfg.bin"
#define STEP_STATE_PATH MAP_DIR "/mapstep.bin"
#define STEP_SAVE_MS 60000u
#define CFG_POLL_MS 3000u                     /* the settings file is read every 3 s */
#define VIEW_PATH MAP_DIR "/mapview.bin"
#define MAP_W 256u
#define MAP_H_MAX 402u                       /* the whole screen: 206 KB. Tried first; smaller heights if the heap is short */
#define MAP_BYTES(h) (MAP_W * (h) * 2u)
#define IMG_Y 0                              /* the picture (with its controls drawn in, mapui.h) at 40..295; text below, Exit pill only when there is no map */
#define ROW2_Y 346
#define TAP_SLOP 14                          /* a touch that moved less than this is a tap */
#define PACE_STRIDE_STEP 5u
#define PACE_MS 100u                         /* redraw at most 10 times a second */
#define MUSIC_PACE_MS 1000u                  /* while the resident player streams and nobody touches the map: a redraw (10 to 15 ms at priority 41) preempts the audio engine (priority 10), so move the dot once a second */
#define TOUCH_FAST_MS 3000u                  /* after a touch the map is fast again (pan, zoom) */
#define EXIT_GUARD_MS 800u
#define ROT_STEP 15u
#define ROT_BASE_MS 160u                    /* a turn takes this plus ROT_MS_PER_DEG per degree, eased in and out */
#define ROT_MS_PER_DEG 5u
#define CARD_Y0 100                                      /* the alert strip, in picture rows */
#define CARD_Y1 212
#define ALERT_DELTA_H 32                                  /* the strip's delta line (alert_delta_set) takes this many rows off the number */
#define VIEW_MS 400u                         /* a recenter or fit takes at least this long, eased in and out */
#define FIT_PX 232u                          /* the route fits in this many pixels at the start */
#define PAN_MARGIN_M 1000                    /* the centre stays within the map's box plus this */
#define DOT 40                              /* the position dot's diameter (radius 20, twice the first version's) */
#define DOT_COL 0x039fu                      /* blue centre, with a white rim like the reference */
#define LOG_MAX 640u
#define POS_PATH MAP_DIR "/mappos.bin"
#define GPS_PATH MAP_DIR "/mapgps.bin"
#define HD_MS 300u                            /* a following map re-checks the route's heading this often, so every bend turns it */
#define HD_MIN_DEG 5                          /* ...and turns when the heading is this far off */
#define HOLD_DELAY_MS 400u                    /* a held advance/reverse button starts walking after this */
#define HOLD_REPEAT_MS 250u                  /* repeat rotation and pace while held */
#define HOLD_FAST_MS 100u                    /* accelerate pace after a longer hold */
#define HOLD_FAST_AFTER_MS 2000u
#define HOLD_RAMP_MS 6000u                    /* ...from HOLD_MIN_PM to HOLD_MAX_PM permille of the route per second over this time */
#define HOLD_MIN_PM 10u
#define HOLD_MAX_PM 80u                       /* 8 % of the route per second */
#define PIN_HIT_X 20                          /* a tap on a reference pin: how far from its centre line and from its middle still counts */
#define PIN_HIT_Y 26
#define GPS_PAN_MS 300000u                    /* a fix this soon after the request on the band moves the view to it */
#define GPS_POLL_MS 500u                      /* the phone's GPS status file (mapgps.h) is read twice a second while there is no position */
#define POS_POLL_MS 250u                      /* the file is read four times a second: a new fix is seen within 250 ms of its write */
#define IV_DEFAULT_MS 1000u                   /* the usual time between fixes; learned from the sequence numbers */
#define POS_STALE_MS 20000u
#define RT_REPLY_MS 60000u                    /* no answer in the overlay file after this: "No reply from phone" */
#define RT_POLL_MS 1000u                      /* the overlay file is read once a second, only while a request is open */
#define RT_CARD_OK_MS 4000u
#define RT_CARD_FAIL_MS 6000u
#define MR_SHOW_CARD 5u                       /* the GPS card's slot shows the route message (after MG_SHOW_*) */
enum { EV_PRESSING = 2, EV_RELEASED = 8, EV_DRAW_BEGIN = 20 };

/* ---- the position hook's input (set by the later position step; nothing drives it yet) ---- */
typedef struct {
    u32 has_pos; i32 x16, y16;                 /* position in the map's frame: sixteenths of a metre east and north of the origin (the view's unit) */
    u32 has_progress, percent, remaining_m, accuracy_m;    /* progress along the route: 0..100, metres left */
} MapFix;

typedef struct {
    Icon dsc; MdCanvas cv; MdView view; MfMap map;
    u8 *pix, *file, *rcls; short *boxes;
    int err; u32 zl, zmin, fsize;
    lv_obj_t *root, *img, *l_pace, *l_scale, *l_total, *l_sh[4], *l_controls[7], *l_settings[8];
    lv_obj_t *pop, *pop_txt, *pop_detail, *pop_yes, *pop_no; u32 pop_close, loc_fit, pop_disable, gps_pan, gps_pan_t, pop_kind, pop_top, pop_buttons, pop_pin; Transport tr;
    u32 hd_lock, hd_t, hold_t0, hold_last, hold_n, hold_acc;   /* following keeps the route up the screen (checked every HD_MS); a held advance/reverse button: press time, last step, steps taken, fraction carried */
    char csh[4][TXT_MAX], cp[TXT_MAX], cpd[TXT_MAX];
    lv_timer_t *timer;
    char cs[TXT_MAX], ct[TXT_MAX];
    u32 pmode, mh, t0, t_last, held, dirty, ui_dirty, menu, zone, drift;
    u32 made, drawn, segs, exit_early, drags, moved;
    u32 rt_sum, rt_max, rt_late, rt_st[4];             /* render timing (ms): total, slowest frame, frames over PACE_MS, slowest frame's stages: water bodies, waterways, roads, route + dot + controls */
    i32 last_x, last_y, down_x, down_y, pt[2];
    MapFix fix;                                  /* what the phone last sent (the target of the glide) */
    i32 sx16, sy16, dx16, dy16, dot_px, dot_py;  /* glide start, shown position (sixteenths), where the dot was last drawn */
    u32 ang_from, ang_goal, ang_t0, ang_ms, ang_on, t_anim;   /* a turn in progress: the angle it started at, where it ends (0..359), start time, length */
    i32 ang_delta;                               /* the signed way round (shortest) from ang_from to ang_goal */
    u32 vw_on, vw_t0, vw_ms, vw_follow; i32 vw_cx0, vw_cy0, vw_cx1, vw_cy1, vw_z0, vw_z1;   /* a move of the centre and zoom in progress (recenter, fit): from, to; to a following dot when vw_follow */
    u32 follow, iv_ms, tw_t0, tw_ms, t_glide, lap_snap;    /* the map follows the position; typical fix interval; the glide: start time and length */
    u32 pos_t, pos_seq, pos_seen, pos_ok, pos_base, pos_last, pos_short;   /* poll time, last sequence, fixes shown, baseline taken, time of the last new fix */
    MgTrack mg; lv_obj_t *g_box, *g_t1, *g_t2; char g_c1[TXT_MAX], g_c2[TXT_MAX]; u32 g_t, g_shown, g_reason;   /* GPS status: what the phone says, its label (hidden while there is a position), poll time, what is shown */
    MoTrack offline; MoSteps steps; u32 stride, off_mode, speed, pace_s, pace_local, pace_view, off_t, lap;   /* in this order: the checkpoint's body (MsState t .. lap); lap = the route lap, 1 first */
    MoSeed gps_seed; u32 off_on, off_draw, step_save_t;
    u32 big, toast_until, toast_on, alert_s, buzz2_at, buzz2; char toast1[TXT_MAX];   /* run alerts (docs/map-app.md "Run alerts"): big top box, strip end, strip seconds (mc_alerts), the pending second lap vibration */
    lv_obj_t *big_label, *alert_num, *alert_unit, *alert_delta;
    u32 delta_on, delta_col; char delta_txt[8];            /* the strip's second line: how far the walked estimate is from the GPS at a mark (alert_delta_set) */
    char big_cache[TXT_MAX], alert_cache[TXT_MAX];
    MaCfg acfg; MaState ast;                     /* the alert settings (mc_alerts, mc_alert_m) and, with no resident worker, the alert state (else the worker's r->st) */
    MapResident *mr; u32 mr_err, mr_seen, mr_pub_t, mr_cfg_new, mr_reset, mr_was_active;   /* the resident alert worker (0 = none; mr_err 1 unsupported, 2 another build: "Restart band"), the worker evaluations taken back, last publish, pending rebase/reset */
    u32 drew_full;                               /* the last frame was a full one (mapmode.h) */
    u32 cfg_s, t_touch, cfg_t, cfg_ok, music_route_only, cfg_page, cfg_failed; char cpace[TXT_MAX];
    u32 ref_n; struct { i32 x, y; char name[21]; } refs[16];
    lv_obj_t *ref_label[16];
    u32 loglen; char log[LOG_MAX];
    MlSlot slots[MLS_COUNT]; u32 slot, map_crc, manifest, slot_valid, slot_poll;
    lv_obj_t *slot_buttons[MLS_COUNT], *slot_warning; u32 slot_overlay;
    u8 *rt_buf; MrRec rt; u32 rt_len, rt_seq, rt_pending, rt_t_req, rt_t_poll, rt_msg_until, rt_msg_ver, rt_msg_shown;   /* route finding: the found route (rt_len bytes in rt_buf, 0 none), the overlay file's last sequence, the open request */
    const char *rt_title, *rt_detail; char rt_dbuf[TXT_MAX];
    lv_obj_t *rt_btn[4]; u32 pop_route; i32 rt_x, rt_y;       /* the travel-mode popup: its buttons (car, bike, walk, cancel) and the point that was held */
} MapApp;
/* The GPS feed is delivering (a fix within POS_STALE_MS): the progress, the marks and the ring follow it, whether or not the estimate walks beside it. */
static int gps_live(const MapApp *a) { return a->pos_last && !a->mg.stop && lv_tick_get() - a->pos_last < POS_STALE_MS; }
static int off_row(const MapApp *a) { return mo_total(&a->map) != 0; }     /* the offline rows are usable whenever there is a route to walk, with or without GPS */


static const char *map_path(u32 s) { static const char *p[4] = {MAP_DIR "/map.bin", MAP_DIR "/map2.bin", MAP_DIR "/map3.bin", MAP_DIR "/map4.bin"}; return p[s < 4 ? s : 0]; }
static const char *refs_path(u32 s) { static const char *p[4] = {MAP_DIR "/maprefs.bin", MAP_DIR "/maprefs2.bin", MAP_DIR "/maprefs3.bin", MAP_DIR "/maprefs4.bin"}; return p[s < 4 ? s : 0]; }
/* -1 means malformed, 0 absent, 1 valid. Never interpret partial metadata as legacy. */
static int slots_read(MlSlot *slots) {
    u8 b[MLS_BYTES+1]; i32 fd=f_open(MAP_DIR "/mapslots.bin", "r"), r;
    if(fd<0) {
        u32 i; i32 probe=f_open(MAP_DIR "/mapmulti.bin","r");
        if(probe>=0) { f_close(probe); return -1; }
        for(i=1;i<MLS_COUNT;i++) {
            probe=f_open(map_path(i),"r"); if(probe>=0) { f_close(probe); return -1; }
            probe=f_open(refs_path(i),"r"); if(probe>=0) { f_close(probe); return -1; }
        }
        return 0;
    }
    r=f_read(fd,b,sizeof b); f_close(fd);
    return r == (i32)MLS_BYTES && ml_manifest(b,(u32)r,slots) ? 1 : -1;
}
static void multi_guard(void) { static const u8 b[4]={'M','M','U','1'}; blob_save(MAP_DIR "/mapmulti.bin",b,sizeof b); }
static void active_save(u32 slot, u32 crc) { u8 b[MLS_ACTIVE_BYTES]; ml_active(b,slot,crc); blob_save(MAP_DIR "/mapactive.bin",b,sizeof b); }
static int refs_valid(u32 slot, u32 crc) {
    u8 b[465]; i32 fd=f_open(refs_path(slot),"r"), r;
    if(fd<0) return 0;
    r=f_read(fd,b,sizeof b); f_close(fd);
    return r==464 && ml_crc(b,464)==crc;
}

/* ---- the state file ---- */
static void lg(MapApp *a, const char *s) { while (*s && a->loglen < LOG_MAX - 1u) a->log[a->loglen++] = *s++; a->log[a->loglen] = 0; }
static void lgn(MapApp *a, u32 v) { char t[12]; putn(t, v, 1); lg(a, t); }
static void lgi(MapApp *a, i32 v) { if (v < 0) { lg(a, "-"); v = -v; } lgn(a, (u32)v); }
static void view_save(MapApp *a) {
    md_u8 b[MU_VIEW_BYTES];
    if (a->err) return;
    mu_view_pack(b, a->zl, a->ang_on ? a->ang_goal : a->view.angle, a->view.cx, a->view.cy, mu_map_key(&a->map, a->fsize) ^ a->map_crc);
    blob_save(VIEW_PATH, b, MU_VIEW_BYTES);
}
static void log_save(MapApp *a) {
    a->loglen = 0; lg(a, "map_app 1\n");
    if (a->err) { lg(a, "load error "); lgn(a, (u32)a->err); lg(a, ": "); lg(a, mf_error_text(a->err)); lg(a, "\n"); }
    else {
        lg(a, "ok roads "); lgn(a, a->map.nroads); lg(a, " route "); lgn(a, a->map.nroute); lg(a, " len "); lgn(a, a->map.length_m);
        lg(a, " m, "); lgn(a, a->fsize); lg(a, a->boxes || !a->map.nroads ? " B\nzoom " : " B, no index\nzoom "); lgn(a, (u32)a->view.zoom); lg(a, " sh "); lgn(a, (u32)a->view.sh); lg(a, " ang "); lgn(a, a->ang_on ? a->ang_goal : a->view.angle);
        lg(a, " x "); lgi(a, a->view.cx >> 4); lg(a, " y "); lgi(a, a->view.cy >> 4); lg(a, "\n");
        lg(a, "made "); lgn(a, a->made); lg(a, " drawn "); lgn(a, a->drawn); lg(a, " segs "); lgn(a, a->segs); lg(a, " drags "); lgn(a, a->drags); lg(a, "\n");
        lg(a, "ms tot "); lgn(a, a->rt_sum); lg(a, " max "); lgn(a, a->rt_max); lg(a, " late "); lgn(a, a->rt_late);
        lg(a, " | slow w "); lgn(a, a->rt_st[0]); lg(a, " l "); lgn(a, a->rt_st[1]); lg(a, " r "); lgn(a, a->rt_st[2]); lg(a, " u "); lgn(a, a->rt_st[3]); lg(a, "\n");
    }
    lg(a, "pos "); lgn(a, a->pos_seen); lg(a, " seq "); lgn(a, a->pos_seq); lg(a, " sh "); lgn(a, a->pos_short); lg(a, "\n");
    lg(a, "early "); lgn(a, a->exit_early); lg(a, "\n");
    blob_save(LOG_PATH, a->log, a->loglen);
    view_save(a);
}

/* the resident Music player's shared block if one runs (validated as music_streaming does), else 0: the other side of the heap guard (heapguard.h) */
static MsvShared *msv_player(void) {
    u32 p = *(volatile u32 *)MSV_SLOT_ADDR; MsvShared *m;
    if (!msv_ptr_ok(p)) return 0;
    m = (MsvShared *)p;
    return msv_shared_ok(m) ? m : 0;
}
/* Memory the Map holds apart from the map: its struct, the framebuffer and the route buffer. With a resident Music player the whole Map must stay within
   its budget (heapguard.h; going over the heap ceiling resets the band). With Opus music live a map that would not fit is refused before anything is allocated for it;
   with the player alone every map fits once its road index is left out, so load() drops the index instead. */
static u32 map_fixed(const MapApp *a) { return (u32)sizeof(MapApp) + MAP_BYTES(a->mh) + MR_MAX_BYTES + 1u; }
/* ---- the file: allocate from the manifest size ----
   The old map is freed before the new one is allocated: two large maps at once (2 x 512 KiB files plus their road
   boxes and the framebuffer) exceed the band's heap ceiling, and going over it resets the band instead of returning
   NULL (docs/band-hardware.md, "Heap ceiling"). So a failed load after the free leaves no map: the caller reloads
   the previous slot (slot_btn). Checks that need no memory come first, so a missing or unlisted slot keeps the map. */
static void unload(MapApp *a) {
    if(a->file) app_free(a->file); if(a->boxes) app_free(a->boxes); if(a->rcls) app_free(a->rcls);
    a->file=0; a->boxes=0; a->rcls=0; a->slot_valid=0;
}
/* An empty map keeps the controls and slot chooser reachable without a valid one. */
static int load_blank(MapApp *a) {
    unload(a); a->file=(u8 *)app_malloc(20); if(!a->file) return MF_NOMEM;
    fill8(a->file,0,20); *(u32 *)a->file=0x3150414du; a->fsize=20; return mf_parse(&a->map,a->file,20);     /* "MAP1", no roads */
}
static int load(MapApp *a, u32 slot) {
    u32 got = 0, crc, cap, budget; i32 fd; int err; MfMap m; u8 *file, *rcls = 0; short *boxes = 0;
    if (slot >= MLS_COUNT || (a->manifest && (!a->slots[slot].name[0] || !refs_valid(slot, a->slots[slot].refs_crc)))) return MF_MISSING;
    /* Legacy files were limited to 96 KiB; new files carry their size in the manifest. */
    cap = a->manifest ? a->slots[slot].size : 96u * 1024u;
    if (!cap || cap > MF_MAX_BYTES) return MF_TOO_BIG;
    if (!hg_map_fits(hg_map_budget(msv_player()), hg_map_need(map_fixed(a), cap, 0, 0))) return MF_STOP_OPUS;   /* before anything changes: the shown map stays */
    fd = f_open(map_path(slot), "r");
    if (fd < 0) return MF_MISSING;
    unload(a);
    file=(u8 *)app_malloc(cap+1u); if(!file) { f_close(fd); return MF_NOMEM; }
    while (got < cap + 1u) {                     /* detect a file larger than its declared size */
        i32 r = f_read(fd, file + got, cap + 1u - got);
        if (r <= 0) break;
        got += (u32)r;
    }
    f_close(fd);
    if (got > cap) { app_free(file); return MF_TOO_BIG; }
    err = mf_parse(&m, file, got);
    if (err) { app_free(file); return err; }
    crc=ml_crc(file,got);
    if(a->manifest && (got!=a->slots[slot].size || crc!=a->slots[slot].crc)) { app_free(file); return MF_MISSING; }
    budget = hg_map_budget(msv_player());
    if (hg_map_fits(budget, hg_map_need(map_fixed(a), got, m.nroads, m.nroute))) {   /* now the road boxes are known too */
        boxes=(short *)app_malloc(m.nroads*8u+8u); if(boxes) mf_boxes(&m,boxes);
        rcls=(u8 *)app_malloc(m.nroute+1u); if(rcls) mf_route_classes(&m,boxes,rcls);
    } else if (budget == HG_MAP_BUDGET_OPUS) { app_free(file); return MF_STOP_OPUS; }
    /* else only the resident player is in the way, and it cannot be freed: no road index (the renderer walks every road) and no route classes
       (finding them without the index takes route points x roads steps; the route is drawn at the path width) */
    a->file=file; a->boxes=boxes; a->rcls=rcls; mcopy(&a->map,&m,sizeof m); a->fsize=got; a->slot=slot; a->map_crc=crc; a->slot_valid=1;
    return MF_OK;
}

/* Bounded reference pins, paired with the map origin. A short/foreign file is ignored. */
static void load_refs(MapApp *a) {
    u8 b[16 + 16 * 28 + 1]; i32 fd = f_open(refs_path(a->slot), "r"), r; u32 i, j, n;
    if (fd < 0) return;
    r = f_read(fd, b, sizeof(b)); f_close(fd);
    if (r != 16 + 16 * 28 || b[0] != 'R' || b[1] != 'E' || b[2] != 'F' || b[3] != '1' ||
        mf_u32(b + 4) != mf_u32(a->map.buf + 12) || mf_u32(b + 8) != mf_u32(a->map.buf + 16)) return;
    n = mf_u32(b + 12); if (n > 16u) return;
    for (i = 0; i < n; i++) {
        const u8 *p = b + 16 + i * 28; i32 x = (i32)mf_u32(p), y = (i32)mf_u32(p + 4);
        if (x < -MF_UNSCREEN_LIM || x > MF_UNSCREEN_LIM || y < -MF_UNSCREEN_LIM || y > MF_UNSCREEN_LIM || !p[8]) return;      /* metres from the origin: a scaled map reaches 262 km */
        for (j = 0; j < 20u && p[8 + j]; j++) if (p[8 + j] < 32u || p[8 + j] > 126u) return;
        a->refs[i].x = x; a->refs[i].y = y;
        for (j = 0; j < 20u; j++) a->refs[i].name[j] = (char)p[8 + j];
        a->refs[i].name[20] = 0;
    }
    a->ref_n = n;
}

/* Reference pins stay the same size at every zoom. At the four closest zooms,
   place as many names as fit without overlapping one another or the controls. */
static void draw_refs(MapApp *a) {
    u32 i, placed = 0; int sx, sy; MuRefLabel labels[16];
    for (i = 0; i < a->ref_n; i++) {
        if (a->ref_label[i]) lv_obj_add_flag(a->ref_label[i], FL_HIDDEN);
        if (mf_screen16(&a->view, a->refs[i].x * 16, a->refs[i].y * 16, (int)MAP_W, (int)a->mh, &sx, &sy)) {
            if (sx < -14 || sx >= (int)MAP_W + 14 || sy < 0 || sy >= (int)a->mh + 30) continue;
            mu_ref_pin(&a->cv, sx, sy);
            if (!a->pop && !a->menu && a->g_shown == MG_SHOW_NONE && a->ref_label[i] && mu_ref_labels_visible(a->view.zoom) &&
                (u32)sx < MAP_W && (u32)sy < a->mh &&
                mu_ref_label((int)a->mh, sx, sy, labels, placed, &labels[placed]) &&
                (!a->toast_on || labels[placed].y >= CARD_Y1 || labels[placed].y + MU_REF_LABEL_H <= CARD_Y0)) {
                lv_obj_set_pos(a->ref_label[i], labels[placed].x, IMG_Y + labels[placed].y);
                lv_obj_clear_flag(a->ref_label[i], FL_HIDDEN);
                placed++;
            }
        }
    }
}

/* Popup surfaces live in the bitmap beneath root labels. Hide those labels
   while a popup is present; popup-owned labels remain above the surface. */
static void popup_hide_root_labels(MapApp *a) {
    u32 i;
    if (a->big_label) lv_obj_add_flag(a->big_label, FL_HIDDEN);
    if (a->alert_num) lv_obj_add_flag(a->alert_num, FL_HIDDEN);
    if (a->alert_unit) lv_obj_add_flag(a->alert_unit, FL_HIDDEN);
    if (a->alert_delta) lv_obj_add_flag(a->alert_delta, FL_HIDDEN);
    a->big_cache[0] = a->alert_cache[0] = 0;
    if (a->l_total) lv_obj_add_flag(a->l_total,FL_HIDDEN);
    if (a->l_pace) lv_obj_add_flag(a->l_pace,FL_HIDDEN);
    if (a->l_scale) lv_obj_add_flag(a->l_scale,FL_HIDDEN);
    if (a->g_box) lv_obj_add_flag(a->g_box,FL_HIDDEN);
    if (a->slot_warning) lv_obj_add_flag(a->slot_warning,FL_HIDDEN);
    for (i=0; i<4u; i++) if (a->l_sh[i]) lv_obj_add_flag(a->l_sh[i],FL_HIDDEN);
    for (i=0; i<7u; i++) if (a->l_controls[i]) lv_obj_add_flag(a->l_controls[i],FL_HIDDEN);
    for (i=0; i<8u; i++) if (a->l_settings[i]) lv_obj_add_flag(a->l_settings[i],FL_HIDDEN);
    for (i=0; i<16u; i++) if (a->ref_label[i]) lv_obj_add_flag(a->ref_label[i],FL_HIDDEN);
}

/* ---- drawing ---- */
static void draw_route_overlay(MapApp *a);
static const MfMap *route_map(const MapApp *a, MfMap *tmp);
/* the position dot is drawn into the picture (own LVGL object avoided: its look was not confirmable and a redraw is 10 to 15 ms, at most 10 a second and only when the dot moved a pixel) */
static void draw_dot(MapApp *a) {
    int sx, sy;
    a->dot_px = a->dot_py = -9999;
    if (a->fix.has_pos && mf_screen16(&a->view, a->dx16, a->dy16, (int)MAP_W, (int)a->mh, &sx, &sy)) {
        mu_accuracy(&a->cv, sx, sy, a->fix.accuracy_m, a->view.sh ? 0 : a->view.zoom);   /* no circle at the far levels */
        if ((!a->off_on || gps_live(a)) && a->fix.has_progress) {                 /* the heading light: the route's direction here, against the map's turn */
            MfMap rm; const MfMap *m = route_map(a, &rm); u32 hd;
            if (mf_route_heading(m, a->dx16, a->dy16, 1u, a->fix.percent, &hd)) mu_heading(&a->cv, sx, sy, 90 - (int)((hd + 360u - a->view.angle) % 360u));
        }
        mu_disc(&a->cv, sx, sy, DOT / 2, MU_WHITE);
        mu_disc(&a->cv, sx, sy, DOT / 2 - 6, a->off_on && !gps_live(a) ? MU_GREEN : DOT_COL);
        a->dot_px = sx; a->dot_py = sy;
    }
    if (a->off_on && gps_live(a)) {                              /* beside the GPS dot: the estimate's own green one */
        i32 ex, ey; int gx, gy;
        if (mo_position(&a->map, a->offline.distance16, &ex, &ey) && mf_screen16(&a->view, ex, ey, (int)MAP_W, (int)a->mh, &gx, &gy)) {
            mu_disc(&a->cv, gx, gy, DOT / 2 - 2, MU_WHITE);
            mu_disc(&a->cv, gx, gy, DOT / 2 - 7, MU_GREEN);
        }
    }
}
static u32 clk(void) { return lv_tick_get(); }
static int music_streaming(void);
static void ring_text(MapApp *a, char *b);
/* Content-sized, non-interactive labels: the image still owns every gesture.
   FT_HUGE is digits-only (plus :-/); never assign arbitrary text to that font. */
static lv_obj_t *map_number_label(lv_obj_t *root) {
    lv_obj_t *l = lv_label_create(root);
    set_text_color(l, C_WHITE);
    lv_obj_clear_flag(l, FL_CLICKABLE | FL_SCROLLABLE);
    lv_label_set_text(l, "-");
    set_text_font(l, FT_SMALL);
    lv_obj_add_flag(l, FL_HIDDEN);
    return l;
}
static void map_number_font(lv_obj_t *l, const char *text, const void *font) {
    /* Reset to a glyph shared by all candidate fonts before switching. */
    lv_label_set_text(l, "-");
    set_text_font(l, font);
    lv_label_set_text(l, text);
    lv_obj_clear_flag(l, FL_HIDDEN);
    lv_obj_update_layout(l);
}
static void map_number_fit(lv_obj_t *l, const char *text, int maxw, int maxh) {
    int slot;
    for (slot = 1; slot <= 10; slot++) {
        const void *font = ROBOTO_MEDIUM(slot);
        if (!font) continue;
        map_number_font(l, text, font);
        if (map_label_width(l) <= maxw && map_label_height(l) <= maxh) break;
    }
}
static int map_number_changed(char *cache, const char *text) {
    int i = 0;
    while (cache[i] && cache[i] == text[i]) i++;
    if (cache[i] == text[i]) return 0;
    put(cache, text); return 1;
}
static void map_number_hide(lv_obj_t *l, char *cache) {
    if (l) lv_obj_add_flag(l, FL_HIDDEN);
    cache[0] = 0;
}
static void map_number_center(lv_obj_t *l, int cx, int cy) {
    lv_obj_set_pos(l, cx - map_label_width(l) / 2, IMG_Y + cy - map_label_height(l) / 2);
}
static void map_number_overlays(MapApp *a) {
    char text[TXT_MAX];
    if (!a->big_label || !a->alert_num || !a->alert_unit) return;
    if (!a->menu && !a->pop && !a->slot_overlay && a->g_shown == MG_SHOW_NONE && a->big && a->fix.has_progress) {
        ring_text(a, text);
        if (map_number_changed(a->big_cache, text)) {
            map_number_fit(a->big_label, text, 112, 64);
            map_number_center(a->big_label, 128, (MU_BAR_H + MU_HEAD_H) / 2 - 1);
        }
    } else map_number_hide(a->big_label, a->big_cache);
    if (a->menu || a->pop || a->slot_overlay || a->g_shown != MG_SHOW_NONE || !a->toast_on) {
        map_number_hide(a->alert_num, a->alert_cache);
        lv_obj_add_flag(a->alert_unit, FL_HIDDEN);
        if (a->alert_delta) lv_obj_add_flag(a->alert_delta, FL_HIDDEN);
        return;
    }
    if (map_number_changed(a->alert_cache, a->toast1)) {
        int n = 0, w, uw, dh = a->delta_on ? ALERT_DELTA_H : 0, cy = (CARD_Y0 + CARD_Y1) / 2 - dh / 2;
        if (a->alert_delta) {                          /* the second line, at the strip's foot: red late, green early, white on time */
            if (dh) {
                map_number_fit(a->alert_delta, a->delta_txt, 150, ALERT_DELTA_H - 4);
                set_text_color(a->alert_delta, a->delta_col);
                lv_obj_set_pos(a->alert_delta, 128 - map_label_width(a->alert_delta) / 2, IMG_Y + CARD_Y1 - 4 - map_label_height(a->alert_delta));
            } else lv_obj_add_flag(a->alert_delta, FL_HIDDEN);
        }
        while (a->toast1[n] >= '0' && a->toast1[n] <= '9') n++;
        lv_obj_add_flag(a->alert_unit, FL_HIDDEN);
        /* Integers with a unit use the Sets timer font. Decimal distances and
           lap captions use a complete Roboto string, fitted to the strip. */
        if (n && n <= 3 && a->toast1[n] != '.' && FT_HUGE) {
            mcopy(text, a->toast1, (u32)n); text[n] = 0;
            map_number_font(a->alert_num, text, FT_HUGE);
            w = map_label_width(a->alert_num);
            if (a->toast1[n]) {
                map_number_fit(a->alert_unit, a->toast1 + n, 100, 64);
                uw = map_label_width(a->alert_unit);
            } else uw = 0;
            if (w + uw + (uw ? 4 : 0) <= 236 && map_label_height(a->alert_num) <= CARD_Y1 - CARD_Y0 - 6 - dh) {
                int x = (256 - w - uw - (uw ? 4 : 0)) / 2;
                lv_obj_set_pos(a->alert_num, x, IMG_Y + cy - map_label_height(a->alert_num) / 2);
                if (uw) lv_obj_set_pos(a->alert_unit, x + w + 4, IMG_Y + cy - map_label_height(a->alert_unit) / 2);
                return;
            }
            lv_obj_add_flag(a->alert_unit, FL_HIDDEN);
        }
        map_number_fit(a->alert_num, a->toast1, 236, CARD_Y1 - CARD_Y0 - 6 - dh);
        map_number_center(a->alert_num, 128, cy);
    }
}
static void render(MapApp *a) {
    u32 px, t0 = lv_tick_get(), st[3], t3, dt;
    int full = mm_full(music_streaming(), a->music_route_only, lv_tick_get() - a->t_touch);
    a->drew_full = (u32)full;
    if (full) a->segs = mf_render_t(&a->cv, &a->view, &a->map, a->boxes, a->rcls, clk, st);
    else { a->segs = mf_render_route(&a->cv, &a->view, &a->map, a->rcls); st[0] = st[1] = st[2] = lv_tick_get(); }
    draw_route_overlay(a);
    draw_refs(a);
    draw_dot(a);                                  /* under the controls */
    mf_scale(a->view.zoom, a->view.sh, 100u, &px);           /* the controls and the scale bar are drawn into the picture (mapui.h); their labels are lv labels */
    mu_draw_ex(&a->cv, (int)a->menu, a->view.angle, a->fix.percent, (int)a->fix.has_progress, px, (int)a->follow, (int)off_row(a));
    if (!a->menu && off_row(a)) mu_play_btn(&a->cv, (int)a->mh, (int)a->offline.playing);
    if (!a->menu && a->big && a->fix.has_progress) mu_top_big(&a->cv);
    if (!a->menu && a->toast_on && a->g_shown == MG_SHOW_NONE) mu_strip(&a->cv, CARD_Y0, CARD_Y1);
    if (a->menu == 2 && !off_row(a)) mu_track_disabled(&a->cv);
    if (a->menu == 2 && a->offline.playing && off_row(a)) {
        int y = MU_BOTTOM((int)a->mh) + 38;
        mu_rbox_col(&a->cv, 70, MU_BOTTOM((int)a->mh), 124, (int)a->mh - 12, 18, MU_CYAN);
        mu_line(&a->cv, 91, y-10, 91, y+10, C_BLACK, 5);
        mu_line(&a->cv, 103, y-10, 103, y+10, C_BLACK, 5);
    }
    if (a->slot_overlay || (!a->pop && a->g_shown != MG_SHOW_NONE)) { /* status messages are modal too: darken the map itself, independent of display alpha blending */
        u32 i; u16 *p = (u16 *)a->pix;
        for (i = 0; i < MAP_W * a->mh; i++) p[i] = (u16)((p[i] & 0xe79cu) >> 2);
    }
    if (a->pop_kind) {                          /* every modal sits on one rounded background box */
        int t = (int)a->pop_top, c0, c1;
        if (a->pop_kind == 1) { c0 = t - 72; c1 = a->pop_buttons ? t + 138 : t + 8; }
        else if (a->pop_kind == 2) { c0 = t - (a->pop_pin ? 58 : 42) - 14; c1 = t + 206; }
        else { c0 = t - 14; c1 = t + 226; }
        mu_modal_card(&a->cv, c0, c1);
    } else if (!a->pop && a->g_shown != MG_SHOW_NONE) { int by = ((int)a->mh - 86) / 2; mu_modal_card(&a->cv, by - 6, by + 66); }
    if (a->pop_kind) mu_popup(&a->cv,(int)a->pop_kind,(int)a->pop_top,(int)a->pop_buttons);
    t3 = lv_tick_get(); dt = t3 - t0;
    a->rt_sum += dt; if (dt > PACE_MS) a->rt_late++;
    if (dt >= a->rt_max) { a->rt_max = dt; a->rt_st[0] = st[0] - t0; a->rt_st[1] = st[1] - st[0]; a->rt_st[2] = st[2] - st[1]; a->rt_st[3] = t3 - st[2]; }
    a->made++;
    map_number_overlays(a);
    if (a->img) lv_obj_invalidate(a->img);
}
static void total_text(char *b, u32 m);
/* ---- click and hold route finding (maproute.h): the held point goes to the phone as "GO m x y crc"; the answer is a code in the status file
   (MR_STATUS_PATH) and, for a found route, the verified overlay MR_PATH. A request never hangs: no answer in RT_REPLY_MS
   is "No reply from phone", and any new request clears the route shown, so a stale route is never kept. ---- */
/* the route the position runs along: a found route when there is one (the phone then reports progress along it), else the map's own */
static const MfMap *route_map(const MapApp *a, MfMap *tmp) {
    if ((a->off_on && !gps_live(a)) || !a->rt_len || a->rt.n < 2u) return &a->map;
    mcopy(tmp, &a->map, sizeof *tmp); tmp->buf = a->rt.pts; tmp->route_off = 0; tmp->nroute = a->rt.n; tmp->length_m = a->rt.length_m;
    return tmp;
}
static void focus_fix(MapApp *a);
static void rt_card(MapApp *a, const char *t, const char *d, u32 now, u32 ms) { a->rt_title = t; a->rt_detail = d; a->rt_msg_until = now + ms; a->rt_msg_ver++; a->dirty = 1; }
static void reset_lap(MapApp *a, u32 now);
static void step_clear(void);
static void rt_clear(MapApp *a) { a->rt_len = 0; a->rt.n = 0; a->rt.pts = 0; a->rt_pending = 0; a->rt_msg_until = 0; a->dirty = 1; }
/* the status file's sequence when it differs from seq0 (0 when unreadable or unchanged) and its code */
static u32 rt_status(u32 seq0, u32 *code) {
    u8 raw[MR_STATUS_BYTES + 1u]; u32 n = 0, seq = 0; i32 fd = f_open(MR_STATUS_PATH, "r");
    if (fd >= 0) { i32 k = f_read(fd, raw, sizeof raw); if (k > 0) n = (u32)k; f_close(fd); }
    return n && mr_answer(raw, n, seq0, code, &seq) ? seq : 0;
}
/* the overlay announced by an answer: 1 when it is a whole route of this map with the answer's sequence, and it is installed */
static int rt_install(MapApp *a, u32 seq) {
    u8 *b = a->rt_buf; i32 fd; u32 n = 0; MrRec r; int ok = 0;
    if (!b || a->rt_len || !a->slot_valid) return 0;
    fd = f_open(MR_PATH, "r");
    if (fd >= 0) { i32 k = f_read(fd, b, MR_MAX_BYTES + 1u); if (k > 0) n = (u32)k; f_close(fd); }
    if (n && mr_confirmed(a->map.scale, b, n, seq, a->map_crc, &r)) {
        a->rt.pts = a->rt_buf + MR_HEADER; a->rt.n = r.n; a->rt.length_m = r.length_m; a->rt.seq = r.seq; a->rt.crc = r.crc; a->rt_len = n; ok = 1; a->dirty = 1;
    }
    return ok;
}
/* Restore only the latest confirmed route for the selected map. */
/* Invalidate the existing fixed overlay file, without touching the phone's
   answer sequence. A tombstone cannot pass mr_confirmed on reopen. */
static int rt_forget(void) {
    static const u8 gone[4] = {'R','T','E','0'};
    i32 fd = f_open(MR_PATH, "r"), n;
    if (fd < 0) return 1;
    f_close(fd);
    fd = f_open(MR_PATH, "w");
    if (fd < 0) return 0;
    n = f_write(fd, gone, sizeof gone); f_close(fd);
    return n == (i32)sizeof gone;
}
static void rt_restore(MapApp *a) {
    u32 code = 0, seq = rt_status(0, &code);
    if (seq && code == MR_OK && rt_install(a, seq)) a->rt_seq = seq;
}
static void rt_poll(MapApp *a, u32 now) {
    u32 code = 0, seq;
    if (!a->rt_pending || a->err || now - a->rt_t_poll < RT_POLL_MS) return;
    a->rt_t_poll = now;
    if (now - a->rt_t_req >= RT_REPLY_MS) { a->rt_pending = 0; rt_card(a, mr_title(MR_E_TIMEOUT), mr_detail(MR_E_TIMEOUT), now, RT_CARD_FAIL_MS); return; }
    seq = rt_status(a->rt_seq, &code);
    if (!seq) return;
    a->rt_pending = 0; a->rt_seq = seq;
    if (code == MR_OK) {
        if (rt_install(a, seq)) { if (a->off_on) { a->off_on = 0; a->offline.playing = 0; a->fix.has_pos = 0; step_clear(); } a->fix.has_progress = 0; reset_lap(a, now); if (a->fix.has_pos) { focus_fix(a); a->ui_dirty = 1; } total_text(a->rt_dbuf, a->rt.length_m); rt_card(a, mr_title(MR_OK), a->rt_dbuf, now, RT_CARD_OK_MS); }
        else rt_card(a, mr_title(MR_E_FILE), mr_detail(MR_E_FILE), now, RT_CARD_FAIL_MS);
    } else rt_card(a, mr_title(code), mr_detail(code), now, RT_CARD_FAIL_MS);
}
static void draw_route_overlay(MapApp *a) {
    int sx, sy;
    if (!a->rt_len || a->rt.n < 2u) return;
    mr_draw(&a->cv, &a->view, a->map.scale, a->rt.pts, a->rt.n);
    { const u8 *e = a->rt.pts + 4u * (a->rt.n - 1u);                                    /* the destination */
      if (mf_screen16(&a->view, mf_pt(a->map.scale, e) * 16, mf_pt(a->map.scale, e + 2) * 16, (int)MAP_W, (int)a->mh, &sx, &sy)) mu_ref_pin(&a->cv, sx, sy); }
}
static void ring_text(MapApp *a, char *b);
static const u32 cfg_timeouts[7] = { 0, 15, 30, 60, 120, 300, 600 };
static const char * const cfg_timeout_names[7] = { "Always on", "15 seconds", "30 seconds", "1 minute", "2 minutes", "5 minutes", "10 minutes" };
static const char *cfg_timeout_name(u32 s) { u32 i; for (i=0; i<7; i++) if (s==cfg_timeouts[i]) return cfg_timeout_names[i]; return "Custom"; }
static void settings_show(MapApp *a) {
    u32 k; int rowh = ((int)a->mh - 110) / 4;
    for (k=0; k<8; k++) if (a->l_settings[k]) lv_obj_add_flag(a->l_settings[k], FL_HIDDEN);
    if (a->menu < 4) return;
    if (a->menu == 4) {
        const char *texts[6]; int rh = ((int)a->mh - 86) / 3;
        texts[0]="Screen timeout"; texts[1]=cfg_timeout_name(a->cfg_s);
        texts[2]="Music playing"; texts[3]=a->music_route_only ? "Route only" : "Full map";
        texts[4]="Run alerts"; texts[5]=a->cfg_failed ? "Could not save" : (a->acfg.flags & MC_F_VIBRATE) ? "On" : "Off";
        for (k=0; k<6; k++) if (a->l_settings[k]) {
            lv_obj_set_pos(a->l_settings[k], 20, 80 + (int)(k / 2u) * rh + (k & 1u ? 25 : 0)); lv_label_set_text(a->l_settings[k], texts[k]);
            set_text_color(a->l_settings[k], (k & 1u) ? MU_CYAN : C_WHITE); lv_obj_clear_flag(a->l_settings[k], FL_HIDDEN);
        }
        if (a->mr_err && a->mh >= 350u && a->l_settings[6]) { lv_obj_set_pos(a->l_settings[6],20,(int)a->mh-56); lv_label_set_text(a->l_settings[6],a->mr_err==2u ? "Restart band" : "No background"); set_text_color(a->l_settings[6],C_MUTED); lv_obj_clear_flag(a->l_settings[6],FL_HIDDEN); }
    } else {
        u32 count = a->menu == 6 ? 2u : (a->cfg_page ? 3u : 4u);
        for (k=0; k<count; k++) if (a->l_settings[k]) {
            u32 index = k + (a->cfg_page ? 4u : 0u);
            const char *text = a->menu == 6 ? (k ? "Route only" : "Full map") : cfg_timeout_names[index];
            int selected = a->menu == 6 ? (k == a->music_route_only) : (a->cfg_s == cfg_timeouts[index]);
            lv_obj_set_pos(a->l_settings[k],20,70 + (int)k*rowh + (rowh-20)/2);
            lv_label_set_text(a->l_settings[k],text); set_text_color(a->l_settings[k],selected ? MU_CYAN : C_WHITE);
            lv_obj_clear_flag(a->l_settings[k],FL_HIDDEN);
        }
        if (a->menu == 5 && a->l_settings[7]) {
            lv_obj_set_pos(a->l_settings[7],20,70+4*rowh+((int)a->mh-12-(70+4*rowh)-20)/2); lv_label_set_text(a->l_settings[7],a->cfg_page ? "Previous options" : "More options");
            set_text_color(a->l_settings[7],C_WHITE); lv_obj_clear_flag(a->l_settings[7],FL_HIDDEN);
        }
    }
}
static void show(MapApp *a) {
    char b[TXT_MAX], *q; u32 px, len = mf_scale(a->view.zoom, a->view.sh, 100u, &px);
    if (a->pop) { popup_hide_root_labels(a); return; }
    if (!a->dirty) map_number_overlays(a);
    if (len >= 1000u) { q = putn(b, len / 1000u, 1); put(q, " km"); } else { q = putn(b, len, 1); put(q, " m"); }
    set_txt(a->l_scale, a->cs, b);
    { u32 k; for (k = 0; k < 4u; k++) if (a->l_sh[k]) set_txt(a->l_sh[k], a->csh[k], b); }
    if (a->l_total) { char tb[TXT_MAX]; ring_text(a, tb); set_txt(a->l_total, a->ct, tb); }
    if (a->l_total) { if (a->menu || (a->big && a->fix.has_progress)) lv_obj_add_flag(a->l_total, FL_HIDDEN); else lv_obj_clear_flag(a->l_total, FL_HIDDEN); }
    if (a->l_pace) {
        int on = a->menu == 3;
        if (on) {
            char pb[TXT_MAX], *q;
            if (a->off_mode == MC_MODE_STEPS) { q = putn(pb, a->stride, 1); *q = 0; }
            else if (a->pace_view) { q = putn(pb, a->pace_s / 60u, 1); q = put(q, ":"); q = putn(q, a->pace_s % 60u, 2); *q = 0; }
            else { q = putn(pb, a->speed / 10u, 1); q = put(q, "."); q = putn(q, a->speed % 10u, 1); *q = 0; }
            set_txt(a->l_pace, a->cpace, pb); lv_obj_clear_flag(a->l_pace, FL_HIDDEN);
        } else lv_obj_add_flag(a->l_pace, FL_HIDDEN);
    }
    { u32 k; int sy = a->menu ? (int)a->mh - 134 : (off_row(a) ? MU_SCALE_Y_DOCK((int)a->mh) : MU_SCALE_Y((int)a->mh)) - 34;
      if (a->l_scale) { lv_obj_set_pos(a->l_scale, 128, IMG_Y + sy); if (a->menu >= 3) lv_obj_add_flag(a->l_scale, FL_HIDDEN); else lv_obj_clear_flag(a->l_scale, FL_HIDDEN); }
      for (k = 0; k < 4; k++) if (a->l_sh[k]) { static const short o[4][2] = {{-1,-1},{1,-1},{-1,1},{1,1}}; lv_obj_set_pos(a->l_sh[k],128+o[k][0],IMG_Y+sy+o[k][1]); if (a->menu >= 3) lv_obj_add_flag(a->l_sh[k],FL_HIDDEN); else lv_obj_clear_flag(a->l_sh[k],FL_HIDDEN); }
      for (k = 0; k < 7; k++) if (a->l_controls[k]) {
        if (a->menu && (k == 0 || (a->menu <= 3 && k < 4) || (a->menu == 3 && k >= 4))) lv_obj_clear_flag(a->l_controls[k],FL_HIDDEN); else lv_obj_add_flag(a->l_controls[k],FL_HIDDEN);
        if (k <= 3) set_text_color(a->l_controls[k], k && a->menu == k ? C_BLACK : a->g_shown != MG_SHOW_NONE ? 0x39e7 : C_WHITE);   /* dimmed with the map while a status message is up */
      }
      if (a->l_controls[6]) lv_label_set_text(a->l_controls[6], a->off_mode == MC_MODE_STEPS ? "cm" : a->pace_view ? "min / km" : "km / h");
      if (a->l_controls[5]) lv_label_set_text(a->l_controls[5], !off_row(a) ? "Off" : a->off_mode == MC_MODE_STEPS ? "Steps" : a->pace_view ? "Pace" : "Speed");
      if (a->l_controls[0]) lv_label_set_text(a->l_controls[0],a->menu == 4 ? "Settings" : a->menu == 5 ? "Screen timeout" : a->menu == 6 ? "Music playing" : "Controls");
    }
    settings_show(a);
    /* Status surface is rasterized below LVGL labels. Keep the header and tabs,
       but hide the potentially overlapping settings/pace text while it is up. */
    if (a->g_shown != MG_SHOW_NONE) {
        u32 k;
        for (k=4; k<7; k++) if (a->l_controls[k]) lv_obj_add_flag(a->l_controls[k], FL_HIDDEN);
        for (k=0; k<8; k++) if (a->l_settings[k]) lv_obj_add_flag(a->l_settings[k], FL_HIDDEN);
        if (a->l_pace) lv_obj_add_flag(a->l_pace, FL_HIDDEN);
        if (a->slot_warning) lv_obj_add_flag(a->slot_warning, FL_HIDDEN);
    } else if (a->slot_warning && !a->slot_valid) lv_obj_clear_flag(a->slot_warning, FL_HIDDEN);
}
/* the route's length for the ring: "850 m", "4.2km", "12km" */
static void total_text(char *b, u32 m) {
    char *q;
    if (m < 1000u) { q = putn(b, m, 1); put(q, " m"); }
    else if (m < 10000u) { q = putn(b, m / 1000u, 1); q = put(q, "."); q = putn(q, m % 1000u / 100u, 1); put(q, "km"); }
    else { q = putn(b, (m + 500u) / 1000u, 1); put(q, "km"); }
}

/* the ring's text, tapped through: the route's length, the distance done, the share done (the last two only once the phone sent progress) */
static void ring_text(MapApp *a, char *b) {
    MfMap rm; const MfMap *m = route_map(a, &rm);
    u32 len = m->length_m, rem = a->fix.remaining_m;
    if (!m->nroute) { put(b, "Map"); return; }
    if (a->lap > 1u && a->fix.has_progress) { b = put(b, "L"); b = putn(b, a->lap, 1); b = put(b, " "); }   /* the lap number leads every text from the second lap */
    if (!a->fix.has_progress || a->pmode == 0u) { total_text(b, len); return; }
    if (a->pmode == 1u) { total_text(b, rem < len ? len - rem : 0u); return; }
    { char *q = putn(b, a->fix.percent > 100u ? 100u : a->fix.percent, 1); put(q, "%"); }
}

/* a button changed the view: redraw on the next paced tick; the state file is rewritten (one small write per tap) */
static void changed(MapApp *a) { a->dirty = 1; a->ui_dirty = 1; log_save(a); }

static void act(MapApp *a, u32 zone, int repeating);
static void gps_popup(MapApp *a, int disable);
static void slot_popup(MapApp *a);
static void route_popup(MapApp *a);
static void slot_dim_labels(MapApp *a, int dim);
static int pin_at(MapApp *a, int x, int y);
static void step_save(MapApp *a, u32 now);
static void img_ev(lv_event_t *e) {
    MapApp *a; u32 code = lv_event_get_code(e);
    if (code != EV_PRESSED && code != EV_PRESSING && code != EV_RELEASED && code != EV_LONG_PRESSED && code != EV_DRAW_BEGIN) return;
    a = (MapApp *)lv_event_get_user_data(e);
    if (code == EV_DRAW_BEGIN) { a->drawn++; return; }
    if (a->pop) { a->zone = MU_NONE; return; }                       /* the popup is modal: the map ignores touches meanwhile */
    if (code == EV_LONG_PRESSED) {
        if (a->zone == MU_FIT && !a->drift && lv_tick_get() - a->t0 >= EXIT_GUARD_MS) { a->zone = MU_DEAD; gps_popup(a, mg_feed_on(&a->mg, gps_live(a), lv_tick_get())); }
        else if (a->zone == MU_PLAY && !a->drift && off_row(a) && lv_tick_get() - a->t0 >= EXIT_GUARD_MS) { a->zone = MU_DEAD; act(a, MU_STOP, 0); }
        else if (a->zone == MU_RING && !a->drift && a->fix.has_progress && lv_tick_get() - a->t0 >= EXIT_GUARD_MS) { a->zone = MU_DEAD; a->big = !a->big; a->dirty = 1; a->ui_dirty = 1; }   /* a hold on the percentage enlarges it */
        else if (a->zone == MU_NORTH && !a->drift && lv_tick_get() - a->t0 >= EXIT_GUARD_MS) { a->zone = MU_DEAD; slot_popup(a); }
        else if (a->zone == MU_NONE && !a->drift && lv_tick_get() - a->t0 >= EXIT_GUARD_MS) { a->zone = MU_DEAD; route_popup(a); }   /* a hold on a plain map point: find a route there */
        return;
    }
    if (code == EV_RELEASED) {
        u32 z = a->zone; a->zone = MU_NONE;
        if (!a->drift && z != MU_DEAD && a->g_shown != MG_SHOW_NONE) {
            if (a->g_shown == MR_SHOW_CARD) a->rt_msg_until = 0;
            mg_dismiss(&a->mg, a->g_shown); a->g_shown = MG_SHOW_NONE;
            lv_obj_add_flag(a->g_box, FL_HIDDEN); a->dirty = a->ui_dirty = 1; slot_dim_labels(a, 0);
        }
        if (!a->drift && z == MU_NONE && (a->menu == 1 || a->menu == 2)) { a->menu = 0; a->dirty = 1; a->ui_dirty = 1; }   /* a tap on the map closes the menu */
        else if (!a->drift && z == MU_NONE && lv_tick_get() - a->t0 >= EXIT_GUARD_MS && pin_at(a, a->pt[0], a->pt[1] - IMG_Y) >= 0) route_popup(a);   /* a tap on a pin: its name and the route choices */
        else if (a->hold_n && (z == MU_REVERSE || z == MU_FORWARD || z == MU_ROTL || z == MU_ROTR || z == MU_PACE_DN || z == MU_PACE_UP)) { u32 now = lv_tick_get(); a->hold_n = 0; if (a->off_on && z != MU_ROTL && z != MU_ROTR) step_save(a, now); changed(a); }   /* the action was done while held */
        else if (!a->drift && z != MU_NONE && z != MU_DEAD) act(a, z, 0);
        if (a->moved) { a->moved = 0; log_save(a); }                                                 /* once per drag */
        return;
    }
    a->t_touch = lv_tick_get();
    lv_indev_get_point(lv_indev_get_act(), a->pt);
    if (code == EV_PRESSED) {
        a->hold_t0 = lv_tick_get(); a->hold_n = 0; a->hold_last = 0; a->hold_acc = 0;
        a->down_x = a->pt[0]; a->down_y = a->pt[1]; a->drift = 0;
        a->zone = (u32)mu_hit_offline((int)a->menu, (int)off_row(a), (int)a->mh, a->pt[0], a->pt[1] - IMG_Y);
        if (a->big && !a->menu && a->zone == MU_RING) a->zone = MU_BIG;   /* a tap on the enlarged top button shrinks it */
    } else {
        i32 dx = a->pt[0] - a->last_x, dy = a->pt[1] - a->last_y, mx = a->pt[0] - a->down_x, my = a->pt[1] - a->down_y;
        if ((mx < 0 ? -mx : mx) + (my < 0 ? -my : my) > TAP_SLOP) a->drift = 1;
        if (a->zone == MU_NONE && (dx || dy)) { md_pan(&a->view, dx, dy); a->vw_on = 0; mf_clamp(&a->map, &a->view, PAN_MARGIN_M); a->follow = 0; a->loc_fit = 0; a->dirty = 1; a->drags++; a->moved = 1; }
    }
    a->last_x = a->pt[0]; a->last_y = a->pt[1];
}

/* ---- turning the map: a button sets a goal angle and the view turns to it over ROT_BASE_MS + ROT_MS_PER_DEG per degree, slow at both
   ends (smoothstep), at the pace of the redraws. A turn started while another runs goes from the angle shown to the new goal. ---- */
static u32 ease(u32 t, u32 total) { u32 x = t >= total ? 1024u : t * 1024u / total; return x * x * (3072u - 2u * x) >> 20; }   /* 0..1024, x*x*(3072-2x) < 2^32 */
static void turn_to(MapApp *a, u32 goal) {
    i32 d = (i32)((goal + 540u - a->view.angle) % 360u) - 180;           /* the shorter way round, -180..179 */
    a->ang_goal = goal % 360u; a->ang_from = a->view.angle; a->ang_delta = d; a->ang_t0 = lv_tick_get();
    a->ang_ms = ROT_BASE_MS + ROT_MS_PER_DEG * (u32)(d < 0 ? -d : d); a->ang_on = d != 0;
    if (!a->ang_on) { a->view.angle = a->ang_goal; md_view_update(&a->view); }
}
static u32 turn_goal(const MapApp *a) { return a->ang_on ? a->ang_goal : a->view.angle; }
/* the centre and zoom move to a new place the same way (as long as a turn in progress, if longer); a drag or a zoom button cancels it. A following dot is the goal's moving target. */
/* zoom is Q16 pixels per metre (mf_zoom_q16): the levels span 2^18, so the glide between them is done on that number */
static void view_to(MapApp *a, i32 cx, i32 cy, i32 zoom, u32 follow) {
    a->vw_cx0 = a->view.cx; a->vw_cy0 = a->view.cy; a->vw_z0 = (i32)mf_zoom_q16(&a->view); a->vw_cx1 = cx; a->vw_cy1 = cy; a->vw_z1 = zoom; a->vw_follow = follow;
    a->vw_t0 = lv_tick_get(); a->vw_ms = a->ang_on && a->ang_ms > VIEW_MS ? a->ang_ms : VIEW_MS; a->vw_on = 1;
}
static void anim_step(MapApp *a, u32 now) {
    u32 e;
    if (a->vw_on) {
        i32 k; e = now - a->vw_t0;
        if (a->vw_follow && a->fix.has_pos) { a->vw_cx1 = a->dx16; a->vw_cy1 = a->dy16; }
        if (e >= a->vw_ms) { k = 1024; a->vw_on = 0; } else k = (i32)ease(e, a->vw_ms);
        a->view.cx = a->vw_cx0 + (a->vw_cx1 - a->vw_cx0) * k / 1024; a->view.cy = a->vw_cy0 + (a->vw_cy1 - a->vw_cy0) * k / 1024;
        { i32 l0 = (i32)mf_zoom_log((md_u32)a->vw_z0), l1 = (i32)mf_zoom_log((md_u32)a->vw_z1);          /* evenly through the levels, not through pixels per metre */
          if (k >= 1024) mf_set_zoom_q16(&a->view, (md_u32)a->vw_z1); else mf_set_zoom_q16(&a->view, mf_zoom_exp((md_u32)(l0 + ((l1 - l0) * k) / 1024))); }
        mf_clamp(&a->map, &a->view, PAN_MARGIN_M); a->dirty = 1;
        if (!a->vw_on) log_save(a);
    }
    if (!a->ang_on) return;
    e = now - a->ang_t0;
    if (e >= a->ang_ms) { a->view.angle = a->ang_goal; a->ang_on = 0; }
    else { i32 c = (i32)a->ang_from + a->ang_delta * (i32)ease(e, a->ang_ms) / 1024; a->view.angle = (u32)((c % 360 + 360) % 360); }
    md_view_update(&a->view); a->dirty = 1;
    if (!a->ang_on && !(a->hold_n && (a->zone == MU_ROTL || a->zone == MU_ROTR))) log_save(a);   /* held turns are saved on release */
}

static void poll_pos(MapApp *a, u32 now);
static void gps_tick(MapApp *a, u32 now);
static void gps_status(MapApp *a, u32 now);
static void glide_step(MapApp *a, u32 now);
static void offline_tick(MapApp *a, u32 now, int force);
static void mr_sync(MapApp *a, u32 now, int force);
/* the no-GPS estimate, kept across a close in both modes (mapstepstate.h); tick is when it was last settled (off_t) */
static void step_save(MapApp *a, u32 now) {
    md_u8 b[MS_BYTES]; MsState s;
    if (a->err || !a->off_on) return;
    s.magic = MS_MAGIC; s.key = ms_route_key(&a->map) ^ a->map_crc; mcopy(&s.t, &a->offline, MS_BODY);
    ms_pack(b, &s); blob_save(STEP_STATE_PATH, b, MS_BYTES); a->step_save_t = now;
}
typedef char ms_layout[__builtin_offsetof(MapApp, lap) - __builtin_offsetof(MapApp, offline) == __builtin_offsetof(MsState, lap) - __builtin_offsetof(MsState, t) ? 1 : -1];
static void step_clear(void) { md_u8 b[MS_BYTES]; fill8(b, 0, sizeof b); blob_save(STEP_STATE_PATH, b, MS_BYTES); }
/* the tracking mode and stride changed (the phone's settings, or the band's Pace tab) */
static void set_offline_inner(MapApp *a, u32 now, u32 mode, u32 stride, int save) {
    if (mode == a->off_mode && stride == a->stride) return;
    if (a->off_on) offline_tick(a, now, 0); /* settle the old mode and stride first */
    if (a->off_on && a->off_mode == MC_MODE_STEPS && stride != a->stride) {
        u32 count = 0;
        if (step_observe(&count) != STEP_OK) mo_steps_rebase(&a->steps);
    }
    if (mode != a->off_mode) mo_steps_rebase(&a->steps);
    a->off_mode = mode; a->stride = stride;
    if (a->off_on) { offline_tick(a, now, 0); if (save) step_save(a, now); }
}
static void set_offline(MapApp *a, u32 now, u32 mode, u32 stride) { set_offline_inner(a, now, mode, stride, 1); }
/* The phone and band share this file. Read immediately before editing: `count` fields from `fields`/`values` (mc_patch), one write. */
static int cfg_write(const u32 *fields, const u32 *values, u32 count) {
    u8 b[MC_BYTES] = { 'M','C','F','1', 0,0,45,0, 0,0,75,0, 1,0, MC_DEF_ALERT_PCT,0, MC_DEF_ALERT_S,0, MC_F_ALL,0, 0,0 };
    i32 fd, n, written; u32 k;
    fd = f_open(CFG_PATH,"r");
    if (fd >= 0) { n = f_read(fd,b,MC_BYTES); f_close(fd); if (n <= 0) return 0; }
    else n = MC_BYTES;
    for (k = 0; k < count; k++) { if (!mc_patch(b,(u32)n,fields[k],values[k])) return 0; n = MC_BYTES; }
    fd = f_open(CFG_PATH,"w"); if (fd < 0) return 0;
    written = f_write(fd,b,MC_BYTES); f_close(fd); return written == (i32)MC_BYTES;
}
static int cfg_change(MapApp *a, u32 field, u32 value, u32 now) {
    if (!cfg_write(&field, &value, 1u)) return 0;
    if (field == MC_FIELD_TIMEOUT) { a->cfg_s=value; a->t_touch=now; }
    else if (field == MC_FIELD_MUSIC) a->music_route_only=value;
    else if (field == MC_FIELD_ALERTS) { a->acfg.flags = value ? (a->acfg.flags | MC_F_VIBRATE) : (a->acfg.flags & ~MC_F_VIBRATE); if (!value) { a->toast_on = 0; a->buzz2 = 0; } a->dirty = a->ui_dirty = 1; }
    a->cfg_t=now; a->cfg_ok=1; return 1;
}
/* The band's Pace tab edits (pace_local = an edit not yet in the file) go into the shared settings file, so the next run starts with them;
   a later phone edit of the same field replaces them there (docs/map-app.md, "Pace tab"). Not while a pace button is held. */
static void pace_save(MapApp *a, u32 now) {
    u32 f[4] = { MC_FIELD_SPEED, MC_FIELD_MODE, MC_FIELD_STRIDE, MC_FIELD_PACE_VIEW }, v[4];
    if (!a->pace_local || a->zone == MU_PACE_DN || a->zone == MU_PACE_UP) return;
    v[0] = a->speed; v[1] = a->off_mode; v[2] = a->stride; v[3] = a->pace_view;
    if (cfg_write(f, v, 4u)) { a->pace_local = 0; a->cfg_t = now; a->cfg_ok = 1; if (a->off_on) step_save(a, now); }
}
static void poll_cfg(MapApp *a, u32 now) {
    u8 b[MC_BYTES]; u32 n = 0, s, speed, mode, stride, music_route_only, ap, as, fl, am; i32 fd;
    if (a->cfg_ok && now - a->cfg_t < CFG_POLL_MS) return;
    a->cfg_t = now; a->cfg_ok = 1;
    fd = f_open(CFG_PATH, "r");
    if (fd >= 0) { i32 r = f_read(fd, b, MC_BYTES); if (r > 0) n = (u32)r; f_close(fd); }
    if (n && mc_parse(b, n, &s) && s != a->cfg_s) { a->cfg_s = s; a->t_touch = now; a->ui_dirty=1; }
    if (n && mc_music_route_only(b, n, &music_route_only) && a->music_route_only != music_route_only) { a->music_route_only = music_route_only; a->dirty=1; a->ui_dirty=1; }
    if (n && mc_alerts(b, n, &ap, &as, &fl) && mc_alert_m(b, n, &am)) {
        if (ap != a->acfg.pct || am != a->acfg.metres) {                       /* a new step announces only what comes next */
            a->acfg.pct = ap; a->acfg.metres = am;
            if (a->mr) a->mr_cfg_new = 1; else ma_rebase(&a->ast, &a->acfg);
        }
        a->alert_s = as; if (a->acfg.flags != (fl & MC_F_ALL)) { a->acfg.flags = fl & MC_F_ALL; a->ui_dirty = 1; if (!(fl & MC_F_VIBRATE)) { a->toast_on = 0; a->buzz2 = 0; a->dirty = 1; } }
    } else fl = 0xffffffffu;
    if (n && !a->pace_local && mc_speed(b, n, &speed) && speed != a->speed) {
        if (a->off_on) offline_tick(a, now, 0); /* consume elapsed time at the previous speed */
        a->speed = speed;
        if (a->pace_view) a->pace_s = mo_edit_pace(speed);
        a->ui_dirty = 1;
    }
    if (n && !a->pace_local && mc_offline(b, n, &mode, &stride)) set_offline(a, now, mode, stride);
    if (n && !a->pace_local && fl != 0xffffffffu) {                                /* the speed or pace view last chosen (by the band's Pace tab) */
        u32 pv = (fl & MC_F_PACE) && a->off_mode == MC_MODE_TIME;
        if (pv != a->pace_view) { a->pace_view = pv; if (pv) a->pace_s = mo_edit_pace(a->speed); a->ui_dirty = 1; }
    }
}
static void slot_check(MapApp *a, u32 now) {
    MlSlot slots[MLS_COUNT]; int status;
    if(now-a->slot_poll<1000u) return;
    a->slot_poll=now;
    status=slots_read(slots);
    if(!a->slot_valid) return;
    if(status<0 || (status==0 && a->manifest) || (status==1 && (!slots[a->slot].name[0] || slots[a->slot].crc!=a->map_crc || slots[a->slot].size!=a->fsize || (a->manifest && slots[a->slot].refs_crc!=a->slots[a->slot].refs_crc) || (!a->manifest && !refs_valid(a->slot,slots[a->slot].refs_crc))))) {
        a->slot_valid=0; rt_clear(a); a->fix.has_pos=0; a->fix.has_progress=0; a->follow=0; a->dirty=1; a->ui_dirty=1;
        if(a->slot_warning && !a->pop) lv_obj_clear_flag(a->slot_warning,FL_HIDDEN);
        active_save(0xffffffffu,0);
    }
    if(status==1) { mcopy(a->slots,slots,sizeof slots); if(!a->manifest) multi_guard(); a->manifest=1; }
    else if(status<0) a->manifest=2;
}
/* The estimate starts at the GPS-seeded point when there is no GPS (the old rule), and at the route start when the GPS is live: it is the plan to measure against. */
static void start_estimate(MapApp *a, u32 now, u32 total) {
    MoSeed none; fill8(&none, 0, sizeof none);
    mo_start(&a->offline, gps_live(a) ? &none : &a->gps_seed, total);
    a->off_on = 1; a->off_t = now; a->delta_on = 0;
}
/* A held advance/reverse button walks the route, faster the longer it is held: HOLD_MIN_PM to HOLD_MAX_PM permille of the route per second. */
static void hold_walk(MapApp *a, u32 now) {
    u32 held, pm, dt, total, step; MoTrack *t = &a->offline;
    if ((a->zone != MU_REVERSE && a->zone != MU_FORWARD) || a->drift || a->pop || !mo_total(&a->map)) return;
    held = now - a->hold_t0;
    if (held < HOLD_DELAY_MS) return;
    total = mo_total(&a->map);
    if (!a->hold_n) { if (!a->off_on) { start_estimate(a, now, total); } offline_tick(a, now, 0); a->hold_last = now; }
    dt = now - a->hold_last; if (dt > 100u) dt = 100u;
    a->hold_last = now; a->hold_n++;
    held -= HOLD_DELAY_MS; if (held > HOLD_RAMP_MS) held = HOLD_RAMP_MS;
    pm = HOLD_MIN_PM + (HOLD_MAX_PM - HOLD_MIN_PM) * held / HOLD_RAMP_MS;
    a->hold_acc += (total / 100u) * pm * dt; step = a->hold_acc / 10000u; a->hold_acc %= 10000u;
    if (!step) return;
    if (a->zone == MU_FORWARD) t->distance16 = step >= total - t->distance16 ? total : t->distance16 + step;
    else t->distance16 = step >= t->distance16 ? 0 : t->distance16 - step;
    if (t->distance16 == total) t->playing = 0;
    t->rem = 0; mo_steps_rebase(&a->steps);
    offline_tick(a, now, 1);
}
/* Repeat a held rotation or pace button after the same delay as route walking.
   Pace speeds up after two seconds; rotation keeps each eased turn distinct. */
static void hold_buttons(MapApp *a, u32 now) {
    u32 z = a->zone, held, interval;
    if ((z != MU_ROTL && z != MU_ROTR && z != MU_PACE_DN && z != MU_PACE_UP) || a->drift || a->pop || now - a->t0 < EXIT_GUARD_MS) return;
    if ((z == MU_PACE_DN || z == MU_PACE_UP) && !off_row(a)) return;
    held = now - a->hold_t0;
    if (held < HOLD_DELAY_MS) return;
    interval = (z == MU_PACE_DN || z == MU_PACE_UP) && held >= HOLD_FAST_AFTER_MS ? HOLD_FAST_MS : HOLD_REPEAT_MS;
    if (a->hold_n && now - a->hold_last < interval) return;
    a->hold_last = now; a->hold_n++;
    act(a, z, 1);
}
static int music_streaming(void) {
    u32 p = *(volatile u32 *)MSV_SLOT_ADDR; const MsvShared *m;
    if (!msv_ptr_ok(p)) return 0;
    m = (const MsvShared *)p;
    return msv_shared_ok(m) && m->pl_state == 2;      /* PL_STREAMING in player.h */
}
static void tick(lv_timer_t *tm) {
    MapApp *a = (MapApp *)timer_user_data(tm); u32 now = lv_tick_get();
    mr_sync(a, now, 0);                                              /* first: after a silent spell the worker's estimate and lap come back */
    poll_cfg(a, now);
    pace_save(a, now);
    if (!a->cfg_s || now - a->t_touch < a->cfg_s * 1000u) {          /* the screen is held on until the timeout after the last touch; then the firmware may blank it (wrist raise wakes it) */
        keep_screen_on();
        if (!a->held) { a->held = 1; screen_off_disable(1); }
    } else if (a->held) { a->held = 0; screen_off_disable(0); }
    if (a->err) return;
    slot_check(a,now);
    gps_tick(a, now);
    offline_tick(a, now, 0);
    hold_walk(a, now);
    hold_buttons(a, now);
    if (a->buzz2 && (i32)(now - a->buzz2_at) >= 0) { a->buzz2 = 0; if (a->acfg.flags & MC_F_VIBRATE) motor_once(4, 1); }
    if (a->toast_on && (i32)(now - a->toast_until) >= 0) { a->toast_on = 0; a->dirty = 1; a->ui_dirty = 1; }
    gps_status(a, now);
    rt_poll(a, now);
    { int music = music_streaming();
      if (!a->dirty && (u32)mm_full(music, a->music_route_only, now - a->t_touch) != a->drew_full) a->dirty = 1;
      if (a->dirty && now - a->t_last >= (now - a->t_touch >= TOUCH_FAST_MS && music ? MUSIC_PACE_MS : PACE_MS)) { a->t_last = now; a->dirty = 0; render(a); } }
    if (a->ui_dirty) { a->ui_dirty = 0; show(a); }
    if (now - a->t_anim >= 50u) { a->t_anim = now; anim_step(a, now); glide_step(a, now); }
    poll_pos(a, now);
}

/* ---- position. map_set_fix takes what the phone sent (the map's frame) as the new target: the dot glides there from where it is
   shown over about one fix interval (glide_step), so it moves with the screen's 10 Hz instead of once a second. The dot and the
   ring are drawn into the picture; the progress text is a label. Each part is hidden while its has_ flag is 0. ---- */
static i32 absi(i32 v) { return v < 0 ? -v : v; }
/* a shown-position change worth a redraw: at least one pixel at this zoom (the distance is capped so the product cannot overflow) */
static int px_far(i32 d, int zoom, int sh) { d = absi(d); if (d > (1 << 20)) d = 1 << 20; return d * zoom >= (4096 << sh); }
static void glide_step(MapApp *a, u32 now) {
    u32 e; i32 dx, dy;
    if (!a->fix.has_pos) return;
    e = now - a->tw_t0;
    dx = a->fix.x16 - a->sx16; dy = a->fix.y16 - a->sy16;
    if (e >= a->tw_ms || absi(dx) > 65536 || absi(dy) > 65536) { a->dx16 = a->fix.x16; a->dy16 = a->fix.y16; }     /* a jump of 4 km or more is not glided */
    else { a->dx16 = a->sx16 + dx * (i32)e / (i32)a->tw_ms; a->dy16 = a->sy16 + dy * (i32)e / (i32)a->tw_ms; }
    if (a->follow && a->hd_lock && now - a->hd_t >= HD_MS) {      /* keep the route ahead pointing up: every bend turns the map */
        MfMap rm; const MfMap *m = route_map(a, &rm); u32 hd;
        a->hd_t = now;
        if (mf_route_heading(m, a->dx16, a->dy16, a->fix.has_progress, a->fix.percent, &hd)) {
            i32 d = (i32)((hd + 540u - turn_goal(a)) % 360u) - 180;
            if (d >= HD_MIN_DEG || d <= -HD_MIN_DEG) turn_to(a, hd);
        }
    }
    if (a->follow) {
        if (!a->vw_on && (px_far(a->dx16 - a->view.cx, a->view.zoom, a->view.sh) || px_far(a->dy16 - a->view.cy, a->view.zoom, a->view.sh))) {
            a->view.cx = a->dx16; a->view.cy = a->dy16; mf_clamp(&a->map, &a->view, PAN_MARGIN_M); md_view_update(&a->view); a->dirty = 1;
        }
    } else {
        int sx, sy, on = mf_screen16(&a->view, a->dx16, a->dy16, (int)MAP_W, (int)a->mh, &sx, &sy);
        if (on ? (sx != a->dot_px || sy != a->dot_py) : a->dot_px != -9999) a->dirty = 1;
    }
}
/* follow the position, turned so the route runs up the screen, at a close zoom (the fit button with a position; also the first fix after GPS was requested on the band) */
static void focus_fix(MapApp *a) {
    u32 hd; MfMap rm; const MfMap *m = route_map(a, &rm);
    a->follow = 1; a->loc_fit = 0;
    a->hd_lock = 0;
    if (mf_route_heading(m, a->dx16, a->dy16, a->fix.has_progress, a->fix.percent, &hd)) { turn_to(a, hd); a->hd_lock = 1; a->hd_t = lv_tick_get(); }
    a->zl = MF_NZOOM - 3u;
    { MdView t = a->view; mf_level(&t, a->zl); view_to(a, a->dx16, a->dy16, (i32)mf_zoom_q16(&t), 1); } changed(a);
}
/* ---- the resident alert worker (mapresident.h; docs/map-app.md "Background alerts"). mr_thread is the only code that outlives the app: it is
   copied alone (section .text.mapres, between the markers mr_code_a and mr_code_b; no_reorder keeps the three in source order, which
   mr_code_ok checks), so it calls nothing of the image (flatten inlines every helper; the firmware calls are
   absolute addresses) and holds no pointer into it (the path, mode and name strings live in MapResident). mr_code_ok checks both at attach. ---- */
#define MR_SECTION __attribute__((section(".text.mapres"), noinline, used, no_reorder))
static MR_SECTION void mr_code_a(void) { __asm__ volatile(""); }
static MR_SECTION __attribute__((flatten)) void mr_thread(void *arg) {
    MapResident *r = (MapResident *)arg; u32 units = 1u;
    for (;;) {
        u32 now = lv_tick_get(), want, t0, elapsed;
        if (r->buzz2 && (i32)(now - r->buzz2_at) >= 0) { r->buzz2 = 0; if (r->armed && (r->cfg.flags & MC_F_VIBRATE)) { motor_once(4, 1); r->wbuzz++; } }
        if (mr_due(r, now)) {
            md_u8 b[MP_BYTES]; u32 n = 0, count = 0, value = 0; int ok = 0, ev;
            if (r->feed == MR_FEED_GPS) { i32 fd = f_open(r->path, r->mode); if (fd >= 0) { i32 z = f_read(fd, b, MP_BYTES); if (z > 0) n = (u32)z; f_close(fd); } }
            else if (r->feed == MR_FEED_STEPS) ok = step_observe(&count) == STEP_OK;
            if (mr_try_lock(r, MR_LOCK_WORKER)) {
                ev = mr_step(r, now, b, n, ok, count, &value);
                mr_unlock(r);
                if (ma_buzzes(&r->cfg, ev)) {
                    motor_once(4, 1); r->wbuzz++; if (ev == MA_LAP) { r->buzz2 = 1; r->buzz2_at = now + MA_BUZZ_GAP_MS; }
                    r->wake_seq++; MR_BARRIER(); aw_lcd_on();           /* screen on; mr_wake_tick brings the Map app back */
                }
            }
        }
        /* osDelay's unit is firmware dependent (music_app.c): calibrated from the measured sleep, never from an oversleep, as the Sets worker */
        if (mr_park(r) && r->signal) {                         /* idle: wait for the app's give, no timeout; an at-once failure drops to the timed sleep below */
            void *sig = r->signal; i32 st;
            t0 = lv_tick_get(); st = F(RT_SEM_TAKE, i32, (void *, u32))(sig, RT_WAIT_FOREVER); elapsed = lv_tick_get() - t0;
            if (st == 0 || (st == -2 && elapsed >= 1000u)) continue;
            r->signal = 0; MR_BARRIER();
        }
        want = r->buzz2 ? MA_BUZZ_GAP_MS : mr_period(r);
        t0 = lv_tick_get(); F(RT_OS_DELAY, u32, (u32))(want * units);
        elapsed = lv_tick_get() - t0;
        if (elapsed < want - want / 10u && units < 4096u) { u32 next = elapsed ? (want * units + elapsed - 1u) / elapsed : units * 2u; units = next > 4096u ? 4096u : next; }
    }
}
/* The slot still holds an app of the Map's name (as the Sets timer's sw_slot_ok): never open a slot another app took since. */
static inline __attribute__((always_inline)) int mr_hub_match(const F3xHeader *h, const char *name) {
    unsigned i;
    if (h->magic != F3X_MAGIC || h->version != 1 || h->fw_id != F3X_FW) return 0;
    for (i = 0; i < sizeof h->name; i++) { if (h->name[i] != name[i]) return 0; if (!name[i]) return 1; }
    return 0;
}
/* GUI thread, every MR_WAKE_MS, from the copied code (the timer outlives the app): after a worker vibration, give the Map's own tick
   MR_WAKE_WAIT_MS to show the app is on screen, else open its hub slot, through Hub first when the host window is not free (setswake.h). */
static MR_SECTION __attribute__((flatten)) void mr_wake_tick(lv_timer_t *t) {
    MapResident *r = (MapResident *)timer_user_data(t); u32 seq, now;
    if (!r) return;
    now = lv_tick_get(); seq = r->wake_seq; MR_BARRIER();
    if (seq != r->wake_seen) { r->wake_seen = seq; r->wake_pending = 1; r->wake_stage = 0; r->wake_since = now; }
    if (!r->wake_pending) return;
    if (!r->armed || !r->wake_slot || (i32)(r->beat - r->wake_since) >= 0 || now - r->wake_since > AW_SETTLE_MS) { r->wake_pending = 0; return; }
    if (now - r->wake_since < MR_WAKE_WAIT_MS || AW_WM[0x2a]) return;   /* never a second window request while the manager transitions */
    { F3xHeader h; i32 fd = f_open(r->hub_path, r->mode), z; int ok = 0;
      if (fd >= 0) { z = f_read(fd, &h, sizeof h); ok = z == (i32)sizeof h && mr_hub_match(&h, r->app_name); f_close(fd); }
      if (!ok) { r->wake_pending = 0; return; } }
    if (!AW_HOST_REC[7] || aw_current() == AW_HOST_ID) {
        if (!r->wake_stage) { r->wake_stage = 1; wm_open(2, AW_HUB_ID, 0x176f, 0xf); }
        return;
    }
    r->wake_pending = 0; r->wake_stage = 0;
    wm_open(2, AW_HOST_ID, 0x100u + r->wake_slot - 1u, 0xf);
}
static MR_SECTION void mr_code_b(void) { __asm__ volatile(""); }
/* The worker's code slice [lo, hi): in order, bounded, no branch out of it, no word pointing into this image. */
static int mr_branch_out(u32 at, u32 h1, u32 h2, u32 lo, u32 hi) {
    u32 s, j1, j2, imm, t;
    if ((h1 & 0xf800u) != 0xf000u || !(h2 & 0x8000u)) return 0;
    s = (h1 >> 10) & 1u; j1 = (h2 >> 13) & 1u; j2 = (h2 >> 11) & 1u;
    if (h2 & 0x5000u) {                                       /* B.W (T4), BL, BLX */
        imm = s << 24 | (~(j1 ^ s) & 1u) << 23 | (~(j2 ^ s) & 1u) << 22 | (h1 & 0x3ffu) << 12 | (h2 & 0x7ffu) << 1; if (s) imm |= 0xfe000000u;
        t = at + 4u + imm; if (!(h2 & 0x1000u)) t &= ~3u;
    } else {                                                  /* B<c>.W (T3); cond 14/15 is not a branch */
        if (((h1 >> 6) & 0xfu) >= 0xeu) return 0;
        imm = s << 20 | j2 << 19 | j1 << 18 | (h1 & 0x3fu) << 12 | (h2 & 0x7ffu) << 1; if (s) imm |= 0xfff00000u;
        t = at + 4u + imm;
    }
    return t < lo || t >= hi;
}
static int mr_code_ok(u32 *lo, u32 *hi) {
#ifdef F3X_BUILD
    u32 p, me = (u32)&f3x_app, a = (u32)mr_code_a & ~1u, b = (u32)mr_code_b & ~1u, t = (u32)mr_thread & ~1u, w = (u32)mr_wake_tick & ~1u;
    *lo = a < b ? a : b; *hi = (a < b ? b : a) + 2u;              /* each marker is one 2-byte bx lr */
    if (t <= *lo || t >= *hi - 2u || w <= *lo || w >= *hi - 2u || *hi - *lo > MR_CODE_MAX) return 0;
    for (p = *lo; p + 2u <= *hi; ) {                             /* in instruction order: a 32-bit instruction starts 0xe800..0xffff */
        u32 h1 = *(const u16 *)p;
        if (h1 < 0xe800u || p + 4u > *hi) { p += 2u; continue; }
        if (mr_branch_out(p, h1, *(const u16 *)(p + 2u), *lo, *hi)) return 0;   /* (a literal word read as code can only refuse, never pass) */
        p += 4u;
    }
    for (p = (*lo + 3u) & ~3u; p + 4u <= *hi; p += 4u) { u32 w = *(const u32 *)p; if (w - (me - 0x20000u) < 0x40000u) return 0; }
    return 1;
#else
    (void)lo; (void)hi; return 0;
#endif
}
static int mr_same_code(const MapResident *r, u32 lo, u32 hi) {
    const u8 *c = (const u8 *)r->code + (lo & 3u), *m = (const u8 *)lo; u32 i;
    if (r->code_size != hi - lo || !msv_ptr_ok((u32)r->code)) return 0;
    for (i = 0; i < hi - lo; i++) if (c[i] != m[i]) return 0;
    return 1;
}
/* The worker of this band session, or a new one (the slot word is cleared by every reset). *err: 1 unsupported / no memory, 2 another build. */
/* GUI thread, at each Map open: find the Map's hub slot again (an update may move it), and start the wake timer once, its callback in
   the copied code. No slot or no timer: the worker still vibrates, it only cannot bring the app back. */
static void mr_wake_attach(MapResident *r, u32 lo) {
#ifdef F3X_BUILD
    u32 s; char path[20], *q; F3xHeader h;
    r->wake_slot = 0;
    for (s = 0; s < F3X_SLOTS && !r->wake_slot; s++) {
        i32 fd; q = put(path, "/user/hub/a"); q = putn(q, s, 2); put(q, ".f3x");
        fd = f_open(path, "r"); if (fd < 0) continue;
        if (f_read(fd, &h, sizeof h) == (i32)sizeof h && mr_hub_match(&h, f3x_app.name)) {
            put(r->hub_path, path); put(r->app_name, f3x_app.name);   /* matched above: at most 23 characters */ r->wake_slot = s + 1u;
        }
        f_close(fd);
    }
    if (!r->wake_timer) r->wake_timer = lv_timer_create((void (*)(lv_timer_t *))((((u32)r->code + (lo & 3u) + (((u32)mr_wake_tick & ~1u) - lo))) | 1u), MR_WAKE_MS, r);
#else
    (void)r; (void)lo;
#endif
}
typedef char mr_heapguard_bound[MR_FOOTPRINT <= HG_MAP_RESIDENT ? 1 : -1];   /* the Map/Opus guard counts the worker (heapguard.h) */
static MapResident *mr_attach(u32 *err) {
    MapResident *r; u8 *code; u32 lo, hi, p;
    *err = 1;
    if (!rt_supported() || *(const volatile u32 *)MR_SLOT_FLASH != 0u || !mr_code_ok(&lo, &hi)) return 0;
    p = *(volatile u32 *)MR_SLOT_ADDR;
    if (p) {
        *err = 2;
        if (!msv_ptr_ok(p)) return 0;
        r = (MapResident *)p;
        if (r->magic != MR_MAGIC) return 0;
        if (r->abi != MR_ABI || r->size != sizeof *r) { r->armed = 0; return 0; }
        if (!mr_same_code(r, lo, hi)) { r->armed = 0; return 0; }   /* the copy of another Map build: silence it, the app vibrates itself */
        mr_wake_attach(r, lo);
        *err = 0; return r;
    }
    r = (MapResident *)app_malloc(sizeof *r);
    if (!r || !msv_ptr_ok((u32)r)) { if (r) app_free(r); return 0; }
    code = (u8 *)app_malloc(hi - lo + 4u);
    if (!code || !msv_ptr_ok((u32)code)) { if (code) app_free(code); app_free(r); return 0; }
    fill8(r, 0, sizeof *r);
    mcopy(code + (lo & 3u), (const void *)lo, hi - lo);       /* the same address modulo 4: the literal loads stay aligned */
    r->magic = MR_MAGIC; r->abi = MR_ABI; r->size = sizeof *r; r->code = code; r->code_size = hi - lo; ma_init(&r->st, 1u);
    put(r->path, POS_PATH); put(r->mode, "r"); put(r->name, "map_alert");
    r->attr.name = r->name; r->attr.stack_size = MR_STACK; r->attr.priority = MR_PRIORITY; r->attr.tz_module = 1;
    r->thread = F(RT_OS_NEW, void *, (u32, void *, const void *))(((u32)code + (lo & 3u) + (((u32)mr_thread & ~1u) - lo)) | 1u, r, &r->attr);
    if (!r->thread) { app_free(code); app_free(r); return 0; }
    if (rt_sem_supported()) { void *sig = F(RT_SEM_NEW, void *, (u32, u32, const void *))(1u, 0u, 0); MR_BARRIER(); r->signal = sig; }   /* after the thread: a failed start leaks no semaphore; the worker reads it each loop (0: timed sleeps) */
    *(volatile u32 *)MR_SLOT_ADDR = (u32)r;
    mr_wake_attach(r, lo);
    *err = 0; return r;
}
/* With the lock held: take back what the worker did while the app's tick was silent (the no-GPS estimate, the lap), then hand over the
   current settings and feed. */
static void mr_takeback(MapApp *a) {
    MapResident *r = a->mr;
    if (a->mr_reset) { /* local run/map reset wins over stale resident state, before any evaluation */
        a->mr_reset = 0; a->mr_seen = r->wevals; ma_init(&r->st, a->lap); r->buzz2 = 0;
        return;
    }
    if (r->wevals != a->mr_seen) {
        a->mr_seen = r->wevals;
        if (!a->mg.stop && r->feed == MR_FEED_GPS && (!a->pos_last || (i32)(r->pos_last - a->pos_last) > 0)) { a->pos_seq = r->pos_seq; a->pos_last = r->pos_last; }
        if (a->off_on && r->st.lap != a->lap && (r->feed == MR_FEED_TIME || r->feed == MR_FEED_STEPS)) a->lap_snap = 1;
        if (a->off_on && (r->feed == MR_FEED_TIME || r->feed == MR_FEED_STEPS)) { mcopy(&a->offline, &r->off, sizeof a->offline); mcopy(&a->steps, &r->steps, sizeof a->steps); a->off_t = r->off_t; }
    }
    a->lap = r->st.lap;
}
static void mr_publish(MapApp *a) {
    MapResident *r = a->mr; MfMap rm; u32 gps;
    if (a->mr_cfg_new) { a->mr_cfg_new = 0; ma_rebase(&r->st, &a->acfg); }
    r->cfg = a->acfg;
    /* GPS only while the phone's feed delivers (a new fix within MR_GPS_FRESH_MS): a closed Map with no feed reads no file */
    gps = !a->rt_pending && !a->mg.stop && a->slot_valid && a->pos_last && lv_tick_get() - a->pos_last < MR_GPS_FRESH_MS;
    r->feed = a->err ? MR_FEED_NONE : gps ? MR_FEED_GPS : a->off_on ? (a->off_mode == MC_MODE_STEPS ? MR_FEED_STEPS : MR_FEED_TIME) : MR_FEED_NONE;
    if (a->rt_len && (!a->off_on || gps) && a->slot_valid) {
        if (r->overlay_seq != a->rt.seq || r->map_crc != a->map_crc || r->overlay_n != a->rt.n) {
            mcopy(r->overlay_pts, a->rt.pts, a->rt.n * 4u);
            r->overlay_seq = a->rt.seq; r->overlay_n = a->rt.n; r->overlay_scale = a->map.scale;
        }
    } else { r->overlay_seq = 0; r->overlay_n = 0; }
    r->map_crc = a->map_crc; r->need_crc = a->manifest != 0u; r->route_m = route_map(a, &rm)->length_m; r->total16 = mo_total(&a->map);
    r->speed = a->speed; r->stride = a->stride; r->off_t = a->off_t; r->pos_seq = a->pos_seq; r->pos_last = a->pos_last;
    mcopy(&r->off, &a->offline, sizeof r->off); mcopy(&r->steps, &a->steps, sizeof r->steps);
}
/* Every tick: the heartbeat that keeps the worker quiet, and four times a second the hand-over (never waits for the lock). */
static void mr_sync(MapApp *a, u32 now, int force) {
    MapResident *r = a->mr;
    if (!r) return;
    r->beat = now;
    if (!force && !a->mr_reset && now - a->mr_pub_t < 250u) return;
    if (!mr_try_lock(r, MR_LOCK_APP)) return;
    mr_takeback(a); mr_publish(a); mr_unlock(r); a->mr_pub_t = now;
    { u32 on = (u32)mr_active(r);                                    /* published first, then a parked worker is woken: only when its feed turns active */
      if (on && !a->mr_was_active && r->signal) { MR_BARRIER(); F(RT_SEM_GIVE, i32, (void *))(r->signal); }
      a->mr_was_active = on; }
}
/* Stop and successful map selection end the run, unlike pause or close. */
static void reset_lap(MapApp *a, u32 now) {
    a->lap = 1; a->lap_snap = 0; a->toast_on = 0; a->buzz2 = 0;
    ma_init(&a->ast, 1u);
    if (a->mr) { a->mr_reset = 1; mr_sync(a, now, 1); }
    a->dirty = a->ui_dirty = 1;
}
static void alert_show(MapApp *a, u32 now, int ev, u32 value) {      /* the strip for alert_s seconds and, when set, one vibration (two for a lap) */
    char *q = a->toast1; u32 n = ma_buzzes(&a->acfg, ev);
    if (!(a->acfg.flags & MC_F_VIBRATE)) return;
    if (ev == MA_LAP) { q = put(q, "LAP "); q = putn(q, value, 1); *q = 0; }
    else if (a->acfg.metres) total_text(q, value);
    else { q = putn(q, value, 1); put(q, "%"); }
    a->toast_on = 1; a->toast_until = now + a->alert_s * 1000u; a->dirty = 1; a->ui_dirty = 1;
    if (n) { motor_once(4, 1); if (n > 1u) { a->buzz2 = 1; a->buzz2_at = now + MA_BUZZ_GAP_MS; } }
}
/* At a step mark while the GPS and the estimate both run: how far the estimate (the plan, at the configured pace) is from the GPS, in seconds
   of that pace. The estimate ahead of the GPS means the walker is late: red +M:SS; early: green -M:SS; level: white 0:00. Distances are compared as a
   fraction of the route, scaled by the GPS route's length, because the calculated route and the map's own route differ in length. */
static void alert_delta_set(MapApp *a, u32 now, u32 done_m, u32 len_m) {
    u32 secs; int late; char *q = a->delta_txt;
    a->delta_on = 0;
    offline_tick(a, now, 0);                              /* the estimate to this very moment */
    if (!a->speed || !mo_total(&a->map) || !len_m) return;
    secs = mo_delta_s(a->offline.distance16, mo_total(&a->map), done_m, len_m, a->speed, &late);
    if (secs) *q++ = late ? '+' : '-';
    q = putn(q, secs / 60u, 1); *q++ = ':'; q = putn(q, secs % 60u, 2); *q = 0;
    a->delta_col = !secs ? MU_WHITE : late ? MU_RED : MU_GREEN; a->delta_on = 1;
}
static void map_set_fix(MapApp *a, const MapFix *f) {
    u32 now = lv_tick_get(), had_pos;
    u32 ring = f->accuracy_m != a->fix.accuracy_m || f->has_pos != a->fix.has_pos || f->has_progress != a->fix.has_progress || (f->has_progress && f->percent != a->fix.percent);
    u32 txt = f->has_progress != a->fix.has_progress || f->percent != a->fix.percent || f->remaining_m / 100u != a->fix.remaining_m / 100u;   /* the ring's text */
    if (f->has_pos && !a->fix.has_pos) { a->dx16 = f->x16; a->dy16 = f->y16; }          /* the first position appears where it is */
    a->sx16 = a->dx16; a->sy16 = a->dy16; a->tw_t0 = now; a->tw_ms = a->iv_ms + a->iv_ms / 8u;   /* a little longer than the interval: late fixes stall the dot less */
    had_pos = a->fix.has_pos; a->fix = *f;
    if (f->has_pos) a->mg.state = MG_IDLE;       /* a new position clears a previous one-off failure */
    if (a->err) return;
    {   /* the alert rule (mapalert.h) on the shared state; whoever evaluates a crossing first alerts it, so app and worker never both do */
        MaSample x; MfMap rm; u32 value = 0; int ev = MA_NONE;
        x.valid = f->has_progress; x.percent = f->percent; x.done_m = ma_done_m(route_map(a, &rm)->length_m, f->remaining_m);
        if (!a->mr) { ev = ma_eval(&a->ast, &a->acfg, &x, &value); a->lap = a->ast.lap; }
        else if (mr_try_lock(a->mr, MR_LOCK_APP)) { mr_takeback(a); ev = ma_eval(&a->mr->st, &a->acfg, &x, &value); a->lap = a->mr->st.lap; mr_publish(a); mr_unlock(a->mr); }
        if (ev) { a->delta_on = 0; if (ev == MA_STEP && a->off_on && f->has_progress && gps_live(a)) alert_delta_set(a, now, x.done_m, route_map(a, &rm)->length_m); alert_show(a, now, ev, value); }
    }
    if (a->gps_pan && f->has_pos && !had_pos) {   /* the GPS just asked for on the band answered: show where it is */
        a->gps_pan = 0;
        if (!a->off_on && now - a->gps_pan_t < GPS_PAN_MS) focus_fix(a);
    }
    if (!f->has_pos) { a->dirty = 1; }
    if (ring) a->dirty = 1;
    if (txt) a->ui_dirty = 1;
}
/* The estimate belongs to the band, and continues without a phone connection. */
static void offline_tick(MapApp *a, u32 now, int force) {
    u32 total, elapsed, count = 0; MapFix f;
    if (!a->off_on) return;
    total = mo_total(&a->map); elapsed = now - a->off_t; a->off_t = now;
    if (a->off_mode == MC_MODE_STEPS) {
        u32 was_playing = a->offline.playing;
        int ok = step_observe(&count) == STEP_OK;
        mo_steps_sample(&a->offline, &a->steps, ok, count, a->stride, total);
        if (was_playing && !a->offline.playing) step_save(a, now);
        if (a->offline.playing && now - a->step_save_t >= STEP_SAVE_MS) step_save(a, now);
    } else mo_advance(&a->offline, elapsed, a->speed, total);
    if ((a->acfg.flags & MC_F_LAPS) && total && a->offline.distance16 >= total) { a->offline.distance16 = 0; a->offline.rem = 0; a->offline.playing = 1; mo_steps_rebase(&a->steps); a->lap_snap = 1; }   /* the circuit starts over */
    if (!force && !a->lap_snap && now - a->off_draw < 250u) return;
    a->off_draw = now;
    if (gps_live(a)) { a->lap_snap = 0; a->dirty = 1; return; }   /* the GPS owns the fix, progress and marks: the estimate only moves its own dot */
    fill8(&f, 0, sizeof f);
    if (!mo_position(&a->map, a->offline.distance16, &f.x16, &f.y16)) return;
    f.has_pos = f.has_progress = 1;
    f.percent = (mo_fraction(a->offline.distance16, total) * 100u) >> 16;
    f.remaining_m = (total - a->offline.distance16) / 16u;
    map_set_fix(a, &f);
    if (a->lap_snap) {
        a->lap_snap = 0; a->sx16 = a->dx16 = f.x16; a->sy16 = a->dy16 = f.y16;
        if (a->follow) { a->vw_on = 0; a->view.cx = f.x16; a->view.cy = f.y16; mf_clamp(&a->map, &a->view, PAN_MARGIN_M); md_view_update(&a->view); }
        a->dirty = 1;
    }
}
/* four times a second: read POS_PATH; a new sequence number is a new fix. The first read only sets the baseline. */
static void poll_pos(MapApp *a, u32 now) {
    u8 b[MP_BYTES]; u32 n = 0; i32 fd; MpFix f;
    if (a->err || !a->img) return;
    if (a->pos_ok && now - a->pos_t < POS_POLL_MS) return;
    a->pos_t = now;
    fd = f_open(POS_PATH, "r");
    if (fd >= 0) { i32 r = f_read(fd, b, MP_BYTES); if (r > 0) n = (u32)r; f_close(fd); }
    if (n && (!mp_parse(b, n, &f) || !a->slot_valid || (f.has_map ? f.map_crc != a->map_crc : a->manifest != 0))) { a->pos_short++; n = 0; }
    if (n) {
        if (!a->pos_base) { a->pos_base = 1; a->pos_seq = f.seq; }
        else if (f.seq != a->pos_seq && a->mg.stop) a->pos_seq = f.seq;     /* fixes already in flight after GPS OFF are consumed, not shown: otherwise the last one reappears when the stop completes */
        else if (f.seq != a->pos_seq) {
            MapFix m; u32 d = f.seq - a->pos_seq, was_live = gps_live(a);
            if (a->pos_last && a->fix.has_pos && d >= 1u && d <= 4u && now - a->pos_last < 4000u) {     /* learn the interval between fixes (smoothed, 0.5 to 3 s) */
                u32 obs = (now - a->pos_last) / d; a->iv_ms = (3u * a->iv_ms + obs) / 4u;
                if (a->iv_ms < 500u) a->iv_ms = 500u;
                if (a->iv_ms > 3000u) a->iv_ms = 3000u;
            }
            m.accuracy_m = f.accuracy_m; m.has_pos = 1; m.x16 = f.x16; m.y16 = f.y16; m.has_progress = f.has_progress; m.percent = f.percent; m.remaining_m = f.remaining_m;
            a->pos_seq = f.seq; a->pos_last = now; a->pos_ok = 1;
            if (!a->pos_seen++) log_save(a);                   /* once: the first fix is on record for the capture */
            if (a->off_on && !was_live) { a->fix.has_progress = 0; reset_lap(a, now); }   /* the marks now follow the GPS, from its own progress; the estimate keeps walking */
            if (a->rt_len) {
                u32 prev_valid = a->fix.has_progress, prev_pct = a->fix.percent;
                if (a->mr && !a->mr_reset && mr_try_lock(a->mr, MR_LOCK_APP)) {
                    prev_valid = a->mr->st.has_prev; prev_pct = a->mr->st.prev_pct; mr_unlock(a->mr);
                }
                m.has_progress = mr_project(a->rt.pts, a->rt.n, a->map.scale, a->rt.length_m,
                                            m.x16, m.y16, m.accuracy_m, prev_valid, prev_pct,
                                            &m.percent, &m.remaining_m);
                if (!m.has_progress) m.percent = m.remaining_m = 0;
            } else if (a->rt_pending) { m.has_progress = m.percent = m.remaining_m = 0; }
            mo_seed_record(&a->gps_seed, !a->rt_len && !a->rt_pending && f.has_progress, f.percent);
            if (a->off_on && !was_live) { a->dx16 = m.x16; a->dy16 = m.y16; }       /* the dot jumps from the estimate to the GPS */
            map_set_fix(a, &m); a->dirty = 1;
        }
    }
    a->pos_ok = 1;
    if (!a->off_on && a->fix.has_pos && a->pos_seen && now - a->pos_last > POS_STALE_MS) { MapFix none; fill8(&none, 0, sizeof none); map_set_fix(a, &none); }
}

/* ---- the drawn controls: each tap is ignored in the first EXIT_GUARD_MS (the tap that opened the app releases on the picture) ---- */
static void set_zoom(MapApp *a, u32 zl) { if (zl < a->zmin) zl = a->zmin; a->vw_on = 0; a->zl = zl; mf_level(&a->view, zl); md_view_update(&a->view); changed(a); }
static void leave(MapApp *a) {
    if (a->mr && !(a->rt_len && (!a->off_on || gps_live(a)) && !a->mg.stop && a->pos_last && lv_tick_get() - a->pos_last < MR_GPS_FRESH_MS)) a->mr->armed = 0; /* Exit keeps an active calculated GPS route running */
    log_save(a);
    wm_open(3, -1, 0, BACK_ANIM);                /* the Hub's own "back": the map keeps its swipes, so this is the way out */
}
/* ---- "Enable GPS?": a small panel over the map. Yes replies to the companion's notification with NT_GPS_ON (transport.h), which starts the phone's
   position feed; the panel then shows what happened and closes by itself. The panel is deleted from the tick, never inside its own button's event. ---- */
#define POP_RESULT_MS 4000u
#define STOP_SENT_MS 3000u            /* "Request sent" stays this long after GPS OFF */
static void gps_end(MapApp *a, const char *msg, const char *detail) {
    set_txt(a->pop_txt, a->cp, msg);
    set_txt(a->pop_detail, a->cpd, detail);
    lv_obj_add_flag(a->pop_yes, FL_HIDDEN); lv_obj_add_flag(a->pop_no, FL_HIDDEN);
    a->pop_buttons=0; a->dirty=1;
    a->pop_close = lv_tick_get() + POP_RESULT_MS;
}
static void gps_btn(lv_event_t *e) {
    MapApp *a = (MapApp *)lv_event_get_user_data(e); lv_obj_t *t = lv_event_get_target(e);
    if (lv_event_get_code(e) == EV_GESTURE && a->pop && !a->pop_route) {      /* a swipe closes it, like the map chooser */
        if (lv_indev_get_gesture_dir(lv_indev_get_act()) == 2u) { a->pop_close = lv_tick_get() + 1u; ui_gesture_consume(); }
        return;
    }
    if (lv_event_get_code(e) != EV_CLICKED || !a->pop || a->pop_close) return;
    if (t != a->pop_yes) { a->pop_close = lv_tick_get() + 1u; return; }        /* No, or a tap on the dark background, just closes */
    if (!transport_open_ble(&a->tr, lv_tick_get()^(lv_tick_get()>>8))) { gps_end(a, "Not enough memory", "Reopen the map"); return; }
    if (transport_post_text(&a->tr, a->pop_disable ? NT_GPS_OFF : NT_GPS_ON)) {
        if (a->pop_disable) {      /* the band goes to its no-GPS state at once; the phone's answer comes later as a card (gps_status) */
            MapFix none; fill8(&none, 0, sizeof none); a->gps_pan = 0; a->pos_last = 0; mg_stop(&a->mg, lv_tick_get()); map_set_fix(a, &none); mr_sync(a, lv_tick_get(), 1);
            gps_end(a, "Request sent", "Stopping GPS"); a->pop_close = lv_tick_get() + STOP_SENT_MS;
        }
        else { mg_request(&a->mg, lv_tick_get()); a->gps_pan = 1; a->gps_pan_t = lv_tick_get(); a->pop_close = lv_tick_get() + 1u; }
    }
    else if (a->tr.nt.why == NT_NO_PHONE) gps_end(a, "Phone disconnected", "Reconnect the phone");
    else gps_end(a, "GPS request failed", "Try again");
    transport_close(&a->tr);
}
/* the status label under the header: "Acquiring GPS..." / "GPS unavailable" + the reason (mapgps.h decides), hidden once a position is shown */
static void gps_status(MapApp *a, u32 now) {
    u32 show, reason, sc; u8 b[MG_BYTES]; u32 n = 0, s, st, re; i32 fd;
    if (a->err || !a->g_box) return;
    if (!a->g_t || now - a->g_t >= GPS_POLL_MS) {
        a->g_t = now ? now : 1u;
        fd = f_open(GPS_PATH, "r");
        if (fd >= 0) { i32 r = f_read(fd, b, MG_BYTES); if (r > 0) n = (u32)r; f_close(fd); }
        if (n && mg_parse(b, n, &s, &st, &re)) mg_record(&a->mg, s, st, re, now); else mg_none(&a->mg);
    }
    sc = a->pop ? 0u : mg_stop_check(&a->mg, now);      /* the result card waits until the "Request sent" panel has closed, so the two never overlap */
    if (sc) { mg_stop_done(&a->mg); if (sc == 1) rt_card(a, "GPS stopped", "Phone confirmed", now, RT_CARD_OK_MS); else rt_card(a, "No reply from phone", "Check phone app", now, RT_CARD_FAIL_MS); }
    show = mg_show(&a->mg, (int)a->fix.has_pos, now);
    if (a->rt_msg_until && (i32)(now - a->rt_msg_until) < 0) show = MR_SHOW_CARD; else a->rt_msg_until = 0;
    if (a->pop) show = MG_SHOW_NONE; /* confirmation dialogs take precedence, not the Controls menu */
    reason = a->mg.reason;
    if (show == a->g_shown && (show != MG_SHOW_UNAVAILABLE || reason == a->g_reason) && (show != MR_SHOW_CARD || a->rt_msg_ver == a->rt_msg_shown)) return;
    a->g_shown = show; a->g_reason = reason; a->dirty = 1; a->ui_dirty = 1;
    slot_dim_labels(a, show != MG_SHOW_NONE);
    if (show == MG_SHOW_NONE) { lv_obj_add_flag(a->g_box, FL_HIDDEN); return; }
    if (show == MR_SHOW_CARD) { a->rt_msg_shown = a->rt_msg_ver; set_txt(a->g_t1, a->g_c1, a->rt_title); set_txt(a->g_t2, a->g_c2, a->rt_detail); }
    else { set_txt(a->g_t1, a->g_c1, mg_title(show)); set_txt(a->g_t2, a->g_c2, mg_detail(show, reason)); }
    lv_obj_clear_flag(a->g_box, FL_HIDDEN);
}
static void gps_popup(MapApp *a, int disable) {
    /* like the map chooser: the map darkened, one centred column of rounded buttons, no back button (a tap outside or a swipe closes) */
    int top, y0;
    if (a->pop) return;
    a->pop_disable = (u32)disable; a->cp[0] = a->cpd[0] = 0;
    top = ((int)a->mh - 190) / 2; y0 = top + 58;
    a->slot_overlay = 1; render(a); slot_dim_labels(a, 1);
    a->pop = mk_box(a->root, 0, 0, 256, (int)a->mh, 0, C_BLACK);
    set_bg_opa(a->pop, 0); lv_obj_clear_flag(a->pop, FL_GESTURE_BUBBLE);
    lv_obj_add_event_cb(a->pop, gps_btn, 0, a);
    a->pop_txt = mk_text(a->pop, 8, top, 240, FT_BTN, C_WHITE, ALIGN_CENTER, disable ? "Disable GPS?" : "Enable GPS?");
    a->pop_detail = mk_text(a->pop, 0, top + 30, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "");
    a->pop_yes = mk_box(a->pop, 48, y0, 160, 56, 16, MU_DARK);
    a->pop_no = mk_box(a->pop, 48, y0 + 68, 160, 56, 16, MU_DARK);
    set_bg_opa(a->pop_yes, 0); set_bg_opa(a->pop_no, 0);
    lv_obj_clear_flag(a->pop_yes, FL_GESTURE_BUBBLE); lv_obj_clear_flag(a->pop_no, FL_GESTURE_BUBBLE);
    lv_obj_add_event_cb(a->pop_yes, gps_btn, 0, a); lv_obj_add_event_cb(a->pop_no, gps_btn, 0, a);
    mk_text(a->pop_yes, 0, 16, 160, FT_BTN, C_WHITE, ALIGN_CENTER, "Yes");
    mk_text(a->pop_no, 0, 16, 160, FT_BTN, C_WHITE, ALIGN_CENTER, "No");
    a->pop_kind = 1; a->pop_buttons = 1; a->pop_top = (u32)y0; a->dirty = 1; popup_hide_root_labels(a);
    a->pop_close = 0;
}
/* ---- the held map point: a small popup asks how to travel (car, bike, walk), then the request goes out. The point was measured when the hold fired. ---- */
static void route_send(MapApp *a, u32 mode) {
    char text[MR_TEXT_MAX]; u32 now = lv_tick_get();
    if (a->rt_pending) { rt_card(a, "Please wait", "Request in progress", now, RT_CARD_FAIL_MS); return; }
    mr_text(text, mode, a->rt_x, a->rt_y, a->map_crc);
    if (!transport_open_ble(&a->tr, lv_tick_get()^(lv_tick_get()>>8))) { rt_card(a, "Not enough memory", "Reopen the map", now, RT_CARD_FAIL_MS); return; }
    { u32 c0 = 0; a->rt_seq = rt_status(0, &c0); }   /* the sequence now there: only a different one is the answer */
    if (transport_post_text(&a->tr, text)) { rt_clear(a); a->rt_pending = 1; a->rt_t_req = now; a->rt_t_poll = now; if (!a->off_on) { a->fix.has_progress = 0; reset_lap(a, now); } rt_card(a, "Finding route...", "Waiting for phone", now, RT_REPLY_MS); }
    else if (a->tr.nt.why == NT_NO_PHONE) rt_card(a, "Phone disconnected", "Reconnect the phone", now, RT_CARD_FAIL_MS);
    else rt_card(a, "Request failed", "Try again", now, RT_CARD_FAIL_MS);
    transport_close(&a->tr);
}
static void route_btn(lv_event_t *e) {
    MapApp *a = (MapApp *)lv_event_get_user_data(e); lv_obj_t *t = lv_event_get_target(e); u32 i;
    if (lv_event_get_code(e) == EV_GESTURE && a->pop && a->pop_route) {      /* a swipe closes it, like the map chooser */
        if (lv_indev_get_gesture_dir(lv_indev_get_act()) == 2u) { a->pop_close = lv_tick_get() + 1u; ui_gesture_consume(); }
        return;
    }
    if (lv_event_get_code(e) != EV_CLICKED || !a->pop || a->pop_close || !a->pop_route) return;
    for (i = 0; i < 3u && t != a->rt_btn[i]; i++) {}
    if (i < 3u) route_send(a, i);                                      /* MR_CAR, MR_BIKE, MR_WALK in button order; a tap on the dark background just closes */
    a->pop_close = lv_tick_get() + 1u;
}
/* the reference pin under a touch at (x, y) in the picture, or -1: the marker is a tall shape above its point, so the target reaches well above it */
static int pin_at(MapApp *a, int x, int y) {
    u32 i; int best = -1, bd = 0;
    for (i = 0; i < a->ref_n; i++) {
        int sx, sy, dx, dy, d;
        if (!mf_screen16(&a->view, a->refs[i].x * 16, a->refs[i].y * 16, (int)MAP_W, (int)a->mh, &sx, &sy)) continue;
        dx = x - sx; dy = y - (sy - MU_PIN_H / 2);
        if (dx < -PIN_HIT_X || dx > PIN_HIT_X || dy < -PIN_HIT_Y || dy > PIN_HIT_Y) continue;
        d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
        if (best < 0 || d < bd) { best = (int)i; bd = d; }
    }
    return best;
}
/* a held map point, or a pin held or tapped (then its name heads the panel and the route goes to the pin's own point) */
static void route_popup(MapApp *a) {
    static const char *names[3] = { "Car", "Bike", "Walk" }; u32 i; int pin;
    if (a->pop || a->err || !a->slot_valid || !a->rt_buf || !a->map_crc) return;
    pin = pin_at(a, a->pt[0], a->pt[1] - IMG_Y);
    if (pin >= 0) { if (!mr_to_units(a->map.scale, a->refs[pin].x, &a->rt_x) || !mr_to_units(a->map.scale, a->refs[pin].y, &a->rt_y)) return; }
    else { int mx, my;
      if (!mf_unscreen_m(&a->view, (int)MAP_W, (int)a->mh, a->pt[0], a->pt[1] - IMG_Y, &mx, &my) || !mr_to_units(a->map.scale, mx, &a->rt_x) || !mr_to_units(a->map.scale, my, &a->rt_y)) return; }   /* beyond the map's 16-bit coordinates */
    /* like the map chooser: the map darkened, one centred column of rounded buttons, no back button (a tap outside or a swipe closes) */
    { int top = ((int)a->mh - (pin >= 0 ? 238 : 218)) / 2, y0;
      a->slot_overlay = 1; render(a); slot_dim_labels(a, 1);
      a->pop = mk_box(a->root, 0, 0, 256, (int)a->mh, 0, C_BLACK); a->pop_route = 1; a->pop_pin = pin >= 0;
      set_bg_opa(a->pop, 0); lv_obj_clear_flag(a->pop, FL_GESTURE_BUBBLE);
      lv_obj_add_event_cb(a->pop, route_btn, 0, a);
      if (pin >= 0) {
          a->pop_txt = mk_text(a->pop, 8, top, 240, FT_BTN, C_WHITE, ALIGN_CENTER, a->refs[pin].name);
          if (a->pop_txt) lv_label_set_long_mode(a->pop_txt, 2u);        /* a long name scrolls */
          a->pop_detail = mk_text(a->pop, 0, top + 30, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "Route by");
          y0 = top + 58;
      } else { a->pop_txt = mk_text(a->pop, 0, top, 256, FT_BTN, C_WHITE, ALIGN_CENTER, "Route by"); y0 = top + 42; }
      for (i = 0; i < 3u; i++) {
          lv_obj_t *label;
          a->rt_btn[i] = mk_box(a->pop, 48, y0 + (int)i * 68, 160, 56, 16, MU_DARK);
          set_bg_opa(a->rt_btn[i],0);
          lv_obj_clear_flag(a->rt_btn[i], FL_GESTURE_BUBBLE);
          lv_obj_add_event_cb(a->rt_btn[i], route_btn, 0, a);
          label = mk_text(a->rt_btn[i], 0, 16, 160, FT_BTN, C_WHITE, ALIGN_CENTER, names[i]);
          (void)label;
      } a->pop_kind=2; a->pop_top=(u32)y0; a->dirty=1; popup_hide_root_labels(a); }
    a->pop_close = 0;
}
static void slot_btn(lv_event_t *e) {
    MapApp *a=(MapApp *)lv_event_get_user_data(e); lv_obj_t *target=lv_event_get_target(e); u32 i,j,old; int st;
    if(lv_event_get_code(e)==EV_GESTURE && a->pop) {
        if(lv_indev_get_gesture_dir(lv_indev_get_act())==2u) { a->pop_close=lv_tick_get()+1u; ui_gesture_consume(); }
        return;
    }
    if(lv_event_get_code(e)!=EV_CLICKED || !a->pop || a->pop_close) return;
    for(i=0;i<MLS_COUNT && target!=a->slot_buttons[i];i++) {}
    if(i==MLS_COUNT) return;
    st=slots_read(a->slots); if(st==0 && a->manifest) st=-1; if(st>0 && !a->manifest) multi_guard(); a->manifest=st>0?1u:st<0?2u:0u;
    if(st<0 || (st==0 && i!=0) || (st>0 && !a->slots[i].name[0])) { set_txt(a->pop_txt,a->cp,"Slot unavailable"); return; }
    if (a->rt_pending) { set_txt(a->pop_txt,a->cp,"Wait for route reply"); return; }
    view_save(a); old=a->slot;
    st=load(a,i);
    if(st!=MF_OK) {
        set_txt(a->pop_txt,a->cp,st==MF_NOMEM ? "Not enough memory" : st==MF_STOP_OPUS ? "Stop Opus music first" : "Slot unavailable"); a->dirty=1;
        /* a->file: failed before the free, the map is untouched. Else the old map was freed first and reloads in the room
           the failed one left; an empty map if it was one (or fails too). */
        if(!a->file && load(a,old)) a->err=load_blank(a);
        return;
    }
    for(j=0;j<16;j++) if(a->ref_label[j]) lv_obj_add_flag(a->ref_label[j],FL_HIDDEN);
    a->ref_n=0; load_refs(a);
    for(j=0;j<a->ref_n;j++) {
        if(!a->ref_label[j]) a->ref_label[j]=mk_text(a->root,0,0,MU_REF_LABEL_W,FT_SMALL,C_WHITE,ALIGN_CENTER,a->refs[j].name);
        else lv_label_set_text(a->ref_label[j],a->refs[j].name);
        if(a->ref_label[j]) lv_obj_add_flag(a->ref_label[j],FL_HIDDEN);
    }
    fill8(&a->fix,0,sizeof a->fix); fill8(&a->offline,0,sizeof a->offline); fill8(&a->gps_seed,0,sizeof a->gps_seed); fill8(&a->steps,0,sizeof a->steps);
    a->off_on=0; a->follow=0; a->vw_on=0; a->ang_on=0; a->loc_fit=0; a->pos_base=0; a->pos_seen=0; a->pos_last=0;
    step_clear(); rt_clear(a);
    if (!rt_forget()) rt_card(a, "Route clear failed", "Reload map to retry", lv_tick_get(), RT_CARD_FAIL_MS);
    reset_lap(a, lv_tick_get());                       /* another map: a new run, not the previous checkpoint */
    a->zmin=mf_zmin(&a->map,FIT_PX); a->zl=mf_fit(&a->map,&a->view,FIT_PX); a->dirty=1; a->ui_dirty=1;
    active_save(a->slot,a->map_crc); a->pop_close=lv_tick_get()+1u;
    if(a->slot_warning) lv_obj_add_flag(a->slot_warning,FL_HIDDEN);
}
static void slot_dim_labels(MapApp *a, int dim) {
    u32 i; u16 white = dim ? 0x39e7 : C_WHITE;
    if(a->l_total) set_text_color(a->l_total,white);
    if(a->l_scale) set_text_color(a->l_scale,white);
    if(a->slot_warning) set_text_color(a->slot_warning,white);
    for(i=0;i<16u;i++) if(a->ref_label[i]) set_text_color(a->ref_label[i],white);
}
static void slot_popup(MapApp *a) {
    u32 i; int st, top; if(a->pop) return;
    st=slots_read(a->slots); if(st==0 && a->manifest) st=-1; if(st>0 && !a->manifest) multi_guard(); a->manifest=st>0?1u:st<0?2u:0u; a->cp[0]=0;
    a->slot_overlay=1; render(a); slot_dim_labels(a,1);
    a->pop=mk_box(a->root,0,0,256,(int)a->mh,0,C_BLACK);
    set_bg_opa(a->pop,0); lv_obj_clear_flag(a->pop,FL_GESTURE_BUBBLE);
    lv_obj_add_event_cb(a->pop,slot_btn,0,a);
    top=((int)a->mh-224)/2;
    a->pop_txt=mk_text(a->pop,0,top,256,FT_BTN,C_WHITE,ALIGN_CENTER,"Maps");
    for(i=0;i<MLS_COUNT;i++) {
        const char *name=st>0 && a->slots[i].name[0] ? a->slots[i].name : st==0 && i==0 ? "Current map" : "Empty";
        lv_obj_t *label;
        a->slot_buttons[i]=mk_box(a->pop,16+(int)(i%2u)*116,top+42+(int)(i/2u)*90,108,80,16,MU_DARK);
        set_bg_opa(a->slot_buttons[i],0);
        lv_obj_clear_flag(a->slot_buttons[i],FL_GESTURE_BUBBLE);
        lv_obj_add_event_cb(a->slot_buttons[i],slot_btn,0,a);
        label=mk_text(a->slot_buttons[i],4,27,100,FT_SMALL,i==a->slot || (st>0 && a->slots[i].name[0]) || (st==0 && i==0) ? C_WHITE : C_MUTED,ALIGN_CENTER,name);
        lv_label_set_long_mode(label,2u); /* scroll long names instead of clipping them */
    }
    a->pop_kind=3; a->pop_top=(u32)top; a->dirty=1; a->pop_close=0; popup_hide_root_labels(a);
}
static void gps_tick(MapApp *a, u32 now) {
    if (!a->pop || !a->pop_close || now < a->pop_close) return;
    if (a->slot_overlay) { a->slot_overlay=0; a->dirty=1; slot_dim_labels(a,0); }
    lv_obj_del(a->pop); a->pop = a->pop_txt = a->pop_detail = a->pop_yes = a->pop_no = 0; a->pop_close = 0; a->pop_route = 0; a->pop_kind=0; a->dirty=1; a->ui_dirty=1;
    if (a->slot_warning && !a->slot_valid) lv_obj_clear_flag(a->slot_warning,FL_HIDDEN);
}
static u32 clampu(u32 v, i32 d, u32 lo, u32 hi) { i32 r = (i32)v + d; return r < (i32)lo ? lo : r > (i32)hi ? hi : (u32)r; }
/* Cycle map, route, then follow the live or estimated position; skip unavailable states. */
static void fit_cycle(MapApp *a) {
    MfMap rm; const MfMap *m = route_map(a, &rm); int mb[4] = { a->map.minx, a->map.miny, a->map.maxx, a->map.maxy }, rb[4] = { 32767, 32767, -32768, -32768 }, cx, cy, has_route;
    u32 what, lv, ang = turn_goal(a); MdView t = a->view;
    has_route = m->nroute >= 2u && mf_points(m->scale, m->buf + m->route_off, m->nroute, rb);
    what = mf_recentre_next(a->follow ? 3u : a->loc_fit, has_route, a->fix.has_pos);
    if (what == 3u) { focus_fix(a); a->loc_fit = 3u; return; }
    lv = what == 2u ? mf_fit_box(rb[0], rb[1], rb[2], rb[3], ang, FIT_PX, &cx, &cy) : mf_fit_box(mb[0], mb[1], mb[2], mb[3], ang, FIT_PX, &cx, &cy);
    if (lv < a->zmin) lv = a->zmin;
    a->follow = 0; a->zl = lv; a->loc_fit = what; mf_level(&t, lv);
    view_to(a, cx, cy, (i32)mf_zoom_q16(&t), 0); changed(a);
}
static void act(MapApp *a, u32 zone, int repeating) {
    u32 now = lv_tick_get();
    if (a->err) return;
    if (now - a->t0 < EXIT_GUARD_MS) { a->exit_early++; log_save(a); return; }
    if (a->pop) return;
    if (zone != MU_FIT) a->loc_fit = 0;
    if (zone == MU_EXIT) { leave(a); return; }
    if (zone == MU_RING) { if (a->fix.has_progress) { a->pmode = (a->pmode + 1u) % 3u; a->ui_dirty = 1; } return; }
    if (zone == MU_BIG) { a->big = 0; a->dirty = 1; a->ui_dirty = 1; return; }
    if (zone == MU_GEAR) { a->menu = 1; changed(a); return; }
    if (zone == MU_CLOSE) { a->menu = a->menu >= 5 ? 4 : a->menu == 4 ? 1 : 0; changed(a); return; }
    if (zone == MU_SETTINGS) { a->menu=4; a->cfg_failed=0; a->cfg_ok=0; poll_cfg(a,now); changed(a); return; }
    if (zone == MU_SET_ALERTS && a->menu == 4) { a->cfg_failed = !cfg_change(a, MC_FIELD_ALERTS, !(a->acfg.flags & MC_F_VIBRATE), now); changed(a); return; }
    if (zone == MU_SET_TIMEOUT || zone == MU_SET_MUSIC) { a->menu = zone == MU_SET_TIMEOUT ? 5 : 6; a->cfg_page=0; changed(a); return; }
    if (zone == MU_SET_MORE && a->menu == 5) { a->cfg_page=!a->cfg_page; changed(a); return; }
    if (zone >= MU_SET_ROW0 && zone <= MU_SET_ROW3 && a->menu >= 5) {
        u32 row=zone-MU_SET_ROW0, index=row+(a->cfg_page ? 4u : 0u);
        if ((a->menu == 5 && index < 7u) || (a->menu == 6 && row < 2u)) {
            u32 field=a->menu == 5 ? 0u : 1u, value=field ? row : cfg_timeouts[index];
            a->cfg_failed=!cfg_change(a,field,value,now); a->menu=4; changed(a);
        }
        return;
    }
    if (zone >= MU_TAB_VIEW && zone <= MU_TAB_PACE) { a->menu = zone - MU_TAB_VIEW + 1; changed(a); return; }
    if (zone >= MU_MODE && zone <= MU_PACE_UP && off_row(a)) {      /* Pace tab: tracking mode and pace, set on the band itself */
        if (zone != MU_PACE_VAL) {
            a->pace_local = 1;          /* the band's own choice now stands in for the phone's settings */
            if (zone == MU_MODE) {      /* steps -> speed -> pace -> steps */
                if (a->off_mode == MC_MODE_STEPS) {
                    a->pace_view = 0; a->speed = mo_edit_speed(a->speed);
                    set_offline(a, now, MC_MODE_TIME, a->stride);
                }
                else if (!a->pace_view) {
                    u32 v;
                    a->pace_view = 1; a->pace_s = mo_edit_pace(a->speed); v = mo_pace_speed(a->pace_s);
                    if (v != a->speed) { if (a->off_on) offline_tick(a, now, 0); a->speed = v; }
                }
                else { a->pace_view = 0; set_offline(a, now, MC_MODE_STEPS, a->stride); }
            } else {                    /* + is faster: more speed, a longer stride, fewer seconds per km */
                i32 d = zone == MU_PACE_UP ? 1 : -1;
                if (a->off_mode == MC_MODE_STEPS) set_offline_inner(a, now, a->off_mode, clampu(a->stride, d * (i32)PACE_STRIDE_STEP, MC_MIN_STRIDE, MC_MAX_STRIDE), !repeating);
                else {
                    u32 v;
                    if (a->pace_view) { a->pace_s = mo_step_pace(a->pace_s, d > 0); v = mo_pace_speed(a->pace_s); }
                    else v = mo_step_speed(a->speed, d > 0, repeating);
                    if (v != a->speed) { if (a->off_on) offline_tick(a, now, 0); a->speed = v; }
                }
            }
            if (a->off_on) { offline_tick(a, now, 1); if (!repeating) step_save(a, now); }
        }
        if (repeating) { a->dirty = 1; a->ui_dirty = 1; } else changed(a); return;
    }
    if (zone >= MU_PLAY && zone <= MU_FORWARD && off_row(a)) {
        u32 total = mo_total(&a->map);
        if (zone == MU_STOP) {
            MapFix none; fill8(&none, 0, sizeof none);
            a->offline.playing = 0; a->offline.distance16 = a->offline.rem = a->steps.rem = 0; mo_steps_rebase(&a->steps);
            step_clear();
            if (gps_live(a)) { a->off_on = 0; a->lap_snap = 0; a->delta_on = 0; changed(a); return; }   /* the GPS run goes on */
            a->off_on = 0; a->lap_snap = 0; a->follow = 0; a->vw_on = 0; a->loc_fit = 0; reset_lap(a, now); map_set_fix(a, &none); changed(a); return;
        }
        if (!a->off_on) start_estimate(a, now, total);
        offline_tick(a, now, 0);
        if (zone == MU_PLAY) {
            if (a->offline.distance16 >= total) a->offline.distance16 = 0;
            a->offline.playing = !a->offline.playing;
            mo_steps_rebase(&a->steps);
        } else mo_adjust(&a->offline, total, zone == MU_FORWARD);
        offline_tick(a, now, 1); step_save(a, now);
        if (zone == MU_PLAY && a->offline.playing) focus_fix(a);                    /* play centres on the position and follows it, route up */
        changed(a); return;
    }

    if (zone == MU_ZIN) { if (a->zl + 1u < MF_NZOOM) set_zoom(a, a->zl + 1u); }
    else if (zone == MU_ZOUT) { if (a->zl > a->zmin) set_zoom(a, a->zl - 1u); }
    else if (zone == MU_ROTL) { a->hd_lock = 0; turn_to(a, (turn_goal(a) + ROT_STEP) % 360u); if (repeating) a->dirty = a->ui_dirty = 1; else changed(a); }
    else if (zone == MU_ROTR) { a->hd_lock = 0; turn_to(a, (turn_goal(a) + 360u - ROT_STEP) % 360u); if (repeating) a->dirty = a->ui_dirty = 1; else changed(a); }
    else if (zone == MU_FIT) fit_cycle(a);
    else if (zone == MU_NORTH) { a->hd_lock = 0; turn_to(a, 0); changed(a); }
}
static void b_exit(lv_event_t *e) {              /* the error screen's only control: there is no picture to touch */
    MapApp *a = (MapApp *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    if (lv_tick_get() - a->t0 < EXIT_GUARD_MS) { a->exit_early++; log_save(a); return; }
    leave(a);
}

static u32 pin_read(u32 addr) { return *(volatile u32 *)addr; }
static void pin_write(u32 addr, u32 value) { *(volatile u32 *)addr = value; }
static void *map_create(lv_obj_t *root) {
    MapApp *a = (MapApp *)app_malloc(sizeof(MapApp)); int opus_block = 0;
    if (!a) return 0;
    fill8(a, 0, sizeof(MapApp));
    hg_map_open(msv_player());                                   /* tell the Music engine the Map is open (before the big allocations): it then refuses to load Opus; cleared in map_destroy */
    mpi_arm(pin_read, pin_write);
    a->root = root; a->speed = MO_DEFAULT_SPEED; a->stride = MC_DEFAULT_STRIDE; a->music_route_only = 1; a->t0 = lv_tick_get(); a->iv_ms = IV_DEFAULT_MS; a->tw_ms = IV_DEFAULT_MS;
    { static const u16 hs[3] = { 402, 336, 256 }; u32 k;      /* the whole screen if the heap has room (the probe only proved 192 KB), else less */
      for (k = 0; k < 3u && !a->pix; k++) {
          a->mh = hs[k];
          if (!hg_map_fits(hg_map_budget(msv_player()), map_fixed(a))) { opus_block = 1; continue; }   /* too big for the budget with Opus live: try the smaller picture */
          a->pix = (u8 *)app_malloc(MAP_BYTES(a->mh));
      } }
    appdata_ensure(MAP_DIR);                                     /* before the first write (mapmulti/mapactive below); the companion cannot create the folder */
    if(a->pix) {
        int st=slots_read(a->slots); u8 active[MLS_ACTIVE_BYTES]; u32 first=0, k;
        if(st>0) multi_guard();
        a->manifest=st>0?1u:st<0?2u:0u;
        if(st>0 && blob_load(MAP_DIR "/mapactive.bin",active,sizeof active) && active[0]=='M' && active[1]=='A' && active[2]=='S' && active[3]=='1' && ml_u32(active+4)<MLS_COUNT) first=ml_u32(active+4);
        a->err=st<0?MF_MISSING:load(a,first);
        if(a->err==MF_STOP_OPUS) opus_block=1;
        if(a->err && st>0) for(k=0;k<MLS_COUNT;k++) { if(k==first) continue; a->err=load(a,k); if(a->err==MF_STOP_OPUS) opus_block=1; if(!a->err) break; }
        if(a->err && opus_block) a->err=MF_STOP_OPUS;          /* no map fits because of the Opus memory: say so (error screen with Exit) and leave the saved choice of map alone */
        else if(a->err) a->err=load_blank(a);
        if(a->err!=MF_STOP_OPUS) active_save(a->slot_valid?a->slot:0xffffffffu,a->slot_valid?a->map_crc:0);
    } else a->err=opus_block?MF_STOP_OPUS:MF_NOMEM;
    if (!a->err) {
        md_canvas(&a->cv, a->pix, MAP_W, a->mh, 16);
        if(a->slot_valid) load_refs(a);
        a->rt_buf = (u8 *)app_malloc(MR_MAX_BYTES + 1u);
        rt_restore(a);
        a->zmin = mf_zmin(&a->map, FIT_PX); a->zl = mf_fit(&a->map, &a->view, FIT_PX);
        { md_u8 b[MU_VIEW_BYTES]; md_u32 zl, ang; int cx, cy;      /* the view the map was left in, if it is for this map */
          if (blob_load(VIEW_PATH, b, MU_VIEW_BYTES) && mu_view_unpack(b, mu_map_key(&a->map, a->fsize) ^ a->map_crc, &zl, &ang, &cx, &cy)) {
              if (zl < a->zmin) zl = a->zmin;
              a->zl = zl; mf_level(&a->view, zl); a->view.angle = ang; a->view.cx = cx; a->view.cy = cy; md_view_update(&a->view); } }
        a->dsc.hdr = 4u | (MAP_W << 10) | (a->mh << 21); a->dsc.data_size = MAP_BYTES(a->mh); a->dsc.data = a->pix; a->dsc.pad = 0;   /* LV_IMG_CF_TRUE_COLOR */
        render(a);                                                   /* the first picture before the image exists */
        a->img = lv_img_create(root);
        lv_img_set_src(a->img, &a->dsc);
        lv_obj_set_pos(a->img, 0, IMG_Y);
        lv_obj_add_flag(a->img, FL_CLICKABLE); lv_obj_clear_flag(a->img, FL_SCROLLABLE);
        lv_obj_clear_flag(a->img, FL_GESTURE_BUBBLE);                 /* a swipe on the map stays with the map */
        lv_obj_add_event_cb(a->img, img_ev, 0, a);
        /* everything after the picture is drawn over it: the labels of the drawn controls, the dot, the text below */
        { u32 i; for (i = 0; i < a->ref_n; i++) {
            a->ref_label[i] = mk_text(root, 0, 0, MU_REF_LABEL_W, FT_SMALL, C_WHITE, ALIGN_CENTER, a->refs[i].name);
            if (a->ref_label[i]) lv_obj_add_flag(a->ref_label[i], FL_HIDDEN);
        } }
        if (a->ref_n) a->dirty = 1; /* label object did not exist for the initial render */
        a->l_total = mk_text(root, MU_TBOX_X0, IMG_Y + MU_HY - 10, MU_TBOX_X1 - MU_TBOX_X0, FT_SMALL, C_WHITE, ALIGN_CENTER, "-");
        { static const short off[4][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } }; u32 k;
          for (k = 0; k < 4u; k++) a->l_sh[k] = mk_text(root, 128 + off[k][0], IMG_Y + MU_SCALE_Y((i32)a->mh) - 34 + off[k][1], MU_SCALE_RIGHT - 128, FT_SMALL, C_BLACK, 3, "-"); }
        a->big_label = map_number_label(root);
        a->alert_num = map_number_label(root);
        a->alert_unit = map_number_label(root);
        a->alert_delta = map_number_label(root);
        a->lap = 1; a->acfg.pct = MC_DEF_ALERT_PCT; a->acfg.metres = 0; a->alert_s = MC_DEF_ALERT_S; a->acfg.flags = MC_F_ALL; ma_init(&a->ast, 1u);
        a->l_pace = mk_text(root, 20, IMG_Y + MU_PACE_VALUE((int)a->mh) + (a->mh < 336 ? 1 : 2), 216, a->mh < 336 ? FT_SMALL : ROBOTO_MEDIUM(1), C_WHITE, ALIGN_CENTER, "-"); lv_obj_add_flag(a->l_pace, FL_HIDDEN);
        a->l_controls[0] = mk_text(root, 50, IMG_Y + 20, 170, FT_BTN, C_WHITE, ALIGN_LEFT, "Controls");
        lv_label_set_long_mode(a->l_controls[0], 2u);   /* "Screen timeout" / "Music playing" scroll instead of wrapping */
        a->l_controls[1] = mk_text(root, 5, IMG_Y + 68, 80, FT_BTN, C_WHITE, ALIGN_CENTER, "View");
        a->l_controls[2] = mk_text(root, 88, IMG_Y + 68, 80, FT_BTN, C_WHITE, ALIGN_CENTER, "Track");
        a->l_controls[3] = mk_text(root, 171, IMG_Y + 68, 80, FT_BTN, C_WHITE, ALIGN_CENTER, "Pace");
        a->l_controls[4] = mk_text(root, 26, IMG_Y + MU_PACE_MODE((int)a->mh) + 8, 80, FT_SMALL, C_WHITE, ALIGN_LEFT, "Mode");
        a->l_controls[5] = mk_text(root, 112, IMG_Y + MU_PACE_MODE((int)a->mh) + 8, 103, FT_SMALL, C_WHITE, 3, "Speed");
        a->l_controls[6] = mk_text(root, 20, IMG_Y + MU_PACE_BUTTON((int)a->mh) - (a->mh < 336 ? 25 : 32), 216, FT_SMALL, C_WHITE, ALIGN_CENTER, "km / h");
        { u32 k; for (k=0; k<8; k++) { a->l_settings[k]=mk_text(root,20,80,215,FT_SMALL,C_WHITE,ALIGN_LEFT,""); if (a->l_settings[k]) lv_obj_add_flag(a->l_settings[k],FL_HIDDEN); } }
        a->l_scale = mk_text(root, 128, IMG_Y + MU_SCALE_Y((i32)a->mh) - 34, MU_SCALE_RIGHT - 128, FT_SMALL, C_WHITE, 3, "-");   /* 3 = right aligned */
        a->g_box = mk_box(root, 0, IMG_Y + ((int)a->mh - 86) / 2, 256, 86, 0, C_CARD); set_bg_opa(a->g_box, 0); lv_obj_clear_flag(a->g_box, FL_CLICKABLE); lv_obj_add_flag(a->g_box, FL_HIDDEN);
        a->g_t1 = mk_text(a->g_box, 8, 7, 240, FT_BTN, C_WHITE, ALIGN_CENTER, "-");
        a->g_t2 = mk_text(a->g_box, 8, 36, 240, FT_SMALL, C_MUTED, ALIGN_CENTER, "-");
        a->slot_warning=mk_text(root, 20, IMG_Y+200, 216, FT_SMALL, C_WHITE, ALIGN_CENTER, "No valid map\nHold compass to select");
        if(a->slot_warning && a->slot_valid) lv_obj_add_flag(a->slot_warning,FL_HIDDEN);
        poll_cfg(a, a->t0);
        { md_u8 b[MS_BYTES]; MsState st; u32 now = a->t0, mode = a->off_mode, speed = a->speed, stride = a->stride;      /* the estimate left at the last close: */
          if (blob_load(STEP_STATE_PATH, b, MS_BYTES) && ms_unpack(b, ms_route_key(&a->map) ^ a->map_crc, mo_total(&a->map), &st)) {
              mcopy(&a->offline, &st.t, MS_BODY);
              a->off_on = 1; a->off_t = (i32)(now - st.tick) >= 0 ? st.tick : now;   /* the uptime clock ran on while closed; lower after a reboot: that time is lost */
              offline_tick(a, now, 1);                                                /* the steps or the time since then, in the mode, pace and stride of then */
              if (!a->pace_local) { a->speed = speed; set_offline(a, now, mode, stride); }   /* then the phone's settings again */
              a->step_save_t = now;
          } }
        a->ast.lap = a->lap;                                         /* the checkpoint's lap */
        a->mr = mr_attach(&a->mr_err);                               /* the resident alert worker: armed while the run goes on, also after a close */
        if (a->mr) {
            MapResident *r = a->mr;
            if (r->armed && r->map_crc == a->map_crc && r->overlay_seq == (a->rt_len && (!a->off_on || r->feed == MR_FEED_GPS) ? a->rt.seq : 0u) && (a->off_on || r->feed == MR_FEED_GPS)) {
                a->mr_seen = r->wevals + 1u;
                if (r->feed == MR_FEED_GPS) { a->pos_base = 1; a->pos_seq = r->pos_seq; a->pos_last = r->pos_last; }
            }   /* a run that went on while closed: take its estimate and lap back */
            else a->mr_reset = 1;                                   /* a new run: the lap of the checkpoint, the first fix is a baseline */
            r->armed = 1; a->mr_was_active = 0; mr_sync(a, a->t0, 1);   /* mr_sync wakes a parked worker if this run's feed is active */
        }
        show(a);
    } else {
        if (a->pix) { app_free(a->pix); a->pix = 0; }
        mk_text(root, 16, IMG_Y + 90, SCREEN_W - 32, FT_SMALL, C_WHITE, ALIGN_CENTER, mf_error_text(a->err));
        mk_pill(root, 87, ROW2_Y, 82, "Exit", 0, b_exit, a);
    }
    log_save(a);
    a->t_touch = lv_tick_get();
    a->timer = lv_timer_create(tick, 10, a);
    return a;
}
static int map_back(void *state) { (void)state; return 0; }
static void map_destroy(void *state) {
    MapApp *a = (MapApp *)state;
    if (!a) return;
    if (a->timer) lv_timer_del(a->timer);
    if (!a->err && a->off_on) { offline_tick(a, lv_tick_get(), 0); step_save(a, lv_tick_get()); }
    if (!a->err) { a->zone = 0; pace_save(a, lv_tick_get()); }
    if (a->mr) mr_sync(a, lv_tick_get(), 1);    /* the last hand-over: the worker goes on from here once the heartbeat is MR_STALE_MS old (unless Exit disarmed it) */
    if (a->held) screen_off_disable(0);
    log_save(a);
    if (a->pix) app_free(a->pix);                /* the image object is deleted by the host; it is not drawn again */
    if (a->file) app_free(a->file);
    if (a->boxes) app_free(a->boxes);
    if (a->rcls) app_free(a->rcls);
    if (a->rt_buf) app_free(a->rt_buf);
    app_free(a);
    hg_map_close(msv_player());                  /* last: the Map's memory is back, Opus may load again */
}
APP_EXPORT(map_app, "Map", 0, map_create, map_back, map_destroy)
