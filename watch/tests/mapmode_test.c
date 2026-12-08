#include <assert.h>
#include "../mapmode.h"

int main(void) {
    uint32_t idle;
    /* no music: always full */
    for (idle = 0; idle <= 100000u; idle += 500u) assert(mm_full(0, 1, idle));
    /* music: full for the hold after a touch, then route only, however long it sits */
    assert(mm_full(1, 1, 0) && mm_full(1, 1, MM_HOLD_MS - 1u));
    assert(!mm_full(1, 1, MM_HOLD_MS) && !mm_full(1, 1, 4000000000u));
    assert(mm_full(1, 0, MM_HOLD_MS) && mm_full(1, 0, 4000000000u));
    return 0;
}
