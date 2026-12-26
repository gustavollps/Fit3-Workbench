/* notice.h and transport.h carry helpers (and the result-notice route) this app no longer uses */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "tile_app.h"
#include "control.h"
#include "transport.h"
#include "home_icons.h"
#include "home_layout.h"

/* LVGL scroll mode clips the label and animates overflow back and forth. */
#define lv_label_set_long_mode(o, m) F(0x2c28eb48, void, (lv_obj_t *, u32))(o, m)
#define HOME_LABEL_SCROLL 2u
#define HOME_LABEL_CLIP 4u
#define HOME_SEND_GAP_MS 800u   /* minimum gap between two BLE frames, any device (like SQ_GUARD_MS in seq_probe.c) */
#define HOME_LABEL_WIDTH 80
#define HOME_LINE_WIDTH 92       /* the result line: "Phone OK" is wider than 80 */
#define HOME_SCROLL_GRACE 4
#define style_prop(o, part, prop) F(0x2c27a5ec, u32, (lv_obj_t *, u32, u32))(o, part, prop)
#define set_style_prop(o, prop, val) F(0x2c27ab0a, void, (lv_obj_t *, u32, u32, u32))(o, prop, val, 0)
#define obj_disp(o) F(0x2c27af54, void *, (lv_obj_t *))(o)
#define disp_dpi(d) F(0x2c289440, u32, (void *))(d)

/* Match LVGL's glyph advances, including kerning. Unknown glyphs conservatively scroll. */
static int home_text_width(const char *text, const void *font) {
    typedef int (*Glyph)(const void *, void *, u32, u32);
    Glyph glyph = *(Glyph const *)font;
    int width = 0;
    while (*text) {
        u32 desc[5];
        unsigned c = (u8)*text++, next = (u8)*text;
        if (!glyph(font, desc, c, next)) return HOME_LABEL_WIDTH + HOME_SCROLL_GRACE + 1;
        width += *(u16 *)((u8 *)desc + 4);
    }
    return width;
}
static void home_set_label(lv_obj_t *label, const char *text, const void *font) {
    lv_label_set_long_mode(label, home_text_width(text, font) > HOME_LABEL_WIDTH + HOME_SCROLL_GRACE
                           ? HOME_LABEL_SCROLL : HOME_LABEL_CLIP);
    lv_label_set_text(label, text);
}
static void home_slow_label(lv_obj_t *label) {
    u32 speed = style_prop(label, 0, 102); /* LV_STYLE_ANIM_SPEED */
    if (!speed) speed = disp_dpi(obj_disp(label)) / 3u; /* LVGL's default */
    speed /= 2u;
    set_style_prop(label, 102, speed ? speed : 1u);
}
/* Layout is independent of command identity: moving a cell never changes its scene. */
typedef struct {
    HcSlot slot[HOME_CELLS];
    lv_obj_t *scene[HOME_CELLS], *line[HOME_CELLS], *name[HOME_CELLS], *frame;
    lv_obj_t *panel, *action[2], *action_line[2];
    u8 extra[HOME_CELLS][HOME_EXTRA_SIZE], selected;
    Icon icons[HOME_CELLS];
    lv_timer_t *timer; Transport tr; hc_u32 last_poll;
    hc_u8 layout[HOME_CELLS*2];
    unsigned int badges[HOME_CELLS];
    hc_u32 last_send; hc_u8 sent_any;
} Home;
static const char *home_names[HOME_ICON_COUNT]={"Kitchen", "Living room", "Climbing wall", "Porch", "Pool", "Office", "Bedroom", "All off", "Bathroom", "Attic", "Yard", "Garage", "Corridor", "Closet", "Device"};
static u32 home_le(const u8 *p) { return p[0] | (u32)p[1]<<8 | (u32)p[2]<<16 | (u32)p[3]<<24; }
static void home_read(Home *s) {
    u8 *b=(u8 *)app_malloc(HOME_LAYOUT_SIZE);
    home_default(s->layout); home_legacy_badges(s->layout,s->badges);
    if (!b) return;
    if (blob_load(HOME_LAYOUT_PATH,b,HOME_LAYOUT_SIZE) && b[0]=='H' && b[1]=='C' && b[2]=='L' && b[3]=='3' &&
        crc32_update(0,b,HOME_LAYOUT_SIZE-4)==home_le(b+HOME_LAYOUT_SIZE-4) && home_extra_valid(b)) {
        mcopy(s->layout,b+4,48); home_badges(b,s->badges);
        mcopy(s->extra,b+HOME_EXTRA_OFFSET,HOME_CELLS*HOME_EXTRA_SIZE);
    } else if (blob_load(HOME_LAYOUT_PATH,b,HOME_LAYOUT_V2_SIZE) && b[0]=='H' && b[1]=='C' && b[2]=='L' && b[3]=='2' &&
        crc32_update(0,b,148)==home_le(b+148) && home_legacy_valid(b+4)) {
        mcopy(s->layout,b+4,48); home_badges(b,s->badges);
    } else if (blob_load(HOME_LAYOUT_PATH,b,HOME_LAYOUT_V1_SIZE) && b[0]=='H' && b[1]=='C' && b[2]=='L' && b[3]=='1' &&
        crc32_update(0,b,52)==home_le(b+52) && home_legacy_valid(b+4)) {
        mcopy(s->layout,b+4,48); home_legacy_badges(s->layout,s->badges);
    }
    app_free(b);
}
static const char *home_outcome(Home *s, unsigned i) {
    const HcSlot *o=&s->slot[i];
    if (o->pending) return o->phone ? "Phone OK" : "Sending";
    switch (o->status) {
    case HC_ACCEPTED: return "Accepted";
    case HC_SENT: return "Sent";
    case HC_TIMEOUT: return o->phone ? "No result" : "No reply"; /* No result: the scene may have run */
    case HC_BACKEND: return "Failed";
    case HC_INVALID: return "Refused";
    default: break;
    }
    switch (o->why) {
    case NT_NO_PHONE: return "No phone";
    default: return "Error";
    }
}
static void home_render(Home *s, unsigned id) {
    unsigned i; const HcSlot *o=&s->slot[id-1];
    for (i=0; i<HOME_CELLS; ++i) if (s->layout[i*2]==id && s->line[i] && s->layout[i*2+1]!=HOME_GENERIC_ICON) {
        home_set_label(s->name[i], "", FT_SMALL);
        home_set_label(s->line[i], home_outcome(s, id-1), ROBOTO_MEDIUM(10));
        set_text_color(s->line[i], o->pending ? C_MUTED : (o->status==HC_ACCEPTED || o->status==HC_SENT) ? C_WHITE : C_SERVE);
    }
    if (s->selected<HOME_CELLS) {
        unsigned n; for (n=0;n<2;n++) {
            unsigned cmd=n ? s->extra[s->selected][0] : s->layout[2*s->selected];
            if (cmd==id && s->action_line[n]) {
                home_set_label(s->action_line[n],home_outcome(s,id-1),ROBOTO_MEDIUM(10));
                set_text_color(s->action_line[n],o->pending ? C_MUTED : (o->status==HC_ACCEPTED || o->status==HC_SENT) ? C_WHITE : C_SERVE);
            }
        }
    }
}
static void home_fill(Home *s, unsigned i) {
    u8 id=s->layout[2*i], iconid=s->layout[2*i+1]; lv_obj_t *o; char num[12];
    const char *label;
    lv_obj_clean(s->scene[i]); s->name[i]=0; s->line[i]=0;
    set_bg_color(s->scene[i], 0x18c3);
    if (id==HOME_EMPTY) {
        o=mk_box(s->scene[i],40,54,32,4,0,C_MUTED); lv_obj_clear_flag(o,FL_CLICKABLE);
        o=mk_box(s->scene[i],54,40,4,32,0,C_MUTED); lv_obj_clear_flag(o,FL_CLICKABLE); return;
    }
    label=s->extra[i][1] ? (const char *)(s->extra[i]+1) : home_names[iconid];
    s->icons[i].hdr=9u | (HOME_ICON_W<<10) | (HOME_ICON_H<<21);
    s->icons[i].data_size=64u+HOME_ICON_W*HOME_ICON_H/2u; s->icons[i].data=(const void *)home_icon_pixels[iconid]; s->icons[i].pad=0;
    o=lv_img_create(s->scene[i]); lv_img_set_src(o,&s->icons[i]); lv_obj_set_pos(o,20,13); lv_obj_clear_flag(o,FL_CLICKABLE);
    if (s->badges[i] && !s->extra[i][1]) { putn(num,s->badges[i],1); mk_text(s->scene[i],85,5,22,ROBOTO_MEDIUM(10),C_WHITE,ALIGN_CENTER,num); }
    s->name[i]=mk_text(s->scene[i],16,70,80,FT_SMALL,C_WHITE,ALIGN_CENTER,label);
    lv_obj_set_size(s->name[i],80,26); home_slow_label(s->name[i]); home_set_label(s->name[i],label,FT_SMALL);
    s->line[i]=mk_text(s->scene[i],(112-HOME_LINE_WIDTH)/2,72,HOME_LINE_WIDTH,ROBOTO_MEDIUM(10),C_WHITE,ALIGN_CENTER,"");
    lv_obj_set_size(s->line[i],HOME_LINE_WIDTH,22); home_slow_label(s->line[i]);
    if (s->slot[id-1].pending || s->slot[id-1].status) home_render(s,id);
}
static void home_send(Home *s, unsigned id) {
    hc_u8 raw[NT_RESULT_SIZE]; int r; u32 now=lv_tick_get();
    if (s->slot[id-1].pending) return;
    if (s->sent_any && now-s->last_send<HOME_SEND_GAP_MS) return;
    fill8(raw,0,sizeof raw); transport_results(raw); r=transport_post_ble(&s->tr,(hc_u8)id);
    hc_slot_begin(&s->slot[id-1],nt_file_seq(raw,(hc_u8)id),now);
    if (r) { s->last_send=now; s->sent_any=1; }
    else { hc_slot_end(&s->slot[id-1],HC_UNAVAILABLE); s->slot[id-1].why=s->tr.nt.why; }
    home_render(s,id);
}
static void home_action_click(lv_event_t *e) {
    Home *s=(Home *)lv_event_get_user_data(e); lv_obj_t *target=lv_event_get_target(e); unsigned n;
    if (lv_event_get_code(e)!=EV_CLICKED || s->selected>=HOME_CELLS) return;
    for (n=0;n<2;n++) if (target==s->action[n]) {
        home_send(s,n ? s->extra[s->selected][0] : s->layout[2*s->selected]); return;
    }
}
static void home_open_device(Home *s, unsigned i) {
    lv_obj_t *label; unsigned n; s->selected=(u8)i;
    lv_obj_clean(s->panel); s->action_line[0]=s->action_line[1]=0; lv_obj_add_flag(s->frame,FL_HIDDEN); lv_obj_clear_flag(s->panel,FL_HIDDEN);
    label=mk_text(s->panel,8,8,240,FT_SMALL,C_WHITE,ALIGN_CENTER,(const char *)(s->extra[i]+1));
    lv_obj_clear_flag(label,FL_CLICKABLE);
    for (n=0;n<2;n++) {
        unsigned id=n ? s->extra[i][0] : s->layout[2*i];
        s->action[n]=mk_box(s->panel,16,48+(i32)n*76,224,66,20,C_CARD);
        lv_obj_add_event_cb(s->action[n],home_action_click,0,s);
        label=mk_text(s->action[n],8,7,208,FT_SMALL,C_WHITE,ALIGN_CENTER,(const char *)(s->extra[i]+1+HOME_TEXT_SIZE*(n+1)));
        lv_obj_clear_flag(label,FL_CLICKABLE);
        s->action_line[n]=mk_text(s->action[n],8,35,208,ROBOTO_MEDIUM(10),C_MUTED,ALIGN_CENTER,"");
        lv_obj_clear_flag(s->action_line[n],FL_CLICKABLE);
        if (s->slot[id-1].pending || s->slot[id-1].status) home_render(s,id);
    }
}
static void home_click(lv_event_t *e) {
    Home *s=(Home *)lv_event_get_user_data(e); unsigned i, id;
    lv_obj_t *target=lv_event_get_target(e);
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    for (i=0;i<HOME_CELLS && target!=s->scene[i];i++) {} if (i==HOME_CELLS) return;
    id=s->layout[i*2]; if (id==HOME_EMPTY) return;
    if (s->layout[i*2+1]==HOME_GENERIC_ICON) home_open_device(s,i); else home_send(s,id);
}
static void home_tick(lv_timer_t *t) {
    Home *s=(Home *)timer_user_data(t); hc_u8 raw[NT_RESULT_SIZE]; unsigned i; int have=0, any=0; u32 now=lv_tick_get();
    for (i=0;i<HOME_CELLS;i++) any|=s->slot[i].pending;
    if (!any) return;
    if (now-s->last_poll>=NT_POLL_MS) { s->last_poll=now; have=transport_results(raw); }
    for (i=0;i<HOME_CELLS;i++) { HcSlot *o=&s->slot[i]; if (!o->pending) continue;
        if (have && nt_slot_file(o,raw,(hc_u8)(i+1))) home_render(s,i+1);
        else if (hc_slot_tick(o,(hc_u8)(i+1),now)) home_render(s,i+1);
    }
}
static void *home_create(lv_obj_t *root) {
    Home *s=(Home *)app_malloc(sizeof(Home)); unsigned i; lv_obj_t *base;
    if (!s) return 0;
    fill8(s,0,sizeof(Home)); base=tile_root(root); transport_open_ble(&s->tr,lv_tick_get()^(lv_tick_get()>>8)); s->selected=HOME_EMPTY; home_read(s);
    s->frame=lv_obj_create(base); lv_obj_set_size(s->frame,SCREEN_W,SCREEN_H-TILE_TOP_PAD); lv_obj_set_pos(s->frame,0,0);
    set_bg_opa(s->frame,0); set_border_width(s->frame,0); set_radius(s->frame,0); set_pad_all(s->frame,0); lv_obj_set_scrollbar_mode(s->frame,0);
    for (i=0;i<HOME_CELLS;i++) {
        if (s->layout[i*2]==HOME_EMPTY) continue;
        s->scene[i]=mk_box(s->frame,10+(i32)(i%2)*124,6+(i32)(i/2)*126,112,112,56,0x18c3);
        lv_obj_add_event_cb(s->scene[i],home_click,0,s); home_fill(s,i);
    }
    s->panel=mk_box(base,0,0,SCREEN_W,SCREEN_H-TILE_TOP_PAD,0,C_BLACK);
    lv_obj_add_flag(s->panel,FL_HIDDEN);
    s->timer=lv_timer_create(home_tick,100,s); return s;
}
static int home_back(void *state) {
    Home *s=(Home *)state;
    if (s->selected==HOME_EMPTY) return 0;
    s->selected=HOME_EMPTY; lv_obj_add_flag(s->panel,FL_HIDDEN); lv_obj_clear_flag(s->frame,FL_HIDDEN); return 1;
}
static void home_destroy(void *state) { Home *s=(Home *)state; if (!s) return; if (s->timer) lv_timer_del(s->timer); transport_close(&s->tr); app_free(s); }
APP_EXPORT(home_controls,"Home controls",0,home_create,home_back,home_destroy)
