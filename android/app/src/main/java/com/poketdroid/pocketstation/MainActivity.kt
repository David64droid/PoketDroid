package com.poketdroid.pocketstation

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.view.Gravity
import android.widget.Button
import android.widget.LinearLayout
import android.widget.Toast
import java.io.File

class MainActivity : Activity() {
    private lateinit var view: EmuView
    private var thread: EmuThread? = null
    private var ready = false

    private val reqBios = 1
    private val reqCard = 2

    private fun file(name: String) = File(filesDir, name)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        view = EmuView(this)

        val bar = LinearLayout(this).apply { gravity = Gravity.CENTER; setPadding(8, 8, 8, 8) }
        fun btn(text: String, onClick: () -> Unit): Button = Button(this).apply {
            this.text = text; setOnClickListener { onClick() }
            bar.addView(this, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        }
        btn("BIOS") { pick(reqBios) }
        btn("Juego") { pick(reqCard) }
        btn("Reset") { synchronized(Native.lock) { if (ready) Native.reset() } }.setOnLongClickListener {
            synchronized(Native.lock) { if (ready) { Native.coldReset(); file("ram.bin").delete() } }
            Toast.makeText(this, "Reset total (RAM y reloj borrados)", Toast.LENGTH_SHORT).show()
            true
        }
        val prefs = getSharedPreferences("cfg", MODE_PRIVATE)
        var fast = prefs.getBoolean("fast", true)
        lateinit var fastBtn: Button
        fun label() = if (fast) "Timers: rápidos" else "Timers: fieles"
        fastBtn = btn(label()) {
            fast = !fast
            prefs.edit().putBoolean("fast", fast).apply()
            synchronized(Native.lock) { Native.setFastTimers(if (fast) 1 else 0) }
            fastBtn.text = label()
        }

        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        root.addView(bar, LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT)
        root.addView(view, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
        setContentView(root)

        Native.create()
        Native.setFastTimers(if (prefs.getBoolean("fast", true)) 1 else 0)
        file("ram.bin").takeIf { it.exists() }?.readBytes()?.let { Native.setRam(it) }
        file("bios.bin").takeIf { it.exists() }?.let { loadBios(it.readBytes()) }
        file("card.mcr").takeIf { it.exists() }?.let { loadCard(it.readBytes()) }
        if (!file("bios.bin").exists()) {
            Toast.makeText(this, "Pulsa BIOS y elige tu pocketstation.bin (16 KB)", Toast.LENGTH_LONG).show()
        }
    }

    private fun pick(req: Int) {
        startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE); type = "*/*"
        }, req)
    }

    override fun onActivityResult(req: Int, res: Int, data: Intent?) {
        super.onActivityResult(req, res, data)
        val uri: Uri = data?.data ?: return
        if (res != RESULT_OK) return
        val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() } ?: return
        if (req == reqBios) {
            if (loadBios(bytes)) file("bios.bin").writeBytes(bytes)
        } else if (req == reqCard) {
            if (loadCard(bytes)) file("card.mcr").writeBytes(bytes)
        }
    }

    private fun loadBios(b: ByteArray): Boolean = synchronized(Native.lock) {
        if (Native.loadBios(b) != 0) {
            Toast.makeText(this, "BIOS no válido: debe ser el pocketstation.bin de 16384 bytes (este pesa ${b.size} y/o no es un BIOS)", Toast.LENGTH_LONG).show()
            false
        } else { ready = true; true }
    }

    private fun loadCard(b: ByteArray): Boolean = synchronized(Native.lock) {
        if (Native.loadCard(b) != 0) {
            Toast.makeText(this, "Formato no reconocido (${b.size} bytes). Usa .mcr/.bin de 128 KB, .gme, .vmp o un ejecutable SC", Toast.LENGTH_LONG).show()
            false
        } else true
    }

    private fun saveState() {
        if (!ready) return
        synchronized(Native.lock) {
            file("card.mcr").writeBytes(Native.getFlash())
            file("ram.bin").writeBytes(Native.getRam())
        }
    }

    override fun onResume() {
        super.onResume()
        thread = EmuThread(view).also { it.start() }
    }

    override fun onPause() {
        thread?.running = false
        thread?.join()
        thread = null
        saveState()
        super.onPause()
    }
}
