#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include "celt.h"

JNIEXPORT jlong JNICALL Java_dev_fit3_home_MusicPreview_00024Decoder_create(JNIEnv *env, jobject self) {
    (void)env; (void)self;
    CELTDecoder *dec = malloc((size_t)celt_decoder_get_size(2));
    if (!dec || celt_decoder_init(dec, 48000, 2) != OPUS_OK) { free(dec); return 0; }
    return (jlong)(uintptr_t)dec;
}
JNIEXPORT void JNICALL Java_dev_fit3_home_MusicPreview_00024Decoder_destroy(JNIEnv *env, jobject self, jlong handle) {
    (void)env; (void)self; free((void *)(uintptr_t)handle);
}
JNIEXPORT jshortArray JNICALL Java_dev_fit3_home_MusicPreview_00024Decoder_decode(JNIEnv *env, jobject self, jlong handle, jbyteArray packet) {
    (void)self;
    jsize n = (*env)->GetArrayLength(env, packet);
    if (!handle || n < 2 || n > 2000) return NULL;
    jbyte *bytes = (*env)->GetByteArrayElements(env, packet, NULL);
    if (!bytes) return NULL;
    float pcm[960 * 2];
    int result = celt_decode_with_ec((CELTDecoder *)(uintptr_t)handle, (unsigned char *)bytes + 1, n - 1, pcm, 960, NULL, 0);
    (*env)->ReleaseByteArrayElements(env, packet, bytes, JNI_ABORT);
    if (result != 960) return NULL;
    jshort samples[960 * 2];
    for (int i = 0; i < 960 * 2; ++i) {
        float v = pcm[i] * 32768.0f;
        samples[i] = (jshort)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    jshortArray out = (*env)->NewShortArray(env, 960 * 2);
    if (out) (*env)->SetShortArrayRegion(env, out, 0, 960 * 2, samples);
    return out;
}
