package com.poketdroid.pocketstation

/** Puente JNI hacia el núcleo en C (core/ps_core.c). */
object Native {
    init { System.loadLibrary("poketdroid") }

    @JvmStatic external fun create()
    @JvmStatic external fun loadBios(data: ByteArray): Int
    @JvmStatic external fun loadCard(data: ByteArray): Int
    @JvmStatic external fun setFastTimers(on: Int)
    @JvmStatic external fun reset()
    @JvmStatic external fun coldReset()
    @JvmStatic external fun setButtons(mask: Int)
    @JvmStatic external fun runFrame(pixels: IntArray, audio: ShortArray)
    @JvmStatic external fun getFlash(): ByteArray
    @JvmStatic external fun getRam(): ByteArray
    @JvmStatic external fun setRam(data: ByteArray)

    /** Un único candado para que la UI no toque el núcleo mientras corre un frame. */
    val lock = Any()
}
