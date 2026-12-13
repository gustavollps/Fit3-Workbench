/* Sets timer with optional rest and timed work for a second side. */
#include "ui.h"
#include "tile_app.h"
#include "setsresident.h"
#include "musicsvc.h"

#ifdef F3X_BUILD
extern const App f3x_app;
#endif

#define SETS_PATH "/user/sets.sav"
#define SETS_MAGIC 0x33544553u                            /* "SET3": series, rest and both work intervals */
#define SETS_CYAN 0x05dfu                                 /* Music app accent */
#define SETS_ADJUST 0x39e7u                               /* charcoal adjustment controls */
#define SETS_ADJUST_OFF 0x2945u
typedef struct { u32 magic; u32 total; u32 rest_s; u32 work_s; u32 side_rest_s; u32 side_work_s; } SetsFile;
/* The resident copy and RTOS stack remain until reboot. The flash word is the
   boot-time initializer of the private slot and must be zero on this firmware. */
#include "rtos.h"
#define SR_OS_NEW RT_OS_NEW
#define SR_OS_DELAY RT_OS_DELAY
static int sr_supported(void) {
    return rt_supported() && *(const volatile u32 *)SR_SLOT_FLASH==0;
}
static int sr_read(i32 fd, void *p, u32 n) {
    u32 got=0; while (got<n) { i32 z=f_read(fd,(u8 *)p+got,n-got); if (z<=0) return 0; got+=(u32)z; } return 1;
}
static int sr_name(const char *a, const char *b) { unsigned i; for (i=0;i<24;i++) { if (a[i]!=b[i]) return 0; if (!a[i]) return 1; } return 0; }
#include "setswake.h"
static void *sr_load(u32 *diff, SetsResident *r) {
#ifdef F3X_BUILD
    const u8 *me=(const u8 *)&f3x_app; int slot;
    for (slot=0;slot<F3X_SLOTS;slot++) {
        char path[32], *p; F3xHeader h; u8 chunk[128], *img=0; u32 crc=0,left,run; i32 fd;
        p=put(path,"/user/hub/a"); p=putn(p,(u32)slot,2); put(p,".f3x");
        fd=f_open(path,"r"); if (fd<0) continue;
        if (!sr_read(fd,&h,sizeof h) || h.magic!=F3X_MAGIC || h.version!=1 || h.fw_id!=F3X_FW || h.flags!=0 || h.image_size<16 || h.image_size>SR_IMAGE_MAX || (h.image_size&3) || h.reloc_len>SR_RELOC_MAX || (h.app_off&3) || h.app_off>h.image_size-sizeof(App) || !sr_name(h.name,f3x_app.name)) goto next;
        run=(u32)me-h.app_off;
        if ((run&7u) || run<MSV_HEAP_LO || run+h.image_size>MSV_HEAP_HI) goto next;
        for (left=F3X_ICON_SIZE;left;) { u32 n=left<sizeof chunk?left:(u32)sizeof chunk; if (!sr_read(fd,chunk,n)) goto next; crc=crc32_update(crc,chunk,n); left-=n; }
        img=(u8 *)app_malloc(h.image_size+h.reloc_len); if (!img || ((u32)img&7u)) goto next;
        if (!sr_read(fd,img,h.image_size+h.reloc_len)) goto next;
        crc=crc32_update(crc,img,h.image_size+h.reloc_len); if (crc!=h.crc) goto next;
        if (f3x_relocate(img,h.image_size,img+h.image_size,h.reloc_len,(u32)img-F3X_LINK_BASE)) goto next;
        if (!f3x_same_build((const u8 *)run,img,h.image_size,img+h.image_size,h.reloc_len,(u32)img-run)) goto next;
        f_close(fd); *diff=(u32)img-run; r->image_size=h.image_size; r->reloc_len=h.reloc_len; r->app_off=h.app_off; r->wake_slot=(u32)slot+1u; return img;
    next: f_close(fd); if (img) app_free(img);
    }
#else
    (void)diff; (void)r;
#endif
    return 0;
}
static void sr_thread(void *arg) {
    SetsResident *r=(SetsResident *)arg; u32 units=1u;
    for (;;) {
        u32 t0, elapsed; int alert=sr_step(r,lv_tick_get());
        if (alert) motor_once(4,1);
        if (alert & SR_TIMED_ALERT) sw_request(r);
        /* Target one check per second; osDelay's unit is firmware-dependent
           (music_app.c). Adapt from measured sleep, never from an oversleep. */
        t0=lv_tick_get(); F(SR_OS_DELAY,u32,(u32))(1000u*units);
        elapsed=lv_tick_get()-t0;
        if (elapsed<900u && units<4096u) {
            u32 next=elapsed ? (1000u*units+elapsed-1u)/elapsed : units*2u;
            units=next>4096u ? 4096u : next;
        }
    }
}
static SetsResident *sr_attach(int *error) {
    SetsResident *r; void *img; u32 p,diff=0;
    *error=0;
    if (!sr_supported()) { *error=1; return 0; }
    p=*(volatile u32 *)SR_SLOT_ADDR;
    if (p) {
        if (!msv_ptr_ok(p)) { *error=2; return 0; }
        r=(SetsResident *)p;
        if (r->magic!=SR_MAGIC || r->abi!=SR_ABI || r->size!=sizeof *r) { *error=2; return 0; }
#ifdef F3X_BUILD
        {
            u32 run=(u32)&f3x_app-r->app_off, img=(u32)r->image;
            if (!msv_ptr_ok(img) || r->image_size<sizeof(App) || r->image_size>SR_IMAGE_MAX || r->reloc_len>SR_RELOC_MAX || img>MSV_HEAP_HI-r->image_size-r->reloc_len || r->app_off>r->image_size-sizeof(App) || (r->app_off&3u) || run<MSV_HEAP_LO || run>MSV_HEAP_HI-r->image_size || !f3x_same_build((const u8 *)run,(const u8 *)img,r->image_size,(const u8 *)(img+r->image_size),r->reloc_len,img-run)) { *error=2; return 0; }
        }
#else
        *error=2; return 0;
#endif
        return r;
    }
    r=(SetsResident *)app_malloc(sizeof *r);
    if (!r || !msv_ptr_ok((u32)r)) { if (r) app_free(r); *error=1; return 0; }
    fill8(r,0,sizeof *r); img=sr_load(&diff,r); if (!img) { app_free(r); *error=1; return 0; }
    r->magic=SR_MAGIC; r->abi=SR_ABI; r->size=sizeof *r; r->image=img;
    st_init(&r->model,3,120); sr_publish(r);
    r->attr.name=(const char *)((u32)"sets_timer"+diff); r->attr.stack_size=SR_STACK; r->attr.priority=10; r->attr.tz_module=1;
    r->thread=F(SR_OS_NEW,void *,(u32,void *,const void *))((u32)sr_thread+diff,r,&r->attr);
    if (!r->thread) { app_free(img); app_free(r); *error=1; return 0; }
    *(volatile u32 *)SR_SLOT_ADDR=(u32)r;
    return r;
}
typedef struct {
    SetsState m;
    SetsResident *resident;
    int resident_error;
    lv_obj_t *setup, *run, *wake_root;
    lv_obj_t *sr_minus, *sr_plus, *sw_minus, *sw_plus, *l_side_rest, *l_side_work;
    lv_obj_t *s_minus, *s_plus, *r_minus, *r_plus, *w_minus, *w_plus, *start, *l_series, *l_rest, *l_work;
    lv_obj_t *value_hit[5][2];
    lv_obj_t *title, *big, *sub, *action, *l_action, *stop, *setup_title;
    lv_timer_t *timer;
    u8 big_small;                          /* 1 while the big time uses FT_POINT (done screen) */
    char t_side_rest[TXT_MAX], t_side_work[TXT_MAX], t_series[TXT_MAX], t_rest[TXT_MAX], t_work[TXT_MAX], t_title[TXT_MAX], t_big[TXT_MAX], t_sub[TXT_MAX], t_action[TXT_MAX];
} Sets;

static void sets_render(Sets *s) {
    char b[TXT_MAX], *p; u32 now=lv_tick_get(); u8 small;
    if (s->m.phase==ST_SETUP) {
        lv_obj_clear_flag(s->setup, FL_HIDDEN); lv_obj_add_flag(s->run, FL_HIDDEN);
        fmt_dur(b, s->m.side_rest_s); set_txt(s->l_side_rest, s->t_side_rest, b);
        fmt_dur(b, s->m.side_work_s); set_txt(s->l_side_work, s->t_side_work, b);
        set_bg_color(s->sr_minus, s->m.side_rest_s ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->sr_plus, s->m.side_rest_s<ST_WORK_MAX ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->sw_minus, s->m.side_work_s ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->sw_plus, s->m.side_work_s<ST_WORK_MAX ? SETS_ADJUST : SETS_ADJUST_OFF);
        lv_label_set_text(s->setup_title, s->resident_error==2 ? "Restart band" : s->resident_error==3 ? "No screen wake" : s->resident_error ? "No background" : "Sets timer");
        set_bg_color(s->start, s->resident ? SETS_CYAN : C_BTN_OFF);
        putn(b, s->m.total, 1); set_txt(s->l_series, s->t_series, b);
        fmt_dur(b, s->m.rest_s); set_txt(s->l_rest, s->t_rest, b);
        if (s->m.work_s) fmt_dur(b, s->m.work_s); else put(b, "Off");
        set_txt(s->l_work, s->t_work, b);
        set_bg_color(s->w_minus, s->m.work_s ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->w_plus, s->m.work_s<ST_WORK_MAX ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->s_minus, s->m.total>ST_SERIES_MIN ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->s_plus, s->m.total<ST_SERIES_MAX ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->r_minus, s->m.rest_s>ST_REST_MIN ? SETS_ADJUST : SETS_ADJUST_OFF);
        set_bg_color(s->r_plus, s->m.rest_s<ST_REST_MAX ? SETS_ADJUST : SETS_ADJUST_OFF);
        return;
    }
    lv_obj_add_flag(s->setup, FL_HIDDEN); lv_obj_clear_flag(s->run, FL_HIDDEN);
    /* FT_HUGE (86 px, digits and ":-/" only, so no "+") fits "59:59" in 256 px; a
       workout total or a forgotten READY overrun can reach "1:02:00", so those use
       the 44 px font. Switch only on change. */
    small=(u8)(s->m.phase==ST_DONE || st_overrun(&s->m, now)>=3600u);
    if (small != s->big_small) {
        s->big_small=small;
        set_text_font(s->big, s->big_small ? FT_POINT : FT_HUGE);
    }
    if (s->m.phase==ST_DONE) {
        set_txt(s->title, s->t_title, "Workout done");
        fmt_dur(b, st_elapsed(&s->m, now)); set_txt(s->big, s->t_big, b);
        p=putn(b, s->m.total, 1); put(p, " series done");
        set_txt(s->sub, s->t_sub, b);
        set_text_color(s->big, C_WHITE);
        set_txt(s->l_action, s->t_action, "Again"); set_bg_color(s->action, SETS_CYAN);
        return;
    }
    p=put(b, "Series "); p=putn(p, s->m.series+(s->m.phase==ST_READY && (s->m.side || !s->m.side_work_s) ? 1u : 0u), 1); p=put(p, " of "); putn(p, s->m.total, 1);
    set_txt(s->title, s->t_title, b);
    if (s->m.phase==ST_WORK) {
        fmt_dur(b, st_current_work(&s->m) ? st_work_left(&s->m, now) : st_elapsed(&s->m, now)); set_txt(s->big, s->t_big, b);
        set_text_color(s->big, C_WHITE);
        set_txt(s->sub, s->t_sub, s->m.side_work_s ? (s->m.side ? "Side 2" : "Side 1") : (s->m.work_s ? "Time left" : "Working"));
        set_txt(s->l_action, s->t_action, (!s->m.side && s->m.side_work_s) ? "Next side" : (s->m.series>=s->m.total ? "Finish" : "Rest"));
        set_bg_color(s->action, SETS_CYAN);
    } else if (s->m.phase==ST_READY) {
        fmt_dur(b, st_overrun(&s->m, now)); set_txt(s->big, s->t_big, b);   /* time past the rest */
        set_text_color(s->big, SETS_CYAN);
        set_txt(s->sub, s->t_sub, (!s->m.side && s->m.side_work_s) ? "Next: side 2" : "Tap Working");
        set_txt(s->l_action, s->t_action, "Working"); set_bg_color(s->action, SETS_CYAN);
    } else {
        fmt_dur(b, st_rest_left(&s->m, now)); set_txt(s->big, s->t_big, b);
        set_text_color(s->big, C_WHITE);
        if (!s->m.side && s->m.side_work_s) put(b, "Next: side 2");
        else { p=put(b, "Next: series "); putn(p, s->m.series+1u, 1); }
        set_txt(s->sub, s->t_sub, b);
        set_txt(s->l_action, s->t_action, "Skip rest"); set_bg_color(s->action, SETS_CYAN);
    }
}
/* GUI events from Hub and tile share the GUI thread, hence one queue producer.
   Never wait for the worker; pending commands temporarily reject further taps. */
static int sets_refresh(Sets *s) {
    SetsState m;
    if (!s->resident || s->resident->wr!=s->resident->rd || !sr_snapshot(s->resident,&m) || s->resident->wr!=s->resident->rd) return 0;
    if (s->m.phase!=ST_SETUP || m.phase!=ST_SETUP) s->m=m;
    return 1;
}
static void sets_apply(Sets *s, lv_obj_t *t) {
    u32 now=lv_tick_get();
    SetsState shown=s->m;
    if (s->resident && !sets_refresh(s)) return;
    /* The button's meaning belongs to the interval that was rendered. */
    if (t==s->action && !sr_same_interval(&shown,&s->m)) { sets_render(s); return; }
    if (t==s->s_minus) st_series_add(&s->m, -1);
    else if (t==s->s_plus) st_series_add(&s->m, 1);
    else if (t==s->r_minus) st_rest_add(&s->m, -1);
    else if (t==s->r_plus) st_rest_add(&s->m, 1);
    else if (t==s->w_minus) st_work_add(&s->m, -1);
    else if (t==s->w_plus) st_work_add(&s->m, 1);
    else if (t==s->sr_minus) st_side_add(&s->m, 0, -1);
    else if (t==s->sr_plus) st_side_add(&s->m, 0, 1);
    else if (t==s->sw_minus) st_side_add(&s->m, 1, -1);
    else if (t==s->sw_plus) st_side_add(&s->m, 1, 1);
    else if (t==s->start) {
        SetsFile f;
        if (!s->resident || s->m.phase!=ST_SETUP || !sr_send(s->resident,SR_START,now,&s->m)) { sets_render(s); return; }
        f.magic=SETS_MAGIC; f.total=s->m.total; f.rest_s=s->m.rest_s; f.work_s=s->m.work_s; f.side_rest_s=s->m.side_rest_s; f.side_work_s=s->m.side_work_s;
        blob_save(SETS_PATH, &f, sizeof f);
    } else if (t==s->stop) {
        if (!s->resident || s->m.phase==ST_SETUP || !sr_send(s->resident,SR_STOP,now,0)) { sets_render(s); return; }
    } else if (t==s->action) {
        if (!s->resident || s->m.phase==ST_SETUP || !sr_send(s->resident,SR_ACTION,now,&s->m)) { sets_render(s); return; }
    }
    motor_once(1, 1);
    sets_render(s);
}
static void sets_click(lv_event_t *e) {
    if (lv_event_get_code(e)==EV_CLICKED) sets_apply((Sets *)lv_event_get_user_data(e),lv_event_get_target(e));
}
static void sets_value_click(lv_event_t *e) {
    Sets *s=(Sets *)lv_event_get_user_data(e); lv_obj_t *target=lv_event_get_target(e); unsigned i;
    lv_obj_t *minus[5]={s->s_minus,s->r_minus,s->w_minus,s->sr_minus,s->sw_minus};
    lv_obj_t *plus[5]={s->s_plus,s->r_plus,s->w_plus,s->sr_plus,s->sw_plus};
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    for (i=0;i<5;i++) {
        if (target==s->value_hit[i][0]) { sets_apply(s,minus[i]); return; }
        if (target==s->value_hit[i][1]) { sets_apply(s,plus[i]); return; }
    }
}
/* Always redraw a transition into setup as well as the live workout. */
static void sets_tick(lv_timer_t *t) {
    Sets *s=(Sets *)timer_user_data(t); u8 old=s->m.phase;
    sets_refresh(s);
    if (s->m.phase!=ST_SETUP || old!=s->m.phase) sets_render(s);
}
static lv_obj_t *sets_value_row(Sets *s, lv_obj_t *parent, i32 y, unsigned index, const char *name, lv_obj_t **minus, lv_obj_t **plus, lv_obj_t **value) {
    lv_obj_t *row=mk_box(parent, 6, y, 244, 52, 18, C_CARD);
    lv_obj_clear_flag(row, FL_CLICKABLE);
    mk_text(row, 6, 15, 88, ROBOTO_MEDIUM(10), C_WHITE, ALIGN_LEFT, name);
    *minus=mk_pill(row, 94, 0, 40, "-", 0, sets_click, s);
    *plus=mk_pill(row, 204, 0, 40, "+", 0, sets_click, s);
    *value=mk_text(row, 134, 13, 70, FT_SMALL, C_WHITE, ALIGN_CENTER, "");
    s->value_hit[index][0]=mk_box(row,134,0,35,52,0,C_BLACK);
    s->value_hit[index][1]=mk_box(row,169,0,35,52,0,C_BLACK);
    set_bg_opa(s->value_hit[index][0],0); set_bg_opa(s->value_hit[index][1],0);
    lv_obj_add_event_cb(s->value_hit[index][0],sets_value_click,0,s);
    lv_obj_add_event_cb(s->value_hit[index][1],sets_value_click,0,s);
    return *value;
}
static void *sets_create(lv_obj_t *root) {
    Sets *s=(Sets *)app_malloc(sizeof(Sets)); SetsFile f; lv_obj_t *wake_root=root, *card; int tl; i32 h, py;
    if (!s) return 0;
    fill8(s, 0, sizeof(Sets));
    tl=in_tile(root); root=tile_root(root);            /* in a tile: clear of the carousel page dots */
    h=SCREEN_H-(tl ? TILE_TOP_PAD : 0); py=tl ? 318 : 330;     /* a tile's frame is 382 px tall: the bottom pill ends at frame y 369 there (Hub layout unchanged) */
    if (blob_load(SETS_PATH, &f, sizeof f) && f.magic==SETS_MAGIC) {
        st_init(&s->m, (st_u8)(f.total<=255 ? f.total : 0), (st_u16)(f.rest_s<=0xffff ? f.rest_s : 0));
        st_set_work(&s->m, f.work_s); st_set_side(&s->m, f.side_rest_s, f.side_work_s);
    } else st_init(&s->m, 3, 120);
    s->resident=sr_attach(&s->resident_error);
    if (s->resident) {
        if (sw_attach(s->resident) && sw_view_add(s->resident,wake_root)) s->wake_root=wake_root;
        else s->resident_error=3;
    }
    if (s->resident) { SetsState m; if (sr_snapshot(s->resident,&m) && m.phase!=ST_SETUP) s->m=m; }
    s->setup=mk_box(root, 0, 0, 256, h, 0, C_BLACK);
    s->setup_title=mk_text(s->setup, 0, 2, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Sets timer");
    sets_value_row(s, s->setup, 30, 0, "Series", &s->s_minus, &s->s_plus, &s->l_series);
    sets_value_row(s, s->setup, 86, 1, "Set rest", &s->r_minus, &s->r_plus, &s->l_rest);
    sets_value_row(s, s->setup, 142, 2, "Side 1", &s->w_minus, &s->w_plus, &s->l_work);
    sets_value_row(s, s->setup, 198, 3, "Side rest", &s->sr_minus, &s->sr_plus, &s->l_side_rest);
    sets_value_row(s, s->setup, 254, 4, "Side 2", &s->sw_minus, &s->sw_plus, &s->l_side_work);
    s->start=mk_pill(s->setup, 6, py, 244, "Start", 0, sets_click, s);
    s->run=mk_box(root, 0, 0, 256, h, 0, C_BLACK);
    card=mk_box(s->run, 6, 24, 244, 264, 18, C_CARD);
    lv_obj_clear_flag(card, FL_CLICKABLE);
    s->title=mk_text(card, 0, 16, 244, FT_NAME, C_WHITE, ALIGN_CENTER, "");
    s->big=mk_text(card, 0, 86, 244, FT_HUGE, C_WHITE, ALIGN_CENTER, "0:00");
    s->sub=mk_text(card, 0, 216, 244, FT_SMALL, C_MUTED, ALIGN_CENTER, "");
    s->action=mk_pill(s->run, 6, py, 154, "", &s->l_action, sets_click, s);
    s->stop=mk_pill(s->run, 166, py, 84, "Stop", 0, sets_click, s);
    set_bg_color(s->stop, C_CARD);
    s->timer=lv_timer_create(sets_tick, 200, s);
    sets_render(s);
    return s;
}
static int sets_back(void *state) {
    (void)state; return 0; /* leave without stopping the resident workout */
}
static void sets_destroy(void *state) {
    Sets *s=(Sets *)state; if (!s) return; if (s->wake_root) sw_view_del(s->resident,s->wake_root); if (s->timer) lv_timer_del(s->timer); app_free(s);
}
APP_EXPORT(sets_timer, "Sets timer", 0, sets_create, sets_back, sets_destroy)
