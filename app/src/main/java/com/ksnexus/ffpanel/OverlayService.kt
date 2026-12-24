package com.ksnexus.ffpanel

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.graphics.Color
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
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView

class OverlayService : Service() {
    private lateinit var wm: WindowManager
    private var panel: LinearLayout? = null
    private var ball: TextView? = null
    private lateinit var content: LinearLayout
    private lateinit var statusView: TextView
    private lateinit var client: HelperClient
    private val ui = Handler(Looper.getMainLooper())

    private var tab = "AIM"
    private val state = mutableMapOf<String, Boolean>()
    private val values = mutableMapOf<String, Float>()
    private val selectedOption = mutableMapOf<String, Int>()
    private var helperStatus = "Desconectado"
    private var statusOk = false

    private val C_BG = 0xF2180D21.toInt()
    private val C_SIDEBAR = 0xFF120919.toInt()
    private val C_CARD = 0xFF23142E.toInt()
    private val C_ACCENT = 0xFFFF2D78.toInt()
    private val C_CYAN = 0xFF00D1FF.toInt()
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
        client = HelperClient()
        client.onLine = { line -> onHelperLine(line) }
        client.onConnected = {
            helperStatus = "Conectado"
            statusOk = true
            updateStatus()
            client.send("ATTACH")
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

    private fun onHelperLine(line: String) {
        ui.post {
            when {
                line.startsWith("OK AIM ON") -> setStatus("Ativado", true)
                line.startsWith("OK AIM OFF") -> setStatus("Desativado", true)
                line.startsWith("OK") -> setStatus(line.take(70), true)
                line.startsWith("ERR") -> setStatus(line.take(70), false)
                else -> setStatus(line.take(70), false)
            }
        }
    }

    private fun setStatus(msg: String, ok: Boolean) {
        helperStatus = msg
        statusOk = ok
        updateStatus()
    }

    private fun updateStatus() {
        if (!::statusView.isInitialized) return
        statusView.text = "Status: $helperStatus"
        statusView.setTextColor(if (statusOk) C_OK else C_ERR)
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

        // Sidebar
        val sidebar = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = round(C_SIDEBAR, 14)
            setPadding(dp(8), dp(10), dp(8), dp(10))
            gravity = Gravity.CENTER_HORIZONTAL
        }
        val logo = TextView(this).apply {
            text = "NX"
            setTextColor(C_ACCENT)
            textSize = 16f
            setTypeface(typeface, Typeface.BOLD)
            setPadding(0, 0, 0, dp(10))
        }
        sidebar.addView(logo)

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
            sidebar.addView(btn, LinearLayout.LayoutParams(dp(56), LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = dp(6)
            })
        }
        root.addView(sidebar)

                // Main area
        val main = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        root.addView(main)

        // Header bar
        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val title = TextView(this).apply {
            text = "SH PROXY MENU"
            setTextColor(C_TEXT)
            textSize = 11f
            setTypeface(typeface, Typeface.BOLD)
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        val minBtn = TextView(this).apply {
            text = "—"
            setTextColor(C_TEXT)
            textSize = 16f
            setPadding(dp(8), 0, dp(8), 0)
            setOnClickListener { collapseToBall() }
        }
        val closeBtn = TextView(this).apply {
            text = "✕"
            setTextColor(C_ACCENT)
            textSize = 14f
            setPadding(dp(6), 0, 0, 0)
            setOnClickListener { stopSelf() }
        }
        header.addView(title)
        header.addView(minBtn)
        header.addView(closeBtn)
        main.addView(header)

        statusView = TextView(this).apply {
            text = "Status: Desconectado"
            setTextColor(C_MUTED)
            textSize = 9f
            setPadding(0, dp(4), 0, dp(6))
        }
        main.addView(statusView)

        val scroll = ScrollView(this).apply {
            layoutParams = LinearLayout.LayoutParams(dp(250), dp(190))
        }
        content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        scroll.addView(content)
        main.addView(scroll)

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
        val tv = TextView(this).apply {
            text = title
            setTextColor(C_TEXT)
            textSize = 10f
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        row.addView(tv)
        row.addView(right)
        parent.addView(row, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(4) })
    }

    private fun renderContent() {
        if (!::content.isInitialized) return
        content.removeAllViews()

        Features.all.filter { it.tab == tab }.forEach { f ->
            when (f.kind) {
                Kind.TOGGLE -> {
                    val sw = Switch(this).apply {
                        isChecked = state[f.id] ?: false
                        setOnCheckedChangeListener { _, checked ->
                            state[f.id] = checked
                            when (f.id) {
                                "aimbot" -> client.send(if (checked) "AIMON" else "AIMOFF")
                                "aim_part" -> {}
                                else -> {
                                    // status real para funções ainda não ligadas
                                    setStatus("Failed (não ativo nesta build)", false)
                                }
                            }
                        }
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
                                if (f.id == "aim_fov") client.send("SETFOV $v")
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
                Kind.RADIO -> {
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
                    val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
                    f.options.forEachIndexed { idx, opt ->
                        val b = Button(this).apply {
                            text = opt
                            textSize = 8f
                            setOnClickListener { selectedOption[f.id] = idx }
                        }
                        row.addView(b, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
                    }
                    box.addView(row)
                    content.addView(box)
                }
            }
        }

                if (tab == "CONFIG") {
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            row.addView(Button(this).apply {
                text = "ESCANEAR"
                textSize = 9f
                setOnClickListener { client.send("RESCAN") }
            }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            row.addView(Button(this).apply {
                text = "TESTE ESP"
                textSize = 9f
                setOnClickListener { client.send("ESP") }
            }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            content.addView(row)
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
        client.close()
    }
}
