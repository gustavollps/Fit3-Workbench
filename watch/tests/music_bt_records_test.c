#include <assert.h>
#include <string.h>
#include "../music_bt_records.h"
int main(void) {
    BpLog log={0}; BpEvent e={0},out={0}; volatile uint32_t seq=0,gen=1; unsigned scan;
    e.kind=BP_FOUND; e.addr[0]=42; e.name_len=1; e.name[0]='A';
    for(scan=1;scan<1000;scan++) {
        bp_store(&seq,2*scan-1); bp_store(&log.count,0); bp_store(&gen,scan);
        assert(!mdr_event(&log,&seq,&gen,0,&out,scan));
        e.value=scan; mdr_write(&log.e[0],&e); bp_store(&log.count,1);
        assert(!mdr_event(&log,&seq,&gen,0,&out,scan));
        bp_store(&seq,2*scan);
        assert(mdr_event(&log,&seq,&gen,0,&out,scan));
        assert(!memcmp(&e,&out,sizeof e));
        assert(!mdr_event(&log,&seq,&gen,0,&out,scan-1));
        assert(!mdr_event(&log,&seq,&gen,1,&out,scan));
        assert(!mdr_event(&log,&seq,&gen,BP_EVENTS,&out,scan));
    }
    return 0;
}
