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
        Feature("aimbot_safe", "Aimbot Safe (pescoço/ombro)", "AIM"),
        Feature("aimbot_sniper", "Aimbot Sniper", "AIM"),
        Feature("aimbot_scope", "Aimbot Scope", "AIM"),
        Feature("no_recoil", "No Recoil", "AIM"),
        Feature("silent_aim", "Silent Aim", "AIM"),
        Feature("kill_chest", "Kill In Chest", "AIM"),
        Feature("ignore_bots", "Ignore Bots", "AIM"),
        Feature("ignore_knocked", "Ignore Knocked", "AIM"),
        Feature("fov", "FOV", "AIM", Kind.SLIDER, 10f, 360f, 120f),
        Feature("watermark", "WaterMark", "ESP"),
        Feature("esp_360", "ESP 360", "ESP"),
        Feature("weapons", "Weapons (ícones/texto)", "ESP"),
        Feature("lines", "Linhas", "ESP"),
        Feature("healthbar", "Barra de vida", "ESP"),
        Feature("box", "Caixa/Box", "ESP"),
        Feature("name", "Name", "ESP"),
        Feature("rank", "ESP Rank", "ESP"),
        Feature("distance", "Distance Player", "ESP"),
        Feature("skeleton", "Skeleton", "ESP"),
        Feature("god_mode", "God Mode (Vida Infinita)", "EXPLOITS"),
        Feature("max_hp", "Max HP", "EXPLOITS"),
        Feature("auto_revive", "Auto Revive", "EXPLOITS"),
        Feature("soco_longe", "Soco Longe", "EXPLOITS"),
        Feature("insta_reload", "Insta Reload", "EXPLOITS"),
        Feature("aimlock", "AimLock", "EXPLOITS"),
        Feature("max_damage", "Max Damage", "EXPLOITS"),
        Feature("semi_tela_parada", "Semi Tela Parada", "EXPLOITS"),
        Feature("unlock_144", "Unlock 144 FPS", "EXPLOITS"),
        Feature("no_fire_delay", "No Fire Delay", "EXPLOITS"),
        Feature("pixel_bug", "Pixel Bug", "EXPLOITS"),
        Feature("rotate_player", "Rotate Player", "EXPLOITS"),
        Feature("up_player", "Up Player", "EXPLOITS"),
        Feature("headtrick", "HeadTrick", "EXPLOITS"),
        Feature("invisible", "Invisible", "EXPLOITS"),
        Feature("anti_invisible", "Anti Invisible", "EXPLOITS"),
        Feature("fast_medkit", "Fast MedKit", "EXPLOITS"),
        Feature("tatsuya_booster", "Tatsuya Booster", "EXPLOITS"),
        Feature("alok_1", "Alok Buffer 1", "EXPLOITS"),
        Feature("alok_2", "Alok Buffer 2", "EXPLOITS"),
        Feature("alok_3", "Alok Buffer 3", "EXPLOITS"),
        Feature("alok_4", "Alok Buffer 4", "EXPLOITS"),
        Feature("ghost_mode", "Ghost Mode", "EXPLOITS"),
        Feature("arma_1", "Atribuir Arma 1", "EXPLOITS"),
        Feature("arma_2", "Atribuir Arma 2", "EXPLOITS"),
        Feature("arma_3", "Atribuir Arma 3", "EXPLOITS"),
        Feature("arma_4", "Atribuir Arma 4", "EXPLOITS"),
        Feature("spoofer_name", "Spoofer Name", "EXPLOITS"),
        Feature("spoofer_badge", "Spoofer Badge", "EXPLOITS"),
        Feature("stream_mode", "Stream Mode", "CONFIG"),
        Feature("save_config", "Save Config", "CONFIG"),
        Feature("frame_rate", "Frame Rate", "CONFIG", Kind.SLIDER, 30f, 144f, 60f),
        Feature("match_counter", "Match Counter", "CONFIG"),
        Feature("keybind", "Key Bind Menu", "CONFIG")
    )
}
