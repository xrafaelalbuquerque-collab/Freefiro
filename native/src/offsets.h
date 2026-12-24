#pragma once
#include <cstdint>

constexpr uint64_t UNKNOWN = ~uint64_t{0};

struct Offsets {
    // COW.GamePlay.Player — confirmados dump 1.135.1
    uint64_t player_main_camera_transform = 0x460;
    uint64_t player_team_mode_id          = 0x4ac;
    uint64_t player_original_nick_name    = 0x510;
    uint64_t player_follow_camera         = 0x710;
    uint64_t player_avatar_manager        = 0x7f0;
    uint64_t player_umadata               = 0xb8;

    // UMAData — do dump anterior
    uint64_t uma_is_local_player = 0x80;
    uint64_t uma_is_teammate     = 0x81;

    // Mira confirmada na auditoria (0x1c9c, não 0x1c94)
    uint64_t player_aim_quat = 0x1c9c;

    // Candidatos de posição (validados em runtime)
    uint64_t player_pos_vec3_a = 0x110;
    uint64_t player_pos_vec3_b = 0x28c;
    uint64_t player_transform_a = 0x780;
    uint64_t player_transform_b = 0xb88;
    uint64_t player_transform_c = 0x1a08;
    uint64_t native_transform_cached_ptr = 0x10;

    // IL2CPP String
    uint64_t string_length = 0x10;
    uint64_t string_chars  = 0x14;

    uint64_t player_cur_hp = UNKNOWN;
    uint64_t player_max_hp = UNKNOWN;
};

inline Offsets g_off;

namespace MethodRva {
    constexpr uint64_t Player_get_CurHP       = 0x7288dd0;
    constexpr uint64_t Player_get_MaxHP       = 0x71fd5a8;
    constexpr uint64_t Player_get_NickName    = 0x7219684;
    constexpr uint64_t Player_get_TeamIndex   = 0x7219530;
    constexpr uint64_t Transform_get_position = 0x9f254dc;
    constexpr uint64_t Camera_get_main        = 0x9ed5708;
}
