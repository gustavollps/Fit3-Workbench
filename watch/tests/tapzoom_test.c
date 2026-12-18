/* Host test of tapzoom.h: single and double tap timing, drags and the double-tap zoom target. */
#include <assert.h>
#include "../tapzoom.h"

int main(void) {
    TapState s = {0, 0};
    assert(!tz_tap(&s, 1000));                     /* first tap */
    assert(tz_tap(&s, 1000 + TZ_DTAP_MS));         /* the window is inclusive */
    assert(!tz_tap(&s, 1100));                     /* a double tap clears the state: the third tap starts over */
    assert(tz_tap(&s, 1200));
    assert(!tz_tap(&s, 5000)); assert(!tz_tap(&s, 5000 + TZ_DTAP_MS + 1u));   /* too slow: only a new first tap */
    assert(tz_tap(&s, 5000 + TZ_DTAP_MS + 100u));
    assert(!tz_tap(&s, 7000)); tz_break(&s); assert(!tz_tap(&s, 7100));       /* a drag between breaks the pair */
    s.n = 0; s.t = 0xfffffff0u; assert(!tz_tap(&s, 0xfffffff0u)); assert(tz_tap(&s, 0x10u));   /* tick wrap-around */
    assert(tz_target(1, 4) == 4 && tz_target(2, 4) == 4 && tz_target(4, 4) == 1);
    assert(!tz_drag(0, 0) && !tz_drag(12, 0) && !tz_drag(-6, 6) && tz_drag(13, 0) && tz_drag(-7, 6) && tz_drag(0, -13));
    return 0;
}
