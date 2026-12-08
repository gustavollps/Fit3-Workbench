#include <assert.h>
#include <stdio.h>
static unsigned int read_word(unsigned int a);
#define STEP_READ_WORD(a) read_word(a)
#include "../step_observe.h"
static unsigned int bad, topic = STEP_RECORD, n, count = 1234, unstable, topic_changes;
static unsigned int read_word(unsigned int a) {
    if (a == bad) return 0;
    switch (a) {
    case 0x2c08005c: return 0x2c3a03a4;
    case 0x2c080060: return 0x200e7688;
    case 0x2c080064: return 0x200fe2dc;
    case 0x2c0cb8a8: return 0x4604b5f8;
    case 0x2c0cb8ac: return 0x460d4616;
    case 0x2c0cb860: return 0x4605b5f8;
    case 0x2c3b08dc: return STEP_RECORD;
    case STEP_TOPIC: return topic_changes && ++n > 1 ? 0 : topic;
    case STEP_RECORD + 4: return unstable ? count++ : count;
    default: assert(!"unexpected address"); return 0;
    }
}
int main(void) {
    const unsigned int guards[] = {0x2c08005c,0x2c080060,0x2c080064,0x2c0cb8a8,0x2c0cb8ac,0x2c0cb860,0x2c3b08dc};
    unsigned int out = 99;
    assert(step_observe(&out) == STEP_OK && out == 1234);
    for (unsigned i = 0; i < sizeof(guards)/sizeof(guards[0]); i++) {
        bad = guards[i]; out = 99; assert(step_observe(&out) == STEP_UNSUPPORTED && out == 99);
    }
    bad = 0; topic = 0; assert(step_observe(&out) == STEP_NO_RECORD && out == 99);
    topic = STEP_RECORD; unstable = 1; assert(step_observe(&out) == STEP_UNSTABLE && out == 99);
    unstable = 0; topic_changes = 1; n = 0; assert(step_observe(&out) == STEP_UNSTABLE && out == 99);
    puts("step observation: stable, seven firmware guards, unavailable and racing records passed");
}
