/* Experimental Classic Bluetooth inquiry probe. See docs/bt-audio.md, "Discovery probe".
 * No pairing, no connection, no name requests. Only immutable bounded event records
 * are shared from the BT thread to the GUI. The copied callback code stays until reset. */
#ifndef FIT3_BTPROBE_H
#define FIT3_BTPROBE_H
#include <stdint.h>
#define BP_SLOT_FLASH 0x2c3af8f8u
#define BP_SLOT_ADDR  0x200f6bdcu
#define BP_MAGIC 0x31504442u /* BDP1 */
#define BP_ABI 2u
#define BP_IMAGE_MAX 10240u
#define BP_RELOC_MAX 2048u
#define BP_EVENTS 48u
#define BP_CONTROL_RESERVE 6u
#define BP_LOG_MAX 8192u
#define BP_NAME_MAX 32u
#define BP_PATH "/user/btprobe.txt"
#define BP_SCAN_MS 10240u
#define BP_TIMEOUT_MS 20000u
#define BP_INQUIRY_OPCODE 0x0401u
#define BP_CANCEL_OPCODE 0x0402u
#define BP_INQUIRY_LEN 5u
/* GIAC, 8 x 1.28 s, unlimited responses (the log itself is capped). */
static const uint8_t bp_inquiry[BP_INQUIRY_LEN] = {0x33,0x8b,0x9e,0x08,0};
enum { BP_NEW, BP_READY, BP_SCANNING, BP_CANCELLING, BP_DONE, BP_FAILED };
enum { BP_REG=1, BP_SUBMIT, BP_FOUND, BP_COMPLETE, BP_CANCEL_SUBMIT, BP_CANCELLED, BP_REFUSED };
enum { BP_CMD_REGISTER=1, BP_CMD_SCAN, BP_CMD_CANCEL };
typedef struct { uint32_t ms, kind, value; uint8_t addr[6], rssi, format, name_len, name_type, name[BP_NAME_MAX]; } BpEvent;
typedef struct {
    /* BT thread is sole producer; each record is immutable after count is published. */
    volatile uint32_t count, dropped;
    BpEvent e[BP_EVENTS];
} BpLog;
static inline uint32_t bp_load(const volatile uint32_t *p) { return __atomic_load_n(p,__ATOMIC_ACQUIRE); }
static inline void bp_store(volatile uint32_t *p,uint32_t v) { __atomic_store_n(p,v,__ATOMIC_RELEASE); }
/* EIR is a 240-byte sequence of length/type/data fields. Prefer complete names. */
static inline void bp_parse_name(BpEvent *e,const uint8_t *eir) {
    unsigned p=0,i,n; e->name_len=0; e->name_type=0;
    if(!eir) return;
    while(p<240u && eir[p]) {
        n=eir[p]; if(n>239u-p) break;
        if(n>1u && (eir[p+1]==9u || (eir[p+1]==8u && !e->name_type))) {
            e->name_type=eir[p+1]; e->name_len=(uint8_t)((n-1u>BP_NAME_MAX)?BP_NAME_MAX:n-1u);
            for(i=0;i<e->name_len;i++) e->name[i]=eir[p+2u+i];
            if(e->name_type==9u) break;
        }
        p+=n+1u;
    }
}
static inline void bp_add_eir(BpLog *l,uint32_t ms,uint32_t kind,uint32_t value,const uint8_t *addr,uint8_t rssi,uint8_t format,const uint8_t *eir) {
    uint32_t n=bp_load(&l->count); unsigned i; BpEvent *e;
    if (n>=BP_EVENTS || (kind==BP_FOUND && n>=BP_EVENTS-BP_CONTROL_RESERVE)) { bp_store(&l->dropped,bp_load(&l->dropped)+1u); return; }
    e=&l->e[n]; e->ms=ms; e->kind=kind; e->value=value; e->rssi=rssi; e->format=format;
    for (i=0;i<6;i++) e->addr[i]=addr?addr[i]:0;
    bp_parse_name(e,eir);
    bp_store(&l->count,n+1u);
}
static inline void bp_add(BpLog *l,uint32_t ms,uint32_t kind,uint32_t value,const uint8_t *addr,uint8_t rssi,uint8_t format) { bp_add_eir(l,ms,kind,value,addr,rssi,format,0); }
static inline int bp_allowed(uint32_t phase,uint32_t cmd) {
    return (phase==BP_NEW && cmd==BP_CMD_REGISTER) || (phase==BP_READY && cmd==BP_CMD_SCAN) || (phase==BP_SCANNING && cmd==BP_CMD_CANCEL);
}
static inline uint32_t bp_count_devices(const BpLog *l,uint32_t n) {
    uint32_t i,j,total=0; unsigned k;
    if(n>BP_EVENTS) n=BP_EVENTS;
    for(i=0;i<n;i++) if(l->e[i].kind==BP_FOUND) {
        for(j=0;j<i;j++) if(l->e[j].kind==BP_FOUND) {
            for(k=0;k<6 && l->e[i].addr[k]==l->e[j].addr[k];k++) {}
            if(k==6) break;
        }
        if(j==i) total++;
    }
    return total;
}
typedef char bp_slot_mapping[(BP_SLOT_FLASH-0x0c2b8d1cu==BP_SLOT_ADDR)?1:-1];
#endif
