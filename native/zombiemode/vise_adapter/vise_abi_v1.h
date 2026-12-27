#ifndef ZM_VISE_ABI_V1_H
#define ZM_VISE_ABI_V1_H

/*
 * Subset of the MIT-licensed VISE v1.1.0 public C ABI (sdk/include/vise.h, ABI 1.10)
 * and binary-verified GTA VI 1.0.2.1 native hashes (sdk/include/vise_natives.hpp).
 * Isolated strictly inside native/zombiemode/vise_adapter/ per ADR-001.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VISE_ABI_MAJOR 1
#define VISE_ABI_MINOR 6 /* Minimum host minor needed (1.6 adds register_hook; 1.10 compatible) */

#define VISE_CALL __cdecl
#define VISE_PLUGIN_EXPORT __declspec(dllexport)

typedef enum vise_status {
    VISE_OK = 0,
    VISE_ERR_INVALID_ARG = 1,
    VISE_ERR_ABI_MISMATCH = 2,
    VISE_ERR_NOT_SUPPORTED = 3,
    VISE_ERR_ALREADY_REGISTERED = 4,
    VISE_ERR_OUT_OF_MEMORY = 5,
    VISE_ERR_NOT_FOUND = 6,
    VISE_ERR_UNAVAILABLE = 7,
    VISE_ERR_INTERNAL = 8
} vise_status_t;

typedef struct vise_str_view {
    const char *data;
    size_t len;
} vise_str_view_t;

typedef struct vise_handle {
    uint32_t id;
    uint32_t generation;
} vise_handle_t;

typedef enum vise_log_level {
    VISE_LOG_TRACE = 0,
    VISE_LOG_DEBUG = 1,
    VISE_LOG_INFO = 2,
    VISE_LOG_WARN = 3,
    VISE_LOG_ERROR = 4
} vise_log_level_t;

typedef void (VISE_CALL *vise_log_line_fn)(void *user, uint64_t sequence, vise_log_level_t level, vise_str_view_t message);
typedef void (VISE_CALL *vise_tick_fn)(void *user, double dt_seconds);
typedef void (VISE_CALL *vise_ui_fn)(void *user);
typedef void (VISE_CALL *vise_event_fn)(void *user, vise_str_view_t name, vise_str_view_t payload_json);
typedef void (VISE_CALL *vise_script_fn)(void *user);

enum {
    VISE_TEXT_ALIGN_LEFT   = 0,
    VISE_TEXT_ALIGN_CENTER = 1,
    VISE_TEXT_ALIGN_RIGHT  = 2
};

enum {
    VISE_TEXT_WEIGHT_REGULAR  = 0,
    VISE_TEXT_WEIGHT_SEMIBOLD = 1,
    VISE_TEXT_WEIGHT_BOLD     = 2
};

enum {
    VISE_GRADIENT_HORIZONTAL = 0,
    VISE_GRADIENT_VERTICAL   = 1
};

typedef struct vise_draw_api_v1 {
    uint32_t size;
    void *ctx;
    float viewport_width;
    float viewport_height;

    void (VISE_CALL *draw_rect)(void *ctx, float x, float y, float w, float h, float r, float g, float b, float a, float rounding);
    void (VISE_CALL *draw_rect_outline)(void *ctx, float x, float y, float w, float h, float r, float g, float b, float a, float rounding, float thickness);
    void (VISE_CALL *draw_line)(void *ctx, float x1, float y1, float x2, float y2, float r, float g, float b, float a, float thickness);
    void (VISE_CALL *draw_text)(void *ctx, float x, float y, vise_str_view_t text, float font_scale, float r, float g, float b, float a, int32_t align);
    void (VISE_CALL *measure_text)(void *ctx, vise_str_view_t text, float font_scale, float *out_width, float *out_height);
    /* ABI 1.8 */
    void (VISE_CALL *draw_text_px)(void *ctx, float x, float y, vise_str_view_t text, float size_px, int32_t weight, float r, float g, float b, float a, int32_t align);
    void (VISE_CALL *measure_text_px)(void *ctx, vise_str_view_t text, float size_px, int32_t weight, float *out_width, float *out_height);
    /* ABI 1.10 */
    void (VISE_CALL *draw_rect_gradient)(void *ctx, float x, float y, float w, float h, float r0, float g0, float b0, float a0, float r1, float g1, float b1, float a1, int32_t direction);
    void (VISE_CALL *push_clip_rect)(void *ctx, float x, float y, float w, float h);
    void (VISE_CALL *pop_clip_rect)(void *ctx);
} vise_draw_api_v1;

typedef void (VISE_CALL *vise_hud_fn)(void *user, const vise_draw_api_v1 *draw);
typedef void (VISE_CALL *vise_key_fn)(void *user, uint32_t vk_code, int32_t down, uint32_t modifiers);

enum {
    VISE_KEY_MOD_NONE   = 0u,
    VISE_KEY_MOD_SHIFT  = 1u << 0u,
    VISE_KEY_MOD_CTRL   = 1u << 1u,
    VISE_KEY_MOD_ALT    = 1u << 2u,
    VISE_KEY_MOD_REPEAT = 1u << 3u
};

typedef struct vise_pause_command_v1 {
    uint32_t size;
    uint32_t kind;
    uint64_t event_rva;
    void *router;
    void *event;
} vise_pause_command_v1;

typedef int32_t (VISE_CALL *vise_pause_select_fn)(void *user, vise_handle_t entry);
typedef int32_t (VISE_CALL *vise_pause_command_fn)(void *user, vise_handle_t entry, const vise_pause_command_v1 *command);

#define VISE_PAUSE_ENTRY_DESC_V15_SIZE 48u

enum {
    VISE_PAUSE_ENTRY_FLAG_NONE      = 0u,
    VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL = 1u << 0u
};

typedef struct vise_pause_entry_desc_v1 {
    uint32_t size;
    uint32_t flags;
    vise_str_view_t label;
    vise_pause_select_fn on_select;
    vise_pause_command_fn on_command;
    void *user;
} vise_pause_entry_desc_v1;

typedef struct vise_hook_desc_v1 {
    uint32_t size;
    uint32_t flags;
    uint64_t target_rva;
    void *detour;
    void **original;
    const uint8_t *expected;
    uint32_t expected_len;
    uint32_t reserved;
} vise_hook_desc_v1;

#define VISE_NATIVE_MAX_ARGS    32u
#define VISE_NATIVE_MAX_RETURNS 4u

typedef struct vise_native_ctx_v1 {
    uint32_t size;
    uint32_t arg_count;
    uint32_t return_count;
    uint32_t flags;
    uint64_t args[VISE_NATIVE_MAX_ARGS];
    uint64_t returns[VISE_NATIVE_MAX_RETURNS];
} vise_native_ctx_v1;

typedef struct vise_target_image_info_v1 {
    uint32_t size;
    uint32_t coff_timestamp;
    uint64_t base_address;
    uint64_t image_size;
    vise_str_view_t build;
} vise_target_image_info_v1;

typedef struct vise_host_api_v1 {
    uint32_t size;
    uint16_t abi_major;
    uint16_t abi_minor;
    void *ctx;

    void (VISE_CALL *log)(void *ctx, vise_log_level_t level, vise_str_view_t message);
    vise_status_t (VISE_CALL *register_tick)(void *ctx, vise_tick_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_tick)(void *ctx, vise_handle_t handle);
    vise_status_t (VISE_CALL *query_capability)(void *ctx, vise_str_view_t name, int32_t *out_present);
    vise_status_t (VISE_CALL *register_ui)(void *ctx, vise_str_view_t tab_name, vise_ui_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_ui)(void *ctx, vise_handle_t handle);

    vise_status_t (VISE_CALL *invoke_native)(void *ctx, uint64_t native_hash, vise_native_ctx_v1 *call_ctx);
    vise_status_t (VISE_CALL *invoke_interface)(void *ctx, uint32_t type_id, uint32_t method_slot, vise_native_ctx_v1 *call_ctx);
    vise_status_t (VISE_CALL *resolve_native_name)(void *ctx, vise_str_view_t name, uint64_t *out_hash);

    vise_status_t (VISE_CALL *is_menu_open)(void *ctx, int32_t *out_open);
    vise_status_t (VISE_CALL *target_image)(void *ctx, vise_target_image_info_v1 *out_info);

    vise_status_t (VISE_CALL *subscribe_event)(void *ctx, vise_str_view_t name, vise_event_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unsubscribe_event)(void *ctx, vise_handle_t handle);
    vise_status_t (VISE_CALL *emit_event)(void *ctx, vise_str_view_t name, vise_str_view_t payload_json, uint32_t flags);

    vise_status_t (VISE_CALL *register_script)(void *ctx, vise_script_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_script)(void *ctx, vise_handle_t handle);
    vise_status_t (VISE_CALL *script_wait)(void *ctx, double ms);
    vise_status_t (VISE_CALL *register_hud)(void *ctx, vise_hud_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_hud)(void *ctx, vise_handle_t handle);
    vise_status_t (VISE_CALL *register_key)(void *ctx, vise_key_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_key)(void *ctx, vise_handle_t handle);

    vise_status_t (VISE_CALL *register_pause_entry)(void *ctx, const vise_pause_entry_desc_v1 *desc, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_pause_entry)(void *ctx, vise_handle_t handle);
    vise_status_t (VISE_CALL *set_pause_page_active)(void *ctx, vise_handle_t handle, int32_t active);
    vise_status_t (VISE_CALL *return_to_pause_entry)(void *ctx, vise_handle_t handle);

    vise_status_t (VISE_CALL *register_hook)(void *ctx, const vise_hook_desc_v1 *desc, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_hook)(void *ctx, vise_handle_t handle);

    vise_status_t (VISE_CALL *read_log)(void *ctx, uint64_t after_sequence, vise_log_line_fn fn, void *user, uint64_t *out_last_sequence);
} vise_host_api_v1;

typedef struct vise_plugin_info_v1 {
    uint32_t size;
    uint16_t abi_major;
    uint16_t abi_minor;
    vise_str_view_t name;
    vise_str_view_t version;
    vise_str_view_t author;
} vise_plugin_info_v1;

#define VISE_PLUGIN_ENTRY extern "C" VISE_PLUGIN_EXPORT vise_status_t VISE_CALL vise_plugin_init
#define VISE_PLUGIN_SHUTDOWN extern "C" VISE_PLUGIN_EXPORT void VISE_CALL vise_plugin_shutdown
#define VISE_PLUGIN_START_EARLY extern "C" VISE_PLUGIN_EXPORT void VISE_CALL vise_plugin_start_early

#ifdef __cplusplus
}

namespace zm::vise_natives_1021 {

// Protagonist PersChar JOAAT32 keys (binary-verified 1.0.2.1)
inline constexpr uint32_t PERSCHAR_PLAYER_JASON = 0x072B3FF4u;
inline constexpr uint32_t PERSCHAR_PLAYER_LUCIA = 0xD058819Fu;

// Player & Protagonist Switcher (Path A safe sync)
inline constexpr uint64_t PLAYER_PED_ID                      = 0x6471F11FF69D8A77ULL; // () -> Ped(2)
inline constexpr uint64_t GET_PLAYER_PED                     = 0x2DFE46C8D8A0DAA1ULL; // (i32) -> Ped(2)
inline constexpr uint64_t GET_PLAYER_CHARACTER_HASH          = 0x6BB683FC651CCE47ULL; // (i32) -> u32
inline constexpr uint64_t GET_PARTNER_PLAYER_CHARACTER_HASH  = 0xD619914E19AA62DDULL; // () -> u32
inline constexpr uint64_t GET_PARTNER_PED                    = 0xDA47D31E9BE29968ULL; // () -> Ped(2)
inline constexpr uint64_t CHANGE_PLAYER_TO_PED               = 0x0AB768C90340657CULL; // (i32, Ped(2), b, b, b) -> b
inline constexpr uint64_t IS_PLAYER_SWITCH_IN_PROGRESS       = 0xAD6886E212DF34E0ULL; // () -> b
inline constexpr uint64_t IS_PLAYER_CONTROL_ON               = 0xBF3072E0CFFAE89EULL; // (i32) -> b
inline constexpr uint64_t SET_PLAYER_CONTROL                 = 0xD9EE36D7A7D55161ULL; // (i32, b, i32) -> void
inline constexpr uint64_t CLEAR_PLAYER_WANTED_LEVEL          = 0x6D738559B1B46693ULL; // (Ped(2)) -> void
inline constexpr uint64_t SET_MAX_WANTED_LEVEL               = 0x11DC91E6D75B42D3ULL; // (i32) -> void
inline constexpr uint64_t SET_POLICE_IGNORE_PLAYER           = 0x3CDC5451252F7504ULL; // (Ped(2), b) -> void

// PersChar
inline constexpr uint64_t QUERY_PERSCHAR_INDEX_FROM_HASH     = 0xCFF4391AEED220A9ULL; // (u32) -> PersChar(2)
inline constexpr uint64_t GET_PERSCHAR_PED_INDEX             = 0x9351E011CE38F58EULL; // (PersChar(2)) -> Ped(2)
inline constexpr uint64_t IS_PERSCHAR_ENTITY_READY           = 0xCD0642905E055F22ULL; // (u32) -> b
inline constexpr uint64_t PERSCHAR_FORCE_SPAWN               = 0x88668B8DF3523C56ULL; // (PersChar(2)) -> Ped(2)

// Entity & Ped
inline constexpr uint64_t DOES_ENTITY_EXIST                  = 0xD1F0E9882BD42914ULL; // (Entity(2)) -> b
inline constexpr uint64_t GET_ENTITY_COORDS                  = 0x6C660BB25792A0F9ULL; // (Entity(2), b) -> Vec3(2)
inline constexpr uint64_t SET_ENTITY_COORDS_NO_OFF           = 0x53E25C7ADC65CCAEULL; // (Entity(2), Vec3(2), b, b, b, f32) -> void
inline constexpr uint64_t SET_ENTITY_COORDS_HEADING_NO_OFF   = 0xA3DF0FC3F6E71CA9ULL; // (Entity(2), Vec3(2), f32 rad, b, b, f32) -> void
inline constexpr uint64_t GET_ENTITY_HEADING                 = 0x91D0AAF83DCF226AULL; // (Entity(2)) -> f32 (RADIANS!)
inline constexpr uint64_t SET_ENTITY_HEADING                 = 0xBA3B9AE430D463F9ULL; // (Entity(2), f32 rad) -> void
inline constexpr uint64_t GET_ENTITY_HEALTH                  = 0x158C3F087DC97878ULL; // (Entity(2)) -> i32
inline constexpr uint64_t SET_ENTITY_HEALTH                  = 0x742054EA53D89812ULL; // (Entity(2), i32, Entity(2), b, b) -> void
inline constexpr uint64_t GET_PED_MAX_HEALTH                 = 0x17CDB10CB8FF5BE9ULL; // (Ped(2)) -> i32
inline constexpr uint64_t IS_ENTITY_DEAD                     = 0x18AFB44582A4E077ULL; // (Entity(2)) -> b
inline constexpr uint64_t IS_PED_DEAD_OR_DYING               = 0x7736AFC7CCE82124ULL; // (Ped(2), b) -> b
inline constexpr uint64_t RESURRECT_PED                      = 0x74639FCA8E43717CULL; // (Ped(2)) -> void
inline constexpr uint64_t REVIVE_INJURED_PED                 = 0x773266317275327CULL; // (Ped(2)) -> void
inline constexpr uint64_t FREEZE_ENTITY_POSITION             = 0x294E68AB82610485ULL; // (Entity(2), b) -> void
inline constexpr uint64_t SET_ENTITY_VELOCITY                = 0x91692E90E3664484ULL; // (Entity(2), Vec3(2)) -> void
inline constexpr uint64_t SET_ENTITY_VISIBLE_REAL            = 0x7CD027BC15860A21ULL; // (Entity(2), b, b) -> void
inline constexpr uint64_t RESET_ENTITY_ALPHA                 = 0xB88626548BB4610BULL; // (Entity(2)) -> void
inline constexpr uint64_t CLEAR_PED_TASKS_IMMEDIATELY        = 0x834CDF67555CB075ULL; // (Ped(2), b, b) -> void
inline constexpr uint64_t IS_PED_IN_ANY_VEHICLE              = 0xE2DA35F466854298ULL; // (Ped(2), b) -> b
inline constexpr uint64_t HAS_COLLISION_LOADED_AROUND_ENTITY = 0xAD4630A3414E9FF6ULL; // (Entity(2)) -> b

// Interiors & Streaming
inline constexpr uint64_t GET_INTERIOR_FROM_ENTITY           = 0xA89B909E4BE89767ULL; // (Entity(2)) -> i32
inline constexpr uint64_t GET_INTERIOR_AT_COORDS             = 0xA3B96F8F322C9361ULL; // (Vec3(2)) -> i32
inline constexpr uint64_t IS_VALID_INTERIOR                  = 0xA6086093FE83E4CEULL; // (i32) -> b
inline constexpr uint64_t PIN_INTERIOR_IN_MEMORY             = 0x4097FE9742C2CC15ULL; // (i32) -> void
inline constexpr uint64_t UNPIN_INTERIOR                     = 0x7EB09FAAF802E5F4ULL; // (i32) -> void
inline constexpr uint64_t IS_INTERIOR_READY                  = 0x2BA240376BEA9F2DULL; // (i32) -> b
inline constexpr uint64_t REQUEST_COLLISION                  = 0x9D5FCC36F5C8DF0EULL; // (Vec3(2)) -> void
inline constexpr uint64_t LOAD_SCENE_START_SPHERE            = 0x40D0E830AEC0755AULL; // (Vec3(2), f32, i32) -> b
inline constexpr uint64_t IS_LOAD_SCENE_ACTIVE               = 0x3888A0D530BA20AFULL; // () -> b
inline constexpr uint64_t IS_LOAD_SCENE_LOADED               = 0xA3F8F868F6F608E4ULL; // () -> b
inline constexpr uint64_t LOAD_SCENE_STOP                    = 0x63C1863CA574FEE6ULL; // () -> void
inline constexpr uint64_t SET_FOCUS_POS_AND_VEL              = 0x99BABF1DDA091077ULL; // (Vec3(2), Vec3(2)) -> void
inline constexpr uint64_t CLEAR_FOCUS                        = 0x1B6C104179335083ULL; // () -> void
inline constexpr uint64_t GET_GROUND_Z_AND_NORMAL            = 0x9CE61954D5D63565ULL; // (Vec3(2), f32*, alignas(16) Vec3*) -> b

// Clock, Camera, Audio, Controls, Pause, Loading
inline constexpr uint64_t GET_CLOCK_HOURS                    = 0x3D4E6E6637D30DF7ULL; // () -> i32
inline constexpr uint64_t GET_CLOCK_MINUTES                  = 0x47DC2440B1E9DDCEULL; // () -> i32
inline constexpr uint64_t SET_CLOCK_TIME                     = 0x04D21127C5AD3A60ULL; // (i32, i32, i32, b skipTime) -> void
inline constexpr uint64_t SET_MISSION_FLAG                   = 0x37A6A63FE57FA549ULL; // (b) -> void
inline constexpr uint64_t GET_PAUSE_STATE_FLAGS              = 0x720E1FEEB8C2F549ULL; // () -> i32
inline constexpr uint64_t IS_SAVE_IN_PROGRESS                = 0xF5B05E48C919637EULL; // () -> b
inline constexpr uint64_t GET_IS_LOADING_SCREEN_ACTIVE       = 0x6F9A64F38E2B40A7ULL; // () -> b
inline constexpr uint64_t GET_IS_INITIAL_LOADING_ACTIVE      = 0x24BA3073F323F757ULL; // () -> b
inline constexpr uint64_t SET_NO_LOADING_SCREEN              = 0x55FC706AA347CEA9ULL; // (b) -> void
inline constexpr uint64_t SHUTDOWN_LOADING_SCREEN            = 0x7779252003E86281ULL; // () -> void
inline constexpr uint64_t RENDER_SCRIPT_CAMS                 = 0x1B6BD1B0CCD7EE98ULL; // (b, b, i32, b, b, i32) -> void
inline constexpr uint64_t DISPATCH_CAMERA_RESET              = 0x3F7352F891FCAF8BULL; // () -> void
inline constexpr uint64_t TRIGGER_GAMEPLAY_CAM_RESET         = 0x9EFCFC119E5203FEULL; // () -> void
inline constexpr uint64_t IS_GAMEPLAY_CAM_RENDERING          = 0xB7CB1BED799F158EULL; // () -> b
inline constexpr uint64_t INITIATE_SCREEN_FADE_OUT           = 0xF9D89F596FC8A650ULL; // (u32, i32, ...) -> void
inline constexpr uint64_t REVOKE_SCREEN_FADE_OUT             = 0x4CEEDCC24AA10604ULL; // (u32, i32, i32) -> void
inline constexpr uint64_t IS_SCREEN_FADED_IN                 = 0x0430B50DC8065BD9ULL; // () -> b
inline constexpr uint64_t IS_SCREEN_FADED_OUT                = 0x20D007B80AB8D37FULL; // () -> b
inline constexpr uint64_t IS_SCREEN_FADING_IN                = 0x005D10DBF313339CULL; // () -> b
inline constexpr uint64_t IS_SCREEN_FADING_OUT               = 0x184772FFFD0C6410ULL; // () -> b
inline constexpr uint64_t ANIMPOSTFX_STOP_ALL                = 0xB39B02DE99A9F5F2ULL; // () -> void
inline constexpr uint64_t CLEAR_TIMECYCLE_MODIFIER           = 0x29CB6E04F1C0B50DULL; // () -> void
inline constexpr uint64_t STOP_SCRIPTED_CONVERSATION         = 0xACBAA14528621104ULL; // (b, b) -> void
inline constexpr uint64_t SET_PLAYER_MOBILE_PHONE_MODE       = 0xFB2F78A04FC0C8EEULL; // (i32) -> void
inline constexpr uint64_t IS_CUTSCENE_PLAYING                = 0x5729033625EDA6F2ULL; // () -> b

// VISE built-in story/save natives (docs/story-flow.md)
inline constexpr uint64_t VISE_IS_MISSION_ACTIVE             = 0x5649534553544F02ULL;
inline constexpr uint64_t VISE_STORY_SAVE_WRITES             = 0x5649534553544F04ULL;
inline constexpr uint64_t VISE_FLOW_IS_RUNNING               = 0x5649534553544F05ULL;
inline constexpr uint64_t VISE_FLOW_ACTIVE_COUNT             = 0x5649534553544F06ULL;

// Verified GTA VI 1.0.2.1 SCRIPT thread management natives (vise_game.hpp)
inline constexpr uint64_t GET_ID_OF_THIS_THREAD              = 0x9410969FAAADA3CBULL; // () -> i32
inline constexpr uint64_t SCRIPT_THREAD_ITERATOR_RESET       = 0x232797B2C6C7D147ULL; // () -> void
inline constexpr uint64_t SCRIPT_THREAD_ITERATOR_NEXT        = 0x817C8283C31C04E9ULL; // () -> i32
inline constexpr uint64_t GET_NAME_OF_SCRIPT_WITH_THIS_ID    = 0xCA4D7C2F8DB34762ULL; // (i32) -> u32 JOAAT32
inline constexpr uint64_t SETUP_SCRIPT_THREAD_PAUSED         = 0x16D61BD21189FA24ULL; // (i32, b) -> void
inline constexpr uint64_t REQUEST_THREAD_EXIT                = 0xA8529B93821B9BCEULL; // (i32) -> void
inline constexpr uint32_t HASH_STORY_PROGRAM                 = 0x17CA1D94u;           // story_flow.cpp story_program

// Verified GTA VI 1.0.2.1 RVAs (VISE v1.1.0 core_dll.cpp, cam-hud-streaming-1.0.2.1.md & player-swap-and-mods-1.0.2.1.md)
inline constexpr uint64_t RVA_PLM_QUEUE_SAVEGAME_OP          = 0x03E8EB30ULL;
inline constexpr uint64_t RVA_REQUEST_SCRIPT_SAVE            = 0x04461180ULL;
inline constexpr uint64_t RVA_AUTOSAVE_JOB_CHECK             = 0x028BB4ECULL;
inline constexpr uint64_t RVA_AUTOSAVE_JOB_SLOT              = 0x078B2680ULL;
inline constexpr uint64_t RVA_PLAYER_SWITCH_IN_PROGRESS      = 0x0A9515A0ULL;
inline constexpr uint64_t RVA_INITIATE_SCREEN_FADE_OUT_STUB  = 0x03CD38F0ULL;
inline constexpr uint64_t RVA_INITIATE_SCREEN_FADE_MGR_REF   = 0x03CE1605ULL;
inline constexpr uint64_t RVA_ENGINE_FADE_TOGGLE             = 0x05BBEF50ULL;
inline constexpr uint64_t RVA_FADE_MGR_PTR                   = 0x0A9EC928ULL;
inline constexpr uint64_t RVA_FADE_MGR_CLEAR_CATEGORY        = 0x02B1D110ULL;
inline constexpr uint64_t RVA_SCREEN_FADE_DIRECT_FLAG        = 0x098C13C4ULL;

// Verified GTA VI 1.0.2.1 Boot Gate, WarningScreen & Script Spawn RVAs (RE passes #1 & #2)
inline constexpr uint64_t RVA_WARNING_SCREEN_MGR_PTR         = 0x09E24DF8ULL;
inline constexpr uint64_t RVA_WARNING_SCREEN_MGR_GETTER      = 0x053D54B0ULL;
inline constexpr uint64_t RVA_WARNING_SCREEN_PUSH            = 0x023598B0ULL;
inline constexpr uint64_t RVA_WARNING_SCREEN_REMOVE          = 0x02358900ULL;
inline constexpr uint64_t RVA_SAVE_DATA_WRITER_D1EA0         = 0x028D1EA0ULL;
inline constexpr uint64_t RVA_AUTOLOAD_SM_E250               = 0x0289E250ULL;
inline constexpr uint64_t RVA_SLOT_SELECT_CE60               = 0x0289CE60ULL;
inline constexpr uint64_t RVA_CREATE_SCR_THREAD_F4F0         = 0x03DDF4F0ULL;
inline constexpr uint32_t WARNING_BG_DARK_PRESET6            = 0x750CBA04u;

// Verified Chapter 1 Starting House: Jason's Keys House (world_poi_catalog.hpp 0x4FDF20E8)
inline constexpr float kChapter1HouseJasonX      = -2350.00f;
inline constexpr float kChapter1HouseJasonY      = -5536.60f;
inline constexpr float kChapter1HouseJasonZ      =     7.10f;
inline constexpr float kChapter1HouseJasonHdgDeg =     0.00f;
inline constexpr float kChapter1HouseLuciaX      = -2348.50f;
inline constexpr float kChapter1HouseLuciaY      = -5536.60f;
inline constexpr float kChapter1HouseLuciaZ      =     7.10f;
inline constexpr float kChapter1HouseLuciaHdgDeg =   180.00f;

// Leonida playable bounds (leonida_landmarks.hpp)
inline constexpr float kLeonidaMinX = -10156.0f;
inline constexpr float kLeonidaMaxX =   4712.0f;
inline constexpr float kLeonidaMinY =  -8574.0f;
inline constexpr float kLeonidaMaxY =  10742.0f;

} // namespace zm::vise_natives_1021
#endif

#endif /* ZM_VISE_ABI_V1_H */
