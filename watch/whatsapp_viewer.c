/* WhatsApp notification list and exact timestamp photo request. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "transport.h"
#include "whatsapp_notices.h"
#include "photofile.h"
#include "photojpeg.h"
#include "whatsapp_buttons.h"
#include "wa_handoff.h"

#define lv_obj_invalidate(o) F(0x2c2782a8, void, (lv_obj_t *))(o)
#define lv_indev_get_point(i, p) F(0x2c279310, void, (lv_indev_t *, void *))(i, p)
#define keep_screen_on() F(0x2c224f2c, void, (void))()
#define EV_PRESSING 2
#define EV_RELEASED 8
#define FL_GESTURE_BUBBLE (1u << 15)

#define WA_PAGE 4u
/* Touch areas (screen pixels, x1 and y1 exclusive), as in the Photo app: each reaches the screen edge or the middle of the gap to its neighbour. */
#define HIT_ZOUT 0, 324, 84, SCREEN_H           /* "-" (drawn 24, 340, 48 x 48) */
#define HIT_ZIN  172, 324, 256, SCREEN_H        /* "+" */
typedef struct {
    Transport tr; WaNotices notices; NtScan scan;
    lv_obj_t *row[WA_PAGE], *label[WA_PAGE], *detail, *picture, *image, *status, *zin, *zout, *zin_v, *zout_v;
    lv_timer_t *timer; Icon dsc; u8 *pixels, *src; PfImage im; PfView view;
    Icon ic_wide, ic_mid, ic_round_on, ic_round_off; /* button faces; zin_v/zout_v are the round zoom faces */
    char text[WA_PAGE][TXT_MAX], detail_text[TXT_MAX], status_text[TXT_MAX];
    unsigned page, saved, mode, pending, have, seq0, selected_lo, selected_hi, start, last_poll;
    i32 pt[2], last_x, last_y;
} Viewer;

/* Button faces are antialiased images (whatsapp_buttons.h, from generate_whatsapp_buttons.py), as the Music app's are. */
static void icon_set(Icon *ic, const unsigned char *d, u32 w, u32 h) {
    ic->hdr = 8u | (w << 10) | (h << 21); ic->data_size = 16u + w * h / 4u; ic->data = d; ic->pad = 0;
}
/* The face image at (x,y) inside parent; it is not clickable, so touches land on the parent. */
static lv_obj_t *face(lv_obj_t *parent, i32 x, i32 y, Icon *ic) {
    lv_obj_t *o = lv_img_create(parent);
    lv_img_set_src(o, ic); lv_obj_set_pos(o, x, y); lv_obj_clear_flag(o, FL_CLICKABLE);
    return o;
}
/* A hit box (x0,y0)-(x1,y1) holding the drawn face (vx,vy in screen coordinates); *vis is the face. */
static lv_obj_t *hit_btn(lv_obj_t *root, i32 x0, i32 y0, i32 x1, i32 y1, i32 vx, i32 vy, Icon *ic, void (*cb)(lv_event_t *), void *ud, lv_obj_t **vis) {
    lv_obj_t *hit = mk_box(root, x0, y0, x1 - x0, y1 - y0, 0, C_BLACK);
    set_bg_opa(hit, 0);
    lv_obj_add_event_cb(hit, cb, 0, ud);
    *vis = face(hit, vx - x0, vy - y0, ic);
    return hit;
}
/* A main-page button: a w x 52 face with the label at its top. */
static lv_obj_t *sq_btn(lv_obj_t *parent, i32 x, i32 y, i32 w, Icon *ic, const char *text, lv_obj_t **lab, void (*cb)(lv_event_t *), void *ud) {
    lv_obj_t *b = mk_box(parent, x, y, w, 52, 0, C_BLACK), *l;
    set_bg_opa(b, 0);
    face(b, 0, 0, ic);
    l = mk_text(b, 0, 13, w, FT_BTN, C_WHITE, ALIGN_CENTER, text);
    if (lab) *lab = l;
    lv_obj_add_event_cb(b, cb, 0, ud);
    return b;
}
/* As in Photo: "-" is dimmed when there is nothing to zoom out of, "+" at the limit. */
static void zoom_dim(Viewer *v) {
    lv_img_set_src(v->zout_v, v->have && v->view.z > 1u ? &v->ic_round_on : &v->ic_round_off);
    lv_img_set_src(v->zin_v, v->have && v->view.z < PF_ZOOM_MAX ? &v->ic_round_on : &v->ic_round_off);
}

static void image_redraw(Viewer *v) {
    zoom_dim(v);
    if (!v->have) return;
    pf_draw_view(&v->im,&v->view,(pf_u16 *)v->pixels);
    lv_obj_invalidate(v->image);
}

/* Read exactly the dedicated status: reject partial files, stale sequence and other timestamps. */
static int read_status(Viewer *v, u32 *seq, u32 *code, u32 *slot) {
    u8 raw[WA_STATUS_BYTES+1u]; i32 fd=f_open(WA_STATUS_PATH,"r"), n;
    if (fd<0) return 0;
    n=f_read(fd,raw,sizeof raw); f_close(fd);
    if (n!=(i32)WA_STATUS_BYTES || !pf_status_ok(raw,PF_STATUS_BYTES)) return 0;
    *seq=raw[4]; *code=raw[5]; *slot=raw[6];
    return wa_status(raw,(unsigned)n,v->selected_lo,v->selected_hi);
}

/* Validated JPEG envelope, copied and decoded before display just as in Photo. */
static int load_photo(Viewer *v, u32 want, u32 slot) {
    u8 head[PF_JPEG_HEADER], *b=0, *out=0, *work=0; u32 n=0,size=0; i32 fd,k; int ok=0; char path[PF_PATH_LEN];
    pf_path(path,slot); fd=f_open(path,"r"); if (fd<0) return 0;
    while (n<sizeof head) { k=f_read(fd,head+n,sizeof head-n); if (k<=0) break; n+=(u32)k; }
    if (n==sizeof head) size=pf_jpeg_size(head,n);
    if (size && (!want || head[4]==want)) {
        if (v->src) app_free(v->src);
        v->src=0; v->have=0;
        b=(u8 *)app_malloc(size);
        if (b) { mcopy(b,head,sizeof head); while(n<size) { k=f_read(fd,b+n,size-n); if(k<=0) break; n+=(u32)k; } if(n==size && f_read(fd,head,1)>0) n=0; }
    }
    f_close(fd);
    if (b && n==size && pf_jpeg_ok(b,n)) {
        u32 decoded=PF_HEADER+pf_u16le(b+6)*pf_u16le(b+8);
        out=(u8 *)app_malloc(decoded); if (out) work=(u8 *)app_malloc(PF_JPEG_WORK_BYTES);
        if (out && work && pf_jpeg_decode_validated(b,n,out,work,&v->im)) { v->src=out; out=0; ok=1; }
    }
    if (work) app_free(work);
    if (out) app_free(out);
    if (b) app_free(b);
    if (ok) { v->have=1; pf_view_fit(&v->view,&v->im,PF_W,PF_H); image_redraw(v); }
    return ok;
}

static void tick(lv_timer_t *timer) {
    Viewer *v=(Viewer *)timer_user_data(timer); u32 seq=0,code=0,slot=0,now=lv_tick_get();
    if (!v || !v->pending || now-v->last_poll<250u) return;
    v->last_poll=now; keep_screen_on();
    if (now-v->start>=90000u) { v->pending=0; set_txt(v->status,v->status_text,"No reply from phone"); return; }
    if (!read_status(v,&seq,&code,&slot) || seq==v->seq0) return;
    v->pending=0;
    if (code==PF_OK || code==PF_SAME) {
        if (load_photo(v,code==PF_OK ? seq : 0,slot)) { lv_obj_add_flag(v->status,FL_HIDDEN); return; }
        set_txt(v->status,v->status_text,"Photo transfer damaged");
    } else if (code==PF_E_NO_PHOTO) set_txt(v->status,v->status_text,"Image unavailable");
    else if (code==PF_E_BUSY) set_txt(v->status,v->status_text,"Phone busy - try again");
    else if (code==PF_E_DECODE) set_txt(v->status,v->status_text,"Image unreadable");
    else set_txt(v->status,v->status_text,"Photo request failed");
}

static void picture_back(Viewer *v) {
    v->pending=0; v->mode=0; lv_obj_add_flag(v->picture,FL_HIDDEN);
    lv_obj_add_flag(v->image,FL_GESTURE_BUBBLE);
    if (v->src) app_free(v->src);
    v->src=0; v->have=0;
    if (v->pixels) app_free(v->pixels);
    v->pixels=0;
}
static void zoom_ev(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e); u32 z;
    if (lv_event_get_code(e)!=EV_CLICKED || !v->have) return;
    z=lv_event_get_target(e)==v->zin ? v->view.z*2u : v->view.z/2u;
    if (z<1u || z>PF_ZOOM_MAX) return;
    pf_view_zoom(&v->view,z);
    if (z>1u) lv_obj_clear_flag(v->image,FL_GESTURE_BUBBLE); else lv_obj_add_flag(v->image,FL_GESTURE_BUBBLE);
    image_redraw(v);
}
static void image_ev(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e); u32 code=lv_event_get_code(e);
    if (code!=EV_PRESSED && code!=EV_PRESSING) return;
    lv_indev_get_point(lv_indev_get_act(),v->pt);
    if (code==EV_PRESSING && v->have && v->view.z>1u) { pf_view_pan(&v->view,v->pt[0]-v->last_x,v->pt[1]-v->last_y); image_redraw(v); }
    v->last_x=v->pt[0]; v->last_y=v->pt[1];
}

/* Fixed existing diagnostic path; bounded identifier hashes only, no notification content. */
static void save_identifiers(Viewer *v) {
    char buf[1280], *p=buf; unsigned i; i32 fd, n;
    p=put(p,"WAIDS2\n");
    for (i=0;i<v->notices.count;++i) {
        WaNotice *a=&v->notices.item[i];
        p=put(p,"seq="); p=putn(p,a->seq,1);
        p=put(p," keylen="); p=putn(p,a->key_len,1);
        p=put(p," keyhash="); p=putn(p,a->key_hash,1);
        p=put(p," taglen="); p=putn(p,a->tag_len,1);
        p=put(p," taghash="); p=putn(p,a->tag_hash,1);
        p=put(p," time_lo="); p=putn(p,a->time_lo,1);
        p=put(p," time_hi="); p=putn(p,a->time_hi,1);
        p=put(p,"\n");
    }
    fd=f_open("/user/noticedump.txt","w"); v->saved=0;
    if (fd<0) return;
    n=f_write(fd,buf,(u32)(p-buf)); f_close(fd);
    v->saved=n==(i32)(p-buf);
}

static void show(Viewer *v) {
    unsigned i, pages=(v->notices.count+WA_PAGE-1u)/WA_PAGE;
    if (!pages) pages=1;
    if (v->page>=pages) v->page=0;
    for (i=0; i<WA_PAGE; ++i) {
        unsigned k=v->page*WA_PAGE+i;
        if (k<v->notices.count) {
            lv_obj_clear_flag(v->row[i],FL_HIDDEN);
            set_txt(v->label[i],v->text[i],v->notices.item[k].title[0] ? v->notices.item[k].title : "WhatsApp notice");
        } else lv_obj_add_flag(v->row[i],FL_HIDDEN);
    }
    set_txt(v->detail,v->detail_text,!v->saved ? "Identifier save failed" : v->notices.count ? "Select a notification" : "No WhatsApp notices");
}
static void scan(Viewer *v) {
    NtStore store; v->notices.count=0; v->page=0;
    transport_store(&store); nt_scan(&store,v->tr.rec,&v->scan,wa_visit,&v->notices); save_identifiers(v); show(v);
}
static void select_index(Viewer *v, unsigned i) {
    u32 seq=0,code=0,slot=0; char cmd[50];
    if (i>=v->notices.count) return;
    v->selected_lo=v->notices.item[i].time_lo; v->selected_hi=v->notices.item[i].time_hi;
    if (!wa_command(cmd,v->selected_hi,v->selected_lo,v->notices.item[i].title_hash,v->notices.item[i].text_hash)) { set_txt(v->detail,v->detail_text,"No message timestamp"); return; }
    if (!v->timer) { set_txt(v->detail,v->detail_text,"No timer - reopen app"); return; }
    v->pixels=(u8 *)app_malloc(PF_W*PF_H*2u);
    if (!v->pixels) { set_txt(v->detail,v->detail_text,"Not enough memory"); return; }
    fill8(v->pixels,0,PF_W*PF_H*2u);
    v->dsc.hdr=4u|(PF_W<<10)|(PF_H<<21); v->dsc.data_size=PF_W*PF_H*2u; v->dsc.data=v->pixels; v->dsc.pad=0;
    lv_img_set_src(v->image,&v->dsc); lv_obj_invalidate(v->image);
    lv_obj_clear_flag(v->picture,FL_HIDDEN); lv_obj_clear_flag(v->status,FL_HIDDEN);
    v->mode=1; v->pending=0; v->have=0; zoom_dim(v);
    (void)read_status(v,&seq,&code,&slot); v->seq0=seq;
    if (transport_post_text(&v->tr,cmd)) {
        v->pending=1; v->start=v->last_poll=lv_tick_get();
        set_txt(v->status,v->status_text,"Requesting photo...");
    } else if (v->tr.nt.why==NT_NO_PHONE) set_txt(v->status,v->status_text,"Phone disconnected");
    else if (v->tr.nt.why==NT_NO_NOTICE) set_txt(v->status,v->status_text,"Restore phone link");
    else set_txt(v->status,v->status_text,"Photo request failed");
}
static void selected(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e); lv_obj_t *target=lv_event_get_target(e); unsigned i;
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    for (i=0;i<WA_PAGE && v->row[i]!=target;++i) {}
    if (i<WA_PAGE) select_index(v,v->page*WA_PAGE+i);
}
/* Re-fetch the precise live record; never substitute a different or deleted notice. */
static void handoff(Viewer *v) {
    uint32_t group,seq; u32 count,i; NtStore store;
    if (!wa_handoff_capable()) return;
    if (!wa_handoff_take((WaHandoff *)WA_HANDOFF_ADDR,lv_tick_get(),&group,&seq)) return;
    transport_store(&store); count=store.fetch(store.ctx,v->tr.rec,group,0);
    if (count>NT_PER_GROUP) count=NT_PER_GROUP;
    for (i=0;i<count;++i) {
        if (i) store.fetch(store.ctx,v->tr.rec,group,i);
        if (nt_seq(v->tr.rec)==seq && nt_u32(v->tr.rec+NT_OFF_GROUP)==group) {
            v->notices.count=0; wa_visit(&v->notices,v->tr.rec);
            if (v->notices.count) { v->page=0; show(v); select_index(v,0); return; }
            break;
        }
    }
    set_txt(v->detail,v->detail_text,"Notification unavailable");
}
static void next(lv_event_t *e) { Viewer *v=(Viewer *)lv_event_get_user_data(e); if (lv_event_get_code(e)==EV_CLICKED) { ++v->page; show(v); } }
static void refresh(lv_event_t *e) { Viewer *v=(Viewer *)lv_event_get_user_data(e); if (lv_event_get_code(e)==EV_CLICKED) scan(v); }
/* Only arm the known hook after checking its signature and boot-copy mapping. */
static int arm_button(void) {
    volatile u32 *flag=(volatile u32 *)WA_ARM_ADDR;
    if (!wa_handoff_capable() || *(volatile u32 *)WA_ARM_FLASH!=0 ||
        *(volatile u32 *)0x2c08005cu!=0x2c3a03a4u ||
        *(volatile u32 *)0x2c080060u!=0x200e7688u ||
        *(volatile u32 *)0x2c080064u!=0x200fe2dcu) {
        return 0;
    }
    *flag=WA_ARM_MAGIC;
    return 1;
}
static void arm_action(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e);
    if (lv_event_get_code(e)==EV_CLICKED)
        set_txt(v->detail,v->detail_text,arm_button() ? "Enabled (v1.0 waits 20 min)" : "Firmware unsupported");
}
static void *create(lv_obj_t *root) {
    Viewer *v=(Viewer *)app_malloc(sizeof(Viewer)); unsigned i;
    if (!v) return 0;
    fill8(v,0,sizeof(Viewer));
    if (!transport_open(&v->tr)) { app_free(v); return 0; }
    mk_text(root,0,8,256,FT_SMALL,C_WHITE,ALIGN_CENTER,"WhatsApp notices");
    v->detail=mk_text(root,0,36,256,FT_SMALL,C_MUTED,ALIGN_CENTER,"-");
    icon_set(&v->ic_wide,wab_wide_on,240,52); icon_set(&v->ic_mid,wab_mid_on,116,52);
    icon_set(&v->ic_round_on,wab_round_on,48,48); icon_set(&v->ic_round_off,wab_round_off,48,48);
    for (i=0;i<WA_PAGE;++i) v->row[i]=sq_btn(root,8,68+(i32)i*56,240,&v->ic_wide,"",&v->label[i],selected,v);
    sq_btn(root,8,310,116,&v->ic_mid,"Scan",0,refresh,v);
    sq_btn(root,132,310,116,&v->ic_mid,"Next",0,next,v);
    { lv_obj_t *arm=mk_box(root,8,370,240,30,0,C_BLACK);
      mk_text(arm,0,3,240,FT_SMALL,C_WHITE,ALIGN_CENTER,"Enable notification button");
      lv_obj_add_event_cb(arm,arm_action,0,v); }
    v->picture=mk_box(root,0,0,SCREEN_W,SCREEN_H,0,C_BLACK);
    v->image=lv_img_create(v->picture); lv_obj_set_pos(v->image,0,0);
    lv_obj_add_flag(v->image,FL_CLICKABLE|FL_GESTURE_BUBBLE); lv_obj_clear_flag(v->image,FL_SCROLLABLE);
    lv_obj_add_event_cb(v->image,image_ev,0,v);
    v->status=mk_text(v->picture,0,185,SCREEN_W,FT_SMALL,C_WHITE,ALIGN_CENTER,"-");
    /* zoom, as in the Photo app; swipe back leaves the picture (back()), so there is no Back button */
    v->zout=hit_btn(v->picture,HIT_ZOUT,24,340,&v->ic_round_off,zoom_ev,v,&v->zout_v);
    mk_text(v->zout_v,0,10,48,FT_BTN,C_WHITE,ALIGN_CENTER,"-");
    v->zin=hit_btn(v->picture,HIT_ZIN,184,340,&v->ic_round_off,zoom_ev,v,&v->zin_v);
    mk_text(v->zin_v,0,10,48,FT_BTN,C_WHITE,ALIGN_CENTER,"+");
    zoom_dim(v);
    lv_obj_add_flag(v->picture,FL_HIDDEN);
    v->timer=lv_timer_create(tick,250u,v);
    arm_button(); scan(v); handoff(v); return v;
}
static int back(void *state) { Viewer *v=(Viewer *)state; if (v && v->mode) { picture_back(v); return 1; } return 0; }
static void destroy(void *state) { Viewer *v=(Viewer *)state; if (v) { if (v->timer) lv_timer_del(v->timer); if (v->src) app_free(v->src); if (v->pixels) app_free(v->pixels); transport_close(&v->tr); app_free(v); } }
APP_EXPORT(whatsapp_viewer,"WhatsApp viewer",0,create,back,destroy)
