#ifndef FIT3_WA_HANDOFF_H
#define FIT3_WA_HANDOFF_H
/* Reset-zeroed mailbox shared by a notification action and the WhatsApp viewer.
   The final 16 bytes of the free-flash data initializer map to this RAM span.
   The package builder must ensure that the initializer remains all zero. */
#include <stdint.h>
#define WA_HOOK_SITE 0x2c1d17f2u
#define WA_CODE_START 0x2c3a0524u
#define WA_CODE_END 0x2c3af900u
#define WA_CAP_MAGIC 0x32434157u /* WAC2: includes the independent arm gate */
#define WA_CAP_CHECK 0xcdbcbea8u /* complement of WAC2 */
#define WA_ARM_FLASH 0x2c3af8fcu
#define WA_ARM_ADDR 0x200f6be0
#define WA_ARM_MAGIC 0x57414732
#define WA_HANDOFF_FLASH 0x2c3af910u
#define WA_HANDOFF_ADDR  0x200f6bf4u
#define WA_HANDOFF_MAGIC 0x31484157u /* WAH1 */
#define WA_HANDOFF_TTL_MS 10000u

typedef struct { volatile uint32_t magic, group, seq, tick; } WaHandoff;
typedef char wa_handoff_size_check[sizeof(WaHandoff)==16 ? 1 : -1];
typedef char wa_handoff_addr_check[WA_HANDOFF_FLASH-0x0c2b8d1cu==WA_HANDOFF_ADDR ? 1 : -1];
/* Decode only Thumb BL and validate the destination before reading its signature. */
static __attribute__((unused)) uint32_t wa_handoff_target(uint16_t a, uint16_t b) {
    uint32_t s, j1, j2, i1, i2, off, target;
    if ((a&0xf800u)!=0xf000u || (b&0xd000u)!=0xd000u) return 0;
    s=(a>>10)&1u; j1=(b>>13)&1u; j2=(b>>11)&1u;
    i1=(~(j1^s))&1u; i2=(~(j2^s))&1u;
    off=(s<<24)|(i1<<23)|(i2<<22)|((uint32_t)(a&0x3ffu)<<12)|((uint32_t)(b&0x7ffu)<<1);
    if (s) off|=0xfe000000u;
    target=WA_HOOK_SITE+4u+off;
    return target>=WA_CODE_START+8u && target<WA_CODE_END && !(target&3u) ? target : 0;
}
static __attribute__((unused)) int wa_handoff_signature(const volatile uint32_t *cap) {
    return cap[0]==WA_CAP_MAGIC && cap[1]==WA_CAP_CHECK;
}
static __attribute__((unused)) int wa_handoff_capable(void) {
    const volatile uint16_t *site=(const volatile uint16_t *)WA_HOOK_SITE;
    uint32_t target=wa_handoff_target(site[0],site[1]);
    return target && wa_handoff_signature((const volatile uint32_t *)(uintptr_t)(target-8u));
}
static __attribute__((unused)) void wa_handoff_put(WaHandoff *m, uint32_t group, uint32_t seq, uint32_t now) {
    m->magic=0; __asm__ volatile("" ::: "memory");
    m->group=group; m->seq=seq; m->tick=now;
    __asm__ volatile("" ::: "memory"); m->magic=WA_HANDOFF_MAGIC;
}
/* Only touch a recognized entry; consume even when stale. Unsigned subtraction handles tick wrap. */
static __attribute__((unused)) int wa_handoff_take(WaHandoff *m, uint32_t now, uint32_t *group, uint32_t *seq) {
    uint32_t magic=m->magic, g=m->group, s=m->seq, t=m->tick;
    if (magic!=WA_HANDOFF_MAGIC) return 0;
    m->magic=0; __asm__ volatile("" ::: "memory");
    if (now-t>WA_HANDOFF_TTL_MS) return 0;
    *group=g; *seq=s; return 1;
}
#endif
