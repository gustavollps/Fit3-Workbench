#include <jni.h>
#include <stdlib.h>
#include "sbc.h"

JNIEXPORT jlong JNICALL Java_dev_fit3_home_MusicEncoder_create(JNIEnv *e, jobject self) {
    (void)e; (void)self; return (jlong)(uintptr_t)calloc(1, sizeof(sbc_t));
}
JNIEXPORT void JNICALL Java_dev_fit3_home_MusicEncoder_destroy(JNIEnv *e, jobject self, jlong handle) {
    (void)e; (void)self; free((void *)(uintptr_t)handle);
}
JNIEXPORT jbyteArray JNICALL Java_dev_fit3_home_MusicEncoder_encode(JNIEnv *e, jobject self, jlong handle, jshortArray samples) {
    (void)self;
    if (!handle || !samples || (*e)->GetArrayLength(e, samples) != 256) return NULL;
    jshort pcm[256]; unsigned char out[128];
    (*e)->GetShortArrayRegion(e, samples, 0, 256, pcm);
    const struct sbc_frame f = { .freq=SBC_FREQ_44K1, .mode=SBC_MODE_JOINT_STEREO, .bam=SBC_BAM_LOUDNESS, .nblocks=16, .nsubbands=8, .bitpool=35 };
    unsigned len = sbc_get_frame_size(&f);
    if (len > sizeof out || sbc_encode((sbc_t *)(uintptr_t)handle, pcm, 2, pcm + 1, 2, &f, out, sizeof out) || out[0] != 0x9c || out[1] != 0xbd || out[2] != 35) return NULL;
    jbyteArray bytes=(*e)->NewByteArray(e, len);
    if (bytes) (*e)->SetByteArrayRegion(e, bytes, 0, len, (jbyte *)out);
    return bytes;
}
