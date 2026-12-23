package com.ksnexus.ffpanel

import android.content.Intent
import android.graphics.Color
import android.os.Bundle
import android.text.InputType
import android.view.Gravity
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity

class LoginActivity : AppCompatActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setPadding(64, 0, 64, 0)
            setBackgroundColor(0xFF0B0F14.toInt())
        }

        val title = TextView(this).apply {
            text = "NX PANEL"
            textSize = 28f
            setTextColor(0xFF33C3FF.toInt())
            gravity = Gravity.CENTER
        }

        val user = EditText(this).apply {
            hint = "usuário"
            setTextColor(Color.WHITE)
            setHintTextColor(0xFF6B7A90.toInt())
        }

        val pass = EditText(this).apply {
            hint = "senha"
            setTextColor(Color.WHITE)
            setHintTextColor(0xFF6B7A90.toInt())
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
        }

        val btn = Button(this).apply { text = "ENTRAR" }
        val msg = TextView(this).apply {
            setTextColor(0xFFFF5555.toInt())
            gravity = Gravity.CENTER
        }

        btn.setOnClickListener {
            if (Auth.check(this, user.text.toString(), pass.text.toString())) {
                startActivity(Intent(this, MainActivity::class.java))
                finish()
            } else {
                msg.text = "usuário ou senha inválidos"
            }
        }

        listOf(title, user, pass, btn, msg).forEach {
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
}
