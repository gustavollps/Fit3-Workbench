/* Host test of watch/photocfg.h: cc -std=c99 -Wall -Wextra -Werror */
#include <assert.h>
#include "../photocfg.h"

int main(void) {
    unsigned char b[PC_BYTES]; unsigned t = 9, r = 9;
    pc_encode(b, 3, 2); assert(pc_parse(b, PC_BYTES, 4, &t, &r) && t == 3 && r == 2);
    t = r = 9; pc_encode(b, 0, 0); assert(pc_parse(b, PC_BYTES, 4, &t, &r) && t == 0 && r == 0);
    t = r = 9; pc_encode(b, 4, 0); assert(!pc_parse(b, PC_BYTES, 4, &t, &r) && t == 9 && r == 9);   /* timer out of range */
    pc_encode(b, 1, 4); assert(!pc_parse(b, PC_BYTES, 4, &t, &r));                                    /* size choice out of range */
    pc_encode(b, 1, 1); b[0] = 'X'; assert(!pc_parse(b, PC_BYTES, 4, &t, &r));
    pc_encode(b, 1, 1); assert(!pc_parse(b, PC_BYTES - 1u, 4, &t, &r) && !pc_parse(b, PC_BYTES + 1u, 4, &t, &r));
    return 0;
}
