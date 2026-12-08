/* Host test of camremote.h: the topic-6 messages read as the stock Camera Remote handler (0x2c2043c4) reads them, and the timer table. */
#include <assert.h>
#include "../camremote.h"

static cr_u32 ev(cr_u8 m0, cr_u8 m1, cr_u32 *phone, cr_u32 *ack, cr_u32 launching) { cr_u8 m[2] = { m0, m1 }; return cr_decode(m, phone, ack, launching); }
int main(void) {
    cr_u32 phone = 0, ack = 9;
    assert(cr_timer_s(0) == 0 && cr_timer_s(1) == 3 && cr_timer_s(2) == 5 && cr_timer_s(3) == 10 && cr_timer_s(CR_TIMER_DEFAULT) == 3);
    /* the launch answer (PROTO_CAM 01 03 v -> m0 = v << 3): 1 ready, 0 and 2 failed */
    assert(ev(0x08, 0, &phone, &ack, 1) == CR_EV_READY && ack == CR_ACK_NONE);
    assert(ev(0x00, 0, &phone, &ack, 1) == CR_EV_FAILED && ev(0x10, 0, &phone, &ack, 1) == CR_EV_FAILED);
    assert(ev(0x18, 0, &phone, &ack, 1) == CR_EV_NONE);
    /* messages 0x0b..0x0d: ready (or nothing) with the stock acknowledgement */
    assert(ev(0, 1, &phone, &ack, 0) == CR_EV_READY && ack == CR_ACK_0E);
    assert(ev(0, 2, &phone, &ack, 0) == CR_EV_READY && ack == CR_ACK_0D);
    assert(ev(0, 3, &phone, &ack, 0) == CR_EV_NONE && ack == CR_ACK_0F);
    assert(ev(0, 4, &phone, &ack, 0) == CR_EV_NONE && ack == CR_ACK_NONE);       /* messages 7..9: ignored */
    /* camera closed on the phone (PROTO_CAM 03 02 0 -> m0 0x40): not while launching; 0x60 ignored */
    assert(ev(0x40, 0, &phone, &ack, 0) == CR_EV_CLOSED && ev(0x40, 0, &phone, &ack, 1) == CR_EV_NONE && ev(0x60, 0, &phone, &ack, 0) == CR_EV_NONE);
    /* phone state: 1 is remembered and changes nothing; 2 (phone locked) sticks until the next open */
    assert(ev(0x01, 0, &phone, &ack, 0) == CR_EV_NONE && phone == 1);
    assert(ev(0, 1, &phone, &ack, 0) == CR_EV_READY);
    assert(ev(0x02, 0, &phone, &ack, 0) == CR_EV_LOCKED && phone == 2);
    assert(ev(0, 1, &phone, &ack, 0) == CR_EV_LOCKED && ack == CR_ACK_NONE);
    assert(ev(0x01, 0, &phone, &ack, 0) == CR_EV_NONE && phone == 1);
    return 0;
}
