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
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView

class OverlayService : Service() {
    private lateinit var wm: WindowManager
    private lateinit var panel: LinearLayout
    private lateinit var content: LinearLayout
    private lateinit var status: TextView
    private lateinit var client: HelperClient
    private val ui = Handler(Looper.getMainLooper())
    private var tab = "AIM"
    private val state = mutableMapOf<String, Boolean>()
    private val values = mutableMapOf<String, Float>()
    private val logLines = mutableListOf<String>()

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        wm = getSystemService(WINDOW_SERVICE) as WindowManager
        client = HelperClient()
        client.onLine = { line -> appendStatus(line) }
        client.onConnected = { client.send("ATTACH") }
        client.connect()
        buildPanel()
        startForeground(1, buildNotification())
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun bg(color: Int, radius: Int) =
        GradientDrawable().apply {
            setColor(color)
            cornerRadius = dp(radius).toFloat()
        }

    private fun appendStatus(line: String) {
        ui.post {
            logLines.add(line)
            while (logLines.size > 6) logLines.removeAt(0)
            status.text = logLines.joinToString("\n")
        }
    }

    private fun buildPanel() {
        panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = bg(0xF00B0F14.toInt(), 14)
            setPadding(dp(12), dp(10), dp(12), dp(10))
        }

        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }

        val title = TextView(this).apply {
            text = "NX PANEL"
            setTextColor(0xFF33C3FF.toInt())
            textSize = 16f
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }

        val close = TextView(this).apply {
            text = "✕"
            setTextColor(Color.WHITE)
            textSize = 18f
            setPadding(dp(8), 0, 0, 0)
        }
        close.setOnClickListener { stopSelf() }

        header.addView(title)
        header.addView(close)
        panel.addView(header)

        val tabs = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        Features.tabs.forEach { name ->
            val b = Button(this).apply {
                text = name
                textSize = 10f
                setOnClickListener { tab = name; renderContent() }
            }
            tabs.addView(b, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        }
        panel.addView(tabs)

        status = TextView(this).apply {
            text = "conectando..."
            setTextColor(0xFF8FA3BF.toInt())
            textSize = 9f
            setPadding(0, dp(4), 0, dp(4))
        }
        panel.addView(status)

        val scroll = ScrollView(this).apply {
            layoutParams = LinearLayout.LayoutParams(dp(340), dp(360))
        }
        content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        scroll.addView(content)
        panel.addView(scroll)

        renderContent()

        val lp = WindowManager.LayoutParams(
            WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.WRAP_CONTENT,
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
            else
                WindowManager.LayoutParams.TYPE_PHONE,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
            PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.TOP or Gravity.START
            x = dp(12)
            y = dp(60)
        }

        header.setOnTouchListener(object : View.OnTouchListener {
            var dx = 0
            var dy = 0
            override fun onTouch(v: View, e: MotionEvent): Boolean {
                when (e.action) {
                    MotionEvent.ACTION_DOWN -> {
                        dx = lp.x - e.rawX.toInt()
                        dy = lp.y - e.rawY.toInt()
                    }
                    MotionEvent.ACTION_MOVE -> {
                        lp.x = e.rawX.toInt() + dx
                        lp.y = e.rawY.toInt() + dy
                        wm.updateViewLayout(panel, lp)
                    }
                }
                return true
            }
        })

        wm.addView(panel, lp)
    }

    private fun renderContent() {
        content.removeAllViews()

        if (tab == "CONFIG") {
            content.addView(Button(this).apply {
                text = "PROBE jogadores"
                setOnClickListener { client.send("PROBE") }
            })
            content.addView(Button(this).apply {
                text = "RESCAN players"
                setOnClickListener { client.send("RESCAN") }
            })
            content.addView(Button(this).apply {
                text = "RESOLVE curhp"
                setOnClickListener { client.send("RESOLVE curhp") }
            })
            content.addView(Button(this).apply {
                text = "RESOLVE maxhp"
                setOnClickListener { client.send("RESOLVE maxhp") }
            })
            content.addView(Button(this).apply {
                text = "RESOLVE pos"
                setOnClickListener { client.send("RESOLVE pos") }
            })
            content.addView(Button(this).apply {
                text = "RESOLVE cam"
                setOnClickListener { client.send("RESOLVE cam") }
            })
        }

        if (tab == "SKINS") {
            content.addView(TextView(this).apply {
                text = "ID do avatar (skin)"
                setTextColor(Color.WHITE)
                textSize = 12f
            })
            val input = EditText(this).apply {
                hint = "ex.: 123456"
                setTextColor(Color.WHITE)
                setHintTextColor(0xFF6B7A90.toInt())
            }
            content.addView(input)
            content.addView(Button(this).apply {
                text = "Aplicar"
                setOnClickListener { client.send("SKIN ${input.text}") }
            })
            return
        }

        Features.all.filter { it.tab == tab }.forEach { f ->
            when (f.kind) {
                Kind.TOGGLE -> content.addView(CheckBox(this).apply {
                    text = f.label
                    setTextColor(Color.WHITE)
                    textSize = 12f
                    isChecked = state[f.id] ?: false
                    setOnCheckedChangeListener { _, checked ->
                        state[f.id] = checked
                        client.send("SET ${f.id} ${if (checked) 1 else 0}")
                    }
                })

                Kind.SLIDER -> {
                    val label = TextView(this).apply {
                        text = "${f.label}: ${values[f.id] ?: f.default}"
                        setTextColor(Color.WHITE)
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
                    content.addView(label)
                    content.addView(sb)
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
        if (::panel.isInitialized) runCatching { wm.removeView(panel) }
        client.close()
    }
}
