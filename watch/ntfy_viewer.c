/* ntfy notification list and picture request: the pictures ntfy attaches, fetched by the companion (docs/band-data-paths.md). No firmware hook. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "transport.h"
#include "ntfy_notices.h"
#include "photofile.h"
#include "photojpeg.h"
#include "tapzoom.h"
#include "ntfycache.h"
#include "whatsapp_buttons.h"

#define lv_obj_invalidate(o) F(0x2c2782a8, void, (lv_obj_t *))(o)
#define lv_indev_get_point(i, p) F(0x2c279310, void, (lv_indev_t *, void *))(i, p)
#define keep_screen_on() F(0x2c224f2c, void, (void))()
#define lv_label_set_long_mode(o, m) F(0x2c28eb48, void, (lv_obj_t *, u32))(o, m)
#define EV_PRESSING 2
#define EV_RELEASED 8
#define FL_GESTURE_BUBBLE (1u << 15)

#define NY_PAGE 4u
/* Touch areas (screen pixels, x1 and y1 exclusive), as in the Photo app: each reaches the screen edge or the middle of the gap to its neighbour. */
#define HIT_ZOUT 0, 324, 84, SCREEN_H           /* "-" (drawn 24, 340, 48 x 48) */
#define HIT_ZIN  172, 324, 256, SCREEN_H        /* "+" */
#define HIT_OLDER 0, 0, 84, 76                  /* previous (older) cached picture, drawn 24, 16, 48 x 48 */
#define HIT_NEWER 172, 0, 256, 76               /* next (newer) cached picture */
typedef struct {
    Transport tr; NyLive live;
    lv_obj_t *row[NY_PAGE], *label[NY_PAGE], *detail, *picture, *image, *status, *zin, *zout, *zin_v, *zout_v, *older, *newer, *older_v, *newer_v;
    lv_timer_t *timer; Icon dsc; u8 *pixels, *src; PfImage im; PfView view;
    Icon ic_wide, ic_mid, ic_round_on, ic_round_off;
    char text[NY_PAGE][TXT_MAX], detail_text[TXT_MAX], status_text[TXT_MAX];
    unsigned page, mode, pending, listing, nonce, have, seq0, selected_lo, selected_hi, start, last_poll, hist, sel_th, sel_xh, got_size;
    i32 pt[2], last_x, last_y, down_x, down_y; unsigned drift, hidden; TapState tap; u32 t_tap; NcIndex idx; int cur;   /* cur: the cache slot shown, -1 when it is not in the cache */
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
/* A control that has nothing to do disappears: "-" at full view, "+" at the limit; the arrows only walk the cached history. */
static void controls_sync(Viewer *v) {
    int on[4]; unsigned i; lv_obj_t *const all[]={v->zin,v->zout,v->older,v->newer};
    on[0]=v->have && v->view.z<PF_ZOOM_MAX; on[1]=v->have && v->view.z>1u;
    on[2]=v->hist && nc_older(&v->idx,v->cur)>=0; on[3]=v->hist && nc_newer(&v->idx,v->cur)>=0;
    for (i=0;i<4;++i) { if (v->hidden || !on[i]) lv_obj_add_flag(all[i],FL_HIDDEN); else lv_obj_clear_flag(all[i],FL_HIDDEN); }
}
static void zoom_dim(Viewer *v) { controls_sync(v); }
static void nav_dim(Viewer *v) { controls_sync(v); }
/* arrow: a shaft and a head built from strips (as the Photo app); right: pointing right. Parts pass touches to the button. */
static void strip(lv_obj_t *parent, i32 x, i32 y, i32 w, i32 h) { lv_obj_t *o=mk_box(parent,x,y,w,h,0,C_WHITE); lv_obj_clear_flag(o,FL_CLICKABLE); }
static void icon_arrow(lv_obj_t *b, i32 x, i32 y, int right) {
    i32 i;
    strip(b,right ? x : x+13,y+8,15,4);
    for (i=0;i<5;i++) { i32 h=2+4*i; strip(b,right ? x+27-3*i-2 : x+3*i,y+10-h/2,3,h); }
}
static void image_redraw(Viewer *v);
static void zoom_set(Viewer *v, u32 z) {
    if (!v->have || z<1u || z>PF_ZOOM_MAX || z==v->view.z) return;
    pf_view_zoom(&v->view,z);
    if (z>1u) lv_obj_clear_flag(v->image,FL_GESTURE_BUBBLE); else lv_obj_add_flag(v->image,FL_GESTURE_BUBBLE);
    image_redraw(v);
}
static void image_redraw(Viewer *v) {
    zoom_dim(v);
    if (!v->have) return;
    pf_draw_view(&v->im,&v->view,(pf_u16 *)v->pixels);
    lv_obj_invalidate(v->image);
}

/* Read exactly the dedicated status: reject partial files, stale sequence and other timestamps. */
static int read_status(Viewer *v, u32 *seq, u32 *code) {
    u8 raw[WA_STATUS_BYTES+1u]; i32 fd=f_open(NY_STATUS_PATH,"r"), n;
    if (fd<0) return 0;
    n=f_read(fd,raw,sizeof raw); f_close(fd);
    if (n!=(i32)WA_STATUS_BYTES || !pf_status_ok(raw,PF_STATUS_BYTES)) return 0;
    *seq=raw[4]; *code=raw[5];
    return wa_status(raw,(unsigned)n,v->selected_lo,v->selected_hi);
}


/* Validated JPEG envelope, copied and decoded before display just as in Photo. */
static int load_photo(Viewer *v, u32 want, const char *path) {
    u8 head[PF_JPEG_HEADER], *b=0, *out=0, *work=0; u32 n=0,size=0; i32 fd,k; int ok=0;
    fd=f_open(path,"r"); if (fd<0) return 0;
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
    if (ok) { lv_obj_add_flag(v->image,FL_GESTURE_BUBBLE); v->have=1; v->got_size=size; pf_view_fit(&v->view,&v->im,PF_W,PF_H); image_redraw(v); }
    return ok;
}

/* ---- the cache (ntfycache.h): a received picture is copied to one of NC_SLOTS fixed files, keyed by the notification ---- */
static void cache_load_index(Viewer *v) {
    u8 raw[NC_BYTES+1u]; u32 n=0; i32 fd=f_open(NC_INDEX_PATH,"r");
    if (fd>=0) { i32 k=f_read(fd,raw,sizeof raw); if (k>0) n=(u32)k; f_close(fd); }
    nc_parse(&v->idx,raw,n);
}
static void cache_write_index(Viewer *v) {
    u8 raw[NC_BYTES]; i32 fd;
    nc_encode(&v->idx,raw);
    fd=f_open(NC_INDEX_PATH,"w"); if (fd>=0) { f_write(fd,raw,NC_BYTES); f_close(fd); }
}
/* Copy exactly the picture's bytes (v->got_size) from the received file into the cache slot for the selected notification, then publish the index. */
static void cache_store(Viewer *v, const char *from) {
    char to[32]; u8 *buf=(u8 *)app_malloc(2048u); u32 left=v->got_size; unsigned slot; int ok=0; i32 in, out;
    if (!buf) return;
    slot=nc_target(&v->idx,v->selected_lo,v->selected_hi,v->sel_th); nc_path(to,slot);
    in=f_open(from,"r");
    if (in>=0) { nc_clear(&v->idx,slot); cache_write_index(v); }   /* the slot's old key goes first: a reset mid-copy must not leave it on the new bytes */
    out=in>=0 ? f_open(to,"w") : -1;
    if (in>=0 && out>=0) {
        ok=1;
        while (left && ok) { u32 want=left<2048u ? left : 2048u; i32 k=f_read(in,buf,want); if (k<=0 || f_write(out,buf,(u32)k)!=k) ok=0; else left-=(u32)k; }
    }
    if (in>=0) f_close(in);
    if (out>=0) f_close(out);
    v->cur=-1;
    if (ok) { v->cur=(int)slot; nc_commit(&v->idx,slot,v->selected_lo,v->selected_hi,v->sel_th,v->sel_xh); cache_write_index(v); }
    app_free(buf);
}

static void show(Viewer *v);
/* The phone's reply to "NTFY LIST": the file with this request's nonce; the phone is silent when the companion is not running or the viewer is off. */
static void list_poll(Viewer *v, u32 now) {
    u8 raw[NY_LIVE_MAX+1u]; i32 fd=f_open(NY_LIVE_PATH,"r"), n=0;
    if (fd>=0) { n=f_read(fd,raw,sizeof raw); f_close(fd); }
    if (n>0 && ny_live_parse(&v->live,raw,(unsigned)n,v->nonce)) { v->listing=0; v->page=0; show(v); return; }
    if (now-v->start>=15000u) { v->listing=0; set_txt(v->detail,v->detail_text,"No reply from phone"); }
}
static void tick(lv_timer_t *timer) {
    Viewer *v=(Viewer *)timer_user_data(timer); u32 seq=0,code=0,now=lv_tick_get();
    if (!v || (!v->pending && !v->listing) || now-v->last_poll<250u) return;
    v->last_poll=now; keep_screen_on();
    if (v->listing) { list_poll(v,now); return; }
    if (now-v->start>=90000u) { v->pending=0; set_txt(v->status,v->status_text,"No reply from phone"); return; }
    if (!read_status(v,&seq,&code) || seq==v->seq0) return;
    v->pending=0;
    if (code==PF_OK || code==PF_SAME) {
        const char *path=NY_PHOTO_PATH;
        if (load_photo(v,code==PF_OK ? seq : 0,path)) { lv_obj_add_flag(v->status,FL_HIDDEN); cache_store(v,path); nav_dim(v); return; }
        set_txt(v->status,v->status_text,"Photo transfer damaged");
    } else if (code==PF_E_NO_PHOTO) set_txt(v->status,v->status_text,"Image unavailable");
    else if (code==PF_E_BUSY) set_txt(v->status,v->status_text,"Phone busy - try again");
    else if (code==PF_E_DECODE) set_txt(v->status,v->status_text,"Image unreadable");
    else set_txt(v->status,v->status_text,"Photo request failed");
}

/* The picture screen with an empty frame; 0 (and a message on the list) when memory is short. */
static int picture_open(Viewer *v) {
    v->pixels=(u8 *)app_malloc(PF_W*PF_H*2u);
    if (!v->pixels) { set_txt(v->detail,v->detail_text,"Not enough memory"); return 0; }
    fill8(v->pixels,0,PF_W*PF_H*2u);
    v->dsc.hdr=4u|(PF_W<<10)|(PF_H<<21); v->dsc.data_size=PF_W*PF_H*2u; v->dsc.data=v->pixels; v->dsc.pad=0;
    lv_img_set_src(v->image,&v->dsc); lv_obj_invalidate(v->image);
    lv_obj_clear_flag(v->picture,FL_HIDDEN); lv_obj_clear_flag(v->status,FL_HIDDEN);
    v->mode=1; v->pending=0; v->have=0; v->hidden=0; v->cur=-1; v->hist=0; tz_break(&v->tap); controls_sync(v);
    return 1;
}
/* Show the cached picture of a slot (no phone request), for History. */
static void show_slot(Viewer *v, int slot) {
    char cp[32]; const unsigned *e=v->idx.e[slot];
    v->pending=0; v->cur=slot; v->selected_lo=e[NC_LO]; v->selected_hi=e[NC_HI]; v->sel_th=e[NC_TH]; v->sel_xh=e[NC_XH]; nc_path(cp,(unsigned)slot);
    if (load_photo(v,0,cp)) lv_obj_add_flag(v->status,FL_HIDDEN);
    else {
        v->have=0; fill8(v->pixels,0,PF_W*PF_H*2u); lv_obj_invalidate(v->image);
        set_txt(v->status,v->status_text,"Cached picture damaged"); lv_obj_clear_flag(v->status,FL_HIDDEN);
    }
    nav_dim(v);
}
/* Post the request command and wait for its status. */
static void send_request(Viewer *v, const char *cmd) {
    u32 seq=0,code=0;
    (void)read_status(v,&seq,&code); v->seq0=seq;
    lv_obj_clear_flag(v->status,FL_HIDDEN);
    if (transport_post_text(&v->tr,cmd)) {
        v->pending=1; v->start=v->last_poll=lv_tick_get();
        set_txt(v->status,v->status_text,"Requesting photo...");
    } else if (v->tr.nt.why==NT_NO_PHONE) set_txt(v->status,v->status_text,"Phone disconnected");
    else set_txt(v->status,v->status_text,"Photo request failed");
}
/* Show the selected message's picture: the band's copy when cached, else ask the phone. */
static void fetch_selected(Viewer *v) {
    char cmd[64]; int c=nc_find(&v->idx,v->selected_lo,v->selected_hi,v->sel_th);
    if (c>=0) { char cp[32]; nc_path(cp,(unsigned)c);
        if (load_photo(v,0,cp)) { v->cur=c; if (nc_promote(&v->idx,(unsigned)c)) cache_write_index(v); nav_dim(v); lv_obj_add_flag(v->status,FL_HIDDEN); return; } }
    v->cur=-1; nav_dim(v);
    if (!ny_command(cmd,v->selected_hi,v->selected_lo,v->sel_th,v->sel_xh)) { lv_obj_clear_flag(v->status,FL_HIDDEN); set_txt(v->status,v->status_text,"No message timestamp"); return; }
    send_request(v,cmd);
}
/* The second tap of a double tap can land on a control the first tap just revealed: control clicks right after a picture tap are ignored. */
static int after_tap(const Viewer *v) { return v->t_tap && lv_tick_get()-v->t_tap<TZ_DTAP_MS; }
static void nav_ev(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e); int to;
    if (lv_event_get_code(e)!=EV_CLICKED || !v->mode || !v->hist || after_tap(v)) return;
    to=lv_event_get_target(e)==v->older ? nc_older(&v->idx,v->cur) : nc_newer(&v->idx,v->cur);
    if (to>=0) show_slot(v,to);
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
    Viewer *v=(Viewer *)lv_event_get_user_data(e);
    if (lv_event_get_code(e)!=EV_CLICKED || !v->have || after_tap(v)) return;
    zoom_set(v,lv_event_get_target(e)==v->zin ? v->view.z*2u : v->view.z/2u);
}
/* press, drag, release: a drag pans the zoomed picture; a tap hides or shows the zoom buttons; a double tap zooms fully in or back out */
static void image_ev(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e); u32 code=lv_event_get_code(e);
    if (code!=EV_PRESSED && code!=EV_PRESSING && code!=EV_RELEASED) return;
    if (code==EV_RELEASED) {
        if (!v->drift && v->have) {
            v->t_tap=lv_tick_get()|1u; v->hidden=!v->hidden; controls_sync(v);                   /* the first tap of a double tap toggles too; the second undoes it */
            if (tz_tap(&v->tap,lv_tick_get())) { v->hidden=!v->hidden; controls_sync(v); zoom_set(v,tz_target(v->view.z,PF_ZOOM_MAX)); }
        } else tz_break(&v->tap);
        return;
    }
    lv_indev_get_point(lv_indev_get_act(),v->pt);
    if (code==EV_PRESSED) { v->down_x=v->pt[0]; v->down_y=v->pt[1]; v->drift=0; }
    else {
        i32 mx=v->pt[0]-v->down_x, my=v->pt[1]-v->down_y;
        if (tz_drag(mx,my)) v->drift=1;
        if (v->drift && v->have && v->view.z>1u) { pf_view_pan(&v->view,v->pt[0]-v->last_x,v->pt[1]-v->last_y); image_redraw(v); }
    }
    v->last_x=v->pt[0]; v->last_y=v->pt[1];
}

static void show(Viewer *v) {
    unsigned i, pages=(v->live.count+NY_PAGE-1u)/NY_PAGE;
    if (!pages) pages=1;
    if (v->page>=pages) v->page=0;
    for (i=0; i<NY_PAGE; ++i) {
        unsigned k=v->page*NY_PAGE+i;
        if (k<v->live.count) {
            lv_obj_clear_flag(v->row[i],FL_HIDDEN);
            set_txt(v->label[i],v->text[i],v->live.item[k].label[0] ? v->live.item[k].label : "ntfy notice");
        } else lv_obj_add_flag(v->row[i],FL_HIDDEN);
    }
    if (v->listing) set_txt(v->detail,v->detail_text,"Asking phone...");
    else set_txt(v->detail,v->detail_text,v->live.no_access ? "Notification access is off" : v->live.count ? "- : no image" : "No ntfy notifications");
}
/* Ask the phone for the notifications alive now (only those; the band's own notice store is not used). */
static void scan(Viewer *v) {
    char cmd[16]; u32 t=lv_tick_get();
    v->live.count=0; v->live.no_access=0; v->page=0; v->listing=0; v->nonce=(t^(t>>8)^(t>>16))&0xffffu;
    ny_list_command(cmd,v->nonce);
    if (transport_post_text(&v->tr,cmd)) { v->listing=1; v->start=v->last_poll=t; show(v); }
    else { show(v); set_txt(v->detail,v->detail_text,v->tr.nt.why==NT_NO_PHONE ? "Phone disconnected" : "List request failed"); }
}
static void select_index(Viewer *v, unsigned i) {
    const NyItem *a;
    if (i>=v->live.count || v->listing) return;
    a=&v->live.item[i];
    if (!(a->lo|a->hi)) { set_txt(v->detail,v->detail_text,"No message timestamp"); return; }
    if (!v->timer) { set_txt(v->detail,v->detail_text,"No timer - reopen app"); return; }
    if (!picture_open(v)) return;
    v->selected_lo=a->lo; v->selected_hi=a->hi; v->sel_th=a->title_hash; v->sel_xh=a->text_hash;
    fetch_selected(v);
}
static void selected(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e); lv_obj_t *target=lv_event_get_target(e); unsigned i;
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    for (i=0;i<NY_PAGE && v->row[i]!=target;++i) {}
    if (i<NY_PAGE) select_index(v,v->page*NY_PAGE+i);
}
/* History: the cached pictures, newest first, even with no notification left. */
static void history(lv_event_t *e) {
    Viewer *v=(Viewer *)lv_event_get_user_data(e); int s=nc_newest(&v->idx);
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    if (s<0) { set_txt(v->detail,v->detail_text,"No cached pictures"); return; }
    if (picture_open(v)) { v->hist=1; show_slot(v,s); }
}
static void next(lv_event_t *e) { Viewer *v=(Viewer *)lv_event_get_user_data(e); if (lv_event_get_code(e)==EV_CLICKED) { ++v->page; show(v); } }
static void refresh(lv_event_t *e) { Viewer *v=(Viewer *)lv_event_get_user_data(e); if (lv_event_get_code(e)==EV_CLICKED) scan(v); }
static void *create(lv_obj_t *root) {
    Viewer *v=(Viewer *)app_malloc(sizeof(Viewer)); unsigned i;
    if (!v) return 0;
    fill8(v,0,sizeof(Viewer));
    if (!transport_open_ble(&v->tr, lv_tick_get()^(lv_tick_get()>>8))) { app_free(v); return 0; }
    mk_text(root,0,8,256,FT_SMALL,C_WHITE,ALIGN_CENTER,"ntfy");
    v->detail=mk_text(root,0,36,256,FT_SMALL,C_MUTED,ALIGN_CENTER,"-");
    icon_set(&v->ic_wide,wab_wide_on,240,52); icon_set(&v->ic_mid,wab_mid_on,116,52);
    icon_set(&v->ic_round_on,wab_round_on,48,48); icon_set(&v->ic_round_off,wab_round_off,48,48);
    for (i=0;i<NY_PAGE;++i) { v->row[i]=sq_btn(root,8,68+(i32)i*56,240,&v->ic_wide,"",&v->label[i],selected,v); lv_label_set_long_mode(v->label[i],2u); }   /* a long row scrolls instead of wrapping */
    sq_btn(root,8,292,116,&v->ic_mid,"Refresh",0,refresh,v);
    sq_btn(root,132,292,116,&v->ic_mid,"Next",0,next,v);
    sq_btn(root,8,348,240,&v->ic_wide,"History",0,history,v);
    v->picture=mk_box(root,0,0,SCREEN_W,SCREEN_H,0,C_BLACK);
    v->image=lv_img_create(v->picture); lv_obj_set_pos(v->image,0,0);
    lv_obj_add_flag(v->image,FL_CLICKABLE|FL_GESTURE_BUBBLE); lv_obj_clear_flag(v->image,FL_SCROLLABLE);
    lv_obj_add_event_cb(v->image,image_ev,0,v);
    v->status=mk_text(v->picture,0,185,SCREEN_W,FT_SMALL,C_WHITE,ALIGN_CENTER,"-");
    v->zout=hit_btn(v->picture,HIT_ZOUT,24,340,&v->ic_round_on,zoom_ev,v,&v->zout_v);
    mk_text(v->zout_v,0,10,48,FT_BTN,C_WHITE,ALIGN_CENTER,"-");
    v->zin=hit_btn(v->picture,HIT_ZIN,184,340,&v->ic_round_on,zoom_ev,v,&v->zin_v);
    mk_text(v->zin_v,0,10,48,FT_BTN,C_WHITE,ALIGN_CENTER,"+");
    v->older=hit_btn(v->picture,HIT_OLDER,24,16,&v->ic_round_on,nav_ev,v,&v->older_v); icon_arrow(v->older_v,10,14,0);
    v->newer=hit_btn(v->picture,HIT_NEWER,184,16,&v->ic_round_on,nav_ev,v,&v->newer_v); icon_arrow(v->newer_v,10,14,1);
    v->cur=-1; zoom_dim(v); nav_dim(v);
    lv_obj_add_flag(v->picture,FL_HIDDEN);
    v->timer=lv_timer_create(tick,250u,v);
    appdata_ensure(NTFY_DIR);   /* before the first write; the companion cannot create the folder */
    cache_load_index(v); scan(v); return v;
}
static int back(void *state) { Viewer *v=(Viewer *)state; if (v && v->mode) { picture_back(v); return 1; } return 0; }
static void destroy(void *state) { Viewer *v=(Viewer *)state; if (v) { if (v->timer) lv_timer_del(v->timer); if (v->src) app_free(v->src); if (v->pixels) app_free(v->pixels); transport_close(&v->tr); app_free(v); } }
APP_EXPORT(ntfy_viewer,"ntfy viewer",0,create,back,destroy)
