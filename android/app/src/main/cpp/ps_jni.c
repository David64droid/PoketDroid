#include <jni.h>
#include <stdlib.h>
#include <string.h>
#include "ps_core.h"

static PS* g_ps;

#define FN(name) Java_com_poketdroid_pocketstation_Native_##name

JNIEXPORT void JNICALL FN(create)(JNIEnv* env, jclass c) {
	if (!g_ps) g_ps = ps_create();
}

JNIEXPORT jint JNICALL FN(loadBios)(JNIEnv* env, jclass c, jbyteArray a) {
	jsize n = (*env)->GetArrayLength(env, a);
	jbyte* p = (*env)->GetByteArrayElements(env, a, NULL);
	int r = ps_load_bios(g_ps, (const uint8_t*) p, (size_t) n);
	(*env)->ReleaseByteArrayElements(env, a, p, JNI_ABORT);
	return r;
}

JNIEXPORT jint JNICALL FN(loadCard)(JNIEnv* env, jclass c, jbyteArray a) {
	jsize n = (*env)->GetArrayLength(env, a);
	jbyte* p = (*env)->GetByteArrayElements(env, a, NULL);
	int r = ps_load_card(g_ps, (const uint8_t*) p, (size_t) n);
	(*env)->ReleaseByteArrayElements(env, a, p, JNI_ABORT);
	return r;
}

JNIEXPORT void JNICALL FN(setFastTimers)(JNIEnv* env, jclass c, jint on) { ps_set_fast_timers(g_ps, on); }
JNIEXPORT void JNICALL FN(reset)(JNIEnv* env, jclass c) { ps_reset(g_ps); }
JNIEXPORT void JNICALL FN(coldReset)(JNIEnv* env, jclass c) { ps_cold_reset(g_ps); }
JNIEXPORT void JNICALL FN(setButtons)(JNIEnv* env, jclass c, jint m) { ps_set_buttons(g_ps, (uint8_t) m); }

/* Ejecuta un frame; rellena pixels[1024] (ARGB) y audio[800]. */
JNIEXPORT void JNICALL FN(runFrame)(JNIEnv* env, jclass c, jintArray px, jshortArray au) {
	ps_run_frame(g_ps);
	uint32_t buf[PS_LCD_W * PS_LCD_H];
	ps_get_pixels(g_ps, buf, 0xFF1C2418u, 0xFFC4D0B4u);
	(*env)->SetIntArrayRegion(env, px, 0, PS_LCD_W * PS_LCD_H, (const jint*) buf);
	int16_t a[PS_AUDIO_PER_FRAME];
	int n = ps_get_audio(g_ps, a, PS_AUDIO_PER_FRAME);
	(*env)->SetShortArrayRegion(env, au, 0, n, (const jshort*) a);
}

JNIEXPORT jbyteArray JNICALL FN(getFlash)(JNIEnv* env, jclass c) {
	jbyteArray r = (*env)->NewByteArray(env, PS_FLASH_SIZE);
	(*env)->SetByteArrayRegion(env, r, 0, PS_FLASH_SIZE, (const jbyte*) ps_flash(g_ps));
	return r;
}

JNIEXPORT jbyteArray JNICALL FN(getRam)(JNIEnv* env, jclass c) {
	jbyteArray r = (*env)->NewByteArray(env, PS_RAM_SIZE);
	(*env)->SetByteArrayRegion(env, r, 0, PS_RAM_SIZE, (const jbyte*) ps_ram(g_ps));
	return r;
}

JNIEXPORT void JNICALL FN(setRam)(JNIEnv* env, jclass c, jbyteArray a) {
	if ((*env)->GetArrayLength(env, a) == PS_RAM_SIZE)
		(*env)->GetByteArrayRegion(env, a, 0, PS_RAM_SIZE, (jbyte*) ps_ram(g_ps));
}
