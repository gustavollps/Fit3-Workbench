/* Firmware ABI for the A2DP source app (docs/bt-audio.md): stock Bluetooth stack functions of R390XXU0AZA3 called by address.
   Types, argument order and guard words come from static analysis (a read of the decompiled code and the image bytes); NONE of it has run on a band.
   Every function is checked against its first 8 code bytes (fw_check) before the app calls any of them. Header-only, no libc. */
#ifndef BTFW_H
#define BTFW_H
#include <stdint.h>

typedef struct bt_pkt {            /* as delivered to the data callback: owned by the stack, copy before returning */
    unsigned int _r0; uint8_t flags4, flags5; uint16_t cap;
    uint16_t len;                  /* +8: payload length */
    uint16_t off;                  /* +0xa: payload offset from +0x10 */
    unsigned int ctx;
} bt_pkt_t;
#define BT_PKT_DATA(p) ((const uint8_t *)(p) + 0x10 + (p)->off)

enum { L2EV_OPEN_INIT = 1, L2EV_OPEN_ACC = 2, L2EV_TX_DONE = 3, L2EV_CLOSED = 4 };
enum { L2TYPE_SIG = 1, L2TYPE_MEDIA = 2 };      /* local CID 0x9040 / 0xa040: open one of each per headphone */
#define PSM_AVDTP 0x19u

typedef int (*l2_notify_t)(unsigned int dev, unsigned int ev, unsigned int handle, void *arg, unsigned int reason);   /* runs in the BT thread; must not be NULL */
typedef void (*l2_data_t)(unsigned int dev, unsigned int handle, bt_pkt_t *pkt);
typedef unsigned int (*l2_open_t)(const uint8_t *bdaddr, unsigned int psm, unsigned int type, l2_notify_t n, l2_data_t d);   /* 0 = failed */
typedef unsigned int (*l2_send_t)(unsigned int handle, const void *buf, unsigned int len, unsigned int ctx);                      /* 0 = queued */
typedef unsigned int (*l2_mtu_t)(unsigned int handle);
typedef unsigned int (*l2_close_t)(unsigned int handle);
typedef void (*bt_fn_t)(unsigned int a0, unsigned int a1, unsigned int a2, unsigned int a3);
typedef unsigned int (*bt_call_t)(unsigned int a0, unsigned int a1, unsigned int a2, unsigned int a3, bt_fn_t fn);   /* runs fn in the BT thread; asserts if the queue is full */
typedef void *(*btm_conn_t)(const uint8_t *bdaddr);
typedef unsigned int (*me_stop_sniff_t)(unsigned int hci_handle);
typedef unsigned int (*btif_disc_t)(const uint8_t *bdaddr);   /* HCI Disconnect (reason 0x13) for the ACL link of that peer; BT thread, never inside an l2cap callback */

typedef struct { unsigned int addr, w0, w1; } FwFn;
enum { FW_OPEN, FW_SEND, FW_MTU, FW_CLOSE, FW_CALL, FW_CONN, FW_SNIFF, FW_DISC, FW_COUNT };
static const FwFn fw_fns[FW_COUNT] = {
    { 0x2c25ff1c, 0xb082b510, 0xe9cd9c04 },   /* l2cap_open wrapper */
    { 0x2c2607f4, 0x4ff0e92d, 0xb0874605 },   /* l2cap_send_data */
    { 0x2c25e00c, 0xb508b128, 0xf8b0f7ff },   /* l2cap_get_tx_mtu */
    { 0x2c25ff34, 0xb508b188, 0xf91cf7fd },   /* l2cap_close */
    { 0x2c2339e8, 0x461cb5f7, 0x46074b11 },   /* call_func_in_bt_thread */
    { 0x2c258d54, 0x4606b5f8, 0x4f12b1e0 },   /* btm_conn by address */
    { 0x2c264e50, 0xb085b530, 0xf7ed9003 },   /* btif_me_stop_sniff */
    { 0x2c26440c, 0xb083b500, 0xf7ed9001 },   /* btif_disconnect(bdaddr): lock, 0x2c25bbbc, HCI Disconnect 0x0406 */
};
static int fw_check(void) {
    int i;
    for (i = 0; i < FW_COUNT; i++) {
        const volatile unsigned int *p = (const volatile unsigned int *)fw_fns[i].addr;
        if (p[0] != fw_fns[i].w0 || p[1] != fw_fns[i].w1) return 0;
    }
    return 1;
}
#define FW(T, id) ((T)(fw_fns[id].addr | 1u))
#define BTM_CONN_HCI_HANDLE 0x1c   /* u16 */
#define BTM_CONN_SNIFF 0x3c        /* u8, 1 = in sniff */
#endif
