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
    var onLine: ((String) -> Unit)? = null
    var onConnected: (() -> Unit)? = null

    fun connect() {
        Thread {
            for (attempt in 0 until 40) {
                try {
                    val s = Socket("127.0.0.1", 27015)
                    socket = s
                    writer = BufferedWriter(OutputStreamWriter(s.getOutputStream()))
                    ui.post {
                        onConnected?.invoke()
                        onLine?.invoke("conectado ao helper")
                    }
                    BufferedReader(InputStreamReader(s.getInputStream())).forEachLine { line ->
                        ui.post { onLine?.invoke(line) }
                    }
                    return@Thread
                } catch (_: Exception) {
                    try {
                        Thread.sleep(500)
                    } catch (_: InterruptedException) {
                    }
                }
            }
            ui.post { onLine?.invoke("helper offline: porta 27015 nao respondeu") }
        }.start()
    }

    @Synchronized
    fun send(cmd: String) {
        Thread {
            try {
                writer?.apply {
                    write(cmd)
                    newLine()
                    flush()
                }
            } catch (_: Exception) {
            }
        }.start()
    }

    fun close() {
        runCatching { writer?.close() }
        runCatching { socket?.close() }
    }
}
