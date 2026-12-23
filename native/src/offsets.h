#pragma once
#include <cstdint>

constexpr uint64_t UNKNOWN = ~uint64_t{0};

// Fonte: dump.cs do usuário (build 1.135.1), classes COW.* e BaseGame.
// Field offsets são a partir do ponteiro do objeto.
// RVAs de métodos ficam separadas em MethodRva; NÃO são field offsets.
struct Offsets {
    // COW.GamePlay.Player — confirmado
    uint64_t player_main_camera_transform = 0x460;
    uint64_t player_team_mode_id          = 0x4ac;
    uint64_t player_original_nick_name    = 0x510;
    uint64_t player_follow_camera         = 0x710;
    uint64_t player_avatar_manager        = 0x7f0;

    // COW.MatchGame — confirmado
    uint64_t match_m_match                = 0x90;
    uint64_t match_m_replication_entities = 0xc8;
    uint64_t match_m_gridata_pool         = 0xd8;
    uint64_t match_m_camera_controller    = 0xe0;

    // Estáticos (não resolvidos pelo helper externo ainda)
    uint64_t facade_current_game          = 0x0;
    uint64_t facade_current_match_game    = 0x8;
    uint64_t basegame_s_all_entities      = 0x8;

    // Layout IL2CPP String
    uint64_t string_length = 0x10;
    uint64_t string_chars  = 0x14;

    // AINDA DESCONHECIDOS
    uint64_t player_position          = UNKNOWN;
    uint64_t player_health            = UNKNOWN;
    uint64_t transform_local_position = UNKNOWN;
};

inline Offsets g_off;

namespace MethodRva {
    constexpr uint64_t GameFacade_CurrentLocalPlayer            = 0x73f4e90;
    constexpr uint64_t GameFacade_CurrentLocalPlayerWithPending = 0x73f620c;
    constexpr uint64_t GameFacade_GetLocalPlayerOrObServer      = 0x73f2a8c;
    constexpr uint64_t CameraUtility_GetMainCamera              = 0x8491b9c;
    constexpr uint64_t Player_get_RootTransform                 = 0x7203fec;
    constexpr uint64_t Player_RootTF                            = 0x721cf34;
    constexpr uint64_t Player_get_HeadBoneTransform             = 0x7222278;
    constexpr uint64_t Player_GetHeadTF                         = 0x72a5e34;
    constexpr uint64_t Player_GetHipTF                          = 0x72a5fc0;
    constexpr uint64_t Player_get_NeckBone                      = 0x73a2868;
    constexpr uint64_t Player_GetAttackableCenterWS             = 0x7218aa8;
    constexpr uint64_t Player_get_NickName                      = 0x7219684;
    constexpr uint64_t Player_get_TeamIndex                     = 0x7219530;
    constexpr uint64_t Player_get_PlayerID                      = 0x71e729c;
}
