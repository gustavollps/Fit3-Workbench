/* Maker edition: in-process smoke test of Unicorn on a Cortex-M4. Code runs from RAM at 0x20000000 (0x40000000 is the M-class peripheral region, not executable). */
#include <jni.h>
#include <stdio.h>
#include <time.h>
#include <unicorn/unicorn.h>

JNIEXPORT jstring JNICALL Java_dev_fit3_home_NativeMaker_selfTest(JNIEnv *env, jclass cls) {
    static const unsigned char code[] = {0x01, 0x30, 0x88, 0x42, 0xfc, 0xd1, 0x00, 0xbe}; /* adds r0,#1; cmp r0,r1; bne; bkpt */
    char out[256]; uc_engine *uc; uc_err err;
    err = uc_open(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS, &uc);
    if (err) { snprintf(out, sizeof out, "uc_open failed: %s", uc_strerror(err)); return (*env)->NewStringUTF(env, out); }
    uc_ctl_set_cpu_model(uc, UC_CPU_ARM_CORTEX_M4);
    uc_mem_map(uc, 0x20000000, 0x1000, UC_PROT_ALL);
    uc_mem_write(uc, 0x20000000, code, sizeof code);
    uint32_t sp = 0x20000800, r0 = 0, r1 = 50000000;
    uc_reg_write(uc, UC_ARM_REG_SP, &sp); uc_reg_write(uc, UC_ARM_REG_R0, &r0); uc_reg_write(uc, UC_ARM_REG_R1, &r1);
    struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
    err = uc_emu_start(uc, 0x20000001, 0x20000006, 0, 0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    uc_reg_read(uc, UC_ARM_REG_R0, &r0);
    double s = (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
    snprintf(out, sizeof out, "emu_start=%s r0=%u time=%.2fs ~%.0f MIPS", uc_strerror(err), r0, s, 3.0 * r0 / s / 1e6);
    uc_close(uc);
    return (*env)->NewStringUTF(env, out);
}
