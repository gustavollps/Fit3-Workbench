#ifndef MUSIC_BT_RECORDS_H
#define MUSIC_BT_RECORDS_H
#include "btprobe.h"
/* All record accesses use atomic bytes: no concurrent plain-copy data race. */
static inline void mdr_write(BpEvent *dst,const BpEvent *src) {
    unsigned i;
    for(i=0;i<sizeof(*src);i++) __atomic_store_n(((uint8_t *)dst)+i,((const uint8_t *)src)[i],__ATOMIC_RELAXED);
}
static inline int mdr_event(const BpLog *log,const volatile uint32_t *sequence,const volatile uint32_t *generation,unsigned index,BpEvent *out,uint32_t expected) {
    unsigned i; uint32_t seq=bp_load(sequence);
    if((seq&1u) || expected!=bp_load(generation) || index>=bp_load(&log->count) || index>=BP_EVENTS) return 0;
    for(i=0;i<sizeof(*out);i++) ((uint8_t *)out)[i]=__atomic_load_n(((const uint8_t *)&log->e[index])+i,__ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return seq==bp_load(sequence) && expected==bp_load(generation);
}
#endif
