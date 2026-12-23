package com.ksnexus.ffpanel

enum class Kind { TOGGLE, SLIDER }

data class Feature(
    val id: String,
    val label: String,
    val tab: String,
    val kind: Kind = Kind.TOGGLE,
    val min: Float = 0f,
    val max: Float = 100f,
    val default: Float = 0f
)

object Features {
    val tabs = listOf("AIM", "ESP", "EXPLOITS", "SKINS", "CONFIG")

    val all = listOf(
        Feature("aimbot_collider", "Aimbot Collider", "AIM"),
        Feature("aimbot_safe", "Aimbot Safe (Pescoço/Ombro)", "AIM"),
        Feature("aimbot_sniper", "Aimbot Sniper", "AIM"),
        Feature("aimbot_scope", "Aimbot Scope", "AIM"),
        Feature("silent_aim", "Silent Aim", "AIM"),
        Feature("no_recoil", "No Recoil", "AIM"),
        Feature("ignore_bots", "Ignore Bots", "AIM"),
        Feature("ignore_knocked", "Ignore Knocked", "AIM"),
        Feature("fov", "FOV", "AIM", Kind.SLIDER, 10f, 360f, 120f),

        Feature("box", "Caixa/Box", "ESP"),
        Feature("name", "Name", "ESP"),
        Feature("healthbar", "Barra de Vida", "ESP"),
        Feature("distance", "Distância", "ESP"),
        Feature("skeleton", "Skeleton", "ESP"),
        Feature("lines", "Linhas", "ESP"),
        Feature("esp_360", "ESP 360", "ESP"),

        Feature("headtrick", "HeadTrick", "EXPLOITS"),
        Feature("soco_longe", "Soco Longe", "EXPLOITS"),
        Feature("insta_reload", "Insta Reload", "EXPLOITS"),
        Feature("aimlock", "AimLock", "EXPLOITS"),
        Feature("fast_medkit", "Fast MedKit", "EXPLOITS"),
        Feature("auto_revive", "Auto Revive", "EXPLOITS"),
        Feature("ghost_mode", "Ghost Mode", "EXPLOITS"),
        Feature("no_fire_delay", "No Fire Delay", "EXPLOITS"),
        Feature("unlock_144", "Unlock 144 FPS", "EXPLOITS"),
        Feature("semi_tela_parada", "Semi Tela Parada", "EXPLOITS")
    )
}
