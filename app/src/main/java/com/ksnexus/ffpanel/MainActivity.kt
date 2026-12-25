package com.ksnexus.ffpanel

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.view.Gravity
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat

class MainActivity : AppCompatActivity() {
    private lateinit var status: TextView
    private val ui = Handler(Looper.getMainLooper())

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) {
                ActivityCompat.requestPermissions(
                    this,
                    arrayOf(Manifest.permission.POST_NOTIFICATIONS),
                    100
                )
            }
        }

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setPadding(48, 0, 48, 0)
            setBackgroundColor(0xFF0B0F14.toInt())
        }

        status = TextView(this).apply {
            text = "pronto"
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            setPadding(0, 24, 0, 24)
            textSize = 13f
        }

        val overlay = Button(this).apply { text = "1. Permitir sobreposição" }
        overlay.setOnClickListener {
            startActivity(
                Intent(
                    Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                    Uri.parse("package:$packageName")
                )
            )
        }

        val start = Button(this).apply { text = "2. Iniciar painel (root)" }
        start.setOnClickListener { startPanel() }

        val stop = Button(this).apply { text = "Parar" }
        stop.setOnClickListener {
            stopService(Intent(this, OverlayService::class.java))
            status.text = "painel parado"
        }

        listOf(status, overlay, start, stop).forEach {
            root.addView(
                it,
                LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                )
            )
        }
        setContentView(root)
    }

    private fun openFreeFire() {
        val pkgs = listOf("com.dts.freefireth", "com.dts.freefiremax")

        for (pkg in pkgs) {
            try {
                val p = Runtime.getRuntime().exec(
                    arrayOf("su", "-c", "monkey -p $pkg -c android.intent.category.LAUNCHER 1")
                )
                val code = p.waitFor()
                if (code == 0) return
            } catch (_: Exception) {
            }
        }

        for (pkg in pkgs) {
            val i = packageManager.getLaunchIntentForPackage(pkg)
            if (i != null) {
                i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                startActivity(i)
                return
            }
        }

        status.text = "não consegui abrir o Free Fire; abra manualmente"
    }

    private fun startPanel() {
        if (!Settings.canDrawOverlays(this)) {
            status.text = "sem permissão de sobreposição"
            return
        }
        status.text = "iniciando helper..."
        Thread {
            val ok = RootHelper.start(this)
            ui.post {
                status.text = if (ok) "helper iniciado; abrindo Free Fire..." else "falha ao iniciar helper/root"
                if (ok) {
                    ContextCompat.startForegroundService(
                        this,
                        Intent(this, OverlayService::class.java)
                    )
                    ui.postDelayed({ openFreeFire() }, 600)
                }
            }
        }.start()
    }
}
