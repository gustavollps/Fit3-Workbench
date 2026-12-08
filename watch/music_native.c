/* music_native.c: OPTIONAL loader hooks that let the stock Music controller (window 0x1c, its AOD page 0x9a and the music tile) show and
 * control the band's own player (watch/music_app.c) instead of the phone. docs/music-app.md, "Native Music control".
 *
 * Compiled into the flashed loader only with `watch/build_tile_package.py --music-native` (MUSIC_NATIVE); the default package does not
 * contain it. The build points three kinds of stock sites here after checking every original byte:
 *   P1  proto_api_send 0x2c10cbcc, first instruction `push.w {r4-r8,lr}` -> `b.w music_tx_hook`: band->phone PROTO_MUSIC frames (sid 9)
 *   R1  PROTO rx table entry for sid 9 (flash 0x2c2e0e50, 0x0c115529) -> music_rx_filter: phone->band PROTO_MUSIC frames
 *   P2  ten `bl 0x2c0e6ef4` ("phone linked") in the Music window, its AOD page and the music tile -> `bl music_linked`
 * Every hook does exactly what stock does unless a resident player is found through the slot word (watch/musicsvc.h) with matching magic,
 * ABI and size AND that player says band_source = 1. Nothing here allocates; the only stock functions called are the original targets and
 * the pool free that proto_api_send itself uses on every path. */
#include "musicsvc.h"

#define STOCK_LINKED   0x2c0e6ef4u        /* u8 (void): phone link flag (byte at RAM 0x20108a5c) */
#define STOCK_MUSIC_RX 0x2c115528u        /* PROTO_MUSIC handler (sid, data, len) */
#define STOCK_POOL_FREE 0x2c14a754u       /* (pool, p): proto_api_send frees its buffer with (2, buf) on every path */

static MsvShared *mn_player(void) {
    u32 p = *(volatile u32 *)MSV_SLOT_ADDR;
    if (!msv_ptr_ok(p)) return 0;
    MsvShared *s = (MsvShared *)p;
    return msv_shared_ok(s) && s->band_source == 1 ? s : 0;
}

/* P2: phone linked, or the band player owns the Music UI */
__attribute__((section(".text.entry.music_linked"))) u32 music_linked(void) {
    if (F(STOCK_LINKED, u32, (void))() & 0xffu) return 1;
    return mn_player() ? 1 : 0;
}

/* R1: phone frames are dropped while the band player owns the Music UI (it injects its own state by calling STOCK_MUSIC_RX directly) */
__attribute__((section(".text.entry.music_rx"))) void music_rx_filter(u32 sid, const u8 *data, u32 len) {
    if (sid == 9 && mn_player()) return;
    F(STOCK_MUSIC_RX, void, (u32, const u8 *, u32))(sid, data, len);
}

/* P1 body: 1 = consumed (the buffer is freed here, as proto_api_send would), 0 = run the stock function */
__attribute__((used, noinline)) u32 music_tx_filter(u32 sid, u8 *buf, u32 len) {
    MsvShared *s; unsigned op, arg;
    if (sid != 9 || !buf || !(s = mn_player())) return 0;
    op = msv_tx_decode_arg(buf, len, &arg);
    if (op != MO_NONE) msvq_push(&s->native, op, arg);
    F(STOCK_POOL_FREE, void, (u32, void *))(2, buf);
    return 1;
}

#define MN_STR_(x) #x
#define MN_STR(x) MN_STR_(x)
typedef char mn_hook_id_check[MSV_HOOK_ID == 0x4e54414eu ? 1 : -1];   /* the literal ID word below */

/* P1 entry: `b.w` lands here with proto_api_send's arguments (r0 sid, r1 buf, r2 len) and its caller's lr. The two words before the label
   identify the hook for the player (MSV_HOOK_ID, MSV_HOOK_WORD = MSV_ABI | MSV_SHARED_SIZE << 16). Not consumed: replay the displaced `push.w {r4-r8,lr}` and continue at 0x2c10cbd0. */
__asm__(
    ".section .text.entry.music_tx,\"ax\",%progbits\n"
    ".syntax unified\n"
    ".balign 4\n"
    ".word 0x4e54414e\n"                                       /* MSV_HOOK_ID */
    ".word " MN_STR(MSV_ABI) " + (" MN_STR(MSV_SHARED_SIZE) " << 16)\n"   /* MSV_HOOK_WORD, from musicsvc.h */
    ".global music_tx_hook\n"
    ".thumb\n"
    ".thumb_func\n"
    "music_tx_hook:\n"
    "    push {r0-r4, lr}\n"                                   /* 24 bytes: keeps the 8-byte stack alignment of the caller */
    "    bl music_tx_filter\n"
    "    mov r12, r0\n"
    "    pop {r0-r4, lr}\n"
    "    cmp r12, #0\n"
    "    bne 1f\n"
    "    push.w {r4-r8, lr}\n"                                 /* the instruction the patch replaced */
    "    ldr.w pc, 2f\n"                                       /* continue at 0x2c10cbd0 (Thumb) */
    "1:  movs r0, #1\n"                                        /* consumed: report success like a queued send */
    "    bx lr\n"
    "    .balign 4\n"
    "2:  .word 0x2c10cbd1\n"
    ".text\n");
