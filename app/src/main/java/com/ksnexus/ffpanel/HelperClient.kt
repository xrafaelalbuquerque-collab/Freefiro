package com.ksnexus.ffpanel

import android.os.Handler
import android.os.Looper
import java.io.BufferedReader
import java.io.BufferedWriter
import java.io.InputStreamReader
import java.io.OutputStreamWriter
import java.net.Socket

class HelperClient {
    private var socket: Socket? = null
    private var writer: BufferedWriter? = null
    private val ui = Handler(Looper.getMainLooper())
    @Volatile private var running = false
    @Volatile private var connected = false
    private var lastRestart = 0L

    var onLine: ((String) -> Unit)? = null
    var onConnected: (() -> Unit)? = null
    var onDisconnected: (() -> Unit)? = null
    var onNeedRestart: (() -> Unit)? = null

    fun connect() {
        if (running) return
        running = true
        Thread {
            while (running) {
                try {
                    val s = Socket("127.0.0.1", 27015)
                    s.tcpNoDelay = true
                    socket = s
                    writer = BufferedWriter(OutputStreamWriter(s.getOutputStream()))
                    connected = true
                    ui.post {
                        onConnected?.invoke()
                        onLine?.invoke("OK conectado ao helper")
                    }
                    BufferedReader(InputStreamReader(s.getInputStream())).forEachLine { line ->
                        ui.post { onLine?.invoke(line) }
                    }
                } catch (_: Exception) {
                }
                if (connected) {
                    connected = false
                    runCatching { writer?.close() }
                    runCatching { socket?.close() }
                    writer = null
                    socket = null
                    ui.post { onDisconnected?.invoke() }
                }
                val now = System.currentTimeMillis()
                if (now - lastRestart > 15000) {
                    lastRestart = now
                    ui.post { onNeedRestart?.invoke() }
                }
                try { Thread.sleep(1000) } catch (_: InterruptedException) {}
            }
        }.start()
    }

    @Synchronized
    fun send(cmd: String) {
        try {
            val w = writer
            if (w != null && connected) {
                w.write(cmd)
                w.newLine()
                w.flush()
            }
        } catch (_: Exception) {
            runCatching { writer?.close() }
            runCatching { socket?.close() }
            connected = false
        }
    }

    fun close() {
        running = false
        runCatching { writer?.close() }
        runCatching { socket?.close() }
    }
}
