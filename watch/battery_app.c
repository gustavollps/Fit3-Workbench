/* Battery (docs/battery-app.md): the band's battery percent over time and the last charge.
   A resident worker (battresident.h) samples the percent every BL_PERIOD_MIN minutes, detects charges from rises (battlog.h) and rewrites
   BATT_LOG after each sample; it starts at the app's first open after a band start and runs until the next reset. The app shows the
   current percent, the last charge, the drain rate and a bar graph of the log. */
#include "ui.h"
#include "musicsvc.h"
#include "heapguard.h"
#include "rtos.h"
#include "battresident.h"
#ifdef F3X_BUILD
extern const App f3x_app;
#endif

#define BR_BARRIER() __asm__ volatile("" ::: "memory")
#define BA_COLS 58u                    /* graph bars: 58 x 4 px = 232 px */
#define BA_GW 200                      /* the level bar under the percent */
#define BA_GX 12                       /* graph area, inside the card */
#define BA_GY 214
#define BA_GH 140
#define BA_REFRESH_MS 10000u
#define ALIGN_RIGHT 3                  /* LV_TEXT_ALIGN_RIGHT (ui.h names only left and center) */

/* The four guard words of power_ctrl (AZA3). The app checks them from literals; the worker compares against the copy in its
   BatteryResident (br_attach), because literal guard words inside the copied slice can decode as a branch out of it in br_code_ok. */
#define BR_GUARD0 0x460cb5f7u
#define BR_GUARD1 0x4b5bb951u
#define BR_GUARD2 0x20032201u
#define BR_GUARD3 0xf1ed495au
static inline __attribute__((always_inline)) int br_power_ok(void) {
    const volatile u32 *p = (const volatile u32 *)BR_POWER_CTRL;
    return p[0] == BR_GUARD0 && p[1] == BR_GUARD1 && p[2] == BR_GUARD2 && p[3] == BR_GUARD3;
}
/* The worker's read: the percent, or 0xff when the guard fails or the value is out of range. */
static inline __attribute__((always_inline)) u32 br_read_pct(const BatteryResident *r) {
    const volatile u32 *p = (const volatile u32 *)BR_POWER_CTRL; u32 v = 0xffu;
    if (p[0] != r->guard[0] || p[1] != r->guard[1] || p[2] != r->guard[2] || p[3] != r->guard[3]) return 0xffu;
    F(BR_POWER_CTRL, i32, (u32, u32 *, u32))(BR_POWER_PCT, &v, 1u);
    return v <= 100u ? v : 0xffu;
}
/* ms from `then` to `now`, both lv_tick_get values (a wrap at BR_TICK_WRAP or at 2^32). */
static inline __attribute__((always_inline)) u32 br_since(u32 now, u32 then) {
    return now >= then ? now - then : (then >= BR_TICK_WRAP ? now - then : now + BR_TICK_WRAP - then);
}

/* ---- the resident worker. br_thread is the only code that outlives the app: it is copied alone (section .text.battres, between the
   markers br_code_a and br_code_b), so it calls nothing of the image (flatten inlines every helper; the firmware calls are absolute
   addresses) and holds no pointer into it (the path, mode and name strings live in BatteryResident). br_code_ok checks both at attach. ---- */
#define BR_SECTION __attribute__((section(".text.battres"), noinline, used, no_reorder))
static BR_SECTION void br_code_a(void) { __asm__ volatile(""); }
static BR_SECTION __attribute__((flatten)) void br_thread(void *arg) {
    BatteryResident *r = (BatteryResident *)arg; u32 units = 1u, acc = 0;   /* acc: ms since the last sample */
    for (;;) {
        u32 v = br_read_pct(r), slept = 0;
        if (v <= 100u) {
            u32 dt = acc / 60000u; BlLog *l = &r->log; i32 fd;
            acc -= dt * 60000u;
            r->seq++; BR_BARRIER();
            bl_add(l, v, dt, (int)r->gap_next);
            r->gap_next = 0; r->last_tick = lv_tick_get();
            BR_BARRIER(); r->seq++;
            r->samples++;
            fd = f_open(r->path, r->mode);
            if (fd >= 0) {
                u8 h[BL_HDR_BYTES];
                bl_header(l, h);
                f_write(fd, h, BL_HDR_BYTES);
                if (l->n) { f_write(fd, l->pct, l->n); f_write(fd, l->dt, l->n); }
                f_close(fd);
            } else r->wfail++;
        }
        /* osDelay's unit is firmware dependent: calibrated from the measured sleep, never from an oversleep, as the Map worker */
        while (slept < BR_PERIOD_MS) {
            u32 want = BR_PERIOD_MS - slept, t0, e;
            if (want > BR_CHUNK_MS) want = BR_CHUNK_MS;
            t0 = lv_tick_get(); F(RT_OS_DELAY, u32, (u32))(want * units);
            e = br_since(lv_tick_get(), t0);
            if (e > 2u * want) e = want;                         /* a tick jump is not a 2x oversleep: count the request */
            if (e < want - want / 10u && units < 4096u) { u32 next = e ? (want * units + e - 1u) / e : units * 2u; units = next > 4096u ? 4096u : next; }
            slept += e;
        }
        acc += slept;
        if (acc > 255u * 60000u) acc = 255u * 60000u;           /* dt is capped at 255 min anyway */
    }
}
static BR_SECTION void br_code_b(void) { __asm__ volatile(""); }

/* The worker's code slice [lo, hi): in order, bounded, no branch out of it, no word pointing into this image (as map_app.c mr_code_ok). */
static int br_branch_out(u32 at, u32 h1, u32 h2, u32 lo, u32 hi) {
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
static int br_code_ok(u32 *lo, u32 *hi) {
#ifdef F3X_BUILD
    u32 p, me = (u32)&f3x_app, a = (u32)br_code_a & ~1u, b = (u32)br_code_b & ~1u, t = (u32)br_thread & ~1u;
    *lo = a < b ? a : b; *hi = (a < b ? b : a) + 2u;              /* each marker is one 2-byte bx lr */
    if (t <= *lo || t >= *hi - 2u || *hi - *lo > BR_CODE_MAX) return 0;
    for (p = *lo; p + 2u <= *hi; ) {
        u32 h1 = *(const u16 *)p;
        if (h1 < 0xe800u || p + 4u > *hi) { p += 2u; continue; }
        if (br_branch_out(p, h1, *(const u16 *)(p + 2u), *lo, *hi)) return 0;
        p += 4u;
    }
    for (p = (*lo + 3u) & ~3u; p + 4u <= *hi; p += 4u) { u32 w = *(const u32 *)p; if (w - (me - 0x20000u) < 0x40000u) return 0; }
    return 1;
#else
    (void)lo; (void)hi; return 0;
#endif
}
static int br_same_code(const BatteryResident *r, u32 lo, u32 hi) {
    const u8 *c = (const u8 *)r->code + (lo & 3u), *m = (const u8 *)lo; u32 i;
    if (r->code_size != hi - lo || !msv_ptr_ok((u32)r->code)) return 0;
    for (i = 0; i < hi - lo; i++) if (c[i] != m[i]) return 0;
    return 1;
}
/* Read the log file into `l` (an empty log when it is missing or invalid). `buf` holds BL_FILE_MAX bytes. */
static void br_load(BlLog *l, u8 *buf) {
    i32 fd = f_open(BATT_LOG, "r"); u32 got = 0;
    bl_clear(l);
    if (fd < 0) return;
    while (got < BL_FILE_MAX) { i32 z = f_read(fd, buf + got, BL_FILE_MAX - got); if (z <= 0) break; got += (u32)z; }
    { u8 extra; if (got == BL_FILE_MAX && f_read(fd, &extra, 1) > 0) got = 0; }   /* longer than any log: not ours */
    f_close(fd);
    bl_parse(l, buf, got);
}
typedef char br_heapguard_bound[BR_FOOTPRINT <= HG_BATTERY_RESIDENT ? 1 : -1];   /* the Map/Opus guard counts the worker (heapguard.h) */
/* The worker of this band session, or a new one (the slot word is cleared by every reset). *err: 1 unsupported / no memory, 2 another build. */
static BatteryResident *br_attach(u32 *err, u8 *buf) {
    BatteryResident *r; u8 *code; u32 lo, hi, p;
    *err = 1;
    if (!rt_supported() || !br_power_ok() || *(const volatile u32 *)BR_SLOT_FLASH != 0u || !br_code_ok(&lo, &hi)) return 0;
    p = *(volatile u32 *)BR_SLOT_ADDR;
    if (p) {
        *err = 2;
        if (!msv_ptr_ok(p)) return 0;
        r = (BatteryResident *)p;
        if (r->magic != BR_MAGIC || r->abi != BR_ABI || r->size != sizeof *r || !br_same_code(r, lo, hi)) return 0;
        *err = 0; return r;
    }
    r = (BatteryResident *)app_malloc(sizeof *r);
    if (!r || !msv_ptr_ok((u32)r)) { if (r) app_free(r); return 0; }
    code = (u8 *)app_malloc(hi - lo + 4u);
    if (!code || !msv_ptr_ok((u32)code)) { if (code) app_free(code); app_free(r); return 0; }
    fill8(r, 0, sizeof *r);
    mcopy(code + (lo & 3u), (const void *)lo, hi - lo);       /* the same address modulo 4: the literal loads stay aligned */
    r->magic = BR_MAGIC; r->abi = BR_ABI; r->size = sizeof *r; r->code = code; r->code_size = hi - lo;
    br_load(&r->log, buf); r->gap_next = r->log.n ? 1u : 0u;  /* the time since the file's last sample is unknown */
    r->guard[0] = BR_GUARD0; r->guard[1] = BR_GUARD1; r->guard[2] = BR_GUARD2; r->guard[3] = BR_GUARD3;
    put(r->path, BATT_LOG); put(r->mode, "w"); put(r->name, "battery");
    r->attr.name = r->name; r->attr.stack_size = BR_STACK; r->attr.priority = BR_PRIORITY; r->attr.tz_module = 1;
    r->thread = F(RT_OS_NEW, void *, (u32, void *, const void *))(((u32)code + (lo & 3u) + (((u32)br_thread & ~1u) - lo)) | 1u, r, &r->attr);
    if (!r->thread) { app_free(code); app_free(r); return 0; }
    *(volatile u32 *)BR_SLOT_ADDR = (u32)r;
    *err = 0; return r;
}

/* ---- the screen ---- */
/* The app's read (guard from literals): the percent, or 0xff. */
static u32 ba_read_pct(void) {
    u32 v = 0xffu;
    if (!br_power_ok()) return 0xffu;
    F(BR_POWER_CTRL, i32, (u32, u32 *, u32))(BR_POWER_PCT, &v, 1u);
    return v <= 100u ? v : 0xffu;
}
typedef struct {
    BatteryResident *r; u32 err;
    BlLog log; u32 last_tick; int live;            /* live: the copy came from the worker (else from the file, no current time) */
    lv_timer_t *timer;
    lv_obj_t *pct, *gauge, *l1, *l2, *l3, *l4, *span, *bars[BA_COLS];
    char c_pct[TXT_MAX], c1[TXT_MAX], c2[TXT_MAX], c3[TXT_MAX], c4[TXT_MAX], c_span[TXT_MAX];
    u8 cols[BA_COLS], shown[BA_COLS];
    u8 buf[BL_FILE_MAX];
} BatteryApp;

/* Minutes as "3d 04h", "5h 07m" or "12m". */
static char *fmt_age(char *b, u32 m) {
    if (m >= 1440u) { b = putn(b, m / 1440u, 1); b = put(b, "d "); b = putn(b, m / 60u % 24u, 2); return put(b, "h"); }
    if (m >= 60u) { b = putn(b, m / 60u, 1); b = put(b, "h "); b = putn(b, m % 60u, 2); return put(b, "m"); }
    b = putn(b, m, 1); return put(b, "m");
}
/* Copy the worker's log under its seqlock; 0 when every try met a write. */
static int ba_copy(BatteryApp *a) {
    BatteryResident *r = a->r; u32 i, s;
    for (i = 0; i < 8u; i++) {
        s = r->seq; BR_BARRIER();
        if (s & 1u) { u32 t = lv_tick_get(); while (lv_tick_get() - t < 2u) { } continue; }
        mcopy(&a->log, &r->log, sizeof a->log); a->last_tick = r->last_tick;
        BR_BARRIER();
        if (r->seq == s) return 1;
    }
    return 0;
}
static void ba_render(BatteryApp *a) {
    char t[TXT_MAX], *q; u32 v = ba_read_pct(), i, now = lv_tick_get(), since = 0, span, rate, left;
    int approx = 0; BlLog *l = &a->log;
    if (a->r) a->live = ba_copy(a) || a->live;
    if (v > 100u && l->n) v = bl_pct(l, l->n - 1u);
    q = t; if (v <= 100u) { q = putn(q, v, 1); put(q, "%"); } else put(q, "-");
    set_txt(a->pct, a->c_pct, t);
    span = bl_span_min(l, &approx);
    if (a->live && l->n) since = br_since(now, a->last_tick) / 60000u;
    if (!l->n) { set_txt(a->l1, a->c1, "No samples yet"); set_txt(a->l2, a->c2, "One every 30 min"); }
    else if (l->flags & BL_F_CHARGING) {
        u32 m = 0;
        for (i = l->n; i > 1u; i--) { m += l->dt[i - 1u]; if (bl_pct(l, i - 2u) == l->from) break; }
        q = put(t, "Charging "); q = fmt_age(q, m + since); set_txt(a->l1, a->c1, t);
        q = put(t, "From "); q = putn(q, l->from, 1); q = put(q, "% to "); q = putn(q, l->peak, 1); put(q, "%"); set_txt(a->l2, a->c2, t);
    } else if (l->flags & BL_F_SEEN) {
        q = put(t, (approx || (l->flags & BL_F_APPROX)) ? "Charged >" : "Charged "); q = fmt_age(q, span + since); put(q, " ago"); set_txt(a->l1, a->c1, t);
        q = put(t, "Charged to "); q = putn(q, l->to, 1); put(q, "%"); set_txt(a->l2, a->c2, t);
    } else {
        set_txt(a->l1, a->c1, "No charge seen yet");
        q = put(t, approx ? "Log >" : "Log "); q = fmt_age(q, span + since); set_txt(a->l2, a->c2, t);
    }
    rate = bl_rate_tenths_day(l); left = bl_hours_left(l);
    if (rate) {
        q = putn(t, rate / 10u, 1); q = put(q, "."); q = putn(q, rate % 10u, 1); put(q, "%/day");   /* "~" is not in the band font (a square) */
        set_txt(a->l3, a->c3, t);
        if (left != 0xffffffffu) { q = fmt_age(t, left * 60u); put(q, " left"); set_txt(a->l4, a->c4, t); } else set_txt(a->l4, a->c4, "");
    } else { set_txt(a->l3, a->c3, (l->flags & BL_F_CHARGING) ? "" : "Rate after 2 h of drain"); set_txt(a->l4, a->c4, ""); }
    if (!a->r) { set_txt(a->l3, a->c3, a->err == 2 ? "Old worker: restart band" : "Sampler not running"); set_txt(a->l4, a->c4, ""); }
    if (v <= 100u) { u32 w = v * BA_GW / 100u; if (!w) w = 1u; lv_obj_set_width(a->gauge, (i32)w); set_bg_color(a->gauge, v <= 15u ? C_WARN : C_A); }
    q = put(t, "-"); q = fmt_age(q, span + since); set_txt(a->span, a->c_span, l->n ? t : "");
    bl_columns(l, BA_COLS, a->cols);
    for (i = 0; i < BA_COLS; i++) {
        u32 p = a->cols[i], h;
        if (p == a->shown[i]) continue;
        a->shown[i] = (u8)p;
        if (p > 100u) { lv_obj_add_flag(a->bars[i], FL_HIDDEN); continue; }
        h = p * BA_GH / 100u; if (!h) h = 1u;
        lv_obj_set_size(a->bars[i], 3, (i32)h); lv_obj_set_pos(a->bars[i], BA_GX + (i32)i * 4, BA_GY + BA_GH - (i32)h);
        set_bg_color(a->bars[i], p <= 15u ? C_WARN : C_A);
        lv_obj_clear_flag(a->bars[i], FL_HIDDEN);
    }
}
static void ba_tick(lv_timer_t *t) { BatteryApp *a = (BatteryApp *)timer_user_data(t); if (a) ba_render(a); }
static void *ba_create(lv_obj_t *root) {
    BatteryApp *a = (BatteryApp *)app_malloc(sizeof(BatteryApp)); u32 i;
    if (!a) return 0;
    fill8(a, 0, sizeof(BatteryApp));
    appdata_ensure(BATT_DIR);                                  /* before the worker's first write */
    a->r = br_attach(&a->err, a->buf);
    if (!a->r) br_load(&a->log, a->buf);                       /* no worker: show the file as it is */
    mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Battery");
    a->pct = mk_text(root, 0, 44, 256, FT_NAME, C_WHITE, ALIGN_CENTER, "-");   /* "90%" in one label: FT_HUGE has digits only */
    mk_box(root, 28, 100, BA_GW, 8, 4, C_CARD);                 /* level bar: track and fill */
    a->gauge = mk_box(root, 28, 100, 1, 8, 4, C_A);
    a->l1 = mk_text(root, 0, 114, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "");
    a->l2 = mk_text(root, 0, 138, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "");
    a->l3 = mk_text(root, 0, 162, 256, FT_SMALL, C_A, ALIGN_CENTER, "");
    a->l4 = mk_text(root, 0, 184, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "");
    mk_box(root, 6, BA_GY - 8, 244, BA_GH + 16, 12, C_CARD);
    mk_box(root, BA_GX, BA_GY + BA_GH / 2, 232, 1, 0, C_LINE);  /* 50 % */
    mk_box(root, BA_GX, BA_GY, 232, 1, 0, C_LINE);              /* 100 % */
    for (i = 0; i < BA_COLS; i++) { a->bars[i] = mk_box(root, BA_GX + (i32)i * 4, BA_GY + BA_GH - 1, 3, 1, 0, C_A); lv_obj_add_flag(a->bars[i], FL_HIDDEN); a->shown[i] = 0xffu; }
    a->span = mk_text(root, 8, BA_GY + BA_GH + 12, 160, FT_SMALL, C_MUTED, ALIGN_LEFT, "");
    mk_text(root, 168, BA_GY + BA_GH + 12, 80, FT_SMALL, C_MUTED, ALIGN_RIGHT, "now");
    ba_render(a);
    a->timer = lv_timer_create(ba_tick, BA_REFRESH_MS, a);
    return a;
}
static int ba_back(void *state) { (void)state; return 0; }
static void ba_destroy(void *state) {
    BatteryApp *a = (BatteryApp *)state;
    if (!a) return;
    if (a->timer) lv_timer_del(a->timer);
    app_free(a);                                               /* never the worker: it lives on in its own copy */
}
APP_EXPORT(battery, "Battery", 0, ba_create, ba_back, ba_destroy)
