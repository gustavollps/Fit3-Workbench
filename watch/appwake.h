#ifndef FIT3_APP_WAKE_H
#define FIT3_APP_WAKE_H
/* Firmware hooks a resident worker uses to bring its hub app back (docs/resident-services.md, "Remote start of a band app"):
   the Sets timer (setswake.h) and the Map alert worker (map_app.c mr_wake_tick). Include after ui.h.
   Everything here is an absolute firmware address: the Map's copied, relocation-free worker code may use it. */
#define AW_HOST_ID 0x10u                                               /* the one shared hub app window */
#define AW_HUB_ID 0x2bu                                                /* the Hub list window */
#define AW_HOST_REC ((const u32 *)(0x200fb4e4u + AW_HOST_ID * 0x30u))  /* its window record; word 7 is 0 until Hub registered it */
#define AW_WM ((const volatile u8 *)0x200fd404u)                       /* window manager state; byte 0x2a set while it transitions */
#define AW_SETTLE_MS 10000u                                            /* a pending request is dropped after this */
#define aw_current() F(0x2c224d90, u32, (void))()                      /* the id of the window on screen */
/* Post the stock notification service's LCD-on event (screen on, no navigation); safe from any thread. */
#define aw_lcd_on() F(0x2c0c4ff8, u32, (u32, u32, u32, u32))(0x502u, 3u, 0u, 0u)
#endif
