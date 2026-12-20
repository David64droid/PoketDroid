package com.poketdroid.pocketstation

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.view.MotionEvent
import android.view.View

/** Dibuja la pantalla LCD de 32x32 y los controles táctiles (cruceta + FIRE). */
class EmuView(context: Context) : View(context) {
    @Volatile var buttons = 0
        private set

    private val bmp = Bitmap.createBitmap(32, 32, Bitmap.Config.ARGB_8888)
    private val lcdPaint = Paint().apply { isFilterBitmap = false }
    private val btnPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val txtPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE; textAlign = Paint.Align.CENTER
    }
    private val lcdRect = RectF()
    private val frame = RectF()

    private class Btn(val mask: Int, val label: String, val rect: RectF = RectF(), var round: Boolean = false)

    private val up = Btn(0x10, "▲")
    private val down = Btn(0x08, "▼")
    private val left = Btn(0x04, "◀")
    private val right = Btn(0x02, "▶")
    private val fire = Btn(0x01, "FIRE", round = true)
    private val all = listOf(up, down, left, right, fire)

    init { setBackgroundColor(Color.rgb(24, 24, 28)) }

    fun setPixels(px: IntArray) {
        bmp.setPixels(px, 0, 32, 0, 0, 32, 32)
        postInvalidate()
    }

    override fun onSizeChanged(w: Int, h: Int, ow: Int, oh: Int) {
        val pad = w * 0.06f
        val side = minOf(w - 2 * pad, h * 0.5f)
        val left0 = (w - side) / 2f
        lcdRect.set(left0, pad, left0 + side, pad + side)
        frame.set(lcdRect.left - 12f, lcdRect.top - 12f, lcdRect.right + 12f, lcdRect.bottom + 12f)

        val areaTop = frame.bottom
        val areaH = h - areaTop
        val cell = minOf(w / 7f, areaH / 4f)
        val cy = areaTop + areaH / 2f
        val cx = w * 0.28f
        fun place(b: Btn, x: Float, y: Float) = b.rect.set(x - cell / 2, y - cell / 2, x + cell / 2, y + cell / 2)
        place(up, cx, cy - cell); place(down, cx, cy + cell)
        place(left, cx - cell, cy); place(right, cx + cell, cy)
        val fx = w * 0.76f
        fire.rect.set(fx - cell, cy - cell, fx + cell, cy + cell)
        txtPaint.textSize = cell * 0.45f
    }

    override fun onDraw(c: Canvas) {
        btnPaint.color = Color.rgb(60, 62, 70)
        c.drawRoundRect(frame, 20f, 20f, btnPaint)
        c.drawBitmap(bmp, null, lcdRect, lcdPaint)
        for (b in all) {
            btnPaint.color = if (buttons and b.mask != 0) Color.rgb(120, 170, 255) else Color.rgb(70, 74, 86)
            if (b.round) c.drawOval(b.rect, btnPaint) else c.drawRoundRect(b.rect, 18f, 18f, btnPaint)
            c.drawText(b.label, b.rect.centerX(), b.rect.centerY() + txtPaint.textSize / 3, txtPaint)
        }
    }

    override fun onTouchEvent(e: MotionEvent): Boolean {
        var m = 0
        if (e.actionMasked != MotionEvent.ACTION_UP && e.actionMasked != MotionEvent.ACTION_CANCEL) {
            for (i in 0 until e.pointerCount) {
                if (e.actionMasked == MotionEvent.ACTION_POINTER_UP && i == e.actionIndex) continue
                for (b in all) {
                    // Zona de toque un poco más grande que el dibujo
                    val r = RectF(b.rect).apply { inset(-b.rect.width() * 0.15f, -b.rect.height() * 0.15f) }
                    if (r.contains(e.getX(i), e.getY(i))) m = m or b.mask
                }
            }
        }
        if (m != buttons) { buttons = m; invalidate() }
        return true
    }
}
