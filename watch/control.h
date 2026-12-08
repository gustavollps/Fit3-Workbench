#ifndef FIT3_CONTROL_H
#define FIT3_CONTROL_H
/* No packed casts: the wire format is six/eight bytes, little endian. */
typedef unsigned char hc_u8;
typedef unsigned short hc_u16;
typedef unsigned int hc_u32;
enum { HC_SET=1, HC_GET=2, HC_TRIGGER=3, HC_OK=0, HC_INVALID=1, HC_UNAVAILABLE=2,
       HC_BACKEND=3, HC_TIMEOUT=4, HC_ACCEPTED=5, HC_UNKNOWN=255 };
/* Local outcome, never on the wire: sent, and no answer will come (results off). */
#define HC_SENT 6u
#define HC_TIMEOUT_MS 15000u
#define HC_DEVICE_COUNT 7u
/* Logical ID 8: ALL OFF, TRIGGER only (protocol/README.md). The gateway reads every
   light, turns off only those that are on, and has a 30 s deadline; the companion
   waits 35 s, so the watch waits longer before reporting an unknown outcome. */
#define HC_ALL_OFF 8u
#define HC_ALL_OFF_TIMEOUT_MS 40000u
typedef struct {
    hc_u8 state[HC_DEVICE_COUNT], pending, device, type, desired, status;
    hc_u16 next_id, request_id;
    hc_u32 started;
} HcState;
static __attribute__((unused)) void hc_init(HcState *s) {
    unsigned i; for (i=0; i<HC_DEVICE_COUNT; ++i) s->state[i]=HC_UNKNOWN;
    s->pending=0; s->device=0; s->type=0; s->desired=0;
    s->status=HC_UNAVAILABLE; s->next_id=1; s->request_id=0; s->started=0;
}
static __attribute__((unused)) void hc_forget(HcState *s) {
    unsigned i;
    if (s->device==HC_ALL_OFF) { for (i=0; i<HC_DEVICE_COUNT; ++i) s->state[i]=HC_UNKNOWN; }
    else s->state[s->device-1]=HC_UNKNOWN;
}
static __attribute__((unused)) int hc_begin(HcState *s, hc_u8 device, hc_u8 type, hc_u8 value,
                    hc_u32 now, hc_u8 out[6]) {
    if (s->pending || device<1 || (device>HC_DEVICE_COUNT && !(device==HC_ALL_OFF && type==HC_TRIGGER)) || (type!=HC_SET && type!=HC_GET && type!=HC_TRIGGER) ||
        value>1 || (type!=HC_SET && value!=0)) return 0;
    if (!s->next_id) { s->status=HC_UNAVAILABLE; return 0; } /* New authenticated session required. */
    s->device=device; s->type=type; s->desired=value;
    s->request_id=s->next_id++;
    s->started=now; s->pending=1;
    out[0]=1; out[1]=type; out[2]=device; out[3]=value;
    out[4]=(hc_u8)s->request_id; out[5]=(hc_u8)(s->request_id>>8);
    return 1;
}
static __attribute__((unused)) int hc_receive(HcState *s, const hc_u8 *in, unsigned n) {
    hc_u16 id;
    if (n!=8 || !s->pending || in[0]!=1 || in[1]!=(s->type|0x80) ||
        in[2]!=s->device || in[6]>HC_ACCEPTED || in[7]!=0 ||
        (in[3]!=0 && in[3]!=1 && in[3]!=HC_UNKNOWN) ||
        (in[6]==HC_OK && (in[3]==HC_UNKNOWN || s->type==HC_TRIGGER)) ||
        (in[6]==HC_ACCEPTED && s->type!=HC_TRIGGER) ||
        (in[6]!=HC_OK && in[3]!=HC_UNKNOWN)) return 0;
    id=(hc_u16)(in[4] | ((hc_u16)in[5]<<8));
    if (id!=s->request_id) return 0;
    s->pending=0; s->status=in[6];
    if (in[6]==HC_OK) s->state[s->device-1]=in[3]; else hc_forget(s); /* HC_OK only for SET/GET on 1..7 */
    if (in[6]==HC_OK && s->type==HC_SET && in[3]!=s->desired) s->status=HC_BACKEND;
    return 1;
}
static __attribute__((unused)) void hc_unavailable(HcState *s) {
    if (s->pending) hc_forget(s);
    s->pending=0; s->status=HC_UNAVAILABLE;
}
static __attribute__((unused)) void hc_sent(HcState *s) {
    if (s->pending) hc_forget(s);
    s->pending=0; s->status=HC_SENT;
}
static __attribute__((unused)) int hc_tick(HcState *s, hc_u32 now) {
    if (s->pending && now-s->started>=(s->device==HC_ALL_OFF ? HC_ALL_OFF_TIMEOUT_MS : HC_TIMEOUT_MS)) {
        hc_forget(s); s->pending=0; s->status=HC_TIMEOUT; return 1;
    }
    return 0;
}
/* One slot per button: several commands can be in flight at once, each waiting for its own status
   (the companion's status file, notice.h). A press on a button that is still waiting is ignored. */
typedef struct { hc_u8 pending, status, seq0, why; hc_u32 started; } HcSlot;
static __attribute__((unused)) inline int hc_slot_begin(HcSlot *s, hc_u8 seq0, hc_u32 now) {
    if (s->pending) return 0;
    s->pending=1; s->status=HC_UNKNOWN; s->why=0; s->seq0=seq0; s->started=now;
    return 1;
}
static __attribute__((unused)) inline void hc_slot_end(HcSlot *s, hc_u8 status) { s->pending=0; s->status=status; }
/* 1 when the wait ran out (HC_TIMEOUT). `device` is the button's logical ID; ALL OFF waits longer. */
static __attribute__((unused)) inline int hc_slot_tick(HcSlot *s, hc_u8 device, hc_u32 now) {
    if (s->pending && now-s->started>=(device==HC_ALL_OFF ? HC_ALL_OFF_TIMEOUT_MS : HC_TIMEOUT_MS)) { hc_slot_end(s, HC_TIMEOUT); return 1; }
    return 0;
}
#endif
