/* To-do lists from the phone: pick a list, tap an item's round mark to check or uncheck it.
   Data: TODO_DAT (TODO_DIR, watch/tododir.h: /user/appdata/todo, created at open) is written by the phone (docs/todo-sync.md); what is toggled here is
   saved at once to TODO_SAV, which the phone reads at the next sync. Model in todo.h
   (host-tested). Lists screen: one menu-style card per list. Items screen: a round
   mark (ring = open, green = done) and the text, wrapped, rows as tall as the text needs; a text
   longer than TD_ROW_MAX bytes is cut (td_preview_len) and ends in " [...]". Only the mark (a 54 px
   wide zone at the row's left) toggles; a tap on the text of a cut item opens the item screen with
   the whole text and its own mark. Back: item -> items -> lists -> out of the app.
   Hosted in a stock tile (watch/tile_host.c marks the screen's user_data with TILE_HOST_MARK) a right swipe goes back a screen through
   tile_swipe_back (tile_app.h) and, on the lists screen, still slides to the neighbouring tile; a tap on the inner screens' title also goes back one screen. The Hub's window never carries the mark, so nothing changes there.
   A list name starts in TITLE_FT and steps down to FT_BTN if it wraps. */
#include "ui.h"
#include "todo.h"
#include "tododir.h"
#include "tile_app.h"                                           /* in_tile, tile_root, TILE_TOP_PAD */

#define lv_obj_get_height(o) F(0x2c277d90, i32, (lv_obj_t *))(o)   /* docs/symbols.csv: verified */
#define lv_obj_get_scroll_y(o) F(0x2c27b6c6, i32, (lv_obj_t *))(o)
#define TODO_DAT TODO_DIR "/todo.dat"
#define TODO_SAV TODO_DIR "/todo.sav"
#define C_DONE 0x3e4c                                               /* green, RGB565 (60,200,100) */
#define C_PENDING 0x52aa                                            /* dark gray, RGB565 (82,85,82) */
#define GAP 8
#define TITLE_FT FT_NAME                                            /* the header title (32 px) */
#define TD_PAGE 40                                                  /* item cards built at once: LVGL objects live on a heap of unmeasured size */
#define MARK_W 54                                                   /* the tappable mark zone at a row's left */
enum { SC_LISTS=0, SC_ITEMS=1, SC_ITEM=2 };
typedef struct {
    TodoDoc doc; TodoState st;
    u8 loaded, bad, screen, list, tile, show_done;
    u16 item, limit;                                                /* item: global index on the item screen; limit: cards the items screen may build (grows by TD_PAGE) */
    lv_obj_t *title, *count, *box, *show_button, *more_button;
    lv_obj_t *row[TD_MAX_PER_LIST], *mark[TD_MAX_PER_LIST], *ring[TD_MAX_PER_LIST], *hole[TD_MAX_PER_LIST], *lab[TD_MAX_PER_LIST];   /* indexed within the shown list; row[] by list on the lists screen */
    TileSwipe sw;                                                   /* tile_app.h: in a tile a right swipe goes back like todo_back, else slides on */
    u16 row_y[TD_MAX_PER_LIST]; u8 cut[(TD_MAX_PER_LIST+7)/8];       /* cut: bit k set when item k of the shown list shows a cut text */
    u8 buf[TD_MAX_FILE];
} Todo;

static u32 read_all(const char *path, u8 *buf, u32 cap) {
    i32 fd=f_open(path, "r"); u32 got=0;
    if (fd<0) return 0;
    while (got<cap) { i32 r=f_read(fd, buf+got, cap-got); if (r<=0) break; got+=(u32)r; }
    f_close(fd); return got;
}
static void save_marks(Todo *t) {
    u8 out[TD_MARKS_MAX]; unsigned n=td_marks_encode(&t->doc, &t->st, out, sizeof out);
    if (n) blob_save(TODO_SAV, out, n);
}
static void cp_text(char *dst, const u8 *src, unsigned n) { unsigned i; for (i=0; i<n; ++i) dst[i]=(char)src[i]; dst[n]=0; }

/* i is the global item index; its widgets sit at i - first item of the shown list. */
static unsigned loc(const Todo *t, unsigned i) { return i-t->doc.list_first[t->list]; }
static void item_visual(Todo *t, unsigned i) {
    int done=td_bit(t->st.done, i); unsigned k=loc(t, i);
    set_bg_color(t->ring[k], done ? C_DONE : C_MUTED);
    set_bg_opa(t->hole[k], done ? 0 : 255);
    set_text_color(t->lab[k], done ? C_MUTED : C_WHITE);
}
/* Unclickable primitive, so taps on an icon reach its row. */
static lv_obj_t *ink(lv_obj_t *p, i32 x, i32 y, i32 w, i32 h, i32 r, u16 c) {
    lv_obj_t *o=mk_box(p, x, y, w, h, r, c); lv_obj_clear_flag(o, FL_CLICKABLE); return o;
}
static int name_is(const char *a, const char *b) { while (*a && *a==*b) { ++a; ++b; } return *a==*b; }
/* A stroke from (x0,y0) to (x1,y1): overlapping round dots 2 px apart, so the line is smooth (anti-aliased
   circles) instead of the stepped squares it replaces. */
static void stroke(lv_obj_t *p, i32 x0, i32 y0, i32 x1, i32 y1, i32 d, u16 c) {
    i32 dx=x1-x0, dy=y1-y0, ax=dx<0?-dx:dx, ay=dy<0?-dy:dy, n=ax>ay?ax:ay, i;
    n=(n+1)/2; if (n<1) n=1;
    for (i=0; i<=n; ++i) ink(p, x0+dx*i/n-d/2, y0+dy*i/n-d/2, d, d, d/2, c);
}
static void check_mark(lv_obj_t *p, i32 x0, i32 y0, i32 xm, i32 ym, i32 x1, i32 y1, i32 d) {
    stroke(p, x0, y0, xm, ym, d, C_WHITE); stroke(p, xm, ym, x1, y1, d, C_WHITE);
}
/* Each list gets a check. Color and framing distinguish the three fixed lists. */
static void list_icon(lv_obj_t *row, const char *name, unsigned open) {
    int work=name_is(name,"Work"), general=name_is(name,"General"), groceries=name_is(name,"Groceries");
    u16 color=work ? 0x247f : general ? 0x8a9f : groceries ? 0x064b : open ? C_PENDING : C_DONE;
    lv_obj_t *icon=ink(row, 12, 14, 54, 54, 27, color);
    if (work) { /* briefcase: handle, body, inner field holding the check */
        ink(icon, 10, 18, 34, 26, 6, C_WHITE); ink(icon, 18, 11, 18, 10, 4, C_WHITE);
        ink(icon, 14, 22, 26, 18, 3, color);
        check_mark(icon, 20, 31, 24, 35, 33, 26, 4);
    } else if (general) { /* note: page and inner field holding the check */
        ink(icon, 13, 11, 28, 32, 6, C_WHITE); ink(icon, 17, 15, 20, 24, 3, color);
        check_mark(icon, 21, 28, 25, 32, 33, 22, 4);
    } else if (groceries) { /* shopping cart: handle, basket, and two wheels */
        stroke(icon, 9, 15, 15, 15, 4, C_WHITE); stroke(icon, 15, 15, 18, 33, 4, C_WHITE);
        ink(icon, 17, 20, 28, 4, 2, C_WHITE); ink(icon, 17, 31, 26, 4, 2, C_WHITE);
        ink(icon, 40, 20, 4, 15, 2, C_WHITE); ink(icon, 19, 39, 7, 7, 3, C_WHITE);
        ink(icon, 35, 39, 7, 7, 3, C_WHITE);
    } else {
        check_mark(icon, 15, 28, 23, 36, 39, 19, 6);
    }
}
static void message(Todo *t, const char *a, const char *b) {
    t->count=0; lv_obj_clean(t->box);
    mk_text(t->box, 0, 70, SCREEN_W, FT_NAME, C_WHITE, ALIGN_CENTER, a);
    mk_text(t->box, 14, 120, 228, FT_SMALL, C_MUTED, ALIGN_CENTER, b);
}
static void todo_click(lv_event_t *e);
static void todo_mark(lv_event_t *e);
static void todo_hdr_click(lv_event_t *e);
static void todo_show_done(lv_event_t *e);
static void todo_more(lv_event_t *e);
static int todo_back(void *state);
static void show_lists(Todo *t) {
    unsigned l, y=GAP, pending; char b[TXT_MAX], *p;
    t->screen=SC_LISTS; t->count=0; lv_obj_clean(t->box); lv_obj_scroll_to_y(t->box, 0, 0);
    if (!t->loaded) { message(t, t->bad ? "Bad list file" : "No lists yet", "Sync from the phone app"); return; }
    if (!t->doc.nlists) { message(t, "No lists", "Nothing to do"); return; }
    for (l=0; l<t->doc.nlists; ++l) {
        unsigned n; i32 h, rh; char name[TD_NAME_MAX+1], count[TXT_MAX], *q; lv_obj_t *r, *a; const u8 *src=td_list_name(&t->doc, l, &n);
        cp_text(name, src, n);
        r=t->row[l]=mk_box(t->box, 6, (i32)y, 244, 82, 22, C_CARD);
        lv_obj_add_event_cb(r, todo_click, 0, t);
        list_icon(r, name, td_list_open(&t->doc, &t->st, l));
        a=mk_text(r, 76, 0, 158, FT_BTN, C_WHITE, ALIGN_LEFT, name);
        lv_obj_update_layout(a); h=lv_obj_get_height(a);
        rh=h+38; if (rh<82) rh=82;
        lv_obj_set_size(r, 244, rh); lv_obj_set_pos(a, 76, (rh-h-22)/2);
        q=putn(count, td_list_done(&t->doc, &t->st, l), 1); q=put(q, "/"); q=putn(q, td_list_total(&t->doc, l), 1); put(q, " done");
        mk_text(r, 76, (rh-h-22)/2+h, 158, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_LEFT, count);
        y+=(unsigned)rh+GAP;
    }
    pending=td_changed_count(&t->doc, &t->st);
    if (pending) {
        p=putn(b, pending, 1); put(p, pending==1 ? " change to sync" : " changes to sync");
        mk_text(t->box, 8, (i32)y+4, 240, FT_SMALL, C_MUTED, ALIGN_CENTER, b); y+=32;
    }
    mk_box(t->box, 0, (i32)y, 1, 10, 0, C_BLACK);
}
/* One item card at y in the list box: the mark zone (MARK_W wide, the whole card's height) with the ring, and the text,
   whole (full) or cut to TD_ROW_MAX with " [...]". Returns the card's height. */
static i32 item_card(Todo *t, lv_obj_t *group, unsigned i, i32 y, int full, int *was_cut) {
    char text[TD_TEXT_MAX+7]; unsigned len, k, x=loc(t, i); int snap; i32 h, rh, one; lv_obj_t *r, *m;
    const u8 *src=td_item_text(&t->doc, i, &len, &snap);
    k=full ? len : td_preview_len(src, len, TD_ROW_MAX);
    cp_text(text, src, k);
    if (k<len) put(text+k, " [...]");
    r=t->row[x]=mk_box(group, 0, y, 240, 60, 0, C_CARD); set_bg_opa(r, 0);
    lv_obj_add_event_cb(r, todo_click, 0, t);
    t->lab[x]=mk_text(r, 52, 10, 178, FT_SMALL, C_WHITE, ALIGN_LEFT, "X");
    lv_obj_update_layout(t->lab[x]); one=lv_obj_get_height(t->lab[x]);
    lv_label_set_text(t->lab[x], text);
    lv_obj_update_layout(t->lab[x]); h=lv_obj_get_height(t->lab[x]);
    while (!full && h>2*one && k>1u) {                           /* at most two lines, one font size: shorten until " [...]" fits */
        --k; while (k>1u && (src[k]&0xc0u)==0x80u) --k;
        while (k>1u && src[k-1]==' ') --k;
        cp_text(text, src, k); put(text+k, " [...]");
        lv_label_set_text(t->lab[x], text); lv_obj_update_layout(t->lab[x]); h=lv_obj_get_height(t->lab[x]);
    }
    *was_cut=k<len;
    rh=h+24; if (rh<76) rh=76;
    lv_obj_set_size(r, 240, rh); lv_obj_set_pos(t->lab[x], 52, (rh-h)/2);
    m=t->mark[x]=mk_box(r, 0, 0, MARK_W, rh, 0, C_CARD);         /* transparent, the tap target for checking */
    set_bg_opa(m, 0); lv_obj_add_event_cb(m, todo_mark, 0, t);
    t->ring[x]=mk_box(m, 12, full ? 13 : (rh-30)/2, 30, 30, 15, C_MUTED);     /* a long text: the mark stays by its first line */
    t->hole[x]=mk_box(t->ring[x], 5, 5, 20, 20, 10, C_CARD);
    lv_obj_clear_flag(t->ring[x], FL_CLICKABLE); lv_obj_clear_flag(t->hole[x], FL_CLICKABLE);   /* a tap on the ring lands on the zone */
    item_visual(t, i);
    return rh;
}
static void show_items(Todo *t, unsigned l, i32 scroll) {
    char name[TD_NAME_MAX+1], count[TXT_MAX], *p; unsigned n, i, shown=0, more=0, first=t->doc.list_first[l], last=t->doc.list_first[l+1], y=0; int c;
    lv_obj_t *group; const u8 *src;
    t->screen=SC_ITEMS; t->list=(u8)l; fill8(t->cut, 0, sizeof t->cut);
    lv_obj_clean(t->box); lv_obj_scroll_to_y(t->box, 0, 0);
    src=td_list_name(&t->doc, l, &n); cp_text(name, src, n);
    t->title=mk_text(t->box, 8, 12, 240, TITLE_FT, C_WHITE, ALIGN_CENTER, name);
    lv_obj_update_layout(t->title); n=(unsigned)lv_obj_get_height(t->title);
    if (n>44) { set_text_font(t->title, FT_BTN); lv_obj_update_layout(t->title); n=(unsigned)lv_obj_get_height(t->title); }
    if (t->tile) { lv_obj_add_flag(t->title, FL_CLICKABLE); lv_obj_add_event_cb(t->title, todo_hdr_click, 0, t); }
    p=putn(count, td_list_done(&t->doc, &t->st, l), 1); p=put(p, "/"); p=putn(p, td_list_total(&t->doc, l), 1); put(p, " done");
    t->count=mk_text(t->box, 8, (i32)n+14, 240, FT_SMALL, C_MUTED, ALIGN_CENTER, count);
    n+=27; /* small completion count below the title */
    group=mk_box(t->box, 8, (i32)n+28, 240, 1, 20, C_CARD); lv_obj_clear_flag(group, FL_CLICKABLE);
    for (i=first; i<last; ++i) { t->row[i-first]=0; t->mark[i-first]=0; t->row_y[i-first]=0; }
    if (t->limit<TD_PAGE) t->limit=TD_PAGE;
    for (i=first; i<last; ++i) {
        if (!t->show_done && td_bit(t->st.done, i)) continue;
        if (shown>=t->limit) { ++more; continue; }
        if (shown) ink(group, 12, (i32)y, 216, 1, 0, C_LINE);
        t->row_y[i-first]=(u16)(y+n+28);
        y+=(unsigned)item_card(t, group, i, (i32)y, 0, &c);
        if (c) t->cut[(i-first)>>3]|=(u8)(1u<<((i-first)&7u));
        ++shown;
    }
    if (shown) ink(group, 12, (i32)y, 216, 1, 0, C_LINE);
    if (more) {                                                  /* the rest is built on request: each card is about 6 LVGL objects */
        char label[TXT_MAX], *q=putn(label, more>TD_PAGE ? TD_PAGE : more, 1);
        q=put(q, " more ("); q=putn(q, more, 1); put(q, " left)");
        t->more_button=mk_box(group, 0, (i32)y, 240, 64, 0, C_CARD); set_bg_opa(t->more_button, 0);
        lv_obj_add_event_cb(t->more_button, todo_more, 0, t);
        mk_text(t->more_button, 8, 18, 224, FT_SMALL, C_WHITE, ALIGN_CENTER, label);
        y+=64; ink(group, 12, (i32)y, 216, 1, 0, C_LINE);
    }
    t->show_button=mk_box(group, 0, (i32)y, 240, 64, 0, C_CARD); set_bg_opa(t->show_button, 0);
    lv_obj_add_event_cb(t->show_button, todo_show_done, 0, t);
    mk_text(t->show_button, 8, 18, 224, FT_SMALL, C_WHITE, ALIGN_CENTER, t->show_done ? "Hide checked" : "Show checked");
    y+=64;
    lv_obj_set_size(group, 240, (i32)y);
    if (td_list_total(&t->doc,l)>last-first) {
        mk_text(t->box, 8, (i32)(y+n+34), 240, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_CENTER, "Some tasks not synced");
        y+=28;
    }
    mk_box(t->box, 0, (i32)(y+n+28), 1, 10, 0, C_BLACK);
    if (scroll) { lv_obj_update_layout(t->box); lv_obj_scroll_to_y(t->box, scroll, 0); }
}
/* The whole text of item i, with its mark. */
static void show_item(Todo *t, unsigned i) {
    char name[TD_NAME_MAX+1]; unsigned n; const u8 *src; lv_obj_t *group; i32 rh; int c;
    t->screen=SC_ITEM; t->item=(u16)i;
    t->count=0; lv_obj_clean(t->box); lv_obj_scroll_to_y(t->box, 0, 0);
    src=td_list_name(&t->doc, t->list, &n); cp_text(name, src, n);
    t->title=mk_text(t->box, 8, 12, 240, TITLE_FT, C_WHITE, ALIGN_CENTER, name);
    lv_obj_update_layout(t->title); n=(unsigned)lv_obj_get_height(t->title);
    if (n>44) { set_text_font(t->title, FT_BTN); lv_obj_update_layout(t->title); n=(unsigned)lv_obj_get_height(t->title); }
    if (t->tile) { lv_obj_add_flag(t->title, FL_CLICKABLE); lv_obj_add_event_cb(t->title, todo_hdr_click, 0, t); }
    group=mk_box(t->box, 8, (i32)n+28, 240, 1, 20, C_CARD); lv_obj_clear_flag(group, FL_CLICKABLE);
    rh=item_card(t, group, i, 0, 1, &c); lv_obj_set_size(group, 240, rh);
    mk_box(t->box, 0, (i32)n+28+rh, 1, 10, 0, C_BLACK);
}
static void todo_click(lv_event_t *e) {
    Todo *t=(Todo *)lv_event_get_user_data(e); lv_obj_t *o=lv_event_get_target(e); unsigned i, first;
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    if (t->screen==SC_LISTS) {
        for (i=0; i<t->doc.nlists; ++i) if (t->row[i]==o) { t->show_done=0; t->limit=TD_PAGE; show_items(t, i, 0); motor_once(1, 1); return; }
        return;
    }
    if (t->screen!=SC_ITEMS) return;                             /* the item screen's card: only its mark reacts */
    first=t->doc.list_first[t->list];
    for (i=first; i<t->doc.list_first[t->list+1]; ++i) if (t->row[i-first]==o) {
        if (t->cut[(i-first)>>3]>>((i-first)&7u)&1u) { show_item(t, i); motor_once(1, 1); }
        return;
    }
}
static void todo_mark(lv_event_t *e) {
    Todo *t=(Todo *)lv_event_get_user_data(e); lv_obj_t *o=lv_event_get_target(e); unsigned i;
    if (lv_event_get_code(e)!=EV_CLICKED || t->screen==SC_LISTS) return;
    for (i=t->doc.list_first[t->list]; i<t->doc.list_first[t->list+1]; ++i) if (t->mark[i-t->doc.list_first[t->list]]==o) {
        if (t->screen==SC_ITEM && i!=t->item) return;
        if (td_toggle(&t->doc, &t->st, i)<0) return;
        item_visual(t, i); save_marks(t);
        if (t->count) {                                          /* a checked item stays in view until the list is reopened */
            char c[TXT_MAX], *q=putn(c, td_list_done(&t->doc, &t->st, t->list), 1);
            q=put(q, "/"); q=putn(q, td_list_total(&t->doc, t->list), 1); put(q, " done");
            lv_label_set_text(t->count, c);
        }
        motor_once(1, 1); return;
    }
}
static void todo_show_done(lv_event_t *e) {
    Todo *t=(Todo *)lv_event_get_user_data(e);
    if (lv_event_get_code(e)!=EV_CLICKED || t->screen!=SC_ITEMS) return;
    t->show_done=!t->show_done; t->limit=TD_PAGE; show_items(t, t->list, 0); motor_once(1, 1);
}
static void todo_more(lv_event_t *e) {
    Todo *t=(Todo *)lv_event_get_user_data(e);
    if (lv_event_get_code(e)!=EV_CLICKED || t->screen!=SC_ITEMS) return;
    t->limit+=TD_PAGE; show_items(t, t->list, lv_obj_get_scroll_y(t->box)); motor_once(1, 1);
}
static void todo_hdr_click(lv_event_t *e) {
    Todo *t=(Todo *)lv_event_get_user_data(e);
    if (lv_event_get_code(e)!=EV_CLICKED || t->screen==SC_LISTS) return;
    todo_back(t); motor_once(1, 1);
}
static void *todo_create(lv_obj_t *root) {
    Todo *t=(Todo *)app_malloc(sizeof(Todo)); u32 n;
    if (!t) return 0;
    fill8(t, 0, sizeof(Todo));
    t->tile=in_tile(root); root=tile_root(root);              /* see the header comment; in a tile the app builds below the carousel page dots */
    tile_swipe_back(root, &t->sw, todo_back, t);              /* in a tile: a right swipe goes back a screen; on the lists it still slides to the next tile */
    appdata_ensure(TODO_DIR);                                 /* before the first write; the companion cannot create the folder */
    n=read_all(TODO_DAT, t->buf, TD_MAX_FILE);
    if (n) {
        if (td_parse(&t->doc, t->buf, n)) {
            u8 m[TD_MARKS_MAX]; u32 mn;
            t->loaded=1; td_state_init(&t->doc, &t->st);
            mn=read_all(TODO_SAV, m, sizeof m);
            if (mn) td_marks_load(&t->doc, &t->st, m, mn);   /* only marks of this very snapshot count */
        } else t->bad=1;
    }
    t->box=lv_obj_create(root);
    lv_obj_set_size(t->box, SCREEN_W, SCREEN_H-(t->tile ? TILE_TOP_PAD : 0)); lv_obj_set_pos(t->box, 0, 0);
    set_bg_opa(t->box, 0); set_border_width(t->box, 0); set_radius(t->box, 0); set_pad_all(t->box, 0); lv_obj_set_scrollbar_mode(t->box, 0);
    show_lists(t);
    return t;
}
static int todo_back(void *state) {
    Todo *t=(Todo *)state;
    if (!t || t->screen==SC_LISTS) return 0;
    if (t->screen==SC_ITEM) { unsigned k=loc(t, t->item); show_items(t, t->list, t->row_y[k]>GAP ? (i32)t->row_y[k]-GAP : 0); return 1; }
    show_lists(t); return 1;
}
static void todo_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(todo, "To-do", 0, todo_create, todo_back, todo_destroy)
