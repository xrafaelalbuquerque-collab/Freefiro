#pragma once
#include <cstdint>

constexpr uint64_t UNKNOWN = ~uint64_t{0};

// Fonte: dump.cs do usuário (build 1.135.1), classes COW.*, BaseGame e métodos acima.
struct Offsets {
    // COW.GamePlay.Player — campos confirmados
    uint64_t player_main_camera_transform = 0x460;
    uint64_t player_team_mode_id          = 0x4ac;
    uint64_t player_original_nick_name    = 0x510;
    uint64_t player_follow_camera         = 0x710;
    uint64_t player_avatar_manager        = 0x7f0;

   // --- posição / transform (fonte: FFOffsets.h v1.135.2, estrutura igual) ---
   constexpr uint64_t OFF_ENTITY_TRANSFORM = 0x58;      // Entity.m_CachedTransform
   constexpr uint64_t OFF_XFORM_MATRIX    = 0x38;       // Transform nativo: posição em mundo
   constexpr uint64_t OFF_PLAYER_CAMERA_TRANSFORM = 0x460;
   constexpr uint64_t OFF_PLAYER_AIM_QUAT = 0x1C94;     // Quaternion de mira
   constexpr uint64_t OFF_PLAYER_ROTATE_DIR = 0x24EC;   // Vector3 direção de rotação

   // --- câmera ---
   constexpr uint64_t OFF_MATCH_CAMERA_MANAGER = 0xE0;
   constexpr uint64_t OFF_CAMMGR_CAMERA        = 0x20;
   constexpr uint64_t OFF_CCB_CAMERA_TRANSFORM = 0x40;


    // COW.MatchGame — confirmados
    uint64_t match_m_match                = 0x90;
    uint64_t match_m_replication_entities = 0xc8;
    uint64_t match_m_gridata_pool         = 0xd8;
    uint64_t match_m_camera_controller    = 0xe0;

    // COW.GamePlay.AttackableEntity — campos declarados (significado NÃO confirmado)
    uint64_t attackable_unknown_7c        = 0x7c;
    uint64_t attackable_unknown_80        = 0x80;

    // Estáticos (não resolvidos pelo helper externo ainda)
    uint64_t facade_current_game          = 0x0;
    uint64_t facade_current_match_game    = 0x8;
    uint64_t basegame_s_all_entities      = 0x8;

    // Layout IL2CPP String
    uint64_t string_length = 0x10;
    uint64_t string_chars  = 0x14;

    // Preenchidos por RESOLVE em runtime; UNKNOWN até medir
    uint64_t player_cur_hp       = UNKNOWN;
    uint64_t player_max_hp       = UNKNOWN;
    uint64_t transform_pos_field = UNKNOWN;
};

inline Offsets g_off;

namespace MethodRva {
    // COW.GameFacade / COW.MatchGame / Camera
    constexpr uint64_t GameFacade_CurrentLocalPlayer            = 0x73f4e90;
    constexpr uint64_t GameFacade_CurrentLocalPlayerWithPending = 0x73f620c;
    constexpr uint64_t GameFacade_GetLocalPlayerOrObServer      = 0x73f2a8c;
    constexpr uint64_t CameraUtility_GetMainCamera              = 0x8491b9c;

    // --- posição / transform (fonte: FFOffsets.h v1.135.2, estrutura igual) ---
    constexpr uint64_t OFF_ENTITY_TRANSFORM = 0x58;      // Entity.m_CachedTransform
    constexpr uint64_t OFF_XFORM_MATRIX    = 0x38;       // Transform nativo: posição em mundo
    constexpr uint64_t OFF_PLAYER_CAMERA_TRANSFORM = 0x460;
    constexpr uint64_t OFF_PLAYER_AIM_QUAT = 0x1C94;     // Quaternion de mira
    constexpr uint64_t OFF_PLAYER_ROTATE_DIR = 0x24EC;   // Vector3 direção de rotação

    // --- câmera ---
    constexpr uint64_t OFF_MATCH_CAMERA_MANAGER = 0xE0;
    constexpr uint64_t OFF_CAMMGR_CAMERA        = 0x20;
    constexpr uint64_t OFF_CCB_CAMERA_TRANSFORM = 0x40;

    // COW.GamePlay.Player — getters/setters/dano
    constexpr uint64_t Player_get_CurHP                         = 0x7288dd0;
    constexpr uint64_t Player_set_CurHP                         = 0x7240dfc;
    constexpr uint64_t Player_get_MaxHP                         = 0x71fd5a8;
    constexpr uint64_t Player_set_MaxHP                         = 0x7369e58;
    constexpr uint64_t Player_get_OriginalMaxHP                 = 0x7207f34;
    constexpr uint64_t Player_TakeDamage_override               = 0x72874b8;
    constexpr uint64_t Player_TakeDamage_virtual                = 0x7287604;
    constexpr uint64_t AttackableEntity_TakeDamage              = 0x7495350;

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

    // UnityEngine.Transform
    constexpr uint64_t Transform_get_position                   = 0x9f254dc;
    constexpr uint64_t Transform_get_localPosition              = 0x9f24628;
    constexpr uint64_t Transform_get_localRotation              = 0x9f257d8;

    // UnityEngine.Camera
    constexpr uint64_t Camera_get_fieldOfView                   = 0x9ed3dd0;
    constexpr uint64_t Camera_get_worldToCameraMatrix           = 0x9ed4db0;
    constexpr uint64_t Camera_get_projectionMatrix              = 0x9ed4ee8;
    constexpr uint64_t Camera_get_main                          = 0x9ed5708;
}
