#pragma once
#include <cstdint>

constexpr uint64_t UNKNOWN = ~uint64_t{0};

struct Offsets {
    // Confirmados no dump 1.135.1
    uint64_t player_umadata               = 0xb8;
    uint64_t player_main_camera_transform = 0x460;
    uint64_t player_team_mode_id          = 0x4ac;
    uint64_t player_original_nick_name    = 0x510;
    uint64_t player_avatar_manager        = 0x7f0;
    uint64_t player_aim_quat              = 0x1c9c;

    // UMAData (dump anterior)
    uint64_t uma_is_local_player = 0x80;
    uint64_t uma_is_teammate     = 0x81;
    uint64_t uma_animator        = 0xe0;
    uint64_t uma_root            = 0x120;
    uint64_t uma_height          = 0x140;
    uint64_t uma_radius          = 0x144;

    // IL2CPP String
    uint64_t string_length = 0x10;
    uint64_t string_chars  = 0x14;

    // Transform nativo Unity (não declarado no dump; validado em runtime)
    uint64_t transform_cached_ptr = 0x10;
    uint64_t transform_rotation   = 0x38;
    uint64_t transform_position   = 0x48;

    // Candidato principal de Transform no Player (base class; calibrado em runtime)
    uint64_t tf_candidate_primary = 0x58;
};
inline Offsets g_off;
