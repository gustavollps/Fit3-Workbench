#include <jni.h>
#include "opusenc.h"

JNIEXPORT jlong JNICALL Java_dev_fit3_home_MusicOpusEncoder_create(JNIEnv *e, jobject self, jint bitrate) {
    (void)e; (void)self; return (jlong)(uintptr_t)f3oe_create(bitrate);
}
JNIEXPORT void JNICALL Java_dev_fit3_home_MusicOpusEncoder_destroy(JNIEnv *e, jobject self, jlong handle) {
    (void)e; (void)self; f3oe_destroy((F3OpusEnc *)(uintptr_t)handle);
}
/* samples: 960 stereo frames interleaved (1920 floats, -1..1). Returns the packet (TOC byte first) or null. */
JNIEXPORT jbyteArray JNICALL Java_dev_fit3_home_MusicOpusEncoder_encode(JNIEnv *e, jobject self, jlong handle, jfloatArray samples) {
    (void)self;
    if (!handle || !samples || (*e)->GetArrayLength(e, samples) != F3OE_FRAME * 2) return NULL;
    jfloat pcm[F3OE_FRAME * 2]; uint8_t out[F3OE_PKT_MAX];
    (*e)->GetFloatArrayRegion(e, samples, 0, F3OE_FRAME * 2, pcm);
    int n = f3oe_encode((F3OpusEnc *)(uintptr_t)handle, pcm, out);
    if (n < 2) return NULL;
    jbyteArray bytes = (*e)->NewByteArray(e, n);
    if (bytes) (*e)->SetByteArrayRegion(e, bytes, 0, n, (jbyte *)out);
    return bytes;
}
