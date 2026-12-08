/* tile_wrap.c: makes the swipe carousel a ring (docs/tiles-feasibility.md, "Carousel as a ring").
 *
 * The strip is: notifications (window 0x1a) | face (2) | tile windows 0x52.. | add-tile page (0x5e). Every window answers the window manager's neighbour query (event kind 6, class 0,
 * issued only by the drag handler 0x2c2261f8 and the back helper 0x2c224298) with a 16-byte table {u32 flags; u8 mode[4]; s16 id[4]}: id[0] is where a finger moving RIGHT goes, id[1] where
 * a finger moving LEFT goes, 0xffff = nowhere. The two ends have nothing past them. These wrappers replace the event pointer of exactly those two window records (watch/build_tile_package.py,
 * WRAPS): they call the stock event function, and when it filled in a table (flags != 0; flags 0 is the stock "swipes off right now") and left the slot empty they add the missing neighbour:
 *   notifications: a right swipe goes to the add-tile page; add-tile page: a left swipe goes to notifications.
 * The direction flag bits and their transition codes are the ones the tile windows use for the same directions (0x100000 right, code 0x14; 0x2000 left, code 0xd), so the slide looks like a
 * tile-to-tile slide. The class and kind arrive as whole registers: the drag handler passes a class whose upper 24 bits are stack garbage (only the low byte is cleared), so both are masked to a byte here
 * instead of being declared char (the compiler would compare the whole register). Only the table is touched: no create, no leave, nothing runs at boot, and the stock return value is passed through. */
typedef struct { u32 flags; u8 mode[4]; short id[4]; } NavTbl;
typedef u32 (*WinEvent)(u32, u32, NavTbl *);
#define NAV_STOCK_NOTICE 0x2c1cf9f1u                              /* stock event of window 0x1a (Thumb) */
#define NAV_STOCK_ADD    0x2c17b0a9u                              /* stock event of window 0x5e (Thumb) */
#define NAV_RIGHT_TILE   0x100000u                                /* finger right, code 0x14: what tile 0x52.. uses to go to its previous window */
#define NAV_LEFT_TILE    0x2000u                                  /* finger left, code 0xd: what the tile windows use to go to their next window */

__attribute__((section(".text.entry.wrap_notice"))) u32 wrap_notice_event(u32 cls, u32 kind, NavTbl *t) {
    u32 r = ((WinEvent)NAV_STOCK_NOTICE)(cls, kind, t);
    if ((cls & 0xff) == 0 && (kind & 0xff) == 6 && t && t->flags && t->id[0] == -1) { t->flags |= NAV_RIGHT_TILE; t->id[0] = 0x5e; t->mode[0] = 1; }
    return r;
}
__attribute__((section(".text.entry.wrap_add"))) u32 wrap_add_event(u32 cls, u32 kind, NavTbl *t) {
    u32 r = ((WinEvent)NAV_STOCK_ADD)(cls, kind, t);
    if ((cls & 0xff) == 0 && (kind & 0xff) == 6 && t && t->flags && t->id[1] == -1) { t->flags |= NAV_LEFT_TILE; t->id[1] = 0x1a; t->mode[1] = 1; }
    return r;
}
