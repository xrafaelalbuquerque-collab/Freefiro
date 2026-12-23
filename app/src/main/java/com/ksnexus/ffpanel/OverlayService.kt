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


class OverlayService : Service() {
    private lateinit var wm: WindowManager
    private var panel: LinearLayout? = null
    private var ball: TextView? = null
    private var radar: RadarView? = null
    private lateinit var scrollView: ScrollView
    private lateinit var content: LinearLayout
    private lateinit var footer: TextView
    private lateinit var logView: TextView
    private lateinit var client: HelperClient
    private val ui = Handler(Looper.getMainLooper())

    private var tab = "AIM"
    private val state = mutableMapOf<String, Boolean>()
    private val values = mutableMapOf<String, Float>()
    private val logs = mutableListOf<String>()
    private val players = mutableListOf<Pair<String, String>>()
    private var selectedLocal = ""

    private val C_BG = 0xF20B0E14.toInt()
    private val C_CARD = 0xFF151A24.toInt()
    private val C_ACCENT = 0xFF00D1FF.toInt()
    private val C_TEXT = Color.WHITE
    private val C_MUTED = 0xFF8A94A6.toInt()
    private val C_BORDER = 0xFF232B38.toInt()
    private val C_OK = 0xFF2ECC71.toInt()
    private val C_ERR = 0xFFFF5252.toInt()

    private var lpPanel: WindowManager.LayoutParams? = null
    private var lpBall: WindowManager.LayoutParams? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        wm = getSystemService(WINDOW_SERVICE) as WindowManager
        client = HelperClient()
        client.onLine = { line -> onHelperLine(line) }
        client.onConnected = {
            client.send("ATTACH")
            resendState()
        }
        client.connect()
        showPanel(dp(12), dp(16))
        startForeground(1, buildNotification())
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun round(color: Int, radius: Int, strokeColor: Int = 0, strokeW: Int = 0) =
        GradientDrawable().apply {
            setColor(color)
            cornerRadius = dp(radius).toFloat()
            if (strokeW > 0) setStroke(dp(strokeW), strokeColor)
        }

    private fun onHelperLine(line: String) {
        ui.post {
            when {
                line.startsWith("LOCKED") -> {
                    if (::footer.isInitialized) {
                        footer.text = "Ainda não ativo: ${line.removePrefix("LOCKED ")}"
                        footer.setTextColor(C_MUTED)
                    }
                }
                line.startsWith("PROBE ") -> {
                    parsePlayers(line)
                    appendLog("Scan: ${players.size} jogador(es)")
                }
                line.startsWith("ESP ") -> {
                    parseEsp(line)
                    appendLog(line.take(80))
                }
                line.startsWith("AIMTEST ") || line.startsWith("RESOLVE ") ||
                        line.startsWith("OK ") || line.startsWith("ERR ") -> {
                    appendLog(line)
                    if (::footer.isInitialized) {
                        footer.text = line.take(100)
                        footer.setTextColor(if (line.startsWith("ERR")) C_ERR else C_OK)
                    }
                }
                else -> {}
            }
        }
    }

    private fun appendLog(line: String) {
        logs.add(line)
        while (logs.size > 20) logs.removeAt(0)
        if (::logView.isInitialized) logView.text = logs.takeLast(6).joinToString("\n")
    }

    private fun parsePlayers(line: String) {
        val re = Regex("\\[(\\d+)\\]=(0x[0-9a-fA-F]+) nome=\"([^\"]*)\"")
        players.clear()
        re.findAll(line).forEach { m ->
            players.add(m.groupValues[2] to m.groupValues[3])
        }
        if (tab == "CONFIG") renderContent()
    }

    private fun parseEsp(line: String) {
        val parts = line.trim().split(" ")
        if (parts.size < 2) return
        val count = parts[1].toIntOrNull() ?: return
        val pts = mutableListOf<Triple<Float, Float, Float>>()
        var idx = 2
        for (i in 0 until count) {
            if (idx + 2 >= parts.size) break
            val dx = parts[idx].toFloatOrNull() ?: break
            val dz = parts[idx + 1].toFloatOrNull() ?: break
            val dist = parts[idx + 2].toFloatOrNull() ?: break
            pts.add(Triple(dx, dz, dist))
            idx += 3
        }
        showRadar(pts)
    }

    private fun showRadar(pts: List<Triple<Float, Float, Float>>) {
        val r = radar
        if (r == null) {
            val v = RadarView(this)
            val size = dp(130)
            val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
            else
                WindowManager.LayoutParams.TYPE_PHONE
            val lp = WindowManager.LayoutParams(
                size, size, type,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                        WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE or
                        WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT
            ).apply {
                gravity = Gravity.TOP or Gravity.END
                x = dp(12)
                y = dp(70)
            }
            wm.addView(v, lp)
            radar = v
            v.points = pts
            v.invalidate()
        } else {
            r.points = pts
            r.invalidate()
        }
    }

    private fun baseLp(w: Int, h: Int, type: Int) = WindowManager.LayoutParams(
        w, h, type,
        WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
        PixelFormat.TRANSLUCENT
    )

    private fun showPanel(x: Int, y: Int) {
        ball?.let { runCatching { wm.removeView(it) } }
        ball = null
        panel?.let { runCatching { wm.removeView(it) } }

        val dm = resources.displayMetrics
        val screenW = (dm.widthPixels / dm.density).toInt()
        val screenH = (dm.heightPixels / dm.density).toInt()
        val panelW = minOf(330, (screenW * 0.62f).toInt()).coerceAtLeast(260)
        val contentH = minOf(230, (screenH * 0.48f).toInt()).coerceAtLeast(130)

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = round(C_BG, 16, C_BORDER, 1)
            setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        panel = root

        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val titleBox = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        titleBox.addView(TextView(this).apply {
            text = "NX SERVICES"
            setTextColor(C_ACCENT)
            textSize = 15f
            setTypeface(typeface, Typeface.BOLD)
        })
        titleBox.addView(TextView(this).apply {
            text = "FREE FIRE · PAINEL EXTERNO"
            setTextColor(C_MUTED)
            textSize = 8f
        })
        val minBtn = TextView(this).apply {
            text = "—"
            setTextColor(C_TEXT)
            textSize = 18f
            setPadding(dp(8), 0, dp(8), 0)
            setOnClickListener { collapseToBall() }
        }
        val closeBtn = TextView(this).apply {
            text = "✕"
            setTextColor(C_MUTED)
            textSize = 14f
            setPadding(dp(6), 0, 0, 0)
            setOnClickListener { stopSelf() }
        }
        header.addView(titleBox)
        header.addView(minBtn)
        header.addView(closeBtn)
        root.addView(header)

        val tabRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, dp(6), 0, dp(6))
        }
        Features.tabs.forEach { name ->
            val selected = name == tab
            val pill = TextView(this).apply {
                text = name
                textSize = 9f
                gravity = Gravity.CENTER
                setPadding(dp(2), dp(5), dp(2), dp(5))
                setTextColor(if (selected) Color.BLACK else C_TEXT)
                background = round(if (selected) C_ACCENT else C_CARD, 7, C_BORDER, if (selected) 0 else 1)
                setOnClickListener { tab = name; renderContent() }
            }
            tabRow.addView(pill, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = dp(3)
            })
        }
        root.addView(tabRow)

        scrollView = ScrollView(this).apply {
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(contentH)
            )
            isFillViewport = false
            isVerticalScrollBarEnabled = true
            overScrollMode = View.OVER_SCROLL_ALWAYS
        }
        content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        scrollView.addView(content)
        root.addView(scrollView)

        footer = TextView(this).apply {
            text = "conectando ao helper..."
            setTextColor(C_MUTED)
            textSize = 8f
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.END
            setPadding(0, dp(4), 0, 0)
        }
        root.addView(footer)

        renderContent()

        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        else
            WindowManager.LayoutParams.TYPE_PHONE

        lpPanel = baseLp(dp(panelW), WindowManager.LayoutParams.WRAP_CONTENT, type).apply {
            gravity = Gravity.TOP or Gravity.START
            this.x = x
            this.y = y
        }

        header.setOnTouchListener(object : View.OnTouchListener {
            var startX = 0; var startY = 0; var touchX = 0f; var touchY = 0f
            override fun onTouch(v: View, e: MotionEvent): Boolean {
                val lp = lpPanel ?: return false
                when (e.action) {
                    MotionEvent.ACTION_DOWN -> {
                        startX = lp.x; startY = lp.y
                        touchX = e.rawX; touchY = e.rawY
                    }
                    MotionEvent.ACTION_MOVE -> {
                        lp.x = startX + (e.rawX - touchX).toInt()
                        lp.y = startY + (e.rawY - touchY).toInt()
                        wm.updateViewLayout(root, lp)
                    }
                }
                return true
            }
        })

        wm.addView(root, lpPanel)
    }

    private fun collapseToBall() {
        val lp = lpPanel
        val x = lp?.x ?: dp(12)
        val y = lp?.y ?: dp(80)
        panel?.let { runCatching { wm.removeView(it) } }
        panel = null

        val b = TextView(this).apply {
            text = "NX"
            setTextColor(Color.WHITE)
            textSize = 12f
            gravity = Gravity.CENTER
            setTypeface(typeface, Typeface.BOLD)
            background = round(0xEE0B0E14.toInt(), 24, C_ACCENT, 2)
        }
        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        else
            WindowManager.LayoutParams.TYPE_PHONE
        lpBall = baseLp(dp(48), dp(48), type).apply {
            gravity = Gravity.TOP or Gravity.START
            this.x = x; this.y = y
        }
        b.setOnTouchListener(object : View.OnTouchListener {
            var startX = 0; var startY = 0; var touchX = 0f; var touchY = 0f; var moved = false
            override fun onTouch(v: View, e: MotionEvent): Boolean {
                val blp = lpBall ?: return false
                when (e.action) {
                    MotionEvent.ACTION_DOWN -> {
                        startX = blp.x; startY = blp.y
                        touchX = e.rawX; touchY = e.rawY; moved = false
                        return true
                    }
                    MotionEvent.ACTION_MOVE -> {
                        val dx = e.rawX - touchX; val dy = e.rawY - touchY
                        if (kotlin.math.abs(dx) > dp(5) || kotlin.math.abs(dy) > dp(5)) moved = true
                        blp.x = startX + dx.toInt(); blp.y = startY + dy.toInt()
                        wm.updateViewLayout(b, blp)
                        return true
                    }
                    MotionEvent.ACTION_UP -> {
                        if (!moved) {
                            val bx = blp.x; val by = blp.y
                            wm.removeView(b); ball = null
                            showPanel(bx, by)
                        }
                        return true
                    }
                }
                return false
            }
        })
        ball = b
        wm.addView(b, lpBall)
    }

    private fun addCardRow(parent: LinearLayout, title: String, right: View) {
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = round(C_CARD, 9, C_BORDER, 1)
            setPadding(dp(10), dp(5), dp(6), dp(5))
        }
        val tv = TextView(this).apply {
            text = title
            setTextColor(C_TEXT)
            textSize = 11f
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        row.addView(tv)
        row.addView(right)
        parent.addView(row, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4) })
    }

    private fun resendState() {
        state.filter { it.value }.forEach { (k, v) -> client.send("SET $k ${if (v) 1 else 0}") }
        values.forEach { (k, v) -> client.send("SETF $k $v") }
    }

    private fun renderContent() {
        if (!::content.isInitialized) return
        content.removeAllViews()
        scrollView.post { scrollView.scrollTo(0, 0) }

        if (tab == "CONFIG") {
            val ctl = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            listOf("RESOLVER" to "RESOLVE", "ESCANEAR" to "RESCAN").forEach { (label, cmd) ->
                ctl.addView(Button(this).apply {
                    text = label
                    textSize = 9f
                    setOnClickListener { client.send(cmd) }
                }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            }
            content.addView(ctl)

            val ctl2 = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            listOf("AIM TESTE" to "AIMTEST", "ESP TESTE" to "ESP").forEach { (label, cmd) ->
                ctl2.addView(Button(this).apply {
                    text = label
                    textSize = 9f
                    setOnClickListener { client.send(cmd) }
                }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            }
            content.addView(ctl2)

            content.addView(TextView(this).apply {
                text = "JOGADOR LOCAL"
                setTextColor(C_ACCENT)
                textSize = 9f
                setPadding(0, dp(6), 0, dp(3))
            })
            if (players.isEmpty()) {
                content.addView(TextView(this).apply {
                    text = "Toque em ESCANEAR"
                    setTextColor(C_MUTED)
                    textSize = 10f
                })
            } else {
                players.take(8).forEach { (addr, label) ->
                    val sel = addr == selectedLocal
                    val btn = TextView(this).apply {
                        text = (if (sel) "● " else "○ ") + label
                        setTextColor(if (sel) Color.BLACK else C_TEXT)
                        textSize = 10f
                        setPadding(dp(8), dp(5), dp(8), dp(5))
                        background = round(if (sel) C_ACCENT else C_CARD, 7, C_BORDER, if (sel) 0 else 1)
                        setOnClickListener { client.send("LOCAL $addr") }
                    }
                    content.addView(btn, LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT
                    ).apply { bottomMargin = dp(3) })
                }
            }

            content.addView(TextView(this).apply {
                text = "LOG"
                setTextColor(C_ACCENT)
                textSize = 9f
                setPadding(0, dp(6), 0, dp(3))
            })
            logView = TextView(this).apply {
                text = logs.takeLast(6).joinToString("\n")
                setTextColor(C_MUTED)
                textSize = 8f
                setTypeface(Typeface.MONOSPACE)
                background = round(C_CARD, 7, C_BORDER, 1)
                setPadding(dp(6), dp(6), dp(6), dp(6))
            }
            content.addView(logView)
        } else if (tab == "SKINS") {
            content.addView(TextView(this).apply {
                text = "ID DO AVATAR (SKIN)"
                setTextColor(C_ACCENT)
                textSize = 9f
                setPadding(0, 0, 0, dp(3))
            })
            val input = EditText(this).apply {
                hint = "ex.: 123456"
                setTextColor(C_TEXT)
                setHintTextColor(C_MUTED)
                background = round(C_CARD, 7, C_BORDER, 1)
                setPadding(dp(8), dp(6), dp(8), dp(6))
            }
            content.addView(input)
            content.addView(Button(this).apply {
                text = "APLICAR SKIN"
                textSize = 10f
                setOnClickListener { client.send("SKIN ${input.text}") }
            })
        } else {
            Features.all.filter { it.tab == tab }.forEach { f ->
                when (f.kind) {
                    Kind.TOGGLE -> {
                        val sw = Switch(this).apply {
                            isChecked = state[f.id] ?: false
                            setOnCheckedChangeListener { _, checked ->
                                state[f.id] = checked
                                client.send("SET ${f.id} ${if (checked) 1 else 0}")
                            }
                        }
                        addCardRow(content, f.label, sw)
                    }
                    Kind.SLIDER -> {
                        val box = LinearLayout(this).apply {
                            orientation = LinearLayout.VERTICAL
                            background = round(C_CARD, 9, C_BORDER, 1)
                            setPadding(dp(10), dp(6), dp(10), dp(2))
                            layoutParams = LinearLayout.LayoutParams(
                                LinearLayout.LayoutParams.MATCH_PARENT,
                                LinearLayout.LayoutParams.WRAP_CONTENT
                            ).apply { bottomMargin = dp(4) }
                        }
                        val label = TextView(this).apply {
                            text = "${f.label}: ${values[f.id] ?: f.default}"
                            setTextColor(C_TEXT)
                            textSize = 11f
                        }
                        val sb = SeekBar(this).apply {
                            max = (f.max - f.min).toInt()
                            progress = ((values[f.id] ?: f.default) - f.min).toInt()
                            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                                override fun onProgressChanged(s: SeekBar?, p: Int, fromUser: Boolean) {
                                    val v = f.min + p
                                    values[f.id] = v
                                    label.text = "${f.label}: $v"
                                    client.send("SETF ${f.id} $v")
                                }
                                override fun onStartTrackingTouch(s: SeekBar?) {}
                                override fun onStopTrackingTouch(s: SeekBar?) {}
                            })
                        }
                        box.addView(label)
                        box.addView(sb)
                        content.addView(box)
                    }
                }
            }
        }
    }

    private fun buildNotification(): Notification {
        val ch = "ffpanel"
        val nm = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
        nm.createNotificationChannel(
            NotificationChannel(ch, "NX Panel", NotificationManager.IMPORTANCE_LOW)
        )
        return Notification.Builder(this, ch)
            .setContentTitle("NX Panel ativo")
            .setSmallIcon(android.R.drawable.ic_menu_view)
            .build()
    }

    override fun onDestroy() {
        super.onDestroy()
        panel?.let { runCatching { wm.removeView(it) } }
        ball?.let { runCatching { wm.removeView(it) } }
        radar?.let { runCatching { wm.removeView(it) } }
        client.close()
    }
}
