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
    void (VISE_CALL *draw_text_px)(void *ctx, float x, float y, vise_str_view_t text, float size_px, int32_t weight, float r, float g, float b, float a, int32_t align);
    void (VISE_CALL *measure_text_px)(void *ctx, vise_str_view_t text, float size_px, int32_t weight, float *out_width, float *out_height);
} vise_draw_api_v1;

typedef void (VISE_CALL *vise_hud_fn)(void *user, const vise_draw_api_v1 *draw);
typedef void (VISE_CALL *vise_key_fn)(void *user, uint32_t vk_code, int32_t down, uint32_t modifiers);

enum {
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
inline constexpr uint64_t PLAYER_PED_ID            = 0x6471F11FF69D8A77ULL;
inline constexpr uint64_t CHANGE_PLAYER_TO_PED     = 0x0AB768C90340657CULL;
inline constexpr uint64_t GET_ENTITY_COORDS        = 0x6C660BB25792A0F9ULL;
inline constexpr uint64_t SET_ENTITY_COORDS_NO_OFF = 0x53E25C7ADC65CCAEULL;
inline constexpr uint64_t GET_ENTITY_HEADING       = 0x91D0AAF83DCF226AULL;
inline constexpr uint64_t SET_ENTITY_HEADING       = 0xBA3B9AE430D463F9ULL;
inline constexpr uint64_t GET_ENTITY_HEALTH        = 0x158C3F087DC97878ULL;
inline constexpr uint64_t SET_ENTITY_HEALTH        = 0x742054EA53D89812ULL;
inline constexpr uint64_t IS_ENTITY_DEAD           = 0x18AFB44582A4E077ULL;
inline constexpr uint64_t GET_CLOCK_HOURS          = 0x3D4E6E6637D30DF7ULL;
inline constexpr uint64_t GET_CLOCK_MINUTES        = 0x47DC2440B1E9DDCEULL;
inline constexpr uint64_t SET_CLOCK_TIME           = 0x04D21127C5AD3A60ULL;
inline constexpr uint64_t GET_INTERIOR_FROM_ENTITY = 0xA89B909E4BE89767ULL;
inline constexpr uint64_t IS_INTERIOR_READY        = 0x2BA240376BEA9F2DULL;
inline constexpr uint64_t IS_PED_IN_ANY_VEHICLE    = 0xE2DA35F466854298ULL;
inline constexpr uint64_t REQUEST_COLLISION        = 0x9D5FCC36F5C8DF0EULL;
inline constexpr uint64_t LOAD_SCENE_START_SPHERE  = 0x40D0E830AEC0755AULL;
inline constexpr uint64_t IS_LOAD_SCENE_LOADED     = 0xA3F8F868F6F608E4ULL;
inline constexpr uint64_t LOAD_SCENE_STOP          = 0x63C1863CA574FEE6ULL;
inline constexpr uint64_t SET_MISSION_FLAG         = 0x37A6A63FE57FA549ULL;

// VISE built-in story/save natives (docs/story-flow.md)
inline constexpr uint64_t VISE_IS_MISSION_ACTIVE     = 0x5649534553544F02ULL;
inline constexpr uint64_t VISE_STORY_SAVE_WRITES     = 0x5649534553544F04ULL;
inline constexpr uint64_t VISE_FLOW_IS_RUNNING       = 0x5649534553544F05ULL;

// Verified GTA VI 1.0.2.1 campaign save / autosave RVAs (from VISE v1.1.0 core_dll.cpp)
inline constexpr uint64_t RVA_PLM_QUEUE_SAVEGAME_OP  = 0x03E8EB30ULL;
inline constexpr uint64_t RVA_REQUEST_SCRIPT_SAVE    = 0x04461180ULL;
inline constexpr uint64_t RVA_AUTOSAVE_JOB_CHECK     = 0x028BB4ECULL;
inline constexpr uint64_t RVA_AUTOSAVE_JOB_SLOT      = 0x078B2680ULL;
} // namespace zm::vise_natives_1021
#endif

#endif /* ZM_VISE_ABI_V1_H */
