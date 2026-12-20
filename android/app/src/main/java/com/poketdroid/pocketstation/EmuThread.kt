package com.poketdroid.pocketstation

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack

/** Ejecuta el núcleo a 60 fps. El audio (escritura bloqueante) marca el ritmo. */
class EmuThread(private val view: EmuView) : Thread("emu") {
    @Volatile var running = true
    @Volatile var paused = false

    override fun run() {
        val px = IntArray(32 * 32)
        val au = ShortArray(800)
        val track = try {
            val minBuf = AudioTrack.getMinBufferSize(48000, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
            AudioTrack.Builder()
                .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).build())
                .setAudioFormat(AudioFormat.Builder().setSampleRate(48000)
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
                .setBufferSizeInBytes(maxOf(minBuf, 800 * 2 * 4))
                .build().also { it.play() }
        } catch (e: Exception) { null }

        while (running) {
            if (paused) { sleep(30); continue }
            synchronized(Native.lock) {
                Native.setButtons(view.buttons)
                Native.runFrame(px, au)
            }
            view.setPixels(px)
            val wrote = track?.write(au, 0, au.size) ?: -1
            if (wrote <= 0) sleep(16) // sin audio: ritmo por reloj
        }
        track?.release()
    }
}
