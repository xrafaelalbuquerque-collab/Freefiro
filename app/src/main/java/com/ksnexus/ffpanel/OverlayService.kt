package com.ksnexus.ffpanel

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.text.TextUtils
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView

class RadarView(context: Context) : View(context) {
    var points: List<Triple<Float, Float, Float>> = emptyList()

    private val bg = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xCC0B0E14.toInt()
        style = Paint.Style.FILL
    }
    private val border = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xFF00D1FF.toInt()
        style = Paint.Style.STROKE
        strokeWidth = 3f
    }
    private val dot = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xFFFF5252.toInt()
    }
    private val selfDot = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xFF00D1FF.toInt()
    }

    override fun onDraw(canvas: Canvas) {
        val cx = width / 2f
        val cy = height / 2f
        val r = minOf(width, height) / 2f - 6f
        canvas.drawCircle(cx, cy, r, bg)
        canvas.drawCircle(cx, cy, r, border)
        canvas.drawCircle(cx, cy, 5f, selfDot)
        val scale = r / 60f
        for ((dx, dz, _) in points) {
            val px = cx + dx * scale
            val py = cy - dz * scale
            val d2 = (px - cx) * (px - cx) + (py - cy) * (py - cy)
            if (d2 <= r * r) canvas.drawCircle(px, py, 6f, dot)
        }
    }
}
