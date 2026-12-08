/* Read-only AZA3 step observation. This is a diagnostic, not a synchronized
 * firmware API: repeated equal reads can still race a writer. No writes, locks,
 * subscriptions or dynamically selected addresses are used. */
#ifndef STEP_OBSERVE_H
#define STEP_OBSERVE_H

enum { STEP_UNSUPPORTED = 0, STEP_NO_RECORD = 1, STEP_UNSTABLE = 2, STEP_OK = 3 };
#define STEP_RECORD 0x3ce7d1ecu
#define STEP_TOPIC  0x200f7bc0u
#ifndef STEP_READ_WORD
#define STEP_READ_WORD(a) (*(volatile unsigned int *)(a))
#endif
static int step_observe(unsigned int *out) {
    unsigned int a, b, c;
    if (STEP_READ_WORD(0x2c08005cu) != 0x2c3a03a4u ||
        STEP_READ_WORD(0x2c080060u) != 0x200e7688u ||
        STEP_READ_WORD(0x2c080064u) != 0x200fe2dcu ||
        STEP_READ_WORD(0x2c0cb8a8u) != 0x4604b5f8u ||
        STEP_READ_WORD(0x2c0cb8acu) != 0x460d4616u ||
        STEP_READ_WORD(0x2c0cb860u) != 0x4605b5f8u ||
        STEP_READ_WORD(0x2c3b08dcu) != STEP_RECORD)
        return STEP_UNSUPPORTED;
    if (STEP_READ_WORD(STEP_TOPIC) != STEP_RECORD) return STEP_NO_RECORD;
    a = STEP_READ_WORD(STEP_RECORD + 4u);
    b = STEP_READ_WORD(STEP_RECORD + 4u);
    c = STEP_READ_WORD(STEP_RECORD + 4u);
    if (a != b || b != c || STEP_READ_WORD(STEP_TOPIC) != STEP_RECORD)
        return STEP_UNSTABLE;
    *out = a;
    return STEP_OK;
}
#endif
