package com.ksnexus.ffpanel

enum class Kind { TOGGLE, SLIDER, RADIO, DROPDOWN }

data class Feature(
    val id: String,
    val label: String,
    val tab: String,
    val kind: Kind = Kind.TOGGLE,
    val min: Float = 0f,
    val max: Float = 100f,
    val default: Float = 0f,
    val options: List<String> = emptyList()
)

object Features {
    val tabs = listOf("AIM", "ESP", "EXPLOITS", "SKINS", "CONFIG")

    val all = listOf(
        Feature("aimbot", "Ativar Aimbot", "AIM"),
        Feature("aim_walls", "Puxar em Paredes", "AIM"),
        Feature("aim_show_fov", "Exibir FOV", "AIM"),
        Feature("aim_fov", "Regular FOV", "AIM", Kind.SLIDER, 10f, 360f, 165f),
        Feature("aim_part", "Puxada", "AIM", Kind.DROPDOWN, options = listOf("Peito", "Cabeça")),
        Feature("aim_mode", "Tipo de Aimbot", "AIM", Kind.RADIO, options = listOf("Ao Atirar", "Ao Olhar")),
        Feature("esp_box", "Caixa/Box", "ESP"),
        Feature("esp_name", "Name", "ESP"),
        Feature("esp_health", "Barra de Vida", "ESP"),
        Feature("esp_dist", "Distância", "ESP"),
        Feature("esp_line", "Linha", "ESP"),
        Feature("headtrick", "HeadTrick", "EXPLOITS"),
        Feature("soco_longe", "Soco Longe", "EXPLOITS"),
        Feature("insta_reload", "Insta Reload", "EXPLOITS"),
        Feature("no_recoil", "No Recoil", "EXPLOITS"),
        Feature("fast_medkit", "Fast MedKit", "EXPLOITS"),
        Feature("stream_mode", "Stream Mode", "CONFIG"),
        Feature("save_config", "Save Config", "CONFIG")
    )
}
