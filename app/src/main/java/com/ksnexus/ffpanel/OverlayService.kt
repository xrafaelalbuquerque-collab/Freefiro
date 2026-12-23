package com.ksnexus.ffpanel

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.graphics.Color
import android.graphics.PixelFormat
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView

class OverlayService : Service() {
    private lateinit var wm: WindowManager
    private var panel: LinearLayout? = null
    private var ball: TextView? = null
    private lateinit var content: LinearLayout
    private lateinit var footer: TextView
    private lateinit var logView: TextView
    private lateinit var client: HelperClient
    private val ui = Handler(Looper.getMainLooper())

    private var tab = "AIM"
    private val state = mutableMapOf<String, Boolean>()
    private val values = mutableMapOf<String, Float>()
    private val logs = mutableListOf<String>()
    private val players = mutableListOf<Pair<String, String>>() // addr to label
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
        client.onConnected = { client.send("ATTACH") }
        client.connect()
        showPanel(24, 80)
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
            logs.add(line)
            while (logs.size > 30) logs.removeAt(0)
            if (::footer.isInitialized) {
                footer.text = line.take(80)
                footer.setTextColor(if (line.startsWith("ERR") || line.startsWith("LOCKED")) C_ERR else C_OK)
            }
            if (::logView.isInitialized) {
                logView.text = logs.joinToString("\n")
            }
            if (line.startsWith("PROBE ")) parsePlayers(line)
            if (line.startsWith("OK local=")) {
                selectedLocal = line.substringAfter("local=").substringBefore(" ").trim()
                if (tab == "CONFIG") renderContent()
            }
        }
    }

    private fun parsePlayers(line: String) {
        val re = Regex("\\[(\\d+)\\]=(0x[0-9a-fA-F]+) team=(\\d+) nome=\"([^\"]*)\"")
        players.clear()
        re.findAll(line).forEach { m ->
            players.add(m.groupValues[2] to "${m.groupValues[4]}  (time ${m.groupValues[3]})")
        }
        if (tab == "CONFIG") renderContent()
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

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = round(C_BG, 16, C_BORDER, 1)
            setPadding(dp(14), dp(12), dp(14), dp(10))
        }
        panel = root

        // Header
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
            textSize = 16f
            setTypeface(typeface, android.graphics.Typeface.BOLD)
        })
        titleBox.addView(TextView(this).apply {
            text = "FREE FIRE · PAINEL EXTERNO"
            setTextColor(C_MUTED)
            textSize = 9f
        })
        val minBtn = TextView(this).apply {
            text = "—"
            setTextColor(C_TEXT)
            textSize = 20f
            setPadding(dp(10), 0, dp(10), 0)
            setOnClickListener { collapseToBall() }
        }
        val closeBtn = TextView(this).apply {
            text = "✕"
            setTextColor(C_MUTED)
            textSize = 16f
            setPadding(dp(8), 0, 0, 0)
            setOnClickListener { stopSelf() }
        }
        header.addView(titleBox)
        header.addView(minBtn)
        header.addView(closeBtn)
        root.addView(header)

        // Tabs
        val tabRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, dp(10), 0, dp(8))
        }
        Features.tabs.forEach { name ->
            val selected = name == tab
            val pill = TextView(this).apply {
                text = name
                textSize = 10f
                gravity = Gravity.CENTER
                setPadding(dp(4), dp(7), dp(4), dp(7))
                setTextColor(if (selected) Color.BLACK else C_TEXT)
                background = round(if (selected) C_ACCENT else C_CARD, 8, C_BORDER, if (selected) 0 else 1)
                setOnClickListener { tab = name; renderContent() }
            }
            tabRow.addView(pill, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = dp(4)
            })
        }
        root.addView(tabRow)

        // Content scroll
        val scroll = ScrollView(this).apply {
            layoutParams = LinearLayout.LayoutParams(dp(340), dp(340))
        }
        content = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
        }
        scroll.addView(content)
        root.addView(scroll)

        // Footer
        footer = TextView(this).apply {
            text = "conectando ao helper..."
            setTextColor(C_MUTED)
            textSize = 9f
            maxLines = 1
            ellipsize = android.text.TextUtils.TruncateAt.END
            setPadding(0, dp(6), 0, 0)
        }
        root.addView(footer)

        renderContent()

        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        else WindowManager.LayoutParams.TYPE_PHONE

        lpPanel = baseLp(WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT, type).apply {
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
        val x = lp?.x ?: dp(16)
        val y = lp?.y ?: dp(120)
        panel?.let { runCatching { wm.removeView(it) } }
        panel = null

        val b = TextView(this).apply {
            text = "NX"
            setTextColor(Color.WHITE)
            textSize = 13f
            gravity = Gravity.CENTER
            setTypeface(typeface, android.graphics.Typeface.BOLD)
            background = round(0xEE0B0E14.toInt(), 28, C_ACCENT, 2)
        }
        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        else WindowManager.LayoutParams.TYPE_PHONE
        lpBall = baseLp(dp(54), dp(54), type).apply {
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
                        if (kotlin.math.abs(dx) > dp(6) || kotlin.math.abs(dy) > dp(6)) moved = true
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
            background = round(C_CARD, 10, C_BORDER, 1)
            setPadding(dp(12), dp(8), dp(8), dp(8))
        }
        val tv = TextView(this).apply {
            text = title
            setTextColor(C_TEXT)
            textSize = 12f
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        row.addView(tv)
        row.addView(right)
        parent.addView(row, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { bottomMargin = dp(6) })
    }

    private fun renderContent() {
        if (!::content.isInitialized) return
        content.removeAllViews()

        if (tab == "CONFIG") {
            // Botões de controle
            val ctl = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            listOf("AUTO RESOLVER" to "ATTACH", "ESCANEAR" to "RESCAN", "HEAL" to "HEAL").forEach { (label, cmd) ->
                ctl.addView(Button(this).apply {
                    text = label
                    textSize = 9f
                    setOnClickListener { client.send(cmd) }
                }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            }
            content.addView(ctl)

            // Jogador local
            content.addView(TextView(this).apply {
                text = "JOGADOR LOCAL"
                setTextColor(C_ACCENT)
                textSize = 10f
                setPadding(0, dp(8), 0, dp(4))
            })
            if (players.isEmpty()) {
                content.addView(TextView(this).apply {
                    text = "Toque em ESCANEAR para listar"
                    setTextColor(C_MUTED)
                    textSize = 10f
                })
            } else {
                players.forEach { (addr, label) ->
                    val sel = addr == selectedLocal
                    val btn = TextView(this).apply {
                        text = (if (sel) "● " else "○ ") + label
                        setTextColor(if (sel) Color.BLACK else C_TEXT)
                        textSize = 11f
                        setPadding(dp(10), dp(7), dp(10), dp(7))
                        background = round(if (sel) C_ACCENT else C_CARD, 8, C_BORDER, if (sel) 0 else 1)
                        setOnClickListener { client.send("LOCAL $addr") }
                    }
                    content.addView(btn, LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT,
                        LinearLayout.LayoutParams.WRAP_CONTENT
                    ).apply { bottomMargin = dp(4) })
                }
            }

            // God Mode em destaque
            val sw = Switch(this).apply {
                isChecked = state["god_mode"] ?: false
                setOnCheckedChangeListener { _, checked ->
                    state["god_mode"] = checked
                    client.send("SET god_mode ${if (checked) 1 else 0}")
                }
            }
            addCardRow(content, "God Mode (Vida Infinita)", sw)

            // Log
            content.addView(TextView(this).apply {
                text = "LOG"
                setTextColor(C_ACCENT)
                textSize = 10f
                setPadding(0, dp(8), 0, dp(4))
            })
            logView = TextView(this).apply {
                text = logs.joinToString("\n")
                setTextColor(C_MUTED)
                textSize = 8f
                setTypeface(android.graphics.Typeface.MONOSPACE)
                background = round(C_CARD, 8, C_BORDER, 1)
                setPadding(dp(8), dp(8), dp(8), dp(8))
            }
            content.addView(logView)
        } else {
            if (tab == "SKINS") {
                content.addView(TextView(this).apply {
                    text = "ID DO AVATAR (SKIN)"
                    setTextColor(C_ACCENT)
                    textSize = 10f
                    setPadding(0, 0, 0, dp(4))
                })
                val input = android.widget.EditText(this).apply {
                    hint = "ex.: 123456"
                    setTextColor(C_TEXT)
                    setHintTextColor(C_MUTED)
                    background = round(C_CARD, 8, C_BORDER, 1)
                    setPadding(dp(10), dp(8), dp(10), dp(8))
                }
                content.addView(input)
                content.addView(Button(this).apply {
                    text = "APLICAR SKIN"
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
                                background = round(C_CARD, 10, C_BORDER, 1)
                                setPadding(dp(12), dp(8), dp(12), dp(4))
                                layoutParams = LinearLayout.LayoutParams(
                                    LinearLayout.LayoutParams.MATCH_PARENT,
                                    LinearLayout.LayoutParams.WRAP_CONTENT
                                ).apply { bottomMargin = dp(6) }
                            }
                            val label = TextView(this).apply {
                                text = "${f.label}: ${values[f.id] ?: f.default}"
                                setTextColor(C_TEXT)
                                textSize = 12f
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
