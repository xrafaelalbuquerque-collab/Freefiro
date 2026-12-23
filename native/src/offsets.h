#pragma once
#include <cstdint>

constexpr uint64_t UNKNOWN = ~uint64_t{0};

struct Offsets {
    // Confirmados no dump 1.135.1 (COW.GamePlay.Player)
    uint64_t player_main_camera_transform = 0x460;
    uint64_t player_team_mode_id          = 0x4ac;
    uint64_t player_original_nick_name    = 0x510;
    uint64_t player_follow_camera         = 0x710;
    uint64_t player_avatar_manager        = 0x7f0;

    // Layout IL2CPP String
    uint64_t string_length = 0x10;
    uint64_t string_chars  = 0x14;

    // CANDIDATOS (não medidos na 1.135.1; validados em runtime)
    uint64_t entity_cached_transform = 0x58;   // candidato: Player.m_CachedTransform
    uint64_t transform_pos_offset    = 0x38;   // candidato: posição no Transform nativo
    uint64_t player_aim_quat         = 0x1C94; // candidato: quaternion de mira

    // Preenchidos em runtime pelo decodificador ARM64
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
