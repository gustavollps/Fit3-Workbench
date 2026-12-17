#ifndef FIT3_SETS_WAKE_H
#define FIT3_SETS_WAKE_H
/* Resident wake request: the worker posts the same LCD-on event used by the
   stock notification service, then a persistent timer runs in the GUI thread.
   Include after ui.h, setsresident.h and the sr_read/sr_name helpers. */
#define SW_HOST_ID 0x10u
#define SW_HUB_ID 0x2bu
#define SW_HOST_REC ((const u32 *)(0x200fb4e4u + SW_HOST_ID * 0x30u))
#define SW_WM ((const volatile u8 *)0x200fd404u)
#define SW_ROOTS 8u

/* Emil only wakes the LCD; unlike regular Sets it does not navigate. */
static void sw_lcd_on(void) {
    F(0x2c0c4ff8, u32, (u32,u32,u32,u32))(0x502u,3u,0u,0u);
}
/* The worker is the only producer. Repeating READY buzzes do not call this. */
static void sw_request(SetsResident *r) {
    r->wake_seq++; SR_BARRIER();
    sw_lcd_on();
}

/* Roots are maintained only on the GUI thread, and removed before their
   owning view is freed. A hidden tile is not the active screen. */
static int sw_view_add(SetsResident *r, lv_obj_t *root) {
    unsigned i; for (i=0;i<SW_ROOTS;i++) if (!r->wake_roots[i]) { r->wake_roots[i]=root; return 1; }
    return 0;
}
static void sw_view_del(SetsResident *r, lv_obj_t *root) {
    unsigned i; for (i=0;i<SW_ROOTS;i++) if (r->wake_roots[i]==root) { r->wake_roots[i]=0; return; }
}
static int sw_visible(SetsResident *r) {
    unsigned i; for (i=0;i<SW_ROOTS;i++) if (r->wake_roots[i]) {
        lv_obj_t *root=(lv_obj_t *)r->wake_roots[i];
        const u8 *disp=(const u8 *)F(0x2c27af54,void *,(lv_obj_t *))(root);
        if (disp && *(lv_obj_t *const *)(disp+0x10)==root) return 1;
    }
    return 0;
}
/* Refuse to navigate to a slot now occupied by another app. */
static int sw_slot_ok(SetsResident *r) {
#ifdef F3X_BUILD
    char path[32], *p; F3xHeader h; i32 fd; int ok;
    if (!r->wake_slot || r->wake_slot>F3X_SLOTS) return 0;
    p=put(path,"/user/hub/a"); p=putn(p,r->wake_slot-1u,2); put(p,".f3x");
    fd=f_open(path,"r"); if (fd<0) return 0;
    ok=sr_read(fd,&h,sizeof h) && h.magic==F3X_MAGIC && h.version==1 && h.fw_id==F3X_FW && sr_name(h.name,f3x_app.name);
    f_close(fd); return ok;
#else
    (void)r; return 0;
#endif
}
static void sw_tick(lv_timer_t *timer) {
    SetsResident *r=(SetsResident *)timer_user_data(timer); SetsState m; SrEmil emil; u32 seq, current;
    if (!r) return;
    if (sr_emil_snapshot(r,&emil) && sr_emil_keep_awake(&emil,lv_tick_get()))
        F(0x2c224f2c,void,(void))();
    seq=r->wake_seq; SR_BARRIER();
    if (seq!=r->wake_seen) { r->wake_seen=seq; r->wake_pending=1; r->wake_stage=0; r->wake_since=lv_tick_get(); }
    if (!r->wake_pending || r->wr!=r->rd || !sr_snapshot(r,&m) || r->wr!=r->rd) return;
    if (lv_tick_get()-r->wake_since>10000u) { r->wake_pending=0; return; }
    if (m.phase==ST_SETUP || sw_visible(r)) { r->wake_pending=0; return; }
    /* Never issue another window request while the manager is transitioning. */
    if (SW_WM[0x2a]) return;
    if (!sw_slot_ok(r)) { r->wake_pending=0; return; }
    current=F(0x2c224d90,u32,(void))();
    /* A tile may be used before Hub registers its app window. Also, a
       different app can already own the one shared host window. Visiting Hub
       first lets its old screen be destroyed before opening the Sets slot. */
    if (!SW_HOST_REC[7] || current==SW_HOST_ID) {
        if (!r->wake_stage) { r->wake_stage=1; wm_open(2,SW_HUB_ID,0x176f,0xf); }
        return;
    }
    r->wake_pending=0; r->wake_stage=0;
    wm_open(2,SW_HOST_ID,0x100u+r->wake_slot-1u,0xf);
}
/* Create this timer on the GUI thread, but point its callback into the
   permanent resident image, never the disposable app instance. */
static int sw_attach(SetsResident *r) {
#ifdef F3X_BUILD
    u32 run, diff;
    if (r->wake_timer) return 1;
    run=(u32)&f3x_app-r->app_off; diff=(u32)r->image-run;
    r->wake_timer=lv_timer_create((void (*)(lv_timer_t *))((u32)sw_tick+diff),200u,r);
    return r->wake_timer!=0;
#else
    (void)r; return 0;
#endif
}
#endif
