package com.ksnexus.ffpanel

enum class Kind { TOGGLE, SLIDER, DROPDOWN }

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
    val tabs = listOf("AIM", "ESP")

    val all = listOf(
        Feature("aimbot", "Ativar Aimbot", "AIM"),
        Feature("aim_part", "Alvo", "AIM", Kind.DROPDOWN, options = listOf("Peito", "Cabeça")),
        Feature("aim_fov", "FOV Aimbot", "AIM", Kind.SLIDER, 10f, 360f, 165f),

        Feature("esp_on", "Ativar ESP", "ESP"),
        Feature("esp_box", "Caixa", "ESP"),
        Feature("esp_line", "Linha", "ESP"),
        Feature("esp_name", "Nome", "ESP"),
        Feature("esp_dist", "Distância", "ESP"),
        Feature("esp_fov", "FOV Câmera", "ESP", Kind.SLIDER, 30f, 110f, 60f)
    )
}
