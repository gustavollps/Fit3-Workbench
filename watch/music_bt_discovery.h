#ifndef MUSIC_BT_DISCOVERY_H
#define MUSIC_BT_DISCOVERY_H
#include "btprobe.h"
#include "music_bt_records.h"
#define BP_LIST 0x2012d5c8u
#define BP_INIT_FLAG 0x2012d53cu
#define BP_ADAPTER_TABLE 0x2012d438u
#define BP_GLOBAL_CB 0x2012d154u
#define BP_STOCK_CB 0x0c265225u
#define BP_STOCK_ADAPTER 0x0c22b1e9u
#define BP_ADAPTER_MASK 1u
#define BP_LIST_MASK 6u /* completion and cancel only; result uses normalized adapter event */
#define BP_FOUND_EVT 0x100au
#define BP_LINKED 0x2c0e6ef4u
#define BP_LIST_INIT 0x2c264fb4u
#define BP_LIST_REGISTER 0x2c264d88u
#define BP_LIST_MASK_SET 0x2c264df8u
#define BP_ADAPTER_REGISTER 0x2c264a78u
#define BP_HCI_ALLOC 0x2c253f48u
#define BP_HCI_RESERVE 0x2c2506f8u
#define BP_HCI_SUBMIT 0x2c254024u
#define BP_BARRIER() __sync_synchronize()

/* All callable addresses and the two stock dispatchers have guards from archived main.bin. */
static const FwFn bp_guards[] = {
    {BP_LIST_INIT,0xe9c02300u,0x47703300u}, {BP_LIST_REGISTER,0x4c16b538u,0x68234605u},
    {BP_LIST_MASK_SET,0x6101b110u,0x47702000u}, {BP_ADAPTER_REGISTER,0xb5304b0bu,0x7580f503u},
    {BP_HCI_ALLOC,0x41f0e92du,0xf106460eu}, {BP_HCI_RESERVE,0x89438902u,0x44134411u},
    {BP_HCI_SUBMIT,0x41f0e92du,0x46f0b082u}, {0x2c2339e8u,0x461cb5f7u,0x46074b11u},
    {0x2c265224u,0x4a96b5f0u,0xab09b095u}, {0x2c265044u,0xe92d460bu,0x46804ff0u},
    {0x2c264ab0u,0x47f0e92du,0xf4014688u}, {0x2c26513cu,0xf8ad79a2u,0xf88d7014u},
    {0x2c26515cu,0x9307aa03u,0xfca6f7ffu}, {0x2c265b84u,0x4d4b2103u,0x682b7826u},
    {0x2c265bd4u,0x2102bbddu,0x78664d36u}, {0x2c25c924u,0x4b05b570u,0xb08a7802u},
    {0x2c25cec4u,0xf88d6ddbu,0xf88d1008u}, {0x2c259b3cu,0x4a11b500u,0xb0857803u}, {BP_LINKED,0x78184b01u,0xbf004770u},
    {0x2c288ef4u,0xf035b508u,0xf44ff89fu}
};
static unsigned bp_guard_error(void) {
    unsigned i;
    for(i=0;i<sizeof(bp_guards)/sizeof(bp_guards[0]);i++) {
        const volatile u32 *p=(const volatile u32 *)bp_guards[i].addr;
        if(p[0]!=bp_guards[i].w0 || p[1]!=bp_guards[i].w1) return i+1u;
    }
    if(*(const volatile u32 *)BP_SLOT_FLASH!=0) return 90;
    if(!(
        *(const volatile u32 *)0x2c08005cu==0x2c3a03a4u &&
        *(const volatile u32 *)0x2c080060u==0x200e7688u &&
        *(const volatile u32 *)0x2c080064u==0x200fe2dcu &&
        *(const volatile u32 *)0x2c264de4u==BP_INIT_FLAG &&
        *(const volatile u32 *)0x2c264de8u==BP_LIST &&
        *(const volatile u32 *)0x2c264aa8u==BP_ADAPTER_TABLE &&
        *(const volatile u32 *)0x2c259174u==BP_GLOBAL_CB-0x5cu &&
        *(const volatile u32 *)0x2c264af8u==BP_ADAPTER_TABLE+4u)) return 91;
    return 0;
}
static int bp_guard(void) { return bp_guard_error()==0; }

typedef struct { u32 next,prev,unknown; void (*cb)(const u8 *); u32 mask; } BpListener;
typedef void (*BpAdapter)(const u8 *,u32,const u8 *);
typedef struct {
    u32 magic,abi,size; void *image; u32 image_size,reloc_len,app_off;
    BpListener listener;
    volatile uint32_t phase,pending,pending_since,t0,phone_before,phone_after;
    BpLog log;
    volatile uint32_t sequence,generation;
} BpResident;
typedef char bp_listener_layout[(sizeof(BpListener)==20 && __builtin_offsetof(BpListener,cb)==12 && __builtin_offsetof(BpListener,mask)==16)?1:-1];

static int bp_heap(u32 p,u32 n) { return !(p&7u) && p>=MSV_HEAP_LO && n<=MSV_HEAP_HI-MSV_HEAP_LO && p<=MSV_HEAP_HI-n; }
static int bp_ram(u32 p,u32 n) {
    return !(p&3u) && ((p>=0x20000000u && p<=0x20140000u-n) || (p>=MSV_HEAP_LO && p<=MSV_HEAP_HI-n));
}
#define MDB_MAGIC 0x3144424du
static BpResident *bp_get(void) {
    u32 p=bp_load((const volatile uint32_t *)BP_SLOT_ADDR); BpResident *r;
    if(!bp_heap(p,sizeof(BpResident))) return 0;
    r=(BpResident *)p;
    return r->magic==MDB_MAGIC && r->abi==BP_ABI && r->size==sizeof(*r)?r:0;
}
/* BT thread is the sole writer. Atomic bytes make snapshots data-race free,
 * including across scan resets. Readers never spin or block the BT thread. */
static void mdb_add(BpResident *r,u32 kind,u32 value,const u8 *addr,u8 rssi,u8 format,const u8 *eir) {
    BpEvent e; unsigned i; uint32_t n=bp_load(&r->log.count),seq=bp_load(&r->sequence);
    __atomic_store_n(&r->sequence,seq+1u,__ATOMIC_SEQ_CST);
    if(n>=BP_EVENTS || (kind==BP_FOUND && n>=BP_EVENTS-BP_CONTROL_RESERVE)) {
        bp_store(&r->log.dropped,bp_load(&r->log.dropped)+1u);
    } else {
        fill8(&e,0,sizeof e); e.ms=lv_tick_get(); e.kind=kind; e.value=value; e.rssi=rssi; e.format=format;
        for(i=0;i<6;i++) e.addr[i]=addr?addr[i]:0;
        bp_parse_name(&e,eir);
        mdr_write(&r->log.e[n],&e);
        bp_store(&r->log.count,n+1u);
    }
    bp_store(&r->sequence,seq+2u);
}
static void bp_event(BpResident *r,u32 kind,u32 v,const u8 *a,u8 rssi) { mdb_add(r,kind,v,a,rssi,0,0); }
static uint32_t mdb_generation(const BpResident *r) { return bp_load(&r->generation); }
static uint32_t mdb_count(const BpResident *r) { return bp_load(&r->log.count); }
static int mdb_event(const BpResident *r,unsigned index,BpEvent *out,uint32_t generation) {
    return mdr_event(&r->log,&r->sequence,&r->generation,index,out,generation);
}
static void mdb_reset(BpResident *r) {
    uint32_t seq=bp_load(&r->sequence);
    __atomic_store_n(&r->sequence,seq+1u,__ATOMIC_SEQ_CST);
    bp_store(&r->log.count,0); bp_store(&r->log.dropped,0);
    bp_store(&r->generation,mdb_generation(r)+1u);
    bp_store(&r->sequence,seq+2u);
}
static int bp_active(BpResident *r) {
    u32 p=bp_load(&r->phase); return p==BP_SCANNING || p==BP_CANCELLING;
}
/* Stock normalized adapter dispatcher (0x2c264ab0) invokes cb(p1,0x100a,p3).
 * The stock adapter's 0x100a handler reads p3[0..5]. Ignore all other events. */
static void bp_adapter(const u8 *p1,u32 event,const u8 *p3) {
    BpResident *r; u32 cod;
    if(event!=BP_FOUND_EVT || !p1 || !p3) return;
    r=bp_get(); if(!r || !bp_active(r)) return;
    /* 0x2c26513c..0x2c265160 builds p3 on the stack: addr at +0,
     * RSSI at +7 and class-of-device (24 bits) at +12. p1[0x101]
     * is the parser's type (0 ordinary, 1 RSSI, 2 EIR). */
    cod=(u32)p3[12]|((u32)p3[13]<<8)|((u32)p3[14]<<16);
    mdb_add(r,BP_FOUND,cod,p3,p3[7],p1[0x101],p1[0x101]==2?p1+17:0);
}
/* The list dispatcher initializes the code and a second byte for events 2/3.
 * For event 2 the upstream HCI dispatcher copies controller status to byte 0
 * and clears byte 1, but 0x2c265bda reads byte 1: do NOT interpret it as HCI
 * success. Event 3 is emitted only for successful HCI Cancel. */
static void bp_listener(const u8 *ev) {
    BpResident *r;
    if(!ev || (ev[0]!=2 && ev[0]!=3)) return;
    r=bp_get(); if(!r || !bp_active(r)) return;
    bp_event(r,ev[0]==2?BP_COMPLETE:BP_CANCELLED,ev[1],0,0);
    bp_store(&r->phone_after,F(BP_LINKED,u32,(void))()!=0);
    bp_store(&r->phase,BP_DONE);
}
/* Fail closed if the list is not initialized, malformed, or unexpectedly large.
 * Invoked only in the BT thread, before stock registration is allowed to run. */
static int bp_list_ok(void) {
    u32 p=BP_LIST,prev=*(const volatile u32 *)(BP_LIST+4u),first=p; unsigned i;
    for(i=0;i<32;i++) {
        u32 n,back;
        if(!bp_ram(p,8) || !bp_ram(prev,8)) return 0;
        n=*(const volatile u32 *)p; back=*(const volatile u32 *)(p+4u);
        if(back!=prev || *(const volatile u32 *)prev!=p || !bp_ram(n,8)) return 0;
        if(n==first) return p==*(const volatile u32 *)(first+4u);
        prev=p; p=n;
    }
    return 0;
}
static int bp_adapter_slot(u32 fn) {
    const volatile u32 *t=(const volatile u32 *)BP_ADAPTER_TABLE; unsigned i;
    for(i=0;i<32;i++) if(t[i*2u]==fn) return (int)i;
    return -1;
}
static int bp_register(BpResident *r) {
    const volatile u32 *t=(const volatile u32 *)BP_ADAPTER_TABLE; int k;
    if(!bp_guard() || *(const volatile u32 *)BP_GLOBAL_CB!=BP_STOCK_CB ||
       *(const volatile u32 *)BP_INIT_FLAG!=1u || !bp_list_ok()) return 10;
    k=bp_adapter_slot(BP_STOCK_ADAPTER);
    if(k<0 || !(t[(unsigned)k*2u+1u]&BP_ADAPTER_MASK) || bp_adapter_slot(0)<0) return 11;
    F(BP_LIST_INIT,void,(BpListener *))(&r->listener);
    r->listener.cb=bp_listener;
    if(F(BP_LIST_REGISTER,u32,(BpListener *))(&r->listener)!=0) return 12;
    if(F(BP_LIST_MASK_SET,u32,(BpListener *,u32))(&r->listener,BP_LIST_MASK)!=0) return 13;
    F(BP_ADAPTER_REGISTER,void,(BpAdapter,u32))(bp_adapter,BP_ADAPTER_MASK);
    k=bp_adapter_slot((u32)bp_adapter);
    if(k<0 || t[(unsigned)k*2u+1u]!=BP_ADAPTER_MASK) return 14;
    return 0;
}
static u32 bp_hci(u32 opcode,const u8 *data,u32 n) {
    void *pkt=F(BP_HCI_ALLOC,void *,(u32,u32,u32))(opcode,n,0);
    if(!pkt) return 0x100u; /* allocation failed; no command sent */
    if(n) {
        u8 *dst=F(BP_HCI_RESERVE,u8 *,(void *,u16))(pkt,(u16)n);
        mcopy(dst,data,n);
    }
    /* Stock submit owns/frees the packet on success AND failure. */
    return F(BP_HCI_SUBMIT,u32,(void *))(pkt);
}
static void bp_bt(u32 arg,u32 cmd,u32 a2,u32 a3) {
    BpResident *r=bp_get(); u32 v; (void)a2; (void)a3;
    if(!r || (u32)r!=arg) return;
    if(!(bp_allowed(bp_load(&r->phase),cmd) || (cmd==BP_CMD_SCAN && bp_load(&r->phase)==BP_DONE))) { bp_event(r,BP_REFUSED,cmd,0,0); goto done; }
    if(cmd==BP_CMD_REGISTER) {
        v=(u32)bp_register(r); bp_event(r,BP_REG,v,0,0);
        bp_store(&r->phase,v?BP_FAILED:BP_READY);
    } else if(cmd==BP_CMD_SCAN) {
        if(*(const volatile u32 *)BP_GLOBAL_CB!=BP_STOCK_CB) { bp_event(r,BP_REFUSED,20,0,0); bp_store(&r->phase,BP_FAILED); goto done; }
        mdb_reset(r);
        bp_store(&r->phone_before,F(BP_LINKED,u32,(void))()!=0);
        bp_store(&r->t0,lv_tick_get()); bp_store(&r->phase,BP_SCANNING);
        v=bp_hci(BP_INQUIRY_OPCODE,bp_inquiry,BP_INQUIRY_LEN);
        bp_event(r,BP_SUBMIT,v,0,0);
        if(v) bp_store(&r->phase,BP_FAILED);
    } else {
        bp_store(&r->phase,BP_CANCELLING); v=bp_hci(BP_CANCEL_OPCODE,0,0);
        bp_event(r,BP_CANCEL_SUBMIT,v,0,0);
        if(v) bp_store(&r->phase,BP_FAILED);
    }
 done:
    bp_store(&r->pending,0);
}


/* Call from the permanent Music image only. This slot is exclusive with the
 * diagnostic probe. The allocation and callbacks stay live until reboot. */
static BpResident *mdb_start(void) {
    BpResident *r; uint32_t expected=0;
    if(!bp_guard()) return 0;
    r=(BpResident *)app_malloc(sizeof(*r));
    if(!r || !bp_heap((u32)r,sizeof(*r))) { if(r) app_free(r); return 0; }
    fill8(r,0,sizeof(*r)); r->magic=MDB_MAGIC; r->abi=BP_ABI; r->size=sizeof(*r);
    if(!__atomic_compare_exchange_n((volatile uint32_t *)BP_SLOT_ADDR,&expected,(u32)r,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED)) { app_free(r); return 0; }
    bp_store(&r->pending_since,lv_tick_get()); bp_store(&r->pending,1);
    FW(bt_call_t,FW_CALL)((u32)r,BP_CMD_REGISTER,0,0,bp_bt);
    return r;
}
/* Queue one user-requested scan, reusing registration and bounded memory. */
static int mdb_scan(BpResident *r) {
    uint32_t expected=0;
    if(!r || (bp_load(&r->phase)!=BP_READY && bp_load(&r->phase)!=BP_DONE) || bp_load(&r->pending)) return 0;
    bp_store(&r->pending_since,lv_tick_get());
    if(!__atomic_compare_exchange_n(&r->pending,&expected,1,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return 0;
    FW(bt_call_t,FW_CALL)((u32)r,BP_CMD_SCAN,0,0,bp_bt);
    return 1;
}
static int mdb_cancel(BpResident *r) {
    uint32_t expected=0;
    if(!r || bp_load(&r->phase)!=BP_SCANNING || bp_load(&r->pending)) return 0;
    bp_store(&r->pending_since,lv_tick_get());
    if(!__atomic_compare_exchange_n(&r->pending,&expected,1,0,__ATOMIC_ACQ_REL,__ATOMIC_RELAXED)) return 0;
    FW(bt_call_t,FW_CALL)((u32)r,BP_CMD_CANCEL,0,0,bp_bt);
    return 1;
}
#endif
