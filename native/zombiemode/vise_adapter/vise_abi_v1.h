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
    uint32_t (VISE_CALL *create_canvas)(void *ctx, uint32_t width, uint32_t height);
    int32_t (VISE_CALL *update_canvas)(void *ctx, uint32_t canvas_id, const uint8_t *rgba, size_t byte_len, uint32_t stride_bytes);
    int32_t (VISE_CALL *draw_canvas)(void *ctx, uint32_t canvas_id, float x, float y, float w, float h, float r, float g, float b, float a);
    void (VISE_CALL *destroy_canvas)(void *ctx, uint32_t canvas_id);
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
inline constexpr uint64_t SET_ENTITY_VISIBLE                 = 0x37B27ED0E86B4B03ULL; // (Entity(2), b) -> void
inline constexpr uint64_t SET_ENTITY_VISIBLE_REAL            = 0x7CD027BC15860A21ULL; // (Entity(2), b, b) -> void
inline constexpr uint64_t SET_ENTITY_ALPHA                   = 0xE2618458F20896D4ULL; // (Entity(2), i32 alpha, b skin) -> void
inline constexpr uint64_t RESET_ENTITY_ALPHA                 = 0xB88626548BB4610BULL; // (Entity(2)) -> void
inline constexpr uint64_t SET_ENTITY_AS_MISSION_ENTITY       = 0xF7D1A79123E63D77ULL; // (Entity(2), b, b) -> void
inline constexpr uint64_t CLEAR_PED_TASKS_IMMEDIATELY        = 0x834CDF67555CB075ULL; // (Ped(2), b, b) -> void
inline constexpr uint64_t IS_PED_IN_ANY_VEHICLE              = 0xE2DA35F466854298ULL; // (Ped(2), b, b, b) -> b (5 cells, RE-S verified!)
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

// VISE built-in story/save/pool/subtitle natives (VISE v1.1.0 sdk/include/vise_builtins.hpp)
inline constexpr uint64_t VISE_IS_MISSION_ACTIVE             = 0x5649534553544F02ULL;
inline constexpr uint64_t VISE_STORY_SAVE_WRITES             = 0x5649534553544F04ULL;
inline constexpr uint64_t VISE_FLOW_IS_RUNNING               = 0x5649534553544F05ULL;
inline constexpr uint64_t VISE_FLOW_ACTIVE_COUNT             = 0x5649534553544F06ULL;
inline constexpr uint64_t VISE_SHOW_SUBTITLE                 = 0x5649534553554231ULL; // (const char*, i32 ms) -> u32
inline constexpr uint64_t VISE_CLEAR_SUBTITLE                = 0x5649534553554230ULL; // (u32 handle) -> b
inline constexpr uint64_t VISE_POOL_SNAPSHOT                 = 0x56495345504C534EULL; // (i32 kind: 0=ped) -> i32 count
inline constexpr uint64_t VISE_POOL_SNAPSHOT_AT              = 0x56495345504C5341ULL; // (i32 kind, i32 idx) -> Entity(2)
inline constexpr uint64_t VISE_CREATE_PED_TRACKED            = 0x5649534554525031ULL; // (u64 model64, Vec3(2), f32 hdgRad) -> u32 reqId
inline constexpr uint64_t VISE_CREATE_RESULT                 = 0x5649534554525231ULL; // (u32 reqId) -> (i32 state, Entity(2))
inline constexpr uint64_t VISE_CREATE_RELEASE                = 0x5649534554525831ULL; // (u32 reqId) -> b
inline constexpr uint64_t VISE_GIVE_ITEM_TO_PED              = 0x5649534547495631ULL; // (Ped(2), u32 itemHash, i32 count, i32 fit) -> b

// Verified GTA VI 1.0.2.1 Traffic / Ped Density & Combat Damage / Bone / Getup natives
inline constexpr uint64_t VEH_SET_DENSITY_MULT_FRAME         = 0x03D84ECC9F9C8B14ULL; // (f32) -> void
inline constexpr uint64_t VEH_SET_RANDOM_DENSITY_MULT_FRAME  = 0x6F1E15F3E06E2BBBULL; // (f32) -> void
inline constexpr uint64_t VEH_SET_PARKED_DENSITY_MULT_FRAME  = 0xC729E2B501205689ULL; // (f32) -> void
inline constexpr uint64_t VEH_SET_DENSITY_ON_ROADS_FRAME     = 0x48E24B3273B0167DULL; // (f32) -> void
inline constexpr uint64_t VEH_SET_DENSITY_MULT_CAP           = 0x5500241FDEFFE663ULL; // (f32) -> void
inline constexpr uint64_t PED_SET_DENSITY_MULT_FRAME         = 0x20E10293D13ADD21ULL; // (f32) -> void
inline constexpr uint64_t PED_SET_TOTAL_DAMAGE_MODIFIER      = 0xF14EF1058EFF53D6ULL; // (Ped(2), f32 incomingMult) -> void (NULL-safe!)
inline constexpr uint64_t PED_GET_LAST_DAMAGE_BONE           = 0x42615B6328A69F09ULL; // (Ped(2), u32* outBone) -> b (NULL-safe!)
inline constexpr uint64_t PED_BLOCK_PED_GETUP_FOR_TIME       = 0xC3085EDD7CED87A3ULL; // (Ped(2), u32 durationMs) -> void
inline constexpr uint64_t PED_UNBLOCK_GETUP                  = 0x6D7347397E589D74ULL; // (Ped(2)) -> void
inline constexpr uint64_t TASK_STAND_STILL                   = 0x126CE6A66E641EC1ULL; // (Ped(2), i32 ms) -> void
inline constexpr uint64_t TASK_START_SCENARIO_IN_PLACE_HASH  = 0xEDD6EAB0ADB4ABC9ULL; // (Ped(2), u32 scen, i32 ms, b enter, u32 cond, f32 hdg, b) -> void
inline constexpr uint64_t WEAPON_SET_CURRENT_PED_WEAPON      = 0xAB6883F352096D4DULL; // (Ped(2), u32 hash, b force, i32 attach, b, b, i32) -> void
inline constexpr uint64_t WEAPON_MAKE_PED_DROP_ALL_WEAPONS   = 0x1ACCEB7BC3D619F5ULL; // (Ped(2), b, b) -> void (NULL-safe!)
inline constexpr uint64_t WEAPON_HAS_PED_GOT_WEAPON          = 0x770BD74372134FD0ULL; // (Ped(2), u32 hash, i32 p2, b p3) -> b
inline constexpr uint64_t WEAPON_GET_SELECTED_PED_WEAPON     = 0xA8FED2547BDA3A0FULL; // (Ped(2)) -> u32
inline constexpr uint64_t WEAPON_GET_AMMO_TYPE_FROM_WEAPON   = 0xCD94608B80152C74ULL; // (Ped(2), u32 weaponHash) -> u32
inline constexpr uint64_t WEAPON_GET_DEFAULT_AMMO_TYPE       = 0x70CEED7D1368EFE5ULL; // (u32 weaponHash) -> u32
inline constexpr uint64_t WEAPON_GET_PED_AMMO_BY_TYPE        = 0xAA86B93EC62DDFCEULL; // (Ped(2), u32 ammoHash) -> i32
inline constexpr uint64_t WEAPON_SET_PED_AMMO_BY_TYPE        = 0xEE189281A02E1E0FULL; // (Ped(2), u32 ammoHash, i32 amount, u32 reason) -> void
inline constexpr uint32_t WEAPON_AMMO_ACQUIRE_REASON         = 0xE5191663u;           // Verified 1.0.2.1 VISE ammo acquisition reason
inline constexpr uint32_t WEAPON_HASH_UNARMED                = 0xA2719263u;           // Verified 1.0.2.1 WEAPON_UNARMED
inline constexpr uint32_t SCEN_KNEEL_INSPECT_GROUND          = 0x0E726ECFu;           // Verified 1.0.2.1 kneel_inspect_ground scenario

// Verified GTA VI 1.0.2.1 Key Lento / Safehouse restriction unlock natives (VISE trainer.cpp:3878,3894)
inline constexpr uint64_t PLAYER_REMOVE_ALL_BLOCKING_SPHERES = 0xC450180DA3DD9F1FULL; // () -> void (removes Key Lento safezone!)
inline constexpr uint64_t PLAYER_SET_GAMEPLAY_RESTRICTED     = 0x8157FC4FAB4EF884ULL; // (i32 playerIdx, b restricted) -> void
inline constexpr uint64_t PED_SET_MAX_MOVE_BLEND_RATIO       = 0xBD882D146BFE0D2DULL; // (Ped(2), f32 ratio) -> void (Sprint Indoors!)

// Verified GTA VI 1.0.2.1 Native World Interaction Prompts (VISE prompt_helpers.luau & natives.1.0.2.1.json!)
inline constexpr uint64_t PLAYER_REGISTER_STANDALONE_INTERACTION   = 0x80354D9FD1E3C19FULL; // (i32 def, v3, Ent(2), v3, b, b, i32, b) -> i32 id
inline constexpr uint64_t PLAYER_GRANT_INTERACTION                 = 0x1E2183CFA8476A5BULL; // (i32 id) -> void
inline constexpr uint64_t PLAYER_GET_HAS_INTERACTION_COMPLETED     = 0xBBCAC00C33D6CC3CULL; // (i32 id) -> b
inline constexpr uint64_t PLAYER_UNREGISTER_STANDALONE_INTERACTION = 0x00F6E2618E1D85F7ULL; // (i32 id) -> void
inline constexpr uint64_t PLAYER_IS_INTERACTION_VALID              = 0xBF3072E0CFFAE89EULL; // (i32 id) -> b (PLAYER::IS_PLAYER_CONTROL_ON)
inline constexpr uint64_t VISE_SET_INTERACTION_PROMPT_TEXT         = 0x5649534549505431ULL; // (i32 id, const char* utf8) -> void ("VISEIPT1")
inline constexpr uint32_t INTERACTION_DEF_PRESS                    = 0x86466347u;           // Standard GTA VI press prompt definition (1.0.2.1)

// Verified GTA VI 1.0.2.1 Zombie Visual natives & damagePack runtime table (RE Report #A)
inline constexpr uint64_t PED_SET_OUTFIT_DIRT_LEVEL          = 0x93CA7214A2F6FBF2ULL; // (Ped(2), f32 0..1) -> void (NULL-safe!)
inline constexpr uint64_t PED_SET_OUTFIT_WETNESS_LEVEL       = 0xF035151831499B64ULL; // (Ped(2), f32 0..1) -> void (NULL-safe!)
inline constexpr uint64_t PED_SET_PED_SWEAT                  = 0xA69C82E0D84FBFA0ULL; // (Ped(2), f32 0..1) -> void (NULL-safe!)
inline constexpr uint64_t PED_APPLY_DAMAGE_PACK              = 0x7734F6C0B9206E78ULL; // (Ped(2), u32 packHash, f32 dmg, f32 mult) -> void
inline constexpr uint64_t PED_APPLY_BLOOD_DAMAGE_BY_ZONE     = 0x4D5D9DF525455468ULL; // (Ped(2), f32 amt, f32 scale, f32 lim, f32 cap) -> void (NULL-safe!)
inline constexpr uint64_t GRAPHICS_ADD_BLOOD_POOLS_FOR_PED   = 0x0C1416C020317316ULL; // (Ped(2)) -> void (NULL-safe!)
inline constexpr uint64_t ENTITY_SET_RENDER_SCORCHED         = 0x9FBD092A5F0B2ED2ULL; // (Ent(2), b) -> void (NULL-safe!)
inline constexpr uint64_t RVA_DAMAGE_PACK_BUCKETS            = 0x0AAF41A0ULL;         // u64 buckets*
inline constexpr uint64_t RVA_DAMAGE_PACK_BUCKET_COUNT       = 0x0AAF41A8ULL;         // u32 bucket_count
inline constexpr uint64_t RVA_RESOLVE_PED_FROM_GUID          = 0x0526E340ULL;         // (const EntityGuid*) -> CPed* (NULL-safe!)
inline constexpr uint64_t RVA_GET_PED_DIRT_ECS_COMPONENT     = 0x04E726B0ULL;         // (u32 ecsHandle) -> ECS_04E726B0* (NULL-safe!)

// Verified GTA VI 1.0.2.1 Zombie Sick / Feasting Scenarios (RE Report #B, JOAAT32 verified)
inline constexpr uint32_t SCEN_KNEEL_VOMIT_DRUNK             = 0x658FA5E4u;
inline constexpr uint32_t SCEN_KNEEL_BROWSE_GARBAGE          = 0x37C8450Du;
inline constexpr uint32_t SCEN_STAND_DRINK_DRUNK             = 0x3F43F172u;
inline constexpr uint32_t SCEN_SIT_GROUND_FLAKKA             = 0x7FEE33B4u;
inline constexpr uint32_t SCEN_SIT_GROUND_JONESING           = 0xE0752EC6u;

// Verified GTA VI 1.0.2.1 Blips, Weather & Blackout natives (RE Report #C)
inline constexpr uint64_t MAP_BLIP_ADD_FOR_COORDS            = 0x09692FFDAAB262ACULL; // (u32 styleHash, Vec3(2)) -> i32 blip
inline constexpr uint64_t MAP_REMOVE_BLIP                    = 0xB8555AB50D3C3625ULL; // (i32* blipPtr) -> void
inline constexpr uint64_t MAP_DOES_BLIP_EXIST                = 0xBF7F4C4E327D05E8ULL; // (i32 blip) -> b
inline constexpr uint64_t MAP_BLIP_OVERRIDE_COLOUR           = 0xB8122E322D15FD34ULL; // (i32 blip, b enable, u32 colorHash) -> b
inline constexpr uint32_t BLIP_STYLE_OBJECTIVE               = 0x1857A152u;
inline constexpr uint32_t BLIP_COLOR_YELLOW                  = 0x96085F9Cu;
inline constexpr uint32_t BLIP_COLOR_RED                     = 0x333FC632u;
inline constexpr uint64_t MISC_SET_WEATHER_TYPE              = 0x01F6A4A5A6E8B0E5ULL; // (u32 hash, b now, b persist, b trans, f32 sec, b lock, b clrWet) -> void
inline constexpr uint32_t WEATHER_HASH_SUN                   = 0x47AE791Au;
inline constexpr uint32_t WEATHER_HASH_FOG                   = 0xD61BDE01u;
inline constexpr uint32_t WEATHER_HASH_RAIN                  = 0x54A69840u;
inline constexpr uint32_t WEATHER_HASH_THUNDER               = 0xB677829Fu;
inline constexpr uint64_t GRAPHICS_DISABLE_LODLIGHTS         = 0x953D811632D7B1D0ULL; // (b disable) -> void (Blackout!)

// Verified GTA VI 1.0.2.1 Key Lento Door Lock/Unlock natives (RE Report #D)
inline constexpr uint64_t VISE_DOOR_FIND_NEAREST             = 0x564953454452464EULL; // (f32 x, f32 y, f32 z, f32 radius) -> u64 doorId
inline constexpr uint64_t VISE_DOOR_GET_INFO                 = 0x564953454452494EULL; // (u64 doorId) -> (b ok, u32 flags, f32 open, f32 target)
inline constexpr uint64_t OBJECT_REQUEST_SET_DOOR_FLAGS      = 0x395269F19E3F424EULL; // (u64 doorId, b en, i32 mask, i32 val, i32 flags) -> void
inline constexpr uint64_t OBJECT_SET_DOOR_OPEN_RATIO         = 0xD86113579EC79365ULL; // (u64 doorId, f32 ratio, b force, i32 mode) -> void

// Binary-verified GTA VI 1.0.2.1 Zombie / Ped / Combat / Ragdoll / Audio / Damage natives
inline constexpr uint64_t AUDIO_PLAY_PAIN                    = 0xFC75A31343651E99ULL; // (Ped(2), i32 painId, f32 p2, b p3) -> void
inline constexpr uint64_t AUDIO_STOP_PED_SPEAKING            = 0xAADF1C2C629B28BFULL; // (Ped(2), b mute) -> void
// BANNED (LIVE CRASH): AUDIO::SET_PED_IS_DRUNK = 0xFB20B8A5825E7177ULL -> AV reading 0xE48 at +0x4C02FF1
// AFTER taking an internal RAGE lock; SEH unwind leaks the lock -> 20s freeze -> 30s watchdog crash (+0x29E0880)!
inline constexpr uint64_t ENTITY_CLEAR_LAST_DAMAGE_ENTITY    = 0xB23102F044E65382ULL; // (Ent(2)) -> void
inline constexpr uint64_t ENTITY_GET_LAST_DAMAGE_ENTITY      = 0x8F9A393434BD93EFULL; // (Ent(2)) -> Ent(2)
inline constexpr uint64_t ENTITY_HAS_BEEN_DAMAGED_BY_ENTITY  = 0xEEBC537984918413ULL; // (Ent(2), Ent(2), b, b) -> b
inline constexpr uint64_t ENTITY_GET_ENTITY_SPEED            = 0x5ACC207E04945AEFULL; // (Ent(2)) -> f32
inline constexpr uint64_t ENTITY_SET_LIQUID_TINT_INDEX       = 0x65813967860DE210ULL; // (Ent(2), i32 idx) -> void
inline constexpr uint64_t PED_SET_PED_MAX_HEALTH             = 0xB0CBE62C0A09C873ULL; // (Ped(2), i32 maxHp) -> void
inline constexpr uint64_t PED_SET_PED_MOVE_RATE_OVERRIDE     = 0x5AF5C62EF7A407F0ULL; // (Ped(2), f32 rate) -> void
inline constexpr uint64_t PED_REQUEST_RAGDOLL_FOR_PED        = 0x54B629567F80CD9AULL; // (Ped(2), const RagdollParams*) -> b
inline constexpr uint64_t PED_SET_PED_CAN_RAGDOLL            = 0xA95AB1D54ED7C88FULL; // (Ped(2), b toggle) -> void
inline constexpr uint64_t PED_SET_RAGDOLL_BLOCKING_FLAGS     = 0x988D727BD996A138ULL; // (Ped(2), u32 mask) -> void
inline constexpr uint64_t PED_CLEAR_RAGDOLL_BLOCKING_FLAGS   = 0x302FF5B42792EFE0ULL; // (Ped(2), u32 mask) -> void
inline constexpr uint64_t PED_IS_PED_SHOOTING                = 0x32F80E5ECB9E97D7ULL; // (Ped(2)) -> b
inline constexpr uint64_t PED_IS_PED_HUMAN                   = 0x566D8862467FF9E2ULL; // (Ped(2)) -> b
inline constexpr uint64_t PED_IS_PED_A_PLAYER                = 0x73934974EDACB3CBULL; // (Ped(2)) -> b
inline constexpr uint64_t PED_SET_PED_CONFIG_FLAG            = 0x40BE3B9CE6EC01B3ULL; // (Ped(2), i32 flagId, b val) -> void
inline constexpr uint64_t PED_SET_PED_COMBAT_ATTRIBUTES      = 0xF86A1FE660886B8CULL; // (Ped(2), i32 attr, b val) -> void
inline constexpr uint64_t PED_SET_PED_COMBAT_ABILITY         = 0xC94D0257389DD3F2ULL; // (Ped(2), i32 ability) -> void
inline constexpr uint64_t PED_SET_PED_COMBAT_MOVEMENT        = 0x65042FA8B2635EFFULL; // (Ped(2), i32 movement) -> void
inline constexpr uint64_t PED_SET_PED_COMBAT_RANGE           = 0x4DC1B684C39F98B8ULL; // (Ped(2), i32 range) -> void
inline constexpr uint64_t PED_SET_PED_KEEP_TASK              = 0xF043FD1068E2C789ULL; // (Ped(2), b toggle) -> void
inline constexpr uint64_t PED_SET_PED_FLEE_ATTRIBUTES        = 0x837128368F5D2EECULL; // (Ped(2), i32 flags, b toggle) -> void
inline constexpr uint64_t PED_IS_PED_IN_COMBAT               = 0x9959D871B7A60E03ULL; // (Ped(2), Target(2)) -> b
inline constexpr uint64_t PED_IS_PED_IN_MELEE_COMBAT         = 0xE152AEA6B1DF64D3ULL; // (Ped(2)) -> b (live-verified VISE sandbox_toys.cpp!)
inline constexpr uint64_t PED_IS_PED_PERFORMING_MELEE_ACTION = 0x0667F0282335E6E2ULL; // (Ped(2)) -> b (live-verified VISE natives.hpp!)
inline constexpr uint64_t PED_SET_BLOCKING_NON_TEMP_EVENTS   = 0x9268240B607556B2ULL; // (Ped(2), b) -> void (live-verified VISE trainer.cpp!)
inline constexpr uint64_t GRAPHICS_WORLD_TO_SCREEN           = 0x3374F13934AF2850ULL; // (Vec3(2), f32* outX, f32* outY) -> b
inline constexpr uint64_t PED_ADD_RELATIONSHIP_GROUP         = 0xD6A6DBC9C781CF9AULL; // (u32 hash, u32* outHash) -> b
inline constexpr uint64_t PED_SET_RELATIONSHIP_BETWEEN       = 0xC8A5C85240DA1476ULL; // (i32 rel 0..5, u32 g1, u32 g2) -> void
inline constexpr uint64_t PED_SET_PED_RELATIONSHIP_GROUP     = 0x7D62226D37F58B53ULL; // (Ped(2), u32 groupHash) -> void
inline constexpr uint64_t PED_SET_PED_REL_GROUP_DEFAULT      = 0xAE786617524C0DF9ULL; // (Ped(2), u32 groupHash) -> void (live-verified VISE trainer.cpp!)
inline constexpr uint64_t PED_GET_PED_RELATIONSHIP_GROUP     = 0x9D26A0FB82422FB7ULL; // (Ped(2)) -> u32
inline constexpr uint64_t TASK_TASK_COMBAT_PED               = 0xF8453B7B0E991B7BULL; // (Ped(2), Target(2), i32, i32, i32, i32) -> void
inline constexpr uint64_t TASK_TASK_GO_STRAIGHT_TO_COORD     = 0xB0E190742894A84BULL; // (Ped(2), GoStraightToCoordParams[10]) -> void
inline constexpr uint64_t TASK_SET_BLOCK_NON_TEMP_EVENTS     = 0x677CE2966F2DEA9EULL; // (Ped(2), b toggle) -> void
inline constexpr uint64_t TASK_IS_PED_SPRINTING              = 0xD3F03E97A81BA832ULL; // (Ped(2)) -> b
inline constexpr uint64_t TASK_IS_PED_RUNNING                = 0xE890D75D3AD79003ULL; // (Ped(2)) -> b
inline constexpr uint64_t WEAPON_REMOVE_ALL_OF_CATEGORY      = 0xB6BD7F776A5B4AECULL; // (Ped(2), i32 carryClass 1..3) -> void
inline constexpr uint64_t PLAYER_SET_HEALTH_RECHARGE_MULT    = 0x14308F2177663DBBULL; // (i32 playerIdx, f32 mult) -> void
inline constexpr uint64_t PLAY_ANIMPOSTFX_STACKHASH_TIMED    = 0x5EB9148687FC9B77ULL; // (u32 stackHash, i32 durationMs) -> void
inline constexpr uint32_t ANIMPOSTFX_PLAYER_IMPACT_FALL      = 0x4C70DCAAu;           // Verified PlayerImpactFall impact jolt

// Verified 1.0.2.1 ragdoll type hashes & relationship constants (RE #X [PROVEN] table 0x06538630!)
// BREAKING GTA VI CHANGE vs GTA V: 0 = NONE (resets relationship!), 1 = RESPECT (ally), 2 = LIKE, 3 = IGNORE, 4 = DISLIKE, 5 = HATE!
inline constexpr uint32_t RAGDOLL_TYPE_RELAX                 = 0x4349E22Bu;
inline constexpr uint32_t RAGDOLL_TYPE_SCRIPT                = 0xE7A8CDF1u;
inline constexpr uint32_t REL_GROUP_ZOMBIE_HASH              = 0x5A4D4249u; // "ZMBI" custom script rel group
inline constexpr uint32_t REL_NO_RELATIONSHIP_HASH           = 0x252FF97Du; // Immutable sentinel (0x05E8EC8C)
inline constexpr uint32_t REL_GROUP_ALLIGATOR                = 0x5F66FD4Bu;
inline constexpr uint32_t REL_GROUP_DEER                     = 0x31E50E10u;
inline constexpr uint32_t REL_GROUP_CAT                      = 0x4503A9A9u;
inline constexpr int32_t  ACQUAINTANCE_NONE                  = 0;           // NONE / clear (NEVER use for allies!)
inline constexpr int32_t  ACQUAINTANCE_RESPECT               = 1;           // Allied comrade (use BOTH WAYS!)
inline constexpr int32_t  ACQUAINTANCE_LIKE                  = 2;
inline constexpr int32_t  ACQUAINTANCE_IGNORE                = 3;
inline constexpr int32_t  ACQUAINTANCE_DISLIKE               = 4;
inline constexpr int32_t  ACQUAINTANCE_HATE                  = 5;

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

// Verified GTA VI 1.0.2.1 Apocalypse Traffic, Population & Zero-Police Natives (RE Report #F [PROVEN])
inline constexpr uint64_t VEH_CLEAR_AMBIENT_VEH_POPULATION   = 0xDDC1721536129101ULL; // () -> void (sets 0x092DFAC0=1)
inline constexpr uint64_t VEH_SET_RANDOM_BOATS               = 0xB1C924780BB2BB92ULL; // (b) -> void
inline constexpr uint64_t VEH_SET_RANDOM_TRAINS              = 0x817D5675EEA93911ULL; // (b) -> void
inline constexpr uint64_t VEH_GET_PED_IN_VEHICLE_SEAT        = 0x8F49AC9944BF22DDULL; // (Veh(2), i32 seat -1..14) -> Ped(2)
inline constexpr uint64_t VEH_DELETE_VEHICLE                 = 0x73B58F071DF56F62ULL; // (Veh(2)) -> void (stub reads lo qword)
inline constexpr uint64_t POP_DISABLE_AMBIENT_ROAD_POP       = 0x577DA37A39233D5CULL; // (b disableVehs, b disablePeds) -> void
inline constexpr uint64_t POP_ENABLE_AMBIENT_ROAD_POP        = 0x1ADD715E436F420BULL; // () -> void
inline constexpr uint64_t POP_CLEAR_AMBIENT_ROAD_POP         = 0xAA022C2DAAC91D0EULL; // () -> void
inline constexpr uint64_t PED_SET_SCENARIO_DENSITY_FRAME     = 0x5E3FC76785AA9EBCULL; // (f32 0..1) -> void (reduction-only)
inline constexpr uint64_t PED_SET_CREATE_RANDOM_COPS         = 0xFDB2AC92EFD1974DULL; // (b) -> void (writes 0x06DD58A8/AA)
inline constexpr uint64_t PED_GET_PED_NEARBY_VEHICLES        = 0x05DEF27D30079634ULL; // (Ped(2), u64* outScrArrayPtr) -> void
inline constexpr uint64_t ENTITY_SET_AS_MISSION_ENTITY       = 0xF7D1A79123E63D77ULL; // (Entity(2), b p1, b p2) -> void
inline constexpr uint64_t ENTITY_IS_A_MISSION_ENTITY         = 0xB24B442EEC7E6F09ULL; // (Entity(2)) -> b
inline constexpr uint64_t ENTITY_GET_POPULATION_TYPE         = 0x492847A4521D779DULL; // (Entity(2)) -> i32 (6=ambient)
inline constexpr uint64_t LAW_SET_WANTED_SUPPRESSED          = 0xBD98CF676638B3A1ULL; // (b) -> void

// Verified GTA VI 1.0.2.1 RE #G (Melee, Gait, ClipSet/AnimDict Dump) [PROVEN]
inline constexpr uint64_t PED_SET_USING_ACTION_MODE          = 0x1F04AC9828A5330AULL; // (Ped(2), b, i32) -> void
inline constexpr uint64_t PED_SET_MELEE_ONLY                 = 0x00B9ADCF9CDA1D8FULL; // (Ped(2), b) -> void
inline constexpr uint64_t PED_SET_MELEE_ABILITY              = 0x0B0B2E48F90A640DULL; // (Ped(2), i32) -> void
inline constexpr uint64_t PED_SET_MELEE_TRIGGER_RANGE        = 0x49BF8B0B044F142FULL; // (Ped(2), f32) -> void
inline constexpr uint64_t STREAMING_REQUEST_MODEL            = 0x9DB903CF05D701C5ULL; // (u64 model64) -> void
inline constexpr uint64_t RVA_CLIP_SET_MANAGER_PTR           = 0x0AB73AE8ULL;
inline constexpr uint64_t RVA_ANIM_DICT_ENTRIES_PTR          = 0x0AB3CE78ULL;
inline constexpr uint64_t RVA_ANIM_DICT_BUCKETS_PTR          = 0x0AB3CE88ULL;
inline constexpr uint64_t RVA_ANIM_DICT_BUCKET_COUNT         = 0x0AB3CE90ULL;

// Verified GTA VI 1.0.2.1 RE #H (Dual Hero Buddy AI, PersChar Outfit, High-Infection FX) [PROVEN]
inline constexpr uint64_t PERSCHAR_CREATE_PERSISTENT         = 0x9A7C26AEB0891C98ULL; // (u32 hash) -> PersChar(2)
inline constexpr uint64_t MISC_GET_DEFAULT_OUTFIT_PERS       = 0x9FB536C1F4096ED3ULL; // (u32 hash, u32 subKey, u32* outCtx) -> u32 coll
inline constexpr uint64_t MISC_FORCE_APPLY_OUTFIT_COLL       = 0x445E49C55E96BD9EULL; // (u32 coll, u64 0, Ped(2), u32 flags) -> b
inline constexpr uint64_t PED_CREATE_GROUP                   = 0xF011E5C26FC8F141ULL; // () -> PedGroup(2)
inline constexpr uint64_t PED_DOES_GROUP_EXIST               = 0x060BF4418394F3DDULL; // (PedGroup(2)) -> b
inline constexpr uint64_t PED_SET_AS_GROUP_LEADER            = 0xAB9A0431D587E69FULL; // (Ped(2), PedGroup(2), b force) -> void
inline constexpr uint64_t PED_SET_AS_GROUP_MEMBER            = 0x9A24CE4A60CB7F01ULL; // (Ped(2), PedGroup(2)) -> void
inline constexpr uint64_t PED_REMOVE_FROM_GROUP              = 0x04EB943D128BFF80ULL; // (Ped(2)) -> void
inline constexpr uint64_t PED_SET_GROUP_FORMATION            = 0x508173E131D0A03CULL; // (PedGroup(2), i32 0..16) -> void
inline constexpr uint64_t PED_SET_GROUP_SEPARATION           = 0x73011B1BBEFD387AULL; // (PedGroup(2), f32) -> void
inline constexpr uint64_t PED_SET_ENABLE_GROUP_FOLLOW        = 0x4E6F915D5756A313ULL; // (PedGroup(2), b) -> void
inline constexpr uint64_t PED_SET_CAN_TP_TO_LEADER           = 0x4C0DB9B8D1D0BDBFULL; // (Ped(2), PedGroup(2), b) -> void
inline constexpr uint64_t PED_BUDDY_ADD_PED                  = 0xCB3636BCC4F7AAC1ULL; // (Ped owner(2), Ped buddy(2)) -> void
inline constexpr uint64_t PED_SET_ENABLE_BUDDY_MODE          = 0xBF113FA5B6CEF325ULL; // (Ped(2), b) -> void
inline constexpr uint64_t PED_SET_ACCURACY                   = 0xE2B62149851047A3ULL; // (Ped(2), i32 0..100) -> void
inline constexpr uint64_t TASK_ENTER_VEHICLE                 = 0xB92F63573DF1AF55ULL; // (Ped(2), Veh(2), i32 timeoutMs, i32 seat, f32 spd, i32 driveMode) -> void
inline constexpr uint64_t TASK_GUARD_CURRENT_POSITION        = 0x8D1C034BB5A75B85ULL; // (Ped(2), f32 r1, f32 r2, b) -> void
inline constexpr uint64_t GRAPHICS_SET_TIMECYCLE_HASH        = 0xDF6B189FEBC2F881ULL; // (u32 hash) -> void
inline constexpr uint64_t GRAPHICS_SET_TIMECYCLE_STR         = 0x3AB3C0C80248B363ULL; // (f32 str) -> void
inline constexpr uint32_t TC_HASH_PLAYER_HEALTH_LOW          = 0x27728287u;           // joaat("player_healthlow")
inline constexpr uint32_t TC_HASH_DRUNK                      = 0x3FDBA102u;           // joaat("drunk")

// Verified GTA VI 1.0.2.1 RE #I + #D (VISE Tracked Spawners, Day 1 Wrecks, 3D Loot & Barricades) [PROVEN]
inline constexpr uint64_t VISE_CREATE_VEHICLE_TRACKED        = 0x5649534554525631ULL; // (u64 model64, Vec3(2), f32 hdgRad) -> u32 reqId
inline constexpr uint64_t VISE_CREATE_OBJECT_TRACKED         = 0x5649534554524F31ULL; // (u64 model64, Vec3(2), b dynamic) -> u32 reqId
inline constexpr uint64_t PATH_GET_CLOSEST_VEH_NODE_HDG      = 0x34DBCCABDC3002B3ULL; // (Vec3(2), Vec3* outPos, f32* outHdgRad, i32 flags) -> b
inline constexpr uint64_t VEH_SET_ON_GROUND_PROPERLY         = 0xFE1F80AD8D9CCCDAULL; // (Veh(2), b, i32, b) -> b
inline constexpr uint64_t VEH_SET_ENGINE_ON                  = 0x3465D18749B305EBULL; // (Veh(2), b, b, b) -> void
inline constexpr uint64_t VEH_SET_ENGINE_HEALTH              = 0x74B9AB107423A466ULL; // (Veh(2), f32 0..1) -> void
inline constexpr uint64_t VEH_SET_BODY_HEALTH                = 0x0D73985FAA33551BULL; // (Veh(2), f32 0..1) -> void
inline constexpr uint64_t VEH_SET_LIGHTS                     = 0x6AD351829D60F5F1ULL; // (Veh(2), i32 1=off/2=on) -> void
inline constexpr uint64_t VEH_SET_INDICATOR_LIGHTS           = 0x1561A233A564614AULL; // (Veh(2), b left, b right) -> void
inline constexpr uint64_t VEH_SET_DIRT_LEVEL                 = 0x116EA2F58A73CB9FULL; // (Veh(2), f32 0..1) -> void
inline constexpr uint64_t VEH_SET_UNDRIVEABLE                = 0x8EC5D56B9177B454ULL; // (Veh(2), b) -> void
inline constexpr uint64_t VEH_SET_DOORS_LOCKED               = 0xF8A2AA2669087595ULL; // (Veh(2), i32) -> void
inline constexpr uint64_t VEH_SET_DOOR_OPEN                  = 0x5B98DBEDAAF31C6DULL; // (Veh(2), i32 0..5, b loose, b instant) -> void
inline constexpr uint64_t VEH_SMASH_WINDOW                   = 0x6E20D1C36CF323AEULL; // (Veh(2), i32 0..11) -> void
inline constexpr uint64_t VEH_SET_TYRE_BURST                 = 0x7EBEF0D1E7E88C8DULL; // (Veh(2), i32 0..7, b, f32) -> void
inline constexpr uint64_t ENTITY_SET_VEH_NO_LONGER_NEED      = 0xBE729DC69D64058BULL; // (alignas(16) EntityGuid* ptr) -> void
inline constexpr uint64_t OBJ_DELETE_OBJECT                  = 0x78DD3D9C6CE6EBD9ULL; // (alignas(16) EntityGuid* ptr) -> void
inline constexpr uint64_t OBJ_PLACE_ON_GROUND                = 0x11DF055CA757AF15ULL; // (Obj(2), b, b) -> b
inline constexpr uint64_t ENTITY_SET_ROTATION                = 0x0121BBE16337CEB2ULL; // (Entity(2), Vec3 rad(2), i32 rotOrder, b) -> void
inline constexpr uint64_t ENTITY_SET_COLLISION               = 0xF6BAC47309907DF6ULL; // (Entity(2), b, b, b) -> void
inline constexpr uint64_t ENTITY_SET_DYNAMIC                 = 0x09931CBB0403BB8CULL; // (Entity(2), b) -> void
inline constexpr uint64_t ENTITY_SET_CAN_BE_DAMAGED          = 0x46F179E0F2F92ADDULL; // (Entity(2), b) -> void
inline constexpr uint64_t ENTITY_SET_INVINCIBLE              = 0x3BD903475A3C78C9ULL; // (Entity(2), b) -> void
inline constexpr uint64_t GRAPHICS_SET_HIGHLIGHT_ENT         = 0xD770CEF9B796C4AFULL; // (Entity(2), b, Vec3 rgb(2)) -> void

// Verified GTA VI 1.0.2.1 RE #J (Vehicle Fuel, Partial Repair, Stamina, 6-Zone Armour) [PROVEN]
inline constexpr uint64_t PED_GET_VEHICLE_USING              = 0xE5D157829F6B52FEULL; // (Ped(2), b includeEntering) -> Veh(2)
inline constexpr uint64_t VEH_GET_PETROL_CAP_AND_LEVEL       = 0x9D3825FF88C2ACF0ULL; // (Veh(2), f32* outCap, f32* outLvl) -> void
inline constexpr uint64_t VEH_SET_PETROL_LEVEL_FRACTION      = 0x27AF2B2CB362AC7BULL; // (Veh(2), f32 0..1) -> void
inline constexpr uint64_t VEH_GET_ENGINE_HEALTH              = 0xBC4DDF7E6F240053ULL; // (Veh(2)) -> f32 0..1
inline constexpr uint64_t VEH_GET_IS_ENGINE_RUNNING          = 0xD33613CFE552CF8AULL; // (Veh(2)) -> b
inline constexpr uint64_t VEH_SET_TYRE_FIXED                 = 0xE96DF8FD94B93678ULL; // (Veh(2), i32 0..7 STRICT!) -> void
inline constexpr uint64_t PED_GET_STAMINA                    = 0x76C5574A88A5E358ULL; // (Ped(2)) -> f32
inline constexpr uint64_t PED_GET_MAX_STAMINA                = 0x49EC11AA34BD501DULL; // (Ped(2)) -> f32
inline constexpr uint64_t PED_RESTORE_STAMINA                = 0x76405DE098A97F2FULL; // (Ped(2), f32 0..100; 1.0=full) -> void
inline constexpr uint64_t PED_GET_TOTAL_ARMOUR               = 0x6FC6758E4241EB7CULL; // (Ped(2)) -> f32
inline constexpr uint64_t PED_FORCE_SET_ARMOUR_BODY_PART     = 0xD4074D363491668FULL; // (Ped(2), f32 val, i32 zone 0..5, b dmgMode) -> void
inline constexpr uint64_t PED_GET_MAX_ARMOUR_BODY_PART       = 0x9B2B5774602469A3ULL; // (Ped(2), i32 zone 0..5) -> f32

// Verified GTA VI 1.0.2.1 RE #K (Emergency Special Lights, Muted Sirens, Live-Verified Core PTFX) [PROVEN]
inline constexpr uint64_t VEH_SET_SPECIAL_LIGHTS             = 0x1B9107B9A2DDFF65ULL; // (Veh(2), b on) -> void
inline constexpr uint64_t VEH_SET_HAS_MUTED_SIRENS           = 0xA8F21F3C1960BF50ULL; // (Veh(2), b mute) -> void
inline constexpr uint64_t STREAMING_REQUEST_PTFX_ASSET       = 0x43F2B1700D4DCAC4ULL; // (u32 assetHash) -> void
inline constexpr uint64_t STREAMING_HAS_PTFX_ASSET_LOADED    = 0x6EC70A299A448D0DULL; // (u32 assetHash) -> b
inline constexpr uint64_t GRAPHICS_USE_PTFX_ASSET            = 0x3DCB22ED5EF24F80ULL; // (u32 assetHash) -> void
inline constexpr uint64_t GRAPHICS_START_PTFX_LOOPED_COORD   = 0x98DF1D7AC33CD18CULL; // (u32 fx, Vec3 pos(2), Vec3 rot(2), f32 scale, b, b, b, b_ign, i32) -> i32 (11 cells)
inline constexpr uint64_t GRAPHICS_DOES_PTFX_LOOPED_EXIST    = 0x9E1770D5622A500AULL; // (i32 handle) -> b
inline constexpr uint64_t GRAPHICS_STOP_PTFX_LOOPED          = 0xF774ECC4DD68F0C5ULL; // (i32 handle) -> void (1 cell!)
inline constexpr uint64_t GRAPHICS_REMOVE_PTFX               = 0x863676D6BA6A670AULL; // (i32 handle) -> void (1 cell!)
inline constexpr uint32_t PTFX_ASSET_CORE                    = 0xC27BFEA1u;           // joaat("core")
inline constexpr uint32_t PTFX_FX_ENGINE_SMOKE               = 0x4CBF724Cu;           // joaat("veh_engine_smoke_plane")
inline constexpr uint32_t PTFX_FX_ELECTRIC_SPARKS            = 0xD32DFE0Cu;           // joaat("ent_amb_electric_sparks_lrg")
inline constexpr uint32_t PTFX_FX_FIRE_BONFIRE               = 0x5E2416BAu;           // joaat("ent_amb_fire_bonfire")

// Verified GTA VI 1.0.2.1 RE #L (Clock Night/Sleep, Blip Text/Modifier, VISE GPS Route to Blip) [PROVEN]
inline constexpr uint64_t CLOCK_ADD_TO_CLOCK_TIME            = 0x88FE2CC95483DAE3ULL; // (i32 h, i32 m, i32 s) -> void (no SKIP_TIME event!)
inline constexpr uint64_t CLOCK_IS_NIGHT_TIME                = 0xB7F7404E9EBEE732ULL; // () -> b (18:00..06:00)
inline constexpr uint64_t MAP_BLIP_SET_TEXT_BY_HASH          = 0xDDBB343E2839E45EULL; // (i32 blip, u32 labelHash) -> void
inline constexpr uint64_t MAP_BLIP_ADD_MODIFIER              = 0x40E921D099D2C9B5ULL; // (i32 blip, u32 modHash) -> b
inline constexpr uint32_t BLIP_MOD_SHOW_DISTANCE             = 0x11FE3AE6u;           // live-verified distance under marker
inline constexpr uint64_t VISE_START_GPS_ROUTE_TO_BLIP       = 0x5649534547505332ULL; // (i32 slot 0..255, u32 colour, u32 flags, i32 blip) -> i32
inline constexpr uint64_t PATH_STOP_ROUTE_IN_GPS_SLOT        = 0xFD65655FBAC675BEULL; // (i32 slot) -> void
inline constexpr uint32_t GPS_COLOR_ZOMBIE_GREEN             = 0x0490DEB3u;           // mission route color (live-verified)

// Verified GTA VI 1.0.2.1 RE #R (Law/Incident Suppression & Death/Hospital Interception) [PROVEN]
inline constexpr uint64_t LAW_SET_FORCE_SUPPRESS_INCIDENTS   = 0xD41C3E867A5D4652ULL; // (b) -> void
inline constexpr uint64_t LAW_SET_ALL_PEDS_IGNORE_PED_CRIMES = 0xC1633965659D7DBAULL; // (Ped(2), b) -> void

// Verified GTA VI 1.0.2.1 RE #N (3D Bag Attachment, Bone Lookup, Radius Blips & Prop Models) [PROVEN]
inline constexpr uint64_t ENTITY_ATTACH_TO_ENTITY            = 0x54F86920946442C7ULL; // (Ent(2), EntTo(2), i32 bone, Vec3 pos(2), Vec3 rot(2), 4xBOOL(4), i32 rotOrder) -> void (14 cells)
inline constexpr uint64_t ENTITY_DETACH_ENTITY               = 0x4071352C9B321629ULL; // (Ent(2), b p1, b collision) -> void (4 cells)
inline constexpr uint64_t ENTITY_GET_BONE_INDEX_BY_NAME      = 0x3893EDB145357016ULL; // (Ent(2), u32 joaat) -> i32
inline constexpr uint64_t PED_GET_BONE_INDEX                 = 0x41A551CEC0BD72F7ULL; // (Ped(2), i32 boneTag) -> i32
inline constexpr uint32_t BONE_JOAAT_SKEL_SPINE3             = 0x2D74FD46u;
inline constexpr uint32_t BONE_JOAAT_SKEL_PELVIS             = 0x79972A8Cu;
inline constexpr uint32_t BONE_JOAAT_SKEL_R_HAND             = 0x9830DC31u;
inline constexpr int32_t  BONE_TAG_SKEL_SPINE3               = 24818;
inline constexpr int32_t  BONE_TAG_SKEL_PELVIS               = 11816;
inline constexpr int32_t  BONE_TAG_SKEL_R_HAND               = 57005;
inline constexpr uint64_t MAP_BLIP_ADD_FOR_RADIUS            = 0x15C345EFBC2ED6F4ULL; // (u32 style, Vec3(2), f32 radius, b p4) -> i32 blip (5 cells)
inline constexpr uint64_t PROP_MODEL_BACKPACK_01A            = 0x73CF13E2CFB27510ULL; // prop_am_backpack_01a
inline constexpr uint64_t PROP_MODEL_DUFFLE_BAG_01A          = 0xCC8B2EC5037E818DULL; // prop_am_con_bag_player_duffle_01a
inline constexpr uint64_t PROP_MODEL_CLUTCH_BAG_01A          = 0xFF6490E111C58072ULL; // prop_am_bag_clutch_01a
inline constexpr uint64_t PROP_MODEL_FIRSTAID_BAG_01A        = 0xB3D251BAB367EB1BULL; // prop_am_com_bag_firstaid_01a
inline constexpr uint32_t SCEN_STAND_EAT_HANDHELDFOOD        = 0xA399EA23u;           // RE #J eat scenario
inline constexpr uint32_t SCEN_STAND_DRINK                   = 0x68AA60CBu;           // RE #J drink scenario

// Verified GTA VI 1.0.2.1 RE #P & #T (Dynamic Lights & Navmesh Blocking for Barricades) [PROVEN]
inline constexpr uint64_t GRAPHICS_DRAW_LIGHT_WITH_RANGE     = 0xF206D80B2D261FB3ULL; // (Vec3(2), i32 r, i32 g, i32 b, f32 range, f32 intensity) -> void (7 cells)
inline constexpr uint64_t PATH_ADD_NAVMESH_BLOCKING_OBJECT   = 0x91AFD0A5032A371FULL; // (Vec3 a(2), Vec3 b(2), f32 f, pad(1), u32 flags) -> i32 handle (7 cells)
inline constexpr uint64_t PATH_REMOVE_NAVMESH_BLOCKING_OBJ   = 0x6A6A83F1B9C66587ULL; // (u32* handlePtr) -> void (1 cell ptr!)

// Verified GTA VI 1.0.2.1 RE #Q (Ped Cleanup, Vehicle Trunks & Classes — 100% verified vs natives.1.0.2.1.json) [PROVEN]
inline constexpr uint64_t PED_DELETE_PED                     = 0x066C9A3A33F10EBFULL; // (alignas(16) EntityGuid* ptr) -> void (1 cell!)
inline constexpr uint64_t VEH_DOES_VEHICLE_HAVE_DOOR         = 0x668E1BDBC2DA5019ULL; // (Veh(2), i32 doorIdx 5=Boot) -> b (3 cells)
inline constexpr uint64_t VEH_SET_DOOR_SHUT                  = 0xE02F15F695C3DB46ULL; // (Veh(2), i32 doorIdx, b instant) -> void (4 cells)
inline constexpr uint64_t VEH_GET_VEHICLE_CLASS              = 0xB9A1D69F41F0839EULL; // (Veh(2)) -> i32 0..29 (2 cells)
inline constexpr uint64_t ENTITY_GET_OFFSET_IN_WORLD_COORDS  = 0x4F1ED7B7E7660CD7ULL; // (Ent(2), Vec3 offset(2)) -> Vec3(2) (4 cells)

// Verified GTA VI 1.0.2.1 RE #P (Live-Verified Audio SoundBank Notifications) [PROVEN: VISE live]
inline constexpr uint64_t AUDIO_SOUNDBANK_CREATE             = 0x75974C32670BA685ULL; // (u32 bankHash, b flag) -> i32 bankIdx
inline constexpr uint64_t AUDIO_SOUNDBANK_SOUND_CREATE       = 0xEA8BDD2E7DA931BAULL; // (i32 bank, u32 sndHash, u64 optsPtr) -> i32 h
inline constexpr uint64_t AUDIO_SOUNDBANK_SOUND_PREPARE      = 0x7D02B81E75B54F63ULL; // (i32 h) -> void
inline constexpr uint64_t AUDIO_SOUNDBANK_SOUND_PLAY         = 0x8EC3AB43B3C128B2ULL; // (i32 h, u64 optsPtr) -> void
inline constexpr uint64_t AUDIO_SOUNDBANK_SOUND_CLEANUP      = 0x06400395719392FDULL; // (i32 h) -> void
inline constexpr uint64_t AUDIO_SOUNDBANK_CLEANUP            = 0x8CEF1452C8BFAFA2ULL; // (i32 bank) -> void
inline constexpr uint32_t SOUNDBANK_PHONE_DEFAULT            = 0x028C8633u;           // joaat("Phone_SoundSet_Default")
inline constexpr uint32_t SOUND_HASH_NOTIFICATION            = 0x175D347Au;           // joaat("notification")

// Verified GTA VI 1.0.2.1 RE #S (Lock-Free ECS Pre-Check RVAs) [PROVEN]
inline constexpr uint64_t RVA_RESOLVE_VEH_FROM_GUID          = 0x00D35050ULL;
inline constexpr uint64_t RVA_PED_ECS_C14_GETTER             = 0x04FA1020ULL;
inline constexpr uint64_t RVA_PED_ECS_AUDIO_GETTER           = 0x04FA1860ULL;
inline constexpr uint64_t RVA_VEH_ECS_COMPS_PER_ENT          = 0x0ABBDFE4ULL;
inline constexpr uint64_t RVA_VEH_ECS_INDEX_TABLE            = 0x0ABBDFF0ULL;
inline constexpr uint64_t RVA_VEH_ECS_POOLS                  = 0x0ABBE000ULL;

// Verified GTA VI 1.0.2.1 RE-01..RE-06 + RE-V/W/X (100% verified vs natives.1.0.2.1.json & Capstone) [PROVEN]
// RE-01: Key Lento restrictions unlock & neighbor speech suppression
inline constexpr uint64_t RVA_ACTION_CATEGORIES_MASK         = 0x09E24F51ULL; // Sticky OR byte from _DISABLE_PLAYER_ACTION_CATEGORIES
inline constexpr uint64_t RVA_SET_GAMEPLAY_RESTRICTED_IMPL   = 0x04512980ULL; // (u8 playerIdx, bool restricted)
inline constexpr uint64_t VEH_SET_NOT_STEALABLE_AMBIENTLY    = 0xA654094DF6368F51ULL; // (Veh(2), b) -> void
inline constexpr uint64_t VEH_SET_DONT_ALLOW_ENTER_LOCKED    = 0x36FC48F69C23E0DDULL; // (Veh(2), b) -> void
inline constexpr uint64_t AUDIO_SET_SPEECH_DISABLED_FOR_PED  = 0xEF70C8D858ADD389ULL; // (Ped(2), b) -> void (NULL-safe)
inline constexpr uint64_t AUDIO_STOP_CURRENT_AMBIENT_SPEECH  = 0x90F124F047413F35ULL; // (Ped(2), u32 0) -> void
inline constexpr uint64_t PED_SET_PLAYER_GREET_DISABLED      = 0xEAC984ABE6E8C3C0ULL; // (Ped(2), u32 playerIdx=0, u32 disabled=1) -> void
inline constexpr uint64_t PED_DISABLE_AMBIENT_INTERACTIONS   = 0x4B82B05DFBDE3A99ULL; // (Ped(2), b) -> void
inline constexpr uint64_t PED_SET_ALLOW_AMBIENT_REACTIONS    = 0x67530AF895703165ULL; // (Ped(2), b) -> void

// RE-04 / RE-W: CPed::ApplyDamage hook, recent damage, melee target & injured zombie gait
inline constexpr uint64_t RVA_CPED_APPLY_DAMAGE              = 0x02B836F0ULL; // (victim, attacker, f32 dmg, u32 weap, i32 a5, b a6)
inline constexpr uint64_t RVA_LOCAL_PLAYER_PED_PTR           = 0x0AB56E38ULL; // CPed* g_LocalPlayerPed
inline constexpr uint64_t ENTITY_HAS_BEEN_DAMAGED_RECENTLY   = 0xA82B4234B92EEF97ULL; // (Ent1(2), Ent2(2), u32 type, f32 sec) -> b
inline constexpr uint64_t ENTITY_GET_DAMAGE_FROM_ENTITY      = 0xD13F5B71C9A1B7B0ULL; // (Ent1(2), Ent2(2)) -> f32
inline constexpr uint64_t ENTITY_GET_MOST_RECENT_DAMAGER     = 0xE956E86716429496ULL; // (Ent(2)) -> Ent(2)
inline constexpr uint64_t PED_GET_MELEE_TARGET_FOR_PED       = 0xED6802C6E75C1611ULL; // (Ped(2)) -> Ent(2)
inline constexpr uint64_t PED_FAKE_SET_LOCO_INJURED          = 0xA7167B7E74C34F7EULL; // (Ped(2), b injured, f32 param) -> void

// RE-05 / RE-X / RE-V: Live RelGroup table, Skin dirt preset, LAW/EVENT anti-aggro suppression
inline constexpr uint64_t RVA_REL_GROUP_ARRAY                = 0x092DAFF0ULL; // GroupEntry* (stride 0x10, u32 hash +0x00)
inline constexpr uint64_t RVA_REL_GROUP_COUNT                = 0x092DAFF8ULL; // u16 count
inline constexpr uint64_t PED_SET_MISSION_ENTITY_DIRT_PRESET = 0x895DCFB4698674C9ULL; // (Ped(2), i32 preset) -> b
inline constexpr uint64_t LAW_SUPPRESS_WITNESS_REPORTS       = 0x69669A8B7D0EE1EDULL; // (Ped(2), b) -> void
inline constexpr uint64_t LAW_SUPPRESS_WITNESSES             = 0xB59B3DEC8EFBB72BULL; // (Ped(2), b) -> void
inline constexpr uint64_t LAW_SUPPRESS_LAW_REACTIONS         = 0x7B8DBF7F6AEE79EDULL; // (Ped(2), b) -> void
inline constexpr uint64_t LAW_SUPPRESS_LAW_DETECTION         = 0xD8FBD72A131C3CB4ULL; // (Ped(2), b) -> void
inline constexpr uint64_t LAW_SET_ALL_LAW_IGNORE_PED         = 0x3DB4761858FD0535ULL; // (Ped(2), b) -> void
inline constexpr uint64_t LAW_SET_ALL_POLICE_IGNORE_PED      = 0xCC94A82A03884C23ULL; // (Ped(2), b) -> void
inline constexpr uint64_t EVENT_SUPPRESS_AGITATION_NEXT_FRAME= 0xAC6DFA7D490B7DAEULL; // () -> void
inline constexpr uint64_t EVENT_SUPPRESS_SHOCKING_NEXT_FRAME = 0xB1B1B1967B66B052ULL; // () -> void

// RE-03: Native Top-Left HUD Meter
inline constexpr uint64_t PLAYER_SET_SPECIAL_ABILITY_METER   = 0x74C5D2DAF356C98EULL; // (Ped(2), i32 slot, f32 val) -> void
inline constexpr uint64_t PLAYER_GET_SPECIAL_ABILITY_METER   = 0xCB46515410D66217ULL; // (Ped(2), i32 slot) -> f32
inline constexpr uint64_t HUD_NOTIFY_HUD_METER_CHANGED       = 0xAD4B41008393E020ULL; // (i32 meterId) -> void
inline constexpr uint64_t RVA_GLOBAL_METER_BLOCK_PTR         = 0x09E24E00ULL;

// RE-06: Vehicle Trunk Bones (boot/bonnet ONLY) & Story-Mode MetaPed Bags
inline constexpr uint64_t ENTITY_GET_WORLD_POS_OF_BONE       = 0xCB97E35A7D305AF1ULL; // (Ent(2), i32 boneIdx) -> Vec3(2)
inline constexpr uint64_t VEH_GET_DOORWAY_POSITION           = 0x81289C2011ED8A5DULL; // (Veh(2), b) -> Vec3(2)
inline constexpr uint64_t PED_IS_META_PED_USING_COMPONENT    = 0xB9548C32BD16DC09ULL; // (Ped(2), u32 catHash) -> b
inline constexpr uint32_t BONE_JOAAT_BOOT                    = 0xB55E9119u;
inline constexpr uint32_t BONE_JOAAT_BONNET                  = 0x659DA09Bu;
inline constexpr uint32_t METAPED_CAT_BACKPACKS              = 0xA0D27180u;
inline constexpr uint32_t METAPED_CAT_DUFFLEBAGS             = 0xB57E3AA1u;
inline constexpr uint32_t METAPED_CAT_SLINGS                 = 0xBC87A0F7u;
inline constexpr uint32_t METAPED_CAT_HANDBAGS               = 0x8D150D40u;
inline constexpr uint32_t METAPED_CAT_BAGSTRAPS              = 0x36F78B53u;

// Prefix of VISE v1.1.0 vise_gameui_api_v1 (core/include/vise/game_ui.hpp) for native GTA VI notices & prompt groups!
struct ViseGameUiApiPrefixV1 {
    uint32_t size;
    uint32_t version;
    uint32_t available;
    uint32_t reserved;
    void*    ctx;
    vise_status_t (VISE_CALL* status)(void* ctx, const char** out_text);
    vise_status_t (VISE_CALL* notice_show)(void* ctx, int32_t kind, const char* title, const char* body,
                                           uint64_t picture_key, float seconds,
                                           const char* const* answers, uint32_t answer_count, uint32_t* out_id);
    vise_status_t (VISE_CALL* notice_cancel)(void* ctx, uint32_t id);
    vise_status_t (VISE_CALL* hud_show)(void* ctx, int32_t type, const char* title, const char* body,
                                        uint64_t picture_key, float seconds,
                                        const char* const* answers, uint32_t answer_count, uint32_t* out_id);
    vise_status_t (VISE_CALL* hud_poll)(void* ctx, uint32_t id, int32_t* out_answer);
    vise_status_t (VISE_CALL* prompt_show)(void* ctx, const char* desc, uint32_t* out_id);
    vise_status_t (VISE_CALL* prompt_pressed)(void* ctx, uint32_t id, int32_t* out_pressed);
    vise_status_t (VISE_CALL* prompt_hide)(void* ctx, uint32_t id);
    vise_status_t (VISE_CALL* group_show)(void* ctx, const char* heading, const char* const* choices,
                                          uint32_t choice_count, uint32_t* out_id);
    vise_status_t (VISE_CALL* group_poll)(void* ctx, uint32_t id, int32_t* out_choice);
    vise_status_t (VISE_CALL* group_close)(void* ctx, uint32_t id);
};
static_assert(sizeof(ViseGameUiApiPrefixV1) == 112u, "ViseGameUiApiPrefixV1 must match game_ui.hpp ABI");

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
