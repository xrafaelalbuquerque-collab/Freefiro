package com.ksnexus.ffpanel

import android.content.Context
import java.security.MessageDigest

object Auth {
    private const val PREFS = "auth"
    private const val KEY_USERS = "users"
    private const val DEFAULT_USER = "ksnexus"
    private const val DEFAULT_PASS = "ff2026"

    private fun hash(s: String): String =
        MessageDigest.getInstance("SHA-256")
            .digest(s.toByteArray())
            .joinToString("") { "%02x".format(it) }

    private fun prefs(c: Context) =
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun ensureSeed(c: Context) {
        val p = prefs(c)
        if (!p.contains(KEY_USERS)) {
            p.edit().putString(KEY_USERS, "$DEFAULT_USER:${hash(DEFAULT_PASS)}").apply()
        }
    }

    fun check(c: Context, user: String, pass: String): Boolean {
        ensureSeed(c)
        val users = prefs(c).getString(KEY_USERS, "")!!.split("\n")
        val h = hash(pass)
        return users.any { it.trim() == "$user:$h" }
    }
}
