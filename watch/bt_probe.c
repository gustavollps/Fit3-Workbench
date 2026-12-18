/* One scan per reboot. An experimental .f3x, not the Music player.
 * Register two native listeners in the BT thread. Never replace the global callback.
 * No unregistration ABI is established; use a verified resident image, never GUI code.
 * The normalized adapter payload contains address, class and RSSI; the source
 * structure also carries an inquiry format byte and an inline EIR buffer.
 * The probe sends HCI Inquiry/Inquiry Cancel only, never AT^/FI^ or pairing commands. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "btfw.h"
#include "musicsvc.h"
#include "btprobe.h"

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
} BpResident;
typedef char bp_listener_layout[(sizeof(BpListener)==20 && __builtin_offsetof(BpListener,cb)==12 && __builtin_offsetof(BpListener,mask)==16)?1:-1];
typedef char bp_resident_budget[(sizeof(BpResident)+BP_IMAGE_MAX+BP_RELOC_MAX<=16u*1024u)?1:-1];
#ifdef F3X_BUILD
extern const App f3x_app;
#endif
static int bp_heap(u32 p,u32 n) { return !(p&7u) && p>=MSV_HEAP_LO && n<=MSV_HEAP_HI-MSV_HEAP_LO && p<=MSV_HEAP_HI-n; }
static int bp_ram(u32 p,u32 n) {
    return !(p&3u) && ((p>=0x20000000u && p<=0x20140000u-n) || (p>=MSV_HEAP_LO && p<=MSV_HEAP_HI-n));
}
static BpResident *bp_get(void) {
    u32 p=bp_load((const volatile uint32_t *)BP_SLOT_ADDR); BpResident *r;
    if(!bp_heap(p,sizeof(BpResident))) return 0;
    r=(BpResident *)p;
    return r->magic==BP_MAGIC && r->abi==BP_ABI && r->size==sizeof(*r)?r:0;
}
static void bp_event(BpResident *r,u32 kind,u32 v,const u8 *a,u8 rssi) {
    bp_add(&r->log,lv_tick_get(),kind,v,a,rssi,0);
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
    bp_add_eir(&r->log,lv_tick_get(),BP_FOUND,cod,p3,p3[7],p1[0x101],p1[0x101]==2?p1+17:0);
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
    if(!bp_allowed(bp_load(&r->phase),cmd)) { bp_event(r,BP_REFUSED,cmd,0,0); goto done; }
    if(cmd==BP_CMD_REGISTER) {
        v=(u32)bp_register(r); bp_event(r,BP_REG,v,0,0);
        bp_store(&r->phase,v?BP_FAILED:BP_READY);
    } else if(cmd==BP_CMD_SCAN) {
        if(*(const volatile u32 *)BP_GLOBAL_CB!=BP_STOCK_CB) { bp_event(r,BP_REFUSED,20,0,0); bp_store(&r->phase,BP_FAILED); goto done; }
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

/* Match the installed image to this exact running build, as Music/Sets do. */
static int bp_read(i32 fd,void *p,u32 n) {
    u32 got=0; while(got<n) { i32 z=f_read(fd,(u8 *)p+got,n-got); if(z<=0 || (u32)z>n-got) return 0; got+=(u32)z; } return 1;
}
static int bp_name(const char *a,const char *b) {
    unsigned i; for(i=0;i<24;i++) { if(a[i]!=b[i]) return 0; if(!a[i]) return 1; } return 0;
}
static void *bp_copy(BpResident *r) {
#ifdef F3X_BUILD
    int slot;
    for(slot=0;slot<F3X_SLOTS;slot++) {
        char path[32],*q; F3xHeader h; u8 chunk[128],*img=0; u32 crc=0,left,run; i32 fd;
        q=put(path,"/user/hub/a"); q=putn(q,(u32)slot,2); put(q,".f3x");
        fd=f_open(path,"r"); if(fd<0) continue;
        if(!bp_read(fd,&h,sizeof h) || h.magic!=F3X_MAGIC || h.version!=1 || h.fw_id!=F3X_FW || h.flags!=0 || h.image_size<sizeof(App) || h.image_size>BP_IMAGE_MAX || (h.image_size&3u) || h.reloc_len>BP_RELOC_MAX || (h.app_off&3u) || h.app_off>h.image_size-sizeof(App) || !bp_name(h.name,f3x_app.name)) goto next;
        run=(u32)&f3x_app-h.app_off;
        if(!bp_heap(run,h.image_size)) goto next;
        for(left=F3X_ICON_SIZE;left;) { u32 n=left<sizeof chunk?left:(u32)sizeof chunk; if(!bp_read(fd,chunk,n)) goto next; crc=crc32_update(crc,chunk,n); left-=n; }
        img=(u8 *)app_malloc(h.image_size+h.reloc_len);
        if(!img || !bp_heap((u32)img,h.image_size+h.reloc_len)) goto next;
        if(!bp_read(fd,img,h.image_size+h.reloc_len)) goto next;
        crc=crc32_update(crc,img,h.image_size+h.reloc_len); if(crc!=h.crc) goto next;
        if(f3x_relocate(img,h.image_size,img+h.image_size,h.reloc_len,(u32)img-F3X_LINK_BASE)) goto next;
        if(!f3x_same_build((const u8 *)run,img,h.image_size,img+h.image_size,h.reloc_len,(u32)img-run)) goto next;
        f_close(fd); r->image_size=h.image_size; r->reloc_len=h.reloc_len; r->app_off=h.app_off; return img;
    next: f_close(fd); if(img) app_free(img);
    }
#else
    (void)r;
#endif
    return 0;
}
static int bp_same(BpResident *r) {
#ifdef F3X_BUILD
    u32 img=(u32)r->image,run=(u32)&f3x_app-r->app_off;
    return r->image_size>=sizeof(App) && r->image_size<=BP_IMAGE_MAX && !(r->image_size&3u) &&
        r->reloc_len<=BP_RELOC_MAX && !(r->app_off&3u) && r->app_off<=r->image_size-sizeof(App) &&
        bp_heap(img,r->image_size+r->reloc_len) && bp_heap(run,r->image_size) &&
        f3x_same_build((const u8 *)run,(const u8 *)img,r->image_size,(const u8 *)(img+r->image_size),r->reloc_len,img-run);
#else
    (void)r; return 0;
#endif
}
static BpResident *bp_attach(void) {
    BpResident *r;
    if(!bp_guard()) return 0;
    if(bp_load((const volatile uint32_t *)BP_SLOT_ADDR)) { r=bp_get(); return r && bp_same(r)?r:0; }
    r=(BpResident *)app_malloc(sizeof(*r));
    if(!r || !bp_heap((u32)r,sizeof(*r))) { if(r) app_free(r); return 0; }
    fill8(r,0,sizeof(*r)); r->image=bp_copy(r); if(!r->image) { app_free(r); return 0; }
    r->magic=BP_MAGIC; r->abi=BP_ABI; r->size=sizeof(*r); r->phone_before=r->phone_after=2;
    /* Nothing refers to GUI memory. Publish once; never free code or resident state before reset. */
    bp_store((volatile uint32_t *)BP_SLOT_ADDR,(u32)r);
    return r;
}
static void bp_post(BpResident *r,u32 cmd) {
#ifdef F3X_BUILD
    u32 run=(u32)&f3x_app-r->app_off,diff=(u32)r->image-run;
    if(!bp_allowed(bp_load(&r->phase),cmd) || bp_load(&r->pending)) return;
    bp_store(&r->pending_since,lv_tick_get()); bp_store(&r->pending,cmd);
    FW(bt_call_t,FW_CALL)((u32)r,cmd,0,0,(bt_fn_t)((u32)bp_bt+diff));
#else
    (void)r; (void)cmd;
#endif
}

/* GUI only. Write one bounded text snapshot on explicit Save. No NAND I/O in callbacks. */
typedef struct { BpResident *r; lv_obj_t *l[6],*b[4]; lv_timer_t *timer; char cache[6][TXT_MAX]; u32 opened; unsigned error; int saved; } BpUi;
static char *bp_hex(char *q,u8 v) {
    static const char h[]="0123456789ABCDEF"; *q++=h[v>>4]; *q++=h[v&15]; *q=0; return q;
}
static char *bp_addr(char *q,const u8 *a) {
    unsigned i; for(i=0;i<6;i++) { if(i) *q++=':'; q=bp_hex(q,a[i]); } return q;
}
static int bp_save(BpResident *r) {
    char *buf=(char *)app_malloc(BP_LOG_MAX),*q; u32 n,i,len,phase,t0; i32 fd; int ok=1;
    if(!buf) return 0;
    phase=bp_load(&r->phase); n=bp_load(&r->log.count); if(n>BP_EVENTS) { app_free(buf); return 0; }
    t0=bp_load(&r->t0); q=put(buf,"BDP1 phase="); q=putn(q,phase,1); q=put(q," pending="); q=putn(q,bp_load(&r->pending),1);
    q=put(q," start_ms="); q=putn(q,t0,1); q=put(q," snapshot_ms="); q=putn(q,lv_tick_get(),1);
    q=put(q," phone_before="); q=putn(q,bp_load(&r->phone_before),1); q=put(q," phone_after="); q=putn(q,bp_load(&r->phone_after),1);
    q=put(q," phone_now="); q=putn(q,F(BP_LINKED,u32,(void))()!=0,1);
    q=put(q," dropped="); q=putn(q,bp_load(&r->log.dropped),1); q=put(q,"\nms kind value raw_addr raw_rssi format name_type name_hex\n");
    for(i=0;i<n;i++) {
        const BpEvent *e=&r->log.e[i];
        unsigned j;
        if((u32)(q-buf)>BP_LOG_MAX-160u) { ok=0; break; }
        q=putn(q,e->ms,1); q=put(q," "); q=putn(q,e->kind,1); q=put(q," "); q=putn(q,e->value,1); q=put(q," ");
        q=bp_addr(q,e->addr); q=put(q," "); q=bp_hex(q,e->rssi); q=put(q," "); q=putn(q,e->format,1); q=put(q," "); q=putn(q,e->name_type,1); q=put(q," ");
        if(!e->name_len) *q++='-'; else for(j=0;j<e->name_len;j++) q=bp_hex(q,e->name[j]);
        q=put(q,"\n");
    }
    len=(u32)(q-buf); if(!ok) { app_free(buf); return 0; }
    fd=f_open(BP_PATH,"w"); if(fd<0) { app_free(buf); return 0; }
    for(i=0;i<len;) { u32 k=len-i>512u?512u:len-i; if(f_write(fd,buf+i,k)!=(i32)k) { ok=0; break; } i+=k; }
    f_close(fd); app_free(buf); return ok;
}
static void bp_show(BpUi *u) {
    BpResident *r=u->r; char b[TXT_MAX],*q; u32 n,phase,i; const char *status;
    if(!r) {
        if(u->error) { q=put(b,"Guard failed: "); putn(q,u->error,1); set_txt(u->l[0],u->cache[0],b); }
        else set_txt(u->l[0],u->cache[0],"Copy/slot failed: reboot");
        return;
    }
    phase=bp_load(&r->phase); n=bp_load(&r->log.count); if(n>BP_EVENTS) n=BP_EVENTS;
    status=phase==BP_NEW?"Not registered":phase==BP_READY?"Registered":phase==BP_SCANNING?"Scanning":phase==BP_CANCELLING?"Cancelling":phase==BP_DONE?"Finished":"Failed";
    if(bp_load(&r->pending)) status=lv_tick_get()-bp_load(&r->pending_since)>BP_TIMEOUT_MS?"Pending: save/reboot":"BT command pending";
    else if((phase==BP_SCANNING || phase==BP_CANCELLING) && lv_tick_get()-bp_load(&r->t0)>BP_TIMEOUT_MS) status="Timeout: save/reboot";
    set_txt(u->l[0],u->cache[0],status);
    q=put(b,"Devices "); q=putn(q,bp_count_devices(&r->log,n),1); q=put(q," / events "); putn(q,n,1); set_txt(u->l[1],u->cache[1],b);
    for(i=n;i>0;i--) if(r->log.e[i-1].kind==BP_FOUND) { bp_addr(b,r->log.e[i-1].addr); set_txt(u->l[2],u->cache[2],b); break; }
    if(n) { q=put(b,"Last "); q=putn(q,r->log.e[n-1].kind,1); q=put(q," rc "); putn(q,r->log.e[n-1].value,1); set_txt(u->l[3],u->cache[3],b); }
    set_txt(u->l[4],u->cache[4],F(BP_LINKED,u32,(void))()?"Phone linked":"Phone not linked");
    set_txt(u->l[5],u->cache[5],u->saved>0?"Log saved":u->saved<0?"Save failed":"Save log manually");
}
static void bp_tick(lv_timer_t *t) { bp_show((BpUi *)timer_user_data(t)); }
static void bp_click(lv_event_t *ev) {
    BpUi *u=(BpUi *)lv_event_get_user_data(ev); lv_obj_t *b=lv_event_get_target(ev); unsigned i;
    if(lv_event_get_code(ev)!=EV_CLICKED || !u->r || lv_tick_get()-u->opened<800u) return;
    for(i=0;i<4;i++) if(b==u->b[i]) break;
    if(i<3) { u->saved=0; bp_post(u->r,i+1u); }
    else if(i==3) u->saved=bp_save(u->r)?1:-1;
    bp_show(u);
}
static void *bp_create(lv_obj_t *root) {
    BpUi *u=(BpUi *)app_malloc(sizeof(*u)); unsigned i; static const char *const names[]={"Register","Scan","Cancel","Save"};
    if(!u) return 0;
    fill8(u,0,sizeof(*u)); u->opened=lv_tick_get();
    mk_text(root,0,6,256,FT_SMALL,C_WHITE,ALIGN_CENTER,"BT Discovery");
    for(i=0;i<6;i++) u->l[i]=mk_text(root,6,44+(i32)i*31,244,ROBOTO_MEDIUM(10),i==0?C_A:C_WHITE,ALIGN_LEFT,"-");
    /* No BT registration or scan on open. A failed guard leaves every action inert. */
    u->error=bp_guard_error();
    if(!u->error) u->r=bp_attach();
    for(i=0;i<4;i++) u->b[i]=mk_pill(root,6+(i32)(i%2)*124,238+(i32)(i/2)*65,120,names[i],0,bp_click,u);
    bp_show(u); u->timer=lv_timer_create(bp_tick,250,u); return u;
}
static int bp_back(void *p) { (void)p; return 0; }
static void bp_destroy(void *p) { BpUi *u=(BpUi *)p; if(!u) return; if(u->timer) lv_timer_del(u->timer); app_free(u); }
APP_EXPORT(bt_probe,"BT Discovery",0,bp_create,bp_back,bp_destroy)
