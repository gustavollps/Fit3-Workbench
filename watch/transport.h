#ifndef FIT3_TRANSPORT_H
#define FIT3_TRANSPORT_H
/* Watch transport: replies to the companion's notification (notice.h has the route
   and the host-tested logic). Firmware R390XXU0AZA3 functions, as the toolkit's
   reply keyboard (kbd.c) uses them on a watch:
     0x2c0e6ef4()                         phone link up
     0x2c0ed1f8(rec, 1, key, index, &n)   copy record `index` of the group with key `key`; n = records in it
     0x2c0eb840(rec, 1, 0, 0, ordinal, &n) copy the head record of group `ordinal`; n = groups
                                          (the call 0x2c0ed22c makes; notice.h has the layout)
     0x2c112f58(seq_id, text, len)        queue the reply to the phone
   Runs on the UI task (LVGL timer and click handlers), like the stock reply rows.
   Security: the band's notification link is Samsung's bonded phone link; anyone who
   can post a notification on that phone is already inside it. The companion still
   accepts only its exact labels and admits one command per 15 s. */
#include "notice.h"

#define nt_fw_linked()             F(0x2c0e6ef4, u32, (void))()
#define nt_fw_fetch(rec, k, i, n)  F(0x2c0ed1f8, void, (void *, u32, u32, u32, void *))(rec, 1, k, i, n)
#define nt_fw_list(rec, o, n)      F(0x2c0eb840, u32, (void *, u32, u32, u32, u32, void *))(rec, 1, 0, 0, o, n)
#define nt_fw_send(seq, text, n)   F(0x2c112f58, u32, (u32, const char *, u32))(seq, text, n)

typedef struct { NtState nt; hc_u8 *rec; } Transport;

static __attribute__((unused)) unsigned transport_fetch(void *ctx, hc_u8 *rec, hc_u32 key, hc_u32 index) {
    u32 n=0; (void)ctx;
    fill8(rec, 0, NT_REC_SIZE);
    nt_fw_fetch(rec, key, index, &n);
    return n & 0xffu;              /* the firmware writes a byte; read only the low byte */
}
static __attribute__((unused)) unsigned transport_list(void *ctx, hc_u8 *rec, hc_u32 ordinal) {
    u32 n=0; (void)ctx;
    fill8(rec, 0, NT_REC_SIZE);
    nt_fw_list(rec, ordinal, &n);
    return n & 0xffu;
}
static __attribute__((unused)) void transport_store(NtStore *st) { st->list=transport_list; st->fetch=transport_fetch; st->ctx=0; }
static __attribute__((unused)) int transport_open(Transport *t) {
    fill8(&t->nt, 0, sizeof t->nt);
    t->rec=(hc_u8 *)app_malloc(NT_REC_SIZE);
    return t->rec!=0;
}
static __attribute__((unused)) void transport_close(Transport *t) { if (t->rec) app_free(t->rec); t->rec=0; t->nt.active=0; }
/* Replies to the companion's newest notice with the label of `device`. 0 when it did not go out (t->nt.why says why),
   1 when the companion will write a status (current titles or legacy NT_NO_RESULTS), 2 when it went out and no status will come. */
static __attribute__((unused)) int transport_post(Transport *t, hc_u8 device) {
    hc_u32 seq=0; int quiet=0; const char *label; NtStore st;
    transport_store(&st);
    if (!t->rec || device<1 || device>24) { t->nt.why=NT_BAD; return 0; }
    if (!nt_fw_linked()) { t->nt.why=NT_NO_PHONE; return 0; }
    if (!nt_latest(&st, t->rec, &seq, &quiet, &t->nt.scan)) { t->nt.why=NT_NO_NOTICE; return 0; }
    label=nt_label(device);
    t->nt.why=(hc_u8)(quiet ? NT_SENT_QUIET : NT_SENT);
    nt_fw_send(seq, label, nt_len(label));
    return quiet ? 1 : 2;
}
/* Opens a transport for the BLE frame path only: no notice record buffer (rec stays 0, transport_close accepts that).
   The command id continues from the transport's last send (the app keeps the Transport in its own block, never a global: the f3x
   builder rejects .bss): re-seeding on every open could repeat an id and, within the phone's 15 s dedupe window, the same text
   would be dropped. `seed` only starts the counter while it is 0 (a fresh app block, or after wrap-around). */
static __attribute__((unused)) int transport_open_ble(Transport *t, hc_u32 seed) {
    hc_u8 id=t->nt.ble_id;
    fill8(&t->nt, 0, sizeof t->nt); t->rec=0; t->nt.ble_id=id ? id : (hc_u8)(seed|1u);
    return 1;
}
/* Sends the BLE reserved-seq frame for `device` (notice.h nt_ble_format) once through the reply sender. No notice scan or fetch.
   1 when it was handed to the sender (the sender's return value is not an ack; the outcome comes through the status file),
   0 when it did not go out (t->nt.why: NT_BAD for a device outside 1..24, NT_NO_PHONE when the link is down). The command id advances only on a send. */
static __attribute__((unused)) int transport_post_ble(Transport *t, hc_u8 device) {
    char text[NT_BLE_LEN];
    if (device<1 || device>24) { t->nt.why=NT_BAD; return 0; }
    if (!nt_fw_linked()) { t->nt.why=NT_NO_PHONE; return 0; }
    nt_ble_format(text, t->nt.ble_id, device);
    nt_fw_send(NT_BLE_SEQ, text, NT_BLE_LEN);
    ++t->nt.ble_id; t->nt.why=NT_SENT;
    return 1;
}
/* Sends a fixed command text (the Map app's NT_GPS_ON, Photo, WhatsApp viewer, route requests) as a BLE reserved-seq text frame
   (notice.h nt_ble_text_format), no notice needed. Open the transport with transport_open_ble. 1 when handed to the sender, 0 when it did
   not go out (t->nt.why: NT_BAD for text the frame cannot carry, NT_NO_PHONE when the link is down). The command id advances only on a send. */
static __attribute__((unused)) int transport_post_text(Transport *t, const char *text) {
    char frame[NT_BLE_TEXT_HEAD+NT_BLE_TEXT_MAX]; unsigned n;
    n=nt_ble_text_format(frame, t->nt.ble_id, text);
    if (!n) { t->nt.why=NT_BAD; return 0; }
    if (!nt_fw_linked()) { t->nt.why=NT_NO_PHONE; return 0; }
    nt_fw_send(NT_BLE_SEQ, frame, n);
    ++t->nt.ble_id; t->nt.why=NT_SENT;
    return 1;
}
/* The companion's status file; 0 when it is not there yet. */
static __attribute__((unused)) int transport_results(hc_u8 raw[NT_RESULT_SIZE]) { return blob_load(NT_RESULT_PATH, raw, NT_RESULT_SIZE) != 0; }
#endif
