/* Experimental notification action for the pinned AZA3 firmware. The patch is
   opt-in and must not be flashed without emulator and device lifecycle checks. */
#include "wa_handoff.h"
#define WA_ASM_STR_(x) #x
#define WA_ASM_STR(x) WA_ASM_STR_(x)
#define WA_GROUP_OFF 0x118u
#define WA_SEQ_OFF 0x124u
#define WA_PKG_OFF 0x524u
#define WA_TEXT_OFF 0x25au
#define WA_TEXT_END 0x47cu
#define WA_WM ((volatile u8 *)0x200fd404u)
typedef struct { u32 group, seq; } WaNativeContext;
static int wa_native_eq(const char *a, const char *b) {
    unsigned n; for (n=0;n<64 && a[n] && b[n] && a[n]==b[n];++n) {}
    return n<64 && a[n]==0 && b[n]==0;
}
/* Accept UTF-8 camera, camera-with-flash or framed-picture emoji. The real
   band record representation of the displayed photo icon is not yet verified. */
static int wa_native_has_photo_marker(const u8 *rec) {
    const u8 *s=rec+WA_TEXT_OFF; unsigned i;
    for (i=0;i+3<WA_TEXT_END-WA_TEXT_OFF && s[i];++i) {
        if (s[i]==0xf0 && s[i+1]==0x9f &&
            ((s[i+2]==0x93 && (s[i+3]==0xb7 || s[i+3]==0xb8)) ||
             (s[i+2]==0x96 && s[i+3]==0xbc))) return 1;
    }
    return 0;
}
/* A future viewer update can set this one-byte file to '1' to show the row
   for every WhatsApp record. Missing, malformed or other values keep the
   photo-marker-only default. Read at most two bytes and always close the file. */
static int wa_native_allow_all(void) {
    u8 mode[2]; i32 fd=f_open("/user/wa_filter.cfg","r"), n;
    if (fd<0) return 0;
    n=f_read(fd,mode,sizeof mode); f_close(fd);
    return n==1 && mode[0]=='1';
}
static u32 wa_native_u32(const u8 *p) { return (u32)p[0]|(u32)p[1]<<8|(u32)p[2]<<16|(u32)p[3]<<24; }
static void wa_native_click(lv_event_t *e) {
    WaNativeContext *c=(WaNativeContext *)lv_event_get_user_data(e); u32 code=lv_event_get_code(e); int i;
    if (code==EV_DELETE) { app_free(c); return; }
    if (code!=EV_CLICKED || WA_WM[0x2a] || F(0x2c224d90,u32,(void))()==HOST_ID) return;
    for (i=0;i<F3X_SLOTS;++i) {
        Inst *in=inst_scan(i); int match=in && wa_native_eq(in->name,"WhatsApp viewer");
        if (in) app_free(in);
        if (match) {
            host_register();
            wa_handoff_put((WaHandoff *)WA_HANDOFF_ADDR,c->group,c->seq,lv_tick_get());
            wm_open(2,HOST_ID,0x100+i,0xf);
            return;
        }
    }
}
/* Only WhatsApp records with a camera/picture emoji get the action. Literal
   emojis in ordinary message text are accepted false positives. */
__attribute__((used,noinline)) lv_obj_t *wa_native_add(lv_obj_t *last, lv_obj_t *parent, const u8 *rec) {
    WaNativeContext *c; lv_obj_t *row,*label; const char *pkg=(const char *)(rec+WA_PKG_OFF);
    if ((!wa_native_eq(pkg,"com.whatsapp") && !wa_native_eq(pkg,"com.whatsapp.w4b")) || (!wa_native_has_photo_marker(rec) && !wa_native_allow_all())) return last;
    c=(WaNativeContext *)app_malloc(sizeof *c); if (!c) return last;
    c->group=wa_native_u32(rec+WA_GROUP_OFF); c->seq=wa_native_u32(rec+WA_SEQ_OFF);
    row=F(0x2c1cffe4,lv_obj_t *,(lv_obj_t *,u32,lv_obj_t *,u32,u32,u32,u32))(parent,14,last,0,6,0x2c2ef9bcu,0);
    if (!row) { app_free(c); return last; }
    label=F(0x2c1cfe44,lv_obj_t *,(lv_obj_t *,u32,i32,u32,u32,u32,u32,u32))(row,200,-1,9,0,0,0,0x596);
    if (!label) { lv_obj_del(row); app_free(c); return last; }
    lv_label_set_text(label,"View Image");
    /* The label helper centers the original stock string; re-align after replacing it.
       Keep its stock action font and text styling. */
    F(0x2c277c80,void,(lv_obj_t *,u32,i32,i32))(label,9,0,0);
    lv_obj_add_event_cb(row,wa_native_click,0,c);
    return row;
}
/* Patch 0x2c1d17f2 (stock ldr r3,[pc,#204]; movs r6,#0). r0 is
   the last stock row, r4 the parent, and SP+8 the 0x568-byte record copy.
   Replay the two instructions after preserving the AAPCS callee-saved r4. */
__asm__(".section .text.entry.wa_native,\"ax\",%progbits\n"
        ".syntax unified\n.thumb\n.balign 4\n.word 0x32434157\n.word 0xcdbcbea8\n.global wa_native_hook\n.thumb_func\n"
        /* Preserve stock live registers while checking the independent reset-cleared flag.
           No function call occurs when disarmed. */
        "wa_native_hook:\n push.w {r0-r5,r12,lr}\n mrs r5,apsr\n ldr r3,=" WA_ASM_STR(WA_ARM_ADDR) "\n ldr r3,[r3]\n ldr r2,=" WA_ASM_STR(WA_ARM_MAGIC) "\n cmp r3,r2\n bne 2f\n"
        " msr apsr_nzcvq,r5\n pop.w {r0-r5,r12,lr}\n push {r4-r6,lr}\n mrs r5,apsr\n mov r1,r4\n add r2,sp,#24\n bl wa_native_add\n msr apsr_nzcvq,r5\n pop {r4-r6,lr}\n b 3f\n"
        "2: msr apsr_nzcvq,r5\n pop.w {r0-r5,r12,lr}\n3: ldr r3,1f\n movs r6,#0\n bx lr\n.balign 4\n1: .word 0x2c2f4e76\n.ltorg\n.text\n");
