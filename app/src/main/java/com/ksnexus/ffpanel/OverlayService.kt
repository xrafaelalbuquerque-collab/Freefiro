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
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView
import kotlin.math.max
import kotlin.math.min
import kotlin.math.tan

data class EspEntity(
    val cx: Float,
    val cy: Float,
    val cz: Float,
    val dist: Float,
    val w: Float,
    val h: Float,
    val name: String
)

class EspView(context: Context) : View(context) {
    var entities: List<EspEntity> = emptyList()
    var espEnabled = false
    var drawBox = true
    var drawLine = true
    var drawName = true
    var drawDist = true
    var fovY = 60f

    private val density = resources.displayMetrics.density

    private val boxPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2f * density
        color = Color.WHITE
    }
    private val linePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        strokeWidth = 1.5f * density
        color = 0xFF00D1FF.toInt()
    }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 11f * density
        color = Color.WHITE
        setShadowLayer(3f * density, 0f, 0f, Color.BLACK)
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (!espEnabled || entities.isEmpty()) return
        val fovRad = Math.toRadians(fovY.toDouble() / 2.0)
        val focal = (0.5f * height / tan(fovRad).toFloat())

        for (e in entities) {
            if (e.cz <= 0.2f) continue
            val sx = width / 2f + (e.cx / e.cz) * focal
            val syFeet = height / 2f - (e.cy / e.cz) * focal
            val syHead = height / 2f - ((e.cy + e.h) / e.cz) * focal
            val top = min(syHead, syFeet)
            val bottom = max(syHead, syFeet)
            val bh = bottom - top
            if (bh < 4f) continue
            val bw = (e.w / e.cz) * focal
            if (sx < -200f || sx > width + 200f || bottom < -200f || top > height + 200f) continue

            if (drawLine) {
                canvas.drawLine(width / 2f, height.toFloat(), sx, bottom, linePaint)
            }
            if (drawBox) {
                canvas.drawRect(sx - bw / 2f, top, sx + bw / 2f, bottom, boxPaint)
            }
            if (drawName && e.name.isNotEmpty()) {
                val tw = textPaint.measureText(e.name)
                canvas.drawText(e.name, sx - tw / 2f, top - 6f * density, textPaint)
            }
            if (drawDist) {
                val t = "${e.dist.toInt()}m"
                val tw = textPaint.measureText(t)
                canvas.drawText(t, sx - tw / 2f, bottom + 14f * density, textPaint)
            }
        }
    }
}

class FovView(context: Context) : View(context) {
    var fovDeg = 165f

    private val density = resources.displayMetrics.density

    private val circlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2.5f * density
        color = 0xFFFF2D78.toInt()
    }
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xFFFF2D78.toInt()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val camHfov = 90.0
        val half = Math.toRadians(fovDeg.coerceIn(1f, 179f) / 2.0)
        val camHalf = Math.toRadians(camHfov / 2.0)
        val r = ((width / 2.0) * Math.tan(half) / Math.tan(camHalf)).toFloat().coerceAtMost(width * 4f)
        val cx = width / 2f
        val cy = height / 2f
        canvas.drawCircle(cx, cy, r, circlePaint)
        canvas.drawCircle(cx, cy, 3f * density, dotPaint)
    }
}

class OverlayService : Service() {
    private lateinit var wm: WindowManager
    private var panel: LinearLayout? = null
    private var ball: TextView? = null
    private var espView: EspView? = null
    private var fovView: FovView? = null
    private lateinit var content: LinearLayout
    private lateinit var statusView: TextView
    private lateinit var client: HelperClient
    private val ui = Handler(Looper.getMainLooper())
    private val diagBuf = StringBuilder()

    private var tab = "AIM"
    private val state = mutableMapOf<String, Boolean>()
    private val values = mutableMapOf<String, Float>()
    private val selectedOption = mutableMapOf<String, Int>()

    private val C_BG = 0xF2180D21.toInt()
    private val C_SIDEBAR = 0xFF120919.toInt()
    private val C_CARD = 0xFF23142E.toInt()
    private val C_ACCENT = 0xFFFF2D78.toInt()
    private val C_TEXT = Color.WHITE
    private val C_MUTED = 0xFF9B8AA6.toInt()
    private val C_BORDER = 0xFF3A234A.toInt()
    private val C_OK = 0xFF2ECC71.toInt()
    private val C_ERR = 0xFFFF5252.toInt()

    private var lpPanel: WindowManager.LayoutParams? = null
    private var lpBall: WindowManager.LayoutParams? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        wm = getSystemService(WINDOW_SERVICE) as WindowManager

        state["esp_box"] = true
        state["esp_line"] = true
        state["esp_name"] = true
        state["esp_dist"] = true
        selectedOption["aim_part"] = 1
        values["aim_fov"] = 165f

        client = HelperClient()
        client.onLine = { line -> onHelperLine(line) }
        client.onConnected = {
            client.send("ATTACH")
            resendState()
        }
        client.onDisconnected = { setStatus("Desconectado", false) }
        client.onNeedRestart = {
            Thread { RootHelper.start(applicationContext) }.start()
        }
        client.connect()
        showPanel(dp(10), dp(16))
        startForeground(1, buildNotification())
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun round(color: Int, radius: Int, strokeColor: Int = 0, strokeW: Int = 0) =
        GradientDrawable().apply {
            setColor(color)
            cornerRadius = dp(radius).toFloat()
            if (strokeW > 0) setStroke(dp(strokeW), strokeColor)
        }

    private fun fullScreenLp(): WindowManager.LayoutParams {
        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        else
            WindowManager.LayoutParams.TYPE_PHONE
        return WindowManager.LayoutParams(
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.MATCH_PARENT,
            type,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                    WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE or
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN or
                    WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
            PixelFormat.TRANSLUCENT
        ).apply { gravity = Gravity.TOP or Gravity.START }
    }

    private fun showEspOverlay() {
        if (espView != null) return
        val v = EspView(this)
        v.espEnabled = true
        v.drawBox = state["esp_box"] ?: true
        v.drawLine = state["esp_line"] ?: true
        v.drawName = state["esp_name"] ?: true
        v.drawDist = state["esp_dist"] ?: true
        v.fovY = 60f
        wm.addView(v, fullScreenLp())
        espView = v
    }

    private fun hideEspOverlay() {
        val v = espView ?: return
        v.espEnabled = false
        v.entities = emptyList()
        v.invalidate()
        runCatching { wm.removeView(v) }
        espView = null
    }

    private fun showFovOverlay() {
        if (fovView != null) return
        val v = FovView(this)
        v.fovDeg = values["aim_fov"] ?: 165f
        wm.addView(v, fullScreenLp())
        fovView = v
    }

    private fun hideFovOverlay() {
        val v = fovView ?: return
        runCatching { wm.removeView(v) }
        fovView = null
    }

    private fun onHelperLine(line: String) {
        ui.post {
            when {
                line.startsWith("D:") -> handleDiagLine(line)
                line.startsWith("ESP|") -> parseEspLine(line)
                line.startsWith("ERR") -> setStatus(line, false)
                line.startsWith("OK") -> setStatus(line, true)
            }
        }
    }

    private fun handleDiagLine(line: String) {
        if (line.startsWith("D: BEGIN")) diagBuf.setLength(0)
        diagBuf.append(line).append('\n')
        if (diagBuf.length > 1500) diagBuf.delete(0, diagBuf.length - 1500)
        if (::statusView.isInitialized) {
            statusView.text = diagBuf.toString()
            statusView.setTextColor(C_OK)
        }
    }

    private fun setStatus(msg: String, ok: Boolean) {
        if (!::statusView.isInitialized) return
        statusView.text = msg.take(80)
        statusView.setTextColor(if (ok) C_OK else C_ERR)
    }

    private fun parseEspLine(line: String) {
        val parts = line.split("|")
        if (parts.size < 2) return
        val count = parts[1].toIntOrNull() ?: 0
        if (count <= 0 || parts.size < 3) {
            espView?.entities = emptyList()
            espView?.invalidate()
            return
        }
        val list = ArrayList<EspEntity>(count)
        val entries = parts[2].split(";")
        for (entry in entries) {
            if (entry.isEmpty()) continue
            val f = entry.split(",")
            if (f.size < 7) continue
            val cx = f[0].toFloatOrNull() ?: continue
            val cy = f[1].toFloatOrNull() ?: continue
            val cz = f[2].toFloatOrNull() ?: continue
            val dist = f[3].toFloatOrNull() ?: continue
            val w = f[4].toFloatOrNull() ?: continue
            val h = f[5].toFloatOrNull() ?: continue
            val name = hexToUtf8(f[6])
            list.add(EspEntity(cx, cy, cz, dist, w, h, name))
        }
        val v = espView ?: return
        v.entities = list
        v.invalidate()
    }

    private fun hexToUtf8(hex: String): String {
        if (hex.isEmpty() || hex.length % 2 != 0) return "Player"
        return try {
            val bytes = ByteArray(hex.length / 2) {
                hex.substring(it * 2, it * 2 + 2).toInt(16).toByte()
            }
            String(bytes, Charsets.UTF_8)
        } catch (_: Exception) {
            "Player"
        }
    }

    private fun baseLp(w: Int, h: Int, type: Int) = WindowManager.LayoutParams(
        w, h, type,
        WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
        PixelFormat.TRANSLUCENT
    )

    private fun showPanel(x: Int, y: Int) {
        panel?.let { runCatching { wm.removeView(it) } }

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            background = round(C_BG, 14, C_BORDER, 1)
        }
        panel = root

        val sidebar = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = round(C_SIDEBAR, 14)
            setPadding(dp(8), dp(10), dp(8), dp(10))
            gravity = Gravity.CENTER_HORIZONTAL
        }
        sidebar.addView(TextView(this).apply {
            text = "NX"
            setTextColor(C_ACCENT)
            textSize = 16f
            setTypeface(typeface, Typeface.BOLD)
            setPadding(0, 0, 0, dp(10))
        })
        Features.tabs.forEach { name ->
            val selected = name == tab
            val btn = TextView(this).apply {
                text = name
                textSize = 9f
                gravity = Gravity.CENTER
                setTextColor(if (selected) Color.WHITE else C_MUTED)
                background = round(if (selected) C_ACCENT else C_CARD, 8, C_BORDER, 1)
                setPadding(dp(6), dp(8), dp(6), dp(8))
                setOnClickListener { tab = name; renderContent() }
            }
            sidebar.addView(btn, LinearLayout.LayoutParams(dp(54), LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = dp(6)
            })
        }
        root.addView(sidebar)

        val main = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        root.addView(main)

        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        header.addView(TextView(this).apply {
            text = "NX SERVICES"
            setTextColor(C_TEXT)
            textSize = 11f
            setTypeface(typeface, Typeface.BOLD)
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        })
        header.addView(TextView(this).apply {
            text = "—"
            setTextColor(C_TEXT)
            textSize = 16f
            setPadding(dp(8), 0, dp(8), 0)
            setOnClickListener { collapseToBall() }
        })
        header.addView(TextView(this).apply {
            text = "✕"
            setTextColor(C_ACCENT)
            textSize = 14f
            setPadding(dp(6), 0, 0, 0)
            setOnClickListener { stopSelf() }
        })
        main.addView(header)

        val scroll = ScrollView(this).apply {
            layoutParams = LinearLayout.LayoutParams(dp(230), dp(190))
        }
        content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        scroll.addView(content)
        main.addView(scroll)

        statusView = TextView(this).apply {
            text = "Desconectado"
            setTextColor(C_MUTED)
            textSize = 7f
            maxLines = 14
            ellipsize = TextUtils.TruncateAt.END
            setPadding(0, dp(4), 0, 0)
        }
        main.addView(statusView)

        renderContent()

        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        else
            WindowManager.LayoutParams.TYPE_PHONE

        lpPanel = baseLp(WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT, type).apply {
            gravity = Gravity.TOP or Gravity.START
            this.x = x
            this.y = y
        }

        header.setOnTouchListener(object : View.OnTouchListener {
            var sx = 0; var sy = 0; var tx = 0f; var ty = 0f
            override fun onTouch(v: View, e: MotionEvent): Boolean {
                val lp = lpPanel ?: return false
                when (e.action) {
                    MotionEvent.ACTION_DOWN -> { sx = lp.x; sy = lp.y; tx = e.rawX; ty = e.rawY }
                    MotionEvent.ACTION_MOVE -> {
                        lp.x = sx + (e.rawX - tx).toInt()
                        lp.y = sy + (e.rawY - ty).toInt()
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
        val x = lp?.x ?: dp(10)
        val y = lp?.y ?: dp(80)
        panel?.let { runCatching { wm.removeView(it) } }
        panel = null

        val b = TextView(this).apply {
            text = "NX"
            setTextColor(Color.WHITE)
            textSize = 11f
            gravity = Gravity.CENTER
            setTypeface(typeface, Typeface.BOLD)
            background = round(C_ACCENT, 24, C_BORDER, 2)
        }
        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        else
            WindowManager.LayoutParams.TYPE_PHONE
        lpBall = baseLp(dp(46), dp(46), type).apply {
            gravity = Gravity.TOP or Gravity.START
            this.x = x; this.y = y
        }
        b.setOnTouchListener(object : View.OnTouchListener {
            var sx = 0; var sy = 0; var tx = 0f; var ty = 0f; var moved = false
            override fun onTouch(v: View, e: MotionEvent): Boolean {
                val blp = lpBall ?: return false
                when (e.action) {
                    MotionEvent.ACTION_DOWN -> { sx = blp.x; sy = blp.y; tx = e.rawX; ty = e.rawY; moved = false; return true }
                    MotionEvent.ACTION_MOVE -> {
                        val dx = e.rawX - tx; val dy = e.rawY - ty
                        if (kotlin.math.abs(dx) > dp(5) || kotlin.math.abs(dy) > dp(5)) moved = true
                        blp.x = sx + dx.toInt(); blp.y = sy + dy.toInt()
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
            background = round(C_CARD, 8, C_BORDER, 1)
            setPadding(dp(8), dp(5), dp(6), dp(5))
        }
        row.addView(TextView(this).apply {
            text = title
            setTextColor(C_TEXT)
            textSize = 10f
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        })
        row.addView(right)
        parent.addView(row, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4) })
    }

    private fun resendState() {
        if (state["aimbot"] == true) client.send("AIMON")
        client.send("SETPART ${selectedOption["aim_part"] ?: 1}")
        client.send("SETFOV ${values["aim_fov"] ?: 165f}")
        if (state["aim_show_fov"] == true) {
            showFovOverlay()
            fovView?.fovDeg = values["aim_fov"] ?: 165f
            fovView?.invalidate()
        }
        if (state["esp_on"] == true) {
            client.send("ESPON 1")
            showEspOverlay()
        }
    }

    private fun onToggleChanged(id: String, checked: Boolean) {
        state[id] = checked
        when (id) {
            "aimbot" -> client.send(if (checked) "AIMON" else "AIMOFF")
            "aim_show_fov" -> if (checked) showFovOverlay() else hideFovOverlay()
            "esp_on" -> {
                client.send(if (checked) "ESPON 1" else "ESPON 0")
                if (checked) showEspOverlay() else hideEspOverlay()
            }
            "esp_box" -> { espView?.drawBox = checked; espView?.invalidate() }
            "esp_line" -> { espView?.drawLine = checked; espView?.invalidate() }
            "esp_name" -> { espView?.drawName = checked; espView?.invalidate() }
            "esp_dist" -> { espView?.drawDist = checked; espView?.invalidate() }
        }
    }

    private fun renderContent() {
        if (!::content.isInitialized) return
        content.removeAllViews()

        Features.all.filter { it.tab == tab }.forEach { f ->
            when (f.kind) {
                Kind.TOGGLE -> {
                    val sw = Switch(this).apply {
                        isChecked = state[f.id] ?: false
                        setOnCheckedChangeListener { _, checked -> onToggleChanged(f.id, checked) }
                    }
                    addCardRow(content, f.label, sw)
                }
                Kind.SLIDER -> {
                    val box = LinearLayout(this).apply {
                        orientation = LinearLayout.VERTICAL
                        background = round(C_CARD, 8, C_BORDER, 1)
                        setPadding(dp(8), dp(4), dp(8), dp(2))
                        layoutParams = LinearLayout.LayoutParams(
                            LinearLayout.LayoutParams.MATCH_PARENT,
                            LinearLayout.LayoutParams.WRAP_CONTENT
                        ).apply { bottomMargin = dp(4) }
                    }
                    val label = TextView(this).apply {
                        text = "${f.label}: ${values[f.id] ?: f.default}"
                        setTextColor(C_TEXT)
                        textSize = 10f
                    }
                    val sb = SeekBar(this).apply {
                        max = (f.max - f.min).toInt()
                        progress = ((values[f.id] ?: f.default) - f.min).toInt()
                        setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                            override fun onProgressChanged(s: SeekBar?, p: Int, fromUser: Boolean) {
                                val v = f.min + p
                                values[f.id] = v
                                label.text = "${f.label}: $v"
                                when (f.id) {
                                    "aim_fov" -> {
                                        client.send("SETFOV $v")
                                        fovView?.fovDeg = v
                                        fovView?.invalidate()
                                    }
                                }
                            }
                            override fun onStartTrackingTouch(s: SeekBar?) {}
                            override fun onStopTrackingTouch(s: SeekBar?) {}
                        })
                    }
                    box.addView(label)
                    box.addView(sb)
                    content.addView(box)
                }
                Kind.DROPDOWN -> {
                    val box = LinearLayout(this).apply {
                        orientation = LinearLayout.VERTICAL
                        background = round(C_CARD, 8, C_BORDER, 1)
                        setPadding(dp(8), dp(4), dp(8), dp(4))
                        layoutParams = LinearLayout.LayoutParams(
                            LinearLayout.LayoutParams.MATCH_PARENT,
                            LinearLayout.LayoutParams.WRAP_CONTENT
                        ).apply { bottomMargin = dp(4) }
                    }
                    box.addView(TextView(this).apply {
                        text = f.label
                        setTextColor(C_MUTED)
                        textSize = 9f
                    })
                    val sp = Spinner(this).apply {
                        adapter = ArrayAdapter(this@OverlayService, android.R.layout.simple_spinner_dropdown_item, f.options)
                        setSelection(selectedOption[f.id] ?: 0)
                        onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                            override fun onItemSelected(parent: AdapterView<*>?, view: View?, pos: Int, id: Long) {
                                selectedOption[f.id] = pos
                                if (f.id == "aim_part") client.send("SETPART $pos")
                            }
                            override fun onNothingSelected(parent: AdapterView<*>?) {}
                        }
                    }
                    box.addView(sp)
                    content.addView(box)
                }
            }
        }

        if (tab == "AIM") {
            val b = Button(this).apply {
                text = "DIAG POS"
                textSize = 9f
                setOnClickListener {
                    diagBuf.setLength(0)
                    statusView.text = "D: aguarde..."
                    client.send("DIAGPOS")
                }
            }
            content.addView(b, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(6) })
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
        hideEspOverlay()
        hideFovOverlay()
        client.close()
    }
}
