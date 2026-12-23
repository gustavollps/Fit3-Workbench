/* Map probe: the go/no-go measurements for the map app (docs/map-feasibility.md). Experiment, not a product.

   What the map app wants to do: draw roads into a bitmap it owns, show that bitmap through one lv_img, and redraw it
   up to 5 times a second while the user drags, rotates and zooms. Nothing about that has run on the band yet. This
   app answers the open questions, unattended, and writes every number to /user/mapprobe.txt (read it over Bluetooth):

   1. Heap: the largest block app_malloc will give (the app's own block is already allocated, the Hub's icons are
      in memory), and the largest lv_mem_alloc block (the LVGL heap), at the start and again at the end (fragmentation).
   2. For 7 bitmap configurations (4-bit, 2-bit and RGB565, 192 and 256 px square; indexed or true colour):
      does the allocation work, and with the same synthetic road map (300 random-walk roads, 2400 segments, rotating,
      panning and zooming every frame) how fast does it go, in two runs of 4 s each:
        max   a new frame every 10 ms, as fast as the band takes it
        10 Hz a new frame every 100 ms
      per run: frames made, frames LVGL really drew (lv_event 20, DRAW_MAIN_BEGIN of the image), our rasteriser's
      time per frame, LVGL's time to draw the image per frame (events 20 to 22). Config 1 refreshes the image by
      setting its source again, the others call lv_obj_invalidate (address "likely" in symbols.csv): if the screen
      shows a frozen picture or the drawn count stays at 0 for a config, that is the answer.
      Look at the screen too: the road picture should keep turning and moving, without stale or torn parts.
   3. Touch: a drag on the picture moves the map (Drag button), and the counters show PRESSED / PRESSING / RELEASED /
      GESTURE events. A swipe on the picture stays with the picture instead of bubbling to the Hub (the first band run
      showed that bubbling made a right swipe close the app); the Exit button leaves. Flag bit 15 is assumed to be GESTURE_BUBBLE.
   4. File: once a second /user/mapprobe.pos is read (16 bytes) and timed; if it starts with "POS1" the next u32
      is shown as a sequence number. Write that file from the PC or the phone while the app is open: the screen and
      the log then show whether a file rewritten under a running app is seen, and how long reading it takes.

   5. Heap total (Heap button, two taps; can reset the band): how much app_malloc gives in all, in small blocks held together.

   Unattended run: about 2 min (7 configs x 8 s + setup). Next skips to the next config, Drag/Auto switches between
   the benchmark and manual dragging of config 1.
   Rules of an f3x app: no writable globals (all state in the app_malloc block), no libc, no libgcc. Model and
   drawing: mapdraw.h (host-tested). */
#include "ui.h"
#include "mapdraw.h"

#define keep_screen_on()          F(0x2c224f2c, void, (void))()
#define screen_off_disable(on)    F(0x2c224d60, void, (int))(on)
#define lv_obj_invalidate(o)      F(0x2c2782a8, void, (lv_obj_t *))(o)          /* symbols.csv: "likely" */
#define lv_indev_get_point(i, p)  F(0x2c279310, void, (lv_indev_t *, void *))(i, p)   /* writes {i32 x, i32 y} (large coordinates) */
#define lv_mem_alloc(n)           F(0x2c28a658, void *, (u32))(n)
#define lv_mem_free(p)            F(0x2c28a668, void, (void *))(p)
#define FL_GESTURE_BUBBLE         (1u << 15)                                   /* LVGL 8 flag order; neighbours verified, this one inferred */

#define LOG_PATH "/user/mapprobe.txt"
#define POS_PATH "/user/mapprobe.pos"
#define NCFG 7u
#define NPOLY 300u
#define NSEG 8u
#define RANGE 300
#define PHASE_MS 4000u
#define PACE_MS 100u                   /* paced phases: 10 Hz (was 5 Hz; the first band run showed peaks above 50 fps) */
#define DOT_MS 2000u                   /* phase 2: the picture is not redrawn, a small box moves every PACE_MS */
#define IMG_Y 60
#define LOG_MAX 4096u
#define APP_SEARCH_MAX (512u * 1024u)
#define LV_SEARCH_MAX (128u * 1024u)
#define MAP_BUFFER_BYTES (256u * 402u * 2u)
#define MAP_FILE_BYTES (250u * 1024u)
#define SUM_STEP (32u * 1024u)         /* heap total test: blocks of this size are held one after another */
#define SUM_BLOCKS 64u                 /* at most this many: 2 MiB, well past the ceiling if it is a total */
#define SUM_MS 150u                    /* between steps, so the firmware runs and the screen shows the last good total */
#define SUM_ARM_MS 5000u               /* the second tap on Heap must come within this time */
enum { ST_BOOT = 0, ST_HEAP, ST_RUN, ST_DONE, ST_SUM };
enum { EV_PRESSING = 2, EV_RELEASED = 8, EV_DRAW_BEGIN = 20, EV_DRAW_END = 22 };

/* bpp, width, height, 1 = refresh by setting the source again (0 = lv_obj_invalidate) */
static const u16 CFG[NCFG][4] = { { 4, 256, 256, 0 }, { 4, 256, 256, 1 }, { 2, 256, 256, 0 }, { 4, 192, 192, 0 }, { 16, 192, 192, 0 }, { 16, 256, 256, 0 }, { 2, 192, 192, 0 } };

typedef struct {
    Icon dsc; MdCanvas cv; MdView view;
    u8 *buf; u32 buf_bytes;
    short *pts;
    lv_obj_t *root, *img, *dot, *l0, *l1, *l2, *lab_mode, *lab_heap;
    lv_timer_t *timer;
    char c0[TXT_MAX], c1[TXT_MAX], c2[TXT_MAX], cm[TXT_MAX], ch[TXT_MAX], res[TXT_MAX];
    u32 stage, cfg, phase, t_phase, t_last, t_ui, held;
    u32 frame, made, drawn, rast_ms, img_ms, t_main;
    u32 m0, d0, r0, i0;
    u32 drag, gest_own, dirty, ev_press, ev_pressing, ev_release, ev_gest, gest_dir;
    i32 last_x, last_y, pt[2];
    u32 pos_t, pos_ms, pos_max, pos_n, pos_seq, pos_seen, t0;
    u32 fps_made10, fps_drawn10, cfg_ok, moves;
    void *sum[SUM_BLOCKS]; u32 sum_n, sum_base, sum_arm, sum_over;
    u32 loglen; char log[LOG_MAX];
} Probe;

/* ---- the log ---- */
static void lg(Probe *p, const char *s) { while (*s && p->loglen < LOG_MAX - 1u) p->log[p->loglen++] = *s++; p->log[p->loglen] = 0; }
static void lgn(Probe *p, u32 v) { char t[12]; putn(t, v, 1); lg(p, t); }
static void lgf(Probe *p, u32 v10) { lgn(p, v10 / 10u); lg(p, "."); lgn(p, v10 % 10u); }
static void lg_save(Probe *p) { blob_save(LOG_PATH, p->log, p->loglen); }
static char *put_i(char *b, i32 v) { if (v < 0) { *b++ = '-'; v = -v; } return putn(b, (u32)v, 1); }
static char *fix1(char *b, u32 v10) { b = putn(b, v10 / 10u, 1); *b++ = '.'; *b++ = (char)('0' + v10 % 10u); *b = 0; return b; }

/* ---- heap probes: increase in steps, saving the candidate before each risky operation ---- */
static void *app_alloc_w(u32 n) { return app_malloc(n); }
static void app_free_w(void *q) { app_free(q); }
static void *lv_alloc_w(u32 n) { return lv_mem_alloc(n); }
static void lv_free_w(void *q) { lv_mem_free(q); }
static u32 largest(Probe *p, const char *name, void *(*alloc)(u32), void (*release)(void *), u32 cap) {
    const u32 step = 32u * 1024u;
    u32 good = 0, n, base = p->loglen; void *q;
    for (n = step; n <= cap; n += step) {
        p->loglen = base; p->log[base] = 0;
        lg(p, name); lg(p, " last freed "); lgn(p, good); lg(p, " B; allocating "); lgn(p, n); lg(p, " B\n"); lg_save(p);
        q = alloc(n);
        if (!q) break;
        p->loglen = base; p->log[base] = 0;
        lg(p, name); lg(p, " last freed "); lgn(p, good); lg(p, " B; freeing "); lgn(p, n); lg(p, " B\n"); lg_save(p);
        release(q); good = n;
    }
    p->loglen = base; p->log[base] = 0;
    return good;
}
static void heap_test(Probe *p, const char *when) {
    u32 a, l; void *pixels, *map;
    lg(p, when); lg(p, " heap search starting\n"); lg_save(p);
    a = largest(p, "app", app_alloc_w, app_free_w, APP_SEARCH_MAX);
    lg(p, when); lg(p, " heap: app block >= "); lgn(p, a); lg(p, " B\n"); lg_save(p);     /* saved before the riskier LVGL-heap search */
    pixels = app_malloc(MAP_BUFFER_BYTES);
    if (pixels) {
        lg(p, when); lg(p, " bitmap held; searching\n"); lg_save(p);
        a = largest(p, "app bitmap", app_alloc_w, app_free_w, APP_SEARCH_MAX);
        lg(p, when); lg(p, " bitmap held: app block >= "); lgn(p, a); lg(p, " B\n"); lg_save(p);
        map = app_malloc(MAP_FILE_BYTES);
        if (map) {
            lg(p, when); lg(p, " bitmap and map held; searching\n"); lg_save(p);
            a = largest(p, "app bitmap map", app_alloc_w, app_free_w, APP_SEARCH_MAX);
            lg(p, when); lg(p, " bitmap and map held: app block >= "); lgn(p, a); lg(p, " B\n"); lg_save(p);
            app_free(map);
        } else { lg(p, when); lg(p, " map allocation failed\n"); lg_save(p); }
        app_free(pixels);
    } else { lg(p, when); lg(p, " bitmap allocation failed\n"); lg_save(p); }
    lg(p, when); lg(p, " lvgl search starting\n"); lg_save(p);
    l = largest(p, "lvgl", lv_alloc_w, lv_free_w, LV_SEARCH_MAX);
    lg(p, when); lg(p, " heap: lvgl block >= "); lgn(p, l); lg(p, " B\n"); lg_save(p);
}

static void lgx(Probe *p, u32 v) { char t[9]; u32 i; for (i = 0; i < 8u; i++) { u32 d = (v >> (28u - 4u * i)) & 15u; t[i] = (char)(d < 10u ? '0' + d : 'a' + d - 10u); } t[8] = 0; lg(p, "0x"); lg(p, t); }
/* Heap total test, started by two taps on Heap (it can reset the band): is the ceiling of a single block also the total of all app_malloc blocks? (Yes: docs/band-hardware.md "Heap ceiling".) Holds
   blocks of SUM_STEP until app_malloc returns NULL, the band resets, or SUM_BLOCKS are held. Small blocks, so a missing contiguous range cannot be taken for a
   missing total. The running total is saved before and after each allocation: after a reset the file's last line is how far it got. */
static void sum_free(Probe *p) { while (p->sum_n) app_free(p->sum[--p->sum_n]); }
static void sum_start(Probe *p) {
    p->loglen = 0; p->log[0] = 0;       /* a fresh log: the benchmark's lines would fill the buffer */
    lg(p, "map_probe 4 heap total test\nprobe itself "); lgn(p, (u32)sizeof(Probe) + NPOLY * (NSEG + 1u) * 4u); lg(p, " B, step "); lgn(p, SUM_STEP); lg(p, " B\n"); lg_save(p);
    p->sum_base = p->loglen; p->sum_over = 0;
}
static int sum_step(Probe *p) {         /* 1 = finished */
    void *b; u32 k; int full = p->sum_n >= SUM_BLOCKS;
    p->loglen = p->sum_base; p->log[p->loglen] = 0;
    if (!full) {
        lg(p, "held "); lgn(p, p->sum_n * SUM_STEP); lg(p, " B; allocating one more\n"); lg_save(p);
        b = app_malloc(SUM_STEP);
        p->loglen = p->sum_base; p->log[p->loglen] = 0;
        if (b) {
            for (k = 0; k < p->sum_n; k++) { u32 x = (u32)b, y = (u32)p->sum[k]; if (x < y + SUM_STEP && y < x + SUM_STEP) p->sum_over++; }
            p->sum[p->sum_n++] = b;
            lg(p, "held "); lgn(p, p->sum_n * SUM_STEP); lg(p, " B; last at "); lgx(p, (u32)b); lg(p, "\n"); lg_save(p);
            return 0;
        }
    }
    lg(p, full ? "RESULT: cap reached, held " : "RESULT: NULL returned, held "); lgn(p, p->sum_n * SUM_STEP);
    lg(p, " B, overlaps "); lgn(p, p->sum_over); lg(p, "\n"); lg_save(p);
    sum_free(p); lg(p, "all freed\n"); lg_save(p);
    return 1;
}

/* ---- the picture ---- */
static void palette(u8 *b, u32 n) {
    static const u8 col[4][4] = { { 20, 16, 16, 255 }, { 130, 120, 120, 255 }, { 255, 255, 255, 255 }, { 0, 165, 255, 255 } };   /* B, G, R, A */
    u32 i, k;
    for (i = 0; i < n; i++) for (k = 0; k < 4; k++) b[i * 4u + k] = col[i < 4u ? i : 0u][k];
}
static void free_cfg(Probe *p) {
    if (p->dot) { lv_obj_del(p->dot); p->dot = 0; }
    if (p->img) { lv_obj_del(p->img); p->img = 0; }
    if (p->buf) { app_free(p->buf); p->buf = 0; }
}
static void render_pixels(Probe *p) {
    u32 t0 = lv_tick_get(), k, j;
    if (!p->buf) return;                   /* no bitmap (allocation failed): never draw into a freed one */
    if (!p->drag) {            /* benchmark: every frame turns 7 degrees, orbits the centre and breathes the zoom, so every frame is different */
        u32 f = p->frame;
        p->view.cx = ((md_cos(f * 5u) * 300) >> 15) * 16; p->view.cy = ((md_sin(f * 5u) * 300) >> 15) * 16;
        p->view.angle = (f * 7u) % 360u; p->view.zoom = 192 + ((md_sin((f * 4u) % 360u) * 128) >> 15);
        md_view_update(&p->view);
    }
    md_clear(&p->cv, MD_BG);
    for (k = 0; k < NPOLY; k++) for (j = 0; j < NSEG; j++) {
        const short *q = p->pts + 2u * (k * (NSEG + 1u) + j);
        md_segment(&p->cv, &p->view, q[0], q[1], q[2], q[3], md_poly_class(k));
    }
    p->rast_ms += lv_tick_get() - t0; p->made++; p->frame++;
}
static void render(Probe *p) {
    render_pixels(p);
    if (!p->img || !p->buf) return;
    if (CFG[p->cfg][3]) lv_img_set_src(p->img, &p->dsc); else lv_obj_invalidate(p->img);
}
static void img_ev(lv_event_t *e) {
    Probe *p; u32 code = lv_event_get_code(e);
    if (code != 1 && code != EV_PRESSING && code != EV_RELEASED && code != 12 && code != EV_DRAW_BEGIN && code != EV_DRAW_END) return;   /* includes EV_DELETE: p may be gone by then */
    p = (Probe *)lv_event_get_user_data(e);
    if (code == EV_DRAW_BEGIN) { p->drawn++; p->t_main = lv_tick_get(); return; }
    if (code == EV_DRAW_END) { p->img_ms += lv_tick_get() - p->t_main; return; }
    if (code == 1) { p->ev_press++; lv_indev_get_point(lv_indev_get_act(), p->pt); p->last_x = p->pt[0]; p->last_y = p->pt[1]; return; }
    if (code == EV_PRESSING) {
        i32 dx, dy; p->ev_pressing++; lv_indev_get_point(lv_indev_get_act(), p->pt);
        dx = p->pt[0] - p->last_x; dy = p->pt[1] - p->last_y; p->last_x = p->pt[0]; p->last_y = p->pt[1];
        if (p->drag && (dx || dy)) { md_pan(&p->view, dx, dy); p->dirty = 1; }
        return;
    }
    if (code == EV_RELEASED) { p->ev_release++; return; }
    p->ev_gest++; p->gest_dir = lv_indev_get_gesture_dir(lv_indev_get_act());
}
/* (re)build config k; returns 0 when the bitmap could not be allocated */
static int open_cfg(Probe *p, u32 k) {
    u32 bpp = CFG[k][0], w = CFG[k][1], h = CFG[k][2], pal = bpp == 4u ? 64u : (bpp == 2u ? 16u : 0u), cf = bpp == 4u ? 9u : (bpp == 2u ? 8u : 4u), bytes;
    free_cfg(p);
    p->cfg = k; p->cfg_ok = 0;
    bytes = pal + ((w * bpp + 7u) / 8u) * h;
    p->buf = (u8 *)app_malloc(bytes);
    lg(p, "c"); lgn(p, k + 1u); lg(p, " bpp"); lgn(p, bpp); lg(p, " "); lgn(p, w); lg(p, "x"); lgn(p, h); lg(p, CFG[k][3] ? " src " : " inv "); lgn(p, bytes); lg(p, " B: ");
    if (!p->buf) { lg(p, "ALLOC FAILED\n"); lg_save(p); return 0; }
    p->buf_bytes = bytes; p->cfg_ok = 1;
    if (pal) palette(p->buf, pal / 4u);
    md_canvas(&p->cv, p->buf + pal, w, h, bpp);
    p->dsc.hdr = cf | (w << 10) | (h << 21); p->dsc.data_size = bytes; p->dsc.data = p->buf; p->dsc.pad = 0;
    if (p->drag) { md_view_init(&p->view, 0, 0, 0, 256); }
    render_pixels(p);                                           /* the first picture is drawn before the image exists */
    p->img = lv_img_create(p->root);
    lv_img_set_src(p->img, &p->dsc);
    lv_obj_set_pos(p->img, (i32)((SCREEN_W - w) / 2u), IMG_Y);
    lv_obj_add_flag(p->img, FL_CLICKABLE); lv_obj_clear_flag(p->img, FL_SCROLLABLE);
    if (p->gest_own) lv_obj_clear_flag(p->img, FL_GESTURE_BUBBLE);
    lv_obj_add_event_cb(p->img, img_ev, 0, p);
    p->dot = mk_box(p->root, 20, IMG_Y + 20, 14, 14, 7, C_B);       /* above the picture in z-order, hidden until phase 2 */
    lv_obj_add_flag(p->dot, FL_HIDDEN);
    p->phase = 0; p->t_phase = p->t_last = lv_tick_get(); p->m0 = p->made; p->d0 = p->drawn; p->r0 = p->rast_ms; p->i0 = p->img_ms;
    lg(p, "ok\n");
    return 1;
}
static void next_cfg(Probe *p) {            /* the next config that can be allocated, or the end */
    u32 tries;
    for (tries = 0; tries < NCFG; tries++) {
        u32 k = p->cfg + 1u;
        if (k >= NCFG) { p->stage = ST_DONE; return; }
        p->cfg = k;
        if (open_cfg(p, k)) return;
    }
    p->stage = ST_DONE;
}
static void phase_end(Probe *p, u32 now) {
    u32 ms = now - p->t_phase, made = p->made - p->m0, drawn = p->drawn - p->d0, r = p->rast_ms - p->r0, im = p->img_ms - p->i0;
    char *q;
    p->fps_made10 = ms ? made * 10000u / ms : 0; p->fps_drawn10 = ms ? drawn * 10000u / ms : 0;
    if (p->phase < 2u) {
        lg(p, p->phase ? "   10hz: " : "   max: "); lg(p, "made "); lgn(p, made); lg(p, " ("); lgf(p, p->fps_made10); lg(p, "/s) drawn "); lgn(p, drawn); lg(p, " ("); lgf(p, p->fps_drawn10);
        lg(p, "/s) in "); lgn(p, ms); lg(p, " ms; raster "); lgf(p, made ? r * 10u / made : 0); lg(p, " ms/frame, image draw "); lgf(p, drawn ? im * 10u / drawn : 0); lg(p, " ms/frame\n");
        q = put(p->res, p->phase ? "10hz " : "max "); q = fix1(q, p->fps_made10); q = put(q, "/"); q = fix1(q, p->fps_drawn10); put(q, " fps");
    } else {      /* the picture was not redrawn: every image draw below was caused by moving a 14 px box */
        lv_obj_add_flag(p->dot, FL_HIDDEN);
        lg(p, "   dot: moves "); lgn(p, p->moves); lg(p, ", image drawn "); lgn(p, drawn); lg(p, " times, "); lgf(p, drawn ? im * 10u / drawn : 0); lg(p, " ms each\n");
        q = put(p->res, "dot "); q = putn(q, drawn, 1); q = put(q, " draws/"); q = putn(q, p->moves, 1); put(q, " moves");
    }
    lg_save(p);
    if (p->phase < 2u) {
        p->phase++; p->t_phase = p->t_last = now; p->m0 = p->made; p->d0 = p->drawn; p->r0 = p->rast_ms; p->i0 = p->img_ms; p->moves = 0;
        if (p->phase == 2u) lv_obj_clear_flag(p->dot, FL_HIDDEN);
    } else next_cfg(p);
}
static void poll_pos(Probe *p, u32 now) {
    u8 b[16]; u32 t0, n = 0, seq = 0; i32 fd;
    if (now - p->pos_t < 1000u) return;
    p->pos_t = now; t0 = lv_tick_get();
    fd = f_open(POS_PATH, "r");
    if (fd >= 0) { i32 r = f_read(fd, b, 16); if (r > 0) n = (u32)r; f_close(fd); }
    p->pos_ms = lv_tick_get() - t0; if (p->pos_ms > p->pos_max) p->pos_max = p->pos_ms;
    p->pos_n = n;
    if (n >= 8u && b[0] == 'P' && b[1] == 'O' && b[2] == 'S' && b[3] == '1') seq = (u32)b[4] | ((u32)b[5] << 8) | ((u32)b[6] << 16) | ((u32)b[7] << 24);
    if (seq != p->pos_seq) {
        p->pos_seq = seq; p->pos_seen++;
        lg(p, "pos file: seq "); lgn(p, seq); lg(p, ", "); lgn(p, n); lg(p, " B, read "); lgn(p, p->pos_ms); lg(p, " ms, at "); lgn(p, (now - p->t0) / 1000u); lg(p, " s\n"); lg_save(p);
    }
}
static void show(Probe *p, u32 now) {
    char b[TXT_MAX], *q; int bench = p->stage == ST_RUN && !p->drag;
    if (!bench && now - p->t_ui < 250u) return;
    p->t_ui = now;
    q = putn(b, p->cfg + 1u, 1); q = put(q, "/"); q = putn(q, NCFG, 1); q = put(q, p->cfg_ok ? " " : " FAIL ");
    q = put(q, CFG[p->cfg][0] == 4u ? "I4 " : (CFG[p->cfg][0] == 2u ? "I2 " : "565 ")); q = putn(q, CFG[p->cfg][1], 1); q = put(q, CFG[p->cfg][3] ? " src" : " inv");
    if (p->stage == ST_DONE) put(b, "done");
    set_txt(p->l0, p->c0, b);
    if (bench) set_txt(p->l1, p->c1, p->res);        /* while measuring only the phase boundaries change a label: a label change may itself redraw the picture */
    else {
        q = put(b, "x"); q = put_i(q, p->view.cx >> 4); q = put(q, " y"); q = put_i(q, p->view.cy >> 4);
        q = put(q, " pos"); q = putn(q, p->pos_n, 1); q = put(q, " "); q = putn(q, p->pos_ms, 1); put(q, "ms");
        set_txt(p->l1, p->c1, b);
    }
    q = put(b, "P"); q = putn(q, p->ev_press, 1); q = put(q, " D"); q = putn(q, p->ev_pressing, 1); q = put(q, " R"); q = putn(q, p->ev_release, 1);
    q = put(q, " G"); q = putn(q, p->ev_gest, 1); put(q, p->gest_own ? " own" : " bub");
    set_txt(p->l2, p->c2, b);
}
static void tick(lv_timer_t *tm) {
    Probe *p = (Probe *)timer_user_data(tm); u32 now = lv_tick_get(), k; int done;
    keep_screen_on();
    if (!p->held) { p->held = 1; screen_off_disable(1); }
    poll_pos(p, now);
    if (p->stage == ST_BOOT) { lg(p, "tick 1\n"); lg_save(p); set_txt(p->l0, p->c0, "measuring heap"); put(p->res, "starting"); p->stage = ST_HEAP; return; }
    if (p->stage == ST_HEAP) {
        lg(p, "tick 2\n"); lg_save(p);
        heap_test(p, "start"); p->cfg = 0;
        if (open_cfg(p, 0)) p->stage = ST_RUN; else { p->stage = ST_RUN; next_cfg(p); }
        return;
    }
    if (p->stage == ST_SUM) {
        char b[TXT_MAX], *q;
        if (now - p->t_last < SUM_MS) return;
        p->t_last = now;
        if (p->sum_over == ~0u) return;                 /* finished: the result stays on the screen */
        k = p->sum_n; done = sum_step(p); if (!done) k = p->sum_n;
        q = put(b, done ? "end " : "held "); q = putn(q, k * (SUM_STEP / 1024u), 1); put(q, " KiB"); set_txt(p->l0, p->c0, b);
        if (done) { p->sum_over = ~0u; set_txt(p->l1, p->c1, "finished, tap Exit"); }
        return;
    }
    if (p->stage == ST_RUN && !p->drag) {
        if (p->phase < 2u) { if (p->phase == 0 || now - p->t_last >= PACE_MS) { p->t_last = now; render(p); } }
        else if (now - p->t_last >= PACE_MS) { u32 n = p->moves++; p->t_last = now; lv_obj_set_pos(p->dot, 20 + (i32)((n * 37u) % 200u), IMG_Y + 20 + (i32)((n * 53u) % 200u)); }
        if (now - p->t_phase >= (p->phase < 2u ? PHASE_MS : DOT_MS)) phase_end(p, now);
    } else if (p->dirty && now - p->t_last >= PACE_MS) {
        p->t_last = now; p->dirty = 0; render(p);
    }
    if (p->stage == ST_DONE && !p->drag) {            /* the benchmark is over: heap again (fragmentation), then manual dragging on config 1 */
        free_cfg(p); heap_test(p, "end"); lg(p, "done\n"); lg_save(p);
        p->drag = 1; set_txt(p->lab_mode, p->cm, "Auto"); open_cfg(p, 0); p->dirty = 1; p->stage = ST_DONE;
    }
    show(p, now);
}

/* ---- buttons ---- */
static void restart_bench(Probe *p) { p->stage = ST_RUN; p->drag = 0; set_txt(p->lab_mode, p->cm, "Drag"); open_cfg(p, 0); }
static void b_next(lv_event_t *e) {
    Probe *p = (Probe *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    if (p->stage == ST_SUM) return;
    if (p->drag || p->stage == ST_DONE) { if (!open_cfg(p, (p->cfg + 1u) % NCFG)) open_cfg(p, 0); p->dirty = 1; }
    else next_cfg(p);
}
static void b_mode(lv_event_t *e) {
    Probe *p = (Probe *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    if (p->stage == ST_SUM) return;
    if (p->drag) restart_bench(p);
    else { p->drag = 1; set_txt(p->lab_mode, p->cm, "Auto"); open_cfg(p, p->cfg); p->dirty = 1; }
}
static void b_heap(lv_event_t *e) {
    Probe *p = (Probe *)lv_event_get_user_data(e); u32 now = lv_tick_get();
    if (lv_event_get_code(e) != EV_CLICKED || p->stage < ST_RUN || p->stage == ST_SUM) return;
    if (!p->sum_arm || now - p->sum_arm > SUM_ARM_MS) { p->sum_arm = now ? now : 1u; set_txt(p->lab_heap, p->ch, "Sure"); return; }
    free_cfg(p); p->stage = ST_SUM; p->t_last = now; sum_start(p);
    set_txt(p->lab_heap, p->ch, "Heap"); set_txt(p->l0, p->c0, "heap total test"); set_txt(p->l1, p->c1, "may reset the band");
}
static void b_exit(lv_event_t *e) {
    Probe *p = (Probe *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    if (lv_tick_get() - p->t0 < 800u) return;   /* the tap that opened the app releases on this button: ignore it */
    wm_open(3, -1, 0, BACK_ANIM);
}   /* the way out while the map keeps its own swipes; same call as the Hub's back from its list */
static void *probe_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe));
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    p->gest_own = 1;                   /* a swipe on the map stays with the map: the first band run showed that bubbling made a right swipe close the app */
    p->pts = (short *)app_malloc(NPOLY * (NSEG + 1u) * 4u);
    if (!p->pts) { app_free(p); return 0; }
    md_synth(p->pts, NPOLY, NSEG, RANGE, 7u);
    md_view_init(&p->view, 0, 0, 0, 256);
    p->root = root; p->t0 = lv_tick_get();
    p->l0 = mk_text(root, 0, 0, SCREEN_W, FT_SMALL, C_WHITE, ALIGN_CENTER, "map probe");
    p->l1 = mk_text(root, 0, 28, SCREEN_W, FT_SMALL, C_A, ALIGN_CENTER, "-");
    p->l2 = mk_text(root, 0, IMG_Y + 256, SCREEN_W, FT_SMALL, C_MUTED, ALIGN_CENTER, "-");
    mk_pill(root, 2, 350, 61, "Next", 0, b_next, p);
    mk_pill(root, 66, 350, 61, "Drag", &p->lab_mode, b_mode, p);
    mk_pill(root, 130, 350, 61, "Heap", &p->lab_heap, b_heap, p);
    mk_pill(root, 194, 350, 60, "Exit", 0, b_exit, p);
    lg(p, "map_probe 4\ncreated\n"); lg_save(p);                /* a trail: if the band resets, the file shows how far this got */
    p->timer = lv_timer_create(tick, 10, p);
    return p;
}
static int probe_back(void *state) { (void)state; return 0; }
static void probe_destroy(void *state) {
    Probe *p = (Probe *)state;
    if (!p) return;
    if (p->timer) lv_timer_del(p->timer);
    if (p->held) screen_off_disable(0);
    sum_free(p);
    if (p->buf) { app_free(p->buf); p->buf = 0; }     /* the image object is deleted by the host after this; it is not drawn again */
    app_free(p->pts); app_free(p);
}
APP_EXPORT(map_probe, "Map probe", 0, probe_create, probe_back, probe_destroy)
