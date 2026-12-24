package com.ksnexus.ffpanel

import android.content.Context
import java.io.File

object RootHelper {
    fun start(c: Context): Boolean {
        val local = File(c.filesDir, "ffhelper")
        c.assets.open("ffhelper").use { input ->
            local.outputStream().use { input.copyTo(it) }
        }
        val cmd = "pkill -x ffhelper 2>/dev/null; " +
                "cp '${local.absolutePath}' /data/local/tmp/ffhelper && " +
                "chmod 755 /data/local/tmp/ffhelper && " +
                "(setsid /data/local/tmp/ffhelper >/dev/null 2>&1 < /dev/null &) && true"
        return try {
            val p = Runtime.getRuntime().exec(arrayOf("su", "-c", cmd))
            p.waitFor() == 0
        } catch (e: Exception) {
            false
        }
    }
}
