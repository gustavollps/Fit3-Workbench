/* Emulator-only research candidate. This is NOT a validated or installable reader.
 * The fake RTOS in capture_step_counter.py supplies zero-on-success semantics;
 * the real ROM mutex ABI, pointer lifecycle and concurrent writers are unknown. */
typedef unsigned int u32;
#define TOPIC ((volatile u32 *)0x200f7bc0u)
#define OS ((volatile u32 *)0x200f7320u)
#define EXPECTED_DATA 0x3ce7d1ecu
__attribute__((section(".text.probe"))) int step_probe(u32 *out) {
    u32 mutex, data;
    int (*take)(u32, u32); int (*give)(u32);
    if (!out) return 0;
    mutex = TOPIC[2];
    /* Range/alignment are necessary conditions, not a proof of a live mutex. */
    if (mutex < 0x20000000u || mutex > 0x207ffffcu || (mutex & 3u)) return 0;
    if (TOPIC[0] != EXPECTED_DATA) return 0;
    take = (int (*)(u32, u32))OS[0x44 / 4];
    give = (int (*)(u32))OS[0x48 / 4];
    if (!take || !give || take(mutex, 0) != 0) return 0;
    data = TOPIC[0];
    if (data != EXPECTED_DATA) { give(mutex); return 0; }
    *out = *(volatile u32 *)(data + 4u);
    give(mutex);
    return 1;
}
