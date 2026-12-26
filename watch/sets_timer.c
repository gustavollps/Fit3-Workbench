/* Sets timer with optional rest and timed work for a second side.
   Three pages, one under the other: setup (and the running workout), Saved sets, Emil's routine.
   A saved set is a named copy of the setup page's five values (setssaved.h). Names are typed with the installed Keyboard app, opened inside this one. */
#include "ui.h"
#include "tile_app.h"
#include "setsresident.h"
#include "musicsvc.h"
#include "setssaved.h"
#include "reply_app.h"
#include "accent_font.h"

#ifdef F3X_BUILD
extern const App f3x_app;
#endif

#define SETS_PATH "/user/sets.sav"
#define SETS_MAGIC 0x33544553u                            /* "SET3": series, rest and both work intervals */
#define SETS_CYAN 0x05dfu                                 /* Music app accent */
#define SETS_ADJUST 0x39e7u                               /* charcoal adjustment controls */
#define SETS_ADJUST_OFF 0x2945u
enum { PG_SETUP=0, PG_SAVED=1, PG_EMIL=2, PG_COUNT=3 };
#define KB_NAME "Keyboard"                                /* watch/kbd_app.c APP_EXPORT */
#define KB_IMAGE_MAX 0x20000u                             /* as shortcuts_app.c */
#define KB_RELOC_MAX 0x2000u
#define FT_TINY ROBOTO_MEDIUM(10)                         /* 20 px */
#define ALIGN_RIGHT 3
#define lv_label_set_long_mode(o, m) F(0x2c28eb48, void, (lv_obj_t *, u32))(o, m)
#define style_prop(o, part, prop) F(0x2c27a5ec, u32, (lv_obj_t *, u32, u32))(o, part, prop)
#define set_style_prop(o, prop, val) F(0x2c27ab0a, void, (lv_obj_t *, u32, u32, u32))(o, prop, val, 0)
#define obj_disp(o) F(0x2c27af54, void *, (lv_obj_t *))(o)
#define disp_dpi(d) F(0x2c289440, u32, (void *))(d)
typedef struct { u32 magic; u32 total; u32 rest_s; u32 work_s; u32 side_rest_s; u32 side_work_s; } SetsFile;
/* The resident copy and RTOS stack remain until reboot. The flash word is the
   boot-time initializer of the private slot and must be zero on this firmware. */
#include "rtos.h"
#define SR_OS_NEW RT_OS_NEW
#define SR_OS_DELAY RT_OS_DELAY
/* the binary semaphore veneers (rtos.h), guarded before use */
#define SR_SEM_NEW RT_SEM_NEW
#define SR_SEM_TAKE RT_SEM_TAKE
#define SR_SEM_GIVE RT_SEM_GIVE
#define SR_GUI_MS 50u
#define sensor_subscribe(id, cb)   F(0x2c0f036c, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_unsubscribe(id, cb) F(0x2c0f03f0, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_set_rate(id, v)     F(0x2c0f04a0, u32, (u32, u32, u32))(id, v, 0)
#define SENSOR_MASK                (*(volatile u32 *)0x20109f08)
#define SR_STOCK_RATE 100u             /* what the stock code asks for; put back afterwards */
#define SR_PUNCH_MOTOR 81u             /* one 750 ms pulse, the longest single one in the firmware's table (docs/gestures.md "Set timer") */
static int sr_signal_supported(void) { return rt_sem_supported(); }
/* Publish first, then signal. A binary semaphore latches a signal sent
   before the worker waits; an already-full semaphore needs no extra token. */
static int sr_post_checked(SetsResident *r,u32 op,u32 now,const SetsState *initial,u32 emil_key) {
    void *signal;
    if (!sr_send_checked(r,op,now,initial,emil_key)) return 0;
    SR_BARRIER(); signal=r->signal;
    if (signal) F(SR_SEM_GIVE,i32,(void *))(signal);
    return 1;
}
static int sr_post(SetsResident *r,u32 op,u32 now,const SetsState *initial) {
    return sr_post_checked(r,op,now,initial,0);
}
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
/* Runs on the sensor-hub task, from the resident copy (the worker subscribes its own address). */
static void sr_punch_cb(const u8 *s) {
    SetsResident *r=(SetsResident *)*(volatile u32 *)SR_SLOT_ADDR; void *signal;
    if (s[0]!=0 || !r || !r->listen) return;
    if (!sr_hear(r,gs_centi(*(const u32 *)(s+8)),gs_centi(*(const u32 *)(s+12)),gs_centi(*(const u32 *)(s+16)),lv_tick_get())) return;
    SR_BARRIER(); signal=r->signal;
    if (signal) F(SR_SEM_GIVE,i32,(void *))(signal);
}
/* The firmware frees the list node without a lock, so do it between two batches of samples (one every 400 ms), never while the hub
   task may be walking the list. Without samples there is nothing to wait for. */
static void sr_punch_off(SetsResident *r) {
    u32 i, age, heard;
    r->listen=0; SR_BARRIER(); heard=r->heard;   /* one read: the callback no longer writes it */
    for (i=0;i<300u;i++) {
        age=lv_tick_get()-heard;
        if (age>=30u && (age<=300u || age>=600u)) break;
        F(SR_OS_DELAY,u32,(u32))(2);
    }
    sensor_unsubscribe(0,sr_punch_cb); r->subscribed=0;
}
/* Worker: listen while a workout runs, paused included. Any app that unsubscribes switches the sensor off for everyone, hence SR_DEAF_MS. */
static void sr_punch_sync(SetsResident *r) {
    u32 now=lv_tick_get(), mask=SENSOR_MASK; int want=sr_wants_punches(r,now);
    if (r->subscribed && (!want || (int)(now-r->heard)>(int)SR_DEAF_MS)) {
        sr_punch_off(r);
        if (!want) sensor_set_rate(0,SR_STOCK_RATE);
    }
    if (!want || r->subscribed || !(mask&0x80000000u) || !(mask&1u)) return;
    gs_punches_init(&r->punch,SR_PUNCH_HZ); r->heard=now; SR_BARRIER(); r->listen=1;
    sensor_set_rate(0,SR_PUNCH_HZ);
    if (sensor_subscribe(0,sr_punch_cb)==0) r->subscribed=1; else r->listen=0;
}
static void sr_thread(void *arg) {
    SetsResident *r=(SetsResident *)arg; u32 units=1u, sem_units=1u;
    if (!r->signal_initialized) {
        if (sr_signal_supported()) r->signal=F(SR_SEM_NEW,void *,(u32,u32,const void *))(1u,0u,0);
        SR_BARRIER(); r->signal_initialized=1;
    }
    for (;;) {
        u32 t0, elapsed, period; int alert=sr_step(r,lv_tick_get());
        /* One native pattern 4 request, not overlapping motor requests.
           Prefer interval expiry over a short cue if a late tick crossed both. */
        if (alert & SR_PUNCH) motor_once(SR_PUNCH_MOTOR,1);
        else if (alert & SR_EMIL_EX_END) motor_once(8,1); /* native 500 ms single pulse */
        else if (alert & (SR_TIMED_ALERT|SR_REPEAT_ALERT|SR_EMIL_END|SR_EMIL_LOAD_END)) motor_once(4,1);
        else if (alert & SR_EMIL_SHORT) motor_once(1,1);
        if (alert & SR_TIMED_ALERT) sw_request(r);
        else if (alert & SR_EMIL_WAKE) sw_lcd_on();
        sr_punch_sync(r);
        /* Sample Emil more frequently to avoid skipping second boundaries.
           Retain the normal one-second cadence when Emil is inactive. */
        period=sr_period_ms(&r->model,&r->emil,lv_tick_get());   /* SR_PARK: nothing timed, wait for the next command without a timeout */
        if (period==SR_PARK && r->subscribed) period=SR_DEAF_MS;   /* untimed work or paused: look after the sensor */
        /* If a command arrived during processing, don't wait at all. A
           concurrent post after this check is caught by the semaphore. */
        if (r->wr!=r->rd) continue;
        if (r->signal) {
            i32 status;
            t0=lv_tick_get();
            status=F(SR_SEM_TAKE,i32,(void *,u32))(r->signal,period==SR_PARK ? SR_PARK : period*sem_units);   /* SR_PARK is osWaitForever, never scaled */
            elapsed=lv_tick_get()-t0;
            if (!status) continue; /* command, not a calibration sample */
            if (period==SR_PARK) {
                if (status==-2 && elapsed>=1000u) continue; /* a real (very long) timeout: park again */
                r->signal=0; SR_BARRIER(); /* an at-once failure of the forever wait: never spin on it, use the timed fallback */
            }
            else if (status==-2) { /* CMSIS osErrorTimeout */
                if (elapsed<period*9u/10u && sem_units<4096u) {
                    u32 next=elapsed ? (period*sem_units+elapsed-1u)/elapsed : sem_units*2u;
                    sem_units=next>4096u ? 4096u : next;
                }
                continue;
            }
            /* Unexpected status: do not spin on a failed RTOS primitive. */
            else { r->signal=0; SR_BARRIER(); }
        }
        /* Conservative fallback if the semaphore is unavailable. */
        period=SR_GUI_MS;
        t0=lv_tick_get(); F(SR_OS_DELAY,u32,(u32))(period*units);
        elapsed=lv_tick_get()-t0;
        if (elapsed<period*9u/10u && units<4096u) {
            u32 next=elapsed ? (period*units+elapsed-1u)/elapsed : units*2u;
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
typedef struct Sets Sets;
typedef struct { ReplyCtx c; Sets *s; } NameCtx;          /* what the Keyboard gets instead of the Reply page's */
/* what a tap asks of the timer: an object is never deleted inside its own event */
enum { SV_IDLE=0, SV_CLOSE, SV_USE, SV_DELETE, SV_TYPE, SV_TYPED };
struct Sets {
    SetsState m;
    SetsResident *resident;
    int resident_error;
    lv_obj_t *setup, *run, *wake_root, *scroll_root;
    i32 page_h, pill_y;
    u8 page, last_exercise, exercise_highlight, exercise_long;
    lv_obj_t *sr_minus, *sr_plus, *sw_minus, *sw_plus, *l_side_rest, *l_side_work;
    lv_obj_t *s_minus, *s_plus, *r_minus, *r_plus, *w_minus, *w_plus, *start, *l_series, *l_rest, *l_work;
    lv_obj_t *value_hit[5][2];
    lv_obj_t *title, *big, *sub, *action, *action_hit, *l_action, *l_stop, *stop, *stop_hit, *setup_title;
    lv_timer_t *timer;
    u8 big_small;                          /* 1 while the big time uses FT_POINT (done screen) */
    lv_obj_t *exercise_page, *exercise_set, *exercise_name, *exercise_count, *exercise_time, *exercise_action, *l_exercise_action, *exercise_stop, *ex_action_hit, *ex_stop_hit;
    lv_obj_t *exercise_label;
    u8 exercise, repetition, exercise_phase, exercise_running, exercise_paused, exercise_done;
    u32 exercise_started, exercise_left, rendered_second;
    char t_side_rest[TXT_MAX], t_side_work[TXT_MAX], t_series[TXT_MAX], t_rest[TXT_MAX], t_work[TXT_MAX], t_title[TXT_MAX], t_big[TXT_MAX], t_sub[TXT_MAX], t_action[TXT_MAX], t_stop[TXT_MAX];
    char t_ex_set[TXT_MAX], t_ex_name[TXT_MAX], t_ex_count[TXT_MAX], t_ex_time[TXT_MAX], t_ex_label[TXT_MAX], t_ex_action[TXT_MAX];
    /* the saved sets page */
    lv_obj_t *sv_page, *sv_list, *sv_row[SV_MAX], *sv_save, *l_sv_save, *sv_view, *sv_use, *sv_back, *sv_name, *sv_del, *l_sv_del, *sv_hint;
    u8 sv_pick, sv_todo, sv_sure, sv_failed;
    lv_font_t acc24;                       /* FT_SMALL with the accents the Keyboard types */
    SvFile saved;
    /* the open Keyboard: its container, code block and state */
    lv_obj_t *kb_root; void *kb_blk, *kb_st; const App *kb; NameCtx kb_ctx; u32 typed_len; char typed[SV_NAME];
    TileSwipe sw;
};

/* The climbing routine is 20 repetitions total: 20 x (10 s load + 20 s rest).
   Keep its clock independent of the configurable Sets workout above. */
static const char *const exercise_names[6]={
    "Four-finger\nhalf crimp", "Three-finger drag",
    "Index and middle\n2-finger drag", "Middle and ring\n2-finger drag",
    "Index and middle\n2-finger half crimp", "Middle and ring\n2-finger half crimp"
};
/* Explicit line breaks keep the next-exercise preview in the same
   two-line, 24 px name area. Compact finger-pair names leave room for Next. */
static const char *const exercise_next_names[5]={
    "Next: 3-finger\ndrag", "Next: Index/middle\n2-finger drag",
    "Next: Middle/ring\n2-finger drag", "Next: Index/middle\n2-finger half crimp",
    "Next: Middle/ring\n2-finger half crimp"
};
static const u8 exercise_sets[6]={6,6,2,2,2,2};
static void exercise_tick(Sets *s,u32 now);
static int exercise_refresh(Sets *s,u32 now);
static void set_ex_name(Sets *s, u8 idx) {
    if (s->last_exercise!=idx) {
        s->last_exercise=idx;
        lv_label_set_text(s->exercise_name,idx<6 ? exercise_names[idx] : exercise_next_names[idx-6]);
    }
}
static void exercise_render(Sets *s) {
    char b[TXT_MAX], *p;
    if (s->exercise_highlight!=s->exercise_running) {
        s->exercise_highlight=s->exercise_running;
        set_text_color(s->exercise_name,s->exercise_running ? SETS_CYAN : C_WHITE);
    }
    if (s->exercise_done) {
        set_txt(s->exercise_set,s->t_ex_set,"Set 2 of 2");
        set_ex_name(s,5);
        set_txt(s->exercise_count,s->t_ex_count,"Exercise 6 of 6");
        set_txt(s->exercise_time,s->t_ex_time,"0:00");
        set_txt(s->exercise_label,s->t_ex_label,"Complete");
        set_txt(s->l_exercise_action,s->t_ex_action,"Again");
        return;
    }
    if (!s->exercise_running) {
        set_txt(s->exercise_set,s->t_ex_set,"Set 1 of 6");
        set_ex_name(s,0);
        set_txt(s->exercise_count,s->t_ex_count,"Exercise 1 of 6");
        set_txt(s->exercise_time,s->t_ex_time,"0:10");
        set_txt(s->exercise_label,s->t_ex_label,"Load 10s, rest 20s");
        set_txt(s->l_exercise_action,s->t_ex_action,s->exercise_paused?"Resume":"Start");
        return;
    }
    /* Preview only: retain the actual interval identity for pause/skip. */
    {
        u8 next=(s->exercise_phase==1 && s->exercise<5 &&
                 s->repetition+1==exercise_sets[s->exercise]);
        u8 ex=s->exercise+next, rep=next?0:s->repetition;
        p=put(b,"Set "); p=putn(p,rep+1,1); p=put(p," of "); putn(p,exercise_sets[ex],1);
        set_txt(s->exercise_set,s->t_ex_set,b);
        set_ex_name(s,next ? 6+s->exercise : s->exercise);
        p=put(b,"Exercise "); p=putn(p,ex+1,1); put(p," of 6"); set_txt(s->exercise_count,s->t_ex_count,b);
    }
    fmt_dur(b,(s->exercise_left+999u)/1000u); set_txt(s->exercise_time,s->t_ex_time,b);
    set_txt(s->exercise_label,s->t_ex_label,s->exercise_phase==2?"Preparing":s->exercise_phase?"Rest":"Loading");
    set_txt(s->l_exercise_action,s->t_ex_action,s->exercise_paused?"Resume":"Pause");
}
static void exercise_stop_click(lv_event_t *e) {
    Sets *s=(Sets *)lv_event_get_user_data(e);
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    if (!exercise_refresh(s,lv_tick_get())) return;
    if (!sr_post(s->resident,SR_EMIL_STOP,lv_tick_get(),0)) return;
    motor_once(1,1);
    exercise_tick(s,lv_tick_get());
    exercise_render(s);
}
/* ---- saved sets ---- */
static void sets_render(Sets *s);
static lv_obj_t *still(lv_obj_t *o) { lv_obj_clear_flag(o, FL_CLICKABLE); return o; }
static void show_flag(lv_obj_t *o, int on) { if (on) lv_obj_clear_flag(o, FL_HIDDEN); else lv_obj_add_flag(o, FL_HIDDEN); }
/* A text that does not fit scrolls back and forth at half the stock speed; one that fits stays still. */
static lv_obj_t *mk_name(lv_obj_t *p, i32 x, i32 y, i32 w, const void *font, u16 c, u32 align, const char *t) {
    lv_obj_t *l=still(mk_text(p,x,y,w,font,c,align,t));
    u32 v=style_prop(l,0,101); if (!v) v=disp_dpi(obj_disp(l))/4u;
    v/=2u; set_style_prop(l,101,v ? v : 1u); lv_label_set_long_mode(l,2u); return l;
}
static int saved_read(SvFile *f) { return blob_load(SV_PATH,f,sizeof *f) && sv_ok(f,crc32_update(0,(const u8 *)f+8,SV_BODY)); }
static void saved_click(lv_event_t *e);
static void saved_fill(Sets *s) {
    u32 i; char b[2*TXT_MAX], *p; int full=s->saved.count>=SV_MAX;
    lv_obj_clean(s->sv_list);
    for (i=0;i<SV_MAX;i++) s->sv_row[i]=0;
    lv_label_set_text(s->l_sv_save,s->sv_failed ? "Can't save" : full ? "List full" : "Save current");
    set_bg_color(s->sv_save,full ? C_BTN_OFF : SETS_CYAN);
    if (!s->saved.count) {
        still(mk_text(s->sv_list,12,84,232,FT_BTN,C_WHITE,ALIGN_CENTER,"No saved sets"));
        still(mk_text(s->sv_list,12,128,232,FT_SMALL,C_MUTED,ALIGN_CENTER,"Set the values on the\nfirst page, then save\nthem here"));
        return;
    }
    for (i=0;i<s->saved.count;i++) {
        const SvSet *v=&s->saved.set[i];
        lv_obj_t *o=s->sv_row[i]=mk_box(s->sv_list,6,(i32)(56u*i),244,52,18,C_CARD);
        lv_obj_add_event_cb(o,saved_click,0,s);
        mk_name(o,12,2,220,&s->acc24,C_WHITE,ALIGN_LEFT,v->name);
        p=putn(b,v->total,1);                              /* "3 x 0:45 + 0:45, rest 2:00" */
        if (v->work_s) { p=put(p," x "); fmt_dur(p,v->work_s); } else put(p,v->total==1u ? " set" : " sets");
        while (*p) p++;
        if (v->side_work_s) { p=put(p," + "); fmt_dur(p,v->side_work_s); while (*p) p++; }
        p=put(p,", rest "); fmt_dur(p,v->rest_s);
        mk_name(o,12,28,220,FT_TINY,C_MUTED,ALIGN_LEFT,b);
    }
}
static void saved_close(Sets *s) {
    if (s->sv_view) lv_obj_del(s->sv_view);
    s->sv_view=0; show_flag(s->sv_list,1); show_flag(s->sv_save,1);
}
static void saved_open(Sets *s, u32 n) {
    static const char *const names[5]={"Set","Set rest","Side 1","Side rest","Side 2"};
    const SvSet *v=&s->saved.set[n]; u32 i, val[5]; char b[TXT_MAX]; lv_obj_t *d, *o;
    val[0]=v->total; val[1]=v->rest_s; val[2]=v->work_s; val[3]=v->side_rest_s; val[4]=v->side_work_s;
    saved_close(s); s->sv_pick=(u8)n; s->sv_sure=0; show_flag(s->sv_list,0); show_flag(s->sv_save,0);
    d=s->sv_view=still(mk_box(s->sv_page,0,0,SCREEN_W,s->page_h,0,C_BLACK));
    mk_name(d,20,0,216,&s->acc24,SETS_CYAN,ALIGN_CENTER,v->name);
    for (i=0;i<5u;i++) {
        o=still(mk_box(d,6,(i32)(34u+34u*i),244,31,10,C_CARD));
        still(mk_text(o,12,4,110,FT_TINY,C_MUTED,ALIGN_LEFT,names[i]));
        if (!i) putn(b,val[i],1); else if (i==2u && !val[i]) put(b,"Off"); else fmt_dur(b,val[i]);
        still(mk_text(o,122,4,110,FT_TINY,C_WHITE,ALIGN_RIGHT,b));
    }
    s->sv_hint=still(mk_text(d,6,206,244,FT_TINY,C_MUTED,ALIGN_CENTER,"Install the Keyboard\napp to type a name")); show_flag(s->sv_hint,0);
    s->sv_name=mk_pill(d,6,s->pill_y-60,120,"Rename",0,saved_click,s); set_bg_color(s->sv_name,C_CARD);
    s->sv_del=mk_pill(d,130,s->pill_y-60,120,"Delete",&s->l_sv_del,saved_click,s); set_bg_color(s->sv_del,C_CARD);
    s->sv_use=mk_pill(d,6,s->pill_y,154,"Use",0,saved_click,s); set_bg_color(s->sv_use,SETS_CYAN);
    s->sv_back=mk_pill(d,166,s->pill_y,84,"Back",0,saved_click,s); set_bg_color(s->sv_back,C_CARD);
}
/* The app can be open twice (Hub and tile): the file is the truth, read again when the page comes up. */
static void saved_load(Sets *s) {
    if (!saved_read(&s->saved)) sv_clear(&s->saved);       /* missing or damaged: an empty list */
    s->sv_failed=0; saved_close(s); saved_fill(s);
}
/* Writes the list and reads it back; on a failure shows what the band really holds. */
static int saved_store(Sets *s) {
    u32 want=s->saved.crc=crc32_update(0,(const u8 *)&s->saved+8,SV_BODY); int ok;
    appdata_ensure(SETS_DIR);
    blob_save(SV_PATH,&s->saved,sizeof s->saved);
    ok=saved_read(&s->saved) && s->saved.crc==want;
    if (!ok) saved_load(s);
    s->sv_failed=(u8)!ok; saved_fill(s);
    return ok;
}
static void saved_click(lv_event_t *e) {
    Sets *s=(Sets *)lv_event_get_user_data(e); lv_obj_t *t=lv_event_get_target(e); u32 i;
    if (lv_event_get_code(e)!=EV_CLICKED || s->sv_todo) return;
    if (t==s->sv_save) {
        SvSet v; int n;
        if (s->m.phase!=ST_SETUP) return;
        v.total=s->m.total; v.rest_s=s->m.rest_s; v.work_s=s->m.work_s; v.side_rest_s=s->m.side_rest_s; v.side_work_s=s->m.side_work_s;
        if ((n=sv_add(&s->saved,&v))<0) return;
        if (saved_store(s)) saved_open(s,(u32)n);          /* the new set, with Rename at hand; a second tap cannot save it twice */
    } else if (!s->sv_view) {
        for (i=0;i<s->saved.count && t!=s->sv_row[i];i++) { }
        if (i==s->saved.count) return;
        saved_open(s,i);
    } else if (t==s->sv_del && !s->sv_sure) {              /* a second tap deletes */
        s->sv_sure=1; lv_label_set_text(s->l_sv_del,"Sure?"); set_bg_color(s->sv_del,C_WARN);
    } else s->sv_todo=t==s->sv_del ? SV_DELETE : t==s->sv_use ? SV_USE : t==s->sv_name ? SV_TYPE : SV_CLOSE;
    motor_once(1,1);
}
/* ---- the Keyboard app, opened for a name: its Send hands the text to name_submit instead of the Reply page's glue (reply_app.h) ---- */
static int name_submit(ReplyCtx *c, const char *text, unsigned len) {
    Sets *s=((NameCtx *)c)->s; u32 i;
    if (s->sv_todo) return REPLY_E_BUSY;
    if (!reply_text_ok(text,len,REPLY_MAX_LEN)) return REPLY_E_TEXT;
    for (i=0;i<len;i++) s->typed[i]=text[i];
    s->typed_len=len; s->sv_todo=SV_TYPED;                  /* closed by the timer: this runs inside the Keyboard's own event */
    return REPLY_OK;
}
static void *kb_load(const App **app) {
    int slot;
    for (slot=0;slot<F3X_SLOTS;slot++) {
        char path[32], *p; F3xHeader h; u8 chunk[128], *img=0; u32 crc=0, left; i32 fd;
        p=put(path,"/user/hub/a"); p=putn(p,(u32)slot,2); put(p,".f3x");
        fd=f_open(path,"r"); if (fd<0) continue;
        if (!sr_read(fd,&h,sizeof h) || h.magic!=F3X_MAGIC || h.version!=1 || h.fw_id!=F3X_FW || h.flags!=0 || h.image_size<sizeof(App) || h.image_size>KB_IMAGE_MAX || (h.image_size&3) || h.reloc_len>KB_RELOC_MAX || (h.app_off&3) || h.app_off>h.image_size-sizeof(App) || !sr_name(h.name,KB_NAME)) goto next;
        for (left=F3X_ICON_SIZE;left;) { u32 n=left<sizeof chunk?left:(u32)sizeof chunk; if (!sr_read(fd,chunk,n)) goto next; crc=crc32_update(crc,chunk,n); left-=n; }
        img=(u8 *)app_malloc(h.image_size+h.reloc_len);
        if (!img || ((u32)img&7u) || !sr_read(fd,img,h.image_size+h.reloc_len) || crc32_update(crc,img,h.image_size+h.reloc_len)!=h.crc) goto next;
        if (f3x_relocate(img,h.image_size,img+h.image_size,h.reloc_len,(u32)img-F3X_LINK_BASE)) goto next;
        f_close(fd); *app=(const App *)(img+h.app_off); return img;
    next: f_close(fd); if (img) app_free(img);
    }
    return 0;
}
static void kb_shut(Sets *s) {                              /* hub.c close_app: the widgets, the app's own cleanup, the code */
    if (!s->kb) return;
    lv_obj_clean(s->kb_root); show_flag(s->kb_root,0);
    s->kb->destroy(s->kb_st); app_free(s->kb_blk);
    s->kb=0; s->kb_st=0; s->kb_blk=0;
    if (s->m.phase==ST_SETUP) lv_obj_add_flag(s->scroll_root,FL_SCROLLABLE);
}
static void kb_open(Sets *s) {
    const App *a=0; void *blk;
    if (s->kb) return;
    if (!(blk=kb_load(&a))) { show_flag(s->sv_hint,1); return; }
    s->kb_ctx.c.magic=REPLY_CTX_MAGIC; s->kb_ctx.c.abi=REPLY_ABI; s->kb_ctx.c.max_len=REPLY_MAX_LEN; s->kb_ctx.c.submit=name_submit; s->kb_ctx.s=s;
    *(NameCtx **)((u8 *)s->kb_root+0x10)=&s->kb_ctx;       /* lv_obj_t.user_data: reply_ctx() in the Keyboard's create */
    lv_obj_scroll_to_y(s->scroll_root,s->page_h*PG_SAVED,0);
    lv_obj_clear_flag(s->scroll_root,FL_SCROLLABLE); show_flag(s->kb_root,1);
    s->kb_st=a->create(s->kb_root);
    if (!s->kb_st) { lv_obj_clean(s->kb_root); show_flag(s->kb_root,0); lv_obj_add_flag(s->scroll_root,FL_SCROLLABLE); app_free(blk); show_flag(s->sv_hint,1); return; }
    s->kb=a; s->kb_blk=blk;
}
static void saved_tick(Sets *s) {
    u8 todo=s->sv_todo; const SvSet *v=&s->saved.set[s->sv_pick];
    if (s->m.phase!=ST_SETUP && (s->kb || s->sv_view)) todo=SV_CLOSE;   /* a workout started from the app's other view */
    s->sv_todo=SV_IDLE;
    if (todo==SV_IDLE) return;
    if (todo==SV_TYPE) { kb_open(s); return; }
    if (todo==SV_TYPED) {
        kb_shut(s);
        if (sv_rename(&s->saved,s->sv_pick,s->typed,s->typed_len) && saved_store(s)) saved_open(s,s->sv_pick);
        return;
    }
    if (todo==SV_USE) {
        st_init(&s->m,(st_u8)(v->total<=255u ? v->total : 0),(st_u16)(v->rest_s<=0xffffu ? v->rest_s : 0));
        st_set_work(&s->m,v->work_s); st_set_side(&s->m,v->side_rest_s,v->side_work_s);
        sets_render(s); s->page=PG_SETUP; lv_obj_scroll_to_y(s->scroll_root,0,1);
    }
    if (todo==SV_DELETE) { sv_delete(&s->saved,s->sv_pick); saved_store(s); }
    kb_shut(s); saved_close(s);
}
static void sets_scroll_cb(lv_event_t *e) {
    Sets *s=(Sets *)lv_event_get_user_data(e);
    i32 y, d, p, h=s->page_h;
    if (lv_event_get_code(e)!=10 || !h || s->kb) return; /* 10 = LV_EVENT_SCROLL_END */
    y=F(0x2c27b6c6, i32, (lv_obj_t *))(s->scroll_root); /* lv_obj_get_scroll_y */
    d=y-(i32)s->page*h;                                  /* past 30 px the drag goes on to the next page */
    p=(i32)s->page+(d>0 ? (d+h-31)/h : -((h-31-d)/h));
    p=p<0 ? 0 : p>=PG_COUNT ? PG_COUNT-1 : p;
    if (p==PG_SAVED && s->page!=PG_SAVED && !s->sv_view) saved_load(s);
    s->page=(u8)p;
    if (y!=p*h) lv_obj_scroll_to_y(s->scroll_root, p*h, 1);
}
static void exercise_click(lv_event_t *e) {
    Sets *s=(Sets *)lv_event_get_user_data(e); u32 now=lv_tick_get();
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    u8 running=s->exercise_running, paused=s->exercise_paused, done=s->exercise_done;
    if (!exercise_refresh(s,now)) return;
    /* Do not reinterpret a second tap against a state not yet displayed. */
    if (running!=s->exercise_running || paused!=s->exercise_paused || done!=s->exercise_done) { exercise_render(s); return; }
    if (!sr_post(s->resident,s->exercise_running&&!s->exercise_paused?SR_EMIL_PAUSE:SR_EMIL_START,now,0)) return;
    /* The initial countdown cue doubles as Start/Again touch feedback. */
    if (running) motor_once(1,1);
    exercise_tick(s,now);
    exercise_render(s);
}
/* Same LVGL long-press/release convention as Shortcuts. Only the blue
   action and its extended hit area use this handler, not the timer label. */
static void exercise_action_event(lv_event_t *e) {
    Sets *s=(Sets *)lv_event_get_user_data(e); u32 code=lv_event_get_code(e);
    if (code==EV_PRESSED) { s->exercise_long=0; return; }
    if (code==EV_LONG_PRESSED) {
        u32 now=lv_tick_get();
        if (s->exercise_long) return;
        s->exercise_long=1;
        if (!exercise_refresh(s,now) || !s->exercise_running) return;
        /* Worker emits the appropriate transition vibration immediately on wake. */
        sr_post_checked(s->resident,SR_EMIL_SKIP,now,0,sr_emil_key(s->exercise,s->repetition,s->exercise_phase));
        return;
    }
    if (code!=EV_CLICKED) return;
    if (s->exercise_long) { s->exercise_long=0; return; }
    exercise_click(e);
}
static int exercise_refresh(Sets *s,u32 now) {
    SrEmil e; u32 gone;
    if (!s->resident || s->resident->wr!=s->resident->rd || !sr_emil_snapshot(s->resident,&e) || s->resident->wr!=s->resident->rd) return 0;
    s->exercise_running=e.running; s->exercise_paused=e.paused; s->exercise_done=e.done;
    s->exercise=e.exercise; s->repetition=e.repetition; s->exercise_phase=e.preparing?2:e.rest;
    gone=(e.running&&!e.paused&&(int)(now-e.started)>=0)?now-e.started:0;
    s->exercise_left=(gone>=e.left)?0:e.left-gone;
    return 1;
}
static void exercise_tick(Sets *s,u32 now) { (void)exercise_refresh(s,now); }

static u32 sets_second(const SetsState *m,u32 now) {
    if (m->phase==ST_REST) return st_rest_left(m,now);
    if (m->phase==ST_READY) return st_overrun(m,now);
    if (m->phase==ST_WORK && st_current_work(m)) return st_work_left(m,now);
    return st_elapsed(m,now);
}
/* The second button: Pause; once paused, Stop, or Finish (done screen) in the last work interval. */
static u32 sets_stop_op(const SetsState *m) {
    if (st_active(m) && !m->paused) return SR_PAUSE;
    return m->phase==ST_WORK && st_last(m) ? SR_FINISH : SR_STOP;
}
static void sets_render(Sets *s) {
    char b[TXT_MAX], *p; u32 now=lv_tick_get(); u8 small;
    s->rendered_second=sets_second(&s->m,now);
    if (s->m.phase==ST_SETUP) {
        if (!s->kb) lv_obj_add_flag(s->scroll_root, FL_SCROLLABLE);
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
    lv_obj_clear_flag(s->scroll_root, FL_SCROLLABLE);
    if (s->page) { s->page=0; lv_obj_scroll_to_y(s->scroll_root, 0, 0); }
    lv_obj_add_flag(s->setup, FL_HIDDEN); lv_obj_clear_flag(s->run, FL_HIDDEN);
    /* FT_HUGE (86 px, digits and ":-/" only, so no "+") fits "59:59" in 256 px; a
       workout total or a forgotten READY overrun can reach "1:02:00", so those use
       the 44 px font. Switch only on change. */
    small=(u8)(s->m.phase==ST_DONE || st_overrun(&s->m, now)>=3600u);
    if (small != s->big_small) {
        s->big_small=small;
        set_text_font(s->big, s->big_small ? FT_POINT : FT_HUGE);
    }
    set_txt(s->l_stop, s->t_stop, sets_stop_op(&s->m)==SR_PAUSE ? "Pause" : sets_stop_op(&s->m)==SR_FINISH ? "Finish" : "Stop");
    if (s->m.phase==ST_DONE) {
        set_txt(s->title, s->t_title, "Workout done");
        fmt_dur(b, st_elapsed(&s->m, now)); set_txt(s->big, s->t_big, b);
        p=putn(b, s->m.total, 1); put(p, s->m.total==1 ? " set done" : " sets done");
        set_txt(s->sub, s->t_sub, "Workout complete");
        set_text_color(s->big, C_WHITE);
        set_txt(s->l_action, s->t_action, "Again"); set_bg_color(s->action, SETS_CYAN);
        return;
    }
    p=put(b, "Set "); p=putn(p, s->m.series+(s->m.phase==ST_READY && (s->m.side || !s->m.side_work_s) ? 1u : 0u), 1); p=put(p, " of "); putn(p, s->m.total, 1);
    set_txt(s->title, s->t_title, b);
    if (s->m.phase==ST_WORK) {
        fmt_dur(b, st_current_work(&s->m) ? st_work_left(&s->m, now) : st_elapsed(&s->m, now)); set_txt(s->big, s->t_big, b);
        set_text_color(s->big, C_WHITE);
        if (s->m.side_work_s) set_txt(s->sub, s->t_sub, s->m.side ? "Working: side 2" : "Working: side 1");
        else set_txt(s->sub, s->t_sub, "Working");
        set_txt(s->l_action, s->t_action, (!s->m.side && s->m.side_work_s) ? "Next side" : "Rest");
        set_bg_color(s->action, SETS_CYAN);
    } else if (s->m.phase==ST_READY) {
        fmt_dur(b, st_overrun(&s->m, now)); set_txt(s->big, s->t_big, b);   /* time past the rest */
        set_text_color(s->big, SETS_CYAN);
        set_txt(s->sub, s->t_sub, (!s->m.side && s->m.side_work_s) ? "Ready for side 2" : "Ready to work");
        set_txt(s->l_action, s->t_action, "Working"); set_bg_color(s->action, SETS_CYAN);
    } else {
        fmt_dur(b, st_rest_left(&s->m, now)); set_txt(s->big, s->t_big, b);
        set_text_color(s->big, C_WHITE);
        set_txt(s->sub, s->t_sub, (!s->m.side && s->m.side_work_s) ? "Resting between sides" : st_last(&s->m) ? "Rest after last set" : "Resting between sets");
        set_txt(s->l_action, s->t_action, "Skip rest"); set_bg_color(s->action, SETS_CYAN);
    }
    if (s->m.paused) {
        set_text_color(s->big, C_MUTED);
        set_txt(s->sub, s->t_sub, "Paused");
        set_txt(s->l_action, s->t_action, "Resume");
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
    int stop=t==s->stop || t==s->stop_hit;
    u32 stop_op=sets_stop_op(&shown);
    if (s->resident && !sets_refresh(s)) return;
    /* The button's meaning belongs to the interval that was rendered. */
    if (((stop && stop_op!=SR_PAUSE) || t==s->action || t==s->action_hit || t==s->big) && !sr_same_interval(&shown,&s->m)) { sets_render(s); return; }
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
        if (!s->resident || s->m.phase!=ST_SETUP || !sr_post(s->resident,SR_START,now,&s->m)) { sets_render(s); return; }
        f.magic=SETS_MAGIC; f.total=s->m.total; f.rest_s=s->m.rest_s; f.work_s=s->m.work_s; f.side_rest_s=s->m.side_rest_s; f.side_work_s=s->m.side_work_s;
        blob_save(SETS_PATH, &f, sizeof f);
    } else if (stop) {
        if (!s->resident || s->m.phase==ST_SETUP || !sr_post(s->resident,stop_op,now,stop_op==SR_PAUSE ? 0 : &s->m)) { sets_render(s); return; }
    } else if (t==s->action || t==s->action_hit || t==s->big) {
        if (!s->resident || s->m.phase==ST_SETUP || !sr_post(s->resident,SR_ACTION,now,&s->m)) { sets_render(s); return; }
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
    Sets *s=(Sets *)timer_user_data(t); SetsState old=s->m; u32 now=lv_tick_get();
    exercise_tick(s,now);
    exercise_render(s); /* cached text and highlight; no unchanged writes */
    sets_refresh(s);
    saved_tick(s);
    if (!sr_same_interval(&old,&s->m) ||
        (s->m.phase!=ST_SETUP && sets_second(&s->m,now)!=s->rendered_second)) sets_render(s);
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
static int sets_back(void *state);
static void *sets_create(lv_obj_t *root) {
    Sets *s=(Sets *)app_malloc(sizeof(Sets)); SetsFile f; lv_obj_t *wake_root=root, *card, *pages; int tl; i32 h, py;
    if (!s) return 0;
    fill8(s, 0, sizeof(Sets));
    tl=in_tile(root); root=tile_root(root);            /* in a tile: clear of the carousel page dots */
    h=SCREEN_H-(tl ? TILE_TOP_PAD : 0); py=tl ? 318 : 330;     /* a tile's frame is 382 px tall: the bottom pill ends at frame y 369 there (Hub layout unchanged) */
    s->scroll_root=root; s->page_h=h; s->pill_y=py; s->page=0; s->last_exercise=0xff;
    lv_obj_set_size(root,SCREEN_W,h); lv_obj_add_flag(root,FL_SCROLLABLE); lv_obj_clear_flag(root,FL_SCROLL_ELASTIC|FL_SCROLL_MOMENTUM); lv_obj_set_scroll_dir(root,12); lv_obj_set_scrollbar_mode(root,0);
    lv_obj_add_event_cb(root, sets_scroll_cb, 0, s);
    pages=mk_box(root,0,0,SCREEN_W,h*PG_COUNT,0,C_BLACK); lv_obj_clear_flag(pages,FL_SCROLLABLE|FL_CLICKABLE); set_pad_all(pages,0);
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
    s->setup=mk_box(pages, 0, 0, 256, h, 0, C_BLACK);
    s->setup_title=mk_text(s->setup, 0, 2, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Sets timer");
    sets_value_row(s, s->setup, 30, 0, "Set", &s->s_minus, &s->s_plus, &s->l_series);
    sets_value_row(s, s->setup, 86, 1, "Set rest", &s->r_minus, &s->r_plus, &s->l_rest);
    sets_value_row(s, s->setup, 142, 2, "Side 1", &s->w_minus, &s->w_plus, &s->l_work);
    sets_value_row(s, s->setup, 198, 3, "Side rest", &s->sr_minus, &s->sr_plus, &s->l_side_rest);
    sets_value_row(s, s->setup, 254, 4, "Side 2", &s->sw_minus, &s->sw_plus, &s->l_side_work);
    s->start=mk_pill(s->setup, 6, py, 244, "Start", 0, sets_click, s);
    s->run=mk_box(pages, 0, 0, 256, h, 0, C_BLACK);
    card=mk_box(s->run, 6, 24, 244, 264, 18, C_CARD);
    lv_obj_clear_flag(card, FL_CLICKABLE);
    s->title=mk_text(card, 0, 16, 244, FT_NAME, C_WHITE, ALIGN_CENTER, "");
    s->big=mk_text(card, 0, 86, 244, FT_HUGE, C_WHITE, ALIGN_CENTER, "0:00");
    lv_obj_add_event_cb(s->big, sets_click, 0, s);
    s->sub=mk_text(card, 0, 216, 244, FT_SMALL, C_MUTED, ALIGN_CENTER, "");
    s->action=mk_pill(s->run, 6, py, 154, "", &s->l_action, sets_click, s);
    s->stop=mk_pill(s->run, 166, py, 84, "", &s->l_stop, sets_click, s);
    set_bg_color(s->stop, C_CARD);
    /* Transparent bottom hit zones reach both frame edges and its bottom edge. */
    s->action_hit=mk_box(s->run, 0, py, 164, h-py, 0, C_BLACK); set_bg_opa(s->action_hit, 0);
    s->stop_hit=mk_box(s->run, 164, py, SCREEN_W-164, h-py, 0, C_BLACK); set_bg_opa(s->stop_hit, 0);
    lv_obj_add_event_cb(s->action_hit, sets_click, 0, s);
    lv_obj_add_event_cb(s->stop_hit, sets_click, 0, s);
    accent_font_attach(&s->acc24,&FONT_ACC24,FT_SMALL);
    s->sv_page=mk_box(pages,0,h*PG_SAVED,256,h,0,C_BLACK);
    still(mk_text(s->sv_page,0,0,256,FT_SMALL,C_WHITE,ALIGN_CENTER,"Saved sets"));
    s->sv_list=still(mk_box(s->sv_page,0,34,256,276,0,C_BLACK));
    s->sv_save=mk_pill(s->sv_page,6,py,244,"",&s->l_sv_save,saved_click,s);
    saved_load(s);
    s->exercise_page=mk_box(pages,0,h*PG_EMIL,256,h,0,C_BLACK);
    mk_text(s->exercise_page,0,0,256,FT_SMALL,C_MUTED,ALIGN_CENTER,"Emil's Sub-Max");
    card=mk_box(s->exercise_page,6,24,244,284,18,C_CARD);
    lv_obj_clear_flag(card,FL_CLICKABLE);
    s->exercise_set=mk_text(card,0,10,244,FT_NAME,C_WHITE,ALIGN_CENTER,"");
    s->exercise_count=mk_text(card,0,46,244,FT_SMALL,C_MUTED,ALIGN_CENTER,"");
    s->exercise_time=mk_text(card,0,82,244,FT_HUGE,C_WHITE,ALIGN_CENTER,"0:10");
    lv_obj_add_event_cb(s->exercise_time,exercise_click,0,s);
    s->exercise_name=mk_text(card,4,174,236,FT_SMALL,C_WHITE,ALIGN_CENTER,"");
    s->exercise_label=mk_text(card,4,246,240,FT_SMALL,C_MUTED,ALIGN_CENTER,"");
    s->exercise_action=mk_pill(s->exercise_page,6,py,154,"Start",&s->l_exercise_action,exercise_action_event,s);
    set_bg_color(s->exercise_action,SETS_CYAN);
    s->exercise_stop=mk_pill(s->exercise_page,166,py,84,"Stop",0,exercise_stop_click,s);
    set_bg_color(s->exercise_stop,C_CARD);
    s->ex_action_hit=mk_box(s->exercise_page,0,py,164,h-py,0,C_BLACK); set_bg_opa(s->ex_action_hit,0);
    s->ex_stop_hit=mk_box(s->exercise_page,164,py,SCREEN_W-164,h-py,0,C_BLACK); set_bg_opa(s->ex_stop_hit,0);
    lv_obj_add_event_cb(s->ex_action_hit,exercise_action_event,0,s);
    lv_obj_add_event_cb(s->ex_stop_hit,exercise_stop_click,0,s);
    exercise_tick(s,lv_tick_get());
    exercise_render(s);
    s->timer=lv_timer_create(sets_tick, SR_GUI_MS, s);
    sets_render(s);
    if (s->m.phase==ST_SETUP && s->exercise_running) {
        s->page=PG_EMIL; lv_obj_scroll_to_y(s->scroll_root,s->page_h*PG_EMIL,0);
    }
    /* The Keyboard's container, made here so that it goes before the tile glue's sentinel. In the Hub it lies over the saved page of the scrolled root; in a
       tile on the screen itself, which does not scroll: either way it is the whole 256 x 402 px, as the Keyboard expects. */
    s->kb_root=tl ? mk_root(wake_root) : mk_box(pages,0,h*PG_SAVED,SCREEN_W,SCREEN_H,0,C_BLACK);
    show_flag(s->kb_root,0);
    if (tl) { tile_swipe_back(wake_root,&s->sw,sets_back,s); lv_obj_set_scrollbar_mode(wake_root,0); }
    return s;
}
static int sets_back(void *state) {
    Sets *s=(Sets *)state;
    if (s && s->kb) { if (!s->kb->back(s->kb_st)) s->sv_todo=SV_IDLE, kb_shut(s); return 1; }
    if (s && s->page==PG_SAVED && s->sv_view) { saved_close(s); return 1; }
    return 0; /* leave without stopping the resident workout */
}
static void sets_destroy(void *state) {
    Sets *s=(Sets *)state; if (!s) return; if (s->wake_root) sw_view_del(s->resident,s->wake_root); if (s->timer) lv_timer_del(s->timer); if (s->kb) { s->kb->destroy(s->kb_st); app_free(s->kb_blk); } app_free(s);
}
APP_EXPORT(sets_timer, "Sets timer", 0, sets_create, sets_back, sets_destroy)
