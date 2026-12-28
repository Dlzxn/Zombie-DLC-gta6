#pragma once

#include "vise_abi_v1.h"
#include "zm_game_adapter.hpp"
#include "zm_inventory_engine.hpp"
#include "zm_menu_fsm.hpp"
#include "zm_zombie_engine.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace zm {

struct SafehouseBridgeState;

// Snapshot passed from script tick thread -> overlay HUD render thread (ZERO native calls on HUD thread).
struct HudRenderSnapshot {
    MenuState state = MenuState::MainMenu;
    bool overlay_visible = false;
    bool entry_badge_visible = false;
    bool diagnostic_visible = false;
    int cursor_index = 0;
    std::string profile_id;
    std::vector<std::string> discovered_profiles;
    std::string notice;
    RuntimeSafetyStatus safety{};
    std::vector<SlotInspection> slots;
    bool can_continue = false;
    LoadStage load_stage = LoadStage::Idle;
    std::string load_detail;
    float curtain_alpha = 0.0f;
    float load_progress = 0.0f;
    bool is_loading_world = false;
    uint64_t tick_count = 0;
    uint64_t blocked_plm_saves = 0;
    uint64_t blocked_script_saves = 0;
    std::string live_telemetry;

    // Live v0.1.0 Zombie Survival HUD snapshot
    ZombieWorldStats zombie_stats{};
    float bite_flash_alpha = 0.0f;
    std::string zombie_alert_text;
    float zombie_alert_alpha = 0.0f;

    // User-configurable Zombie DLC settings (toggled right in Pause Menu -> Зомби-режим or [F6])
    bool show_world_markers = true;
    bool show_infection_hud = true;
    bool scorched_zombies = false;
    bool city_blackout = false;
    int weather_preset = 0; // 0=Auto, 1=Fog, 2=Rain, 3=Thunder

    // F5 Interactive Zombie Test Panel snapshot
    bool test_panel_open = false;
    int test_panel_cursor = 0;
    int pool_ped_count = 0;
    int nearby_living_npcs = 0;
    int pending_spawns = 0;

    // 3D->2D projected overhead status tags for nearby zombies, turning corpses & wounded survivors
    struct WorldMarker {
        float sx = 0.0f; // normalized 0..1
        float sy = 0.0f; // normalized 0..1
        PedInfectionStage stage = PedInfectionStage::TurnedZombie;
        ZombieTier tier = ZombieTier::Shambler;
        ZombieAiState ai_state = ZombieAiState::Wander;
        float progress = 0.0f; // bluing_progress 0..1 when turning
        int remaining_sec = 0;
        int bites_taken = 0;
        int bites_needed = 4;
        float dist_m = 0.0f;
    };
    std::vector<WorldMarker> zombie_markers;
    std::string interact_prompt;
    std::string partner_status;
    int pause_tab = 0; // 0=Сохранения, 1=Настройки, 2=Управление
    int active_slot = 0;
    bool clean_exit_confirm = false;
    std::string active_hero_name;
    std::string active_district;

    // RE #J / #K / #L Survival HUD fields (Fuel, Armour, Day/Night, GPS POI, Safehouse Sleep)
    bool in_vehicle = false;
    float veh_fuel_pct = -1.0f;   // 0..100, <0 if vehicle has no fuel tank
    float veh_engine_pct = 100.0f;
    int fuel_cans = 1;
    float hero_armour_total = 0.0f;
    bool is_night_time = false;
    int clock_hour = 12;
    int clock_min = 0;
    int survival_day = 1;
    std::string gps_target_label;

    // v0.3.0 Native-Style 3D World Prompts (projected onto objects/trunks/bags via WORLD_TO_SCREEN — ZERO bottom bars!)
    struct WorldKeyPrompt {
        float sx = 0.5f;
        float sy = 0.5f;
        std::string key_cap; // "E", "I", "N", "R"
        std::string label;
        float dist_m = 0.0f;
        bool ready = true;
    };
    std::vector<WorldKeyPrompt> world_prompts;

    // v0.3.0 GTA VI Radial TAB Wheel (Pockets / InsideBag / Food&Meds / Build / VehicleTrunk / Stash)
    enum class WheelMode : int {
        Pockets      = 0,
        FoodMeds     = 1,
        Build        = 2,
        InsideBag    = 3,
        VehicleTrunk = 4,
        Stash        = 5,
    };
    struct WheelSector {
        std::string title;
        std::string count_str;
        std::string full_name;
        std::string desc;
        bool filled = false;
        bool accent = false;
        bool available = true;
    };
    bool wheel_open = false;
    WheelMode wheel_mode = WheelMode::Pockets;
    int wheel_selected = 0;
    bool wheel_trunk_put_mode = false;
    std::string wheel_title;
    std::string wheel_subtitle;
    std::string wheel_status;
    std::array<WheelSector, 8> wheel_sectors{};
    bool show_3d_backpack = true;
    bool tab_opens_wheel = false;

    bool consume_active = false;
    float consume_progress = 0.0f;
    std::string consume_label;
    int safehouse_tier = 0; // TASK-01 Jason's House Fortification Tier (0..3)
};

class ViseGameAdapter final : public IGameAdapter {
public:
    explicit ViseGameAdapter(const vise_host_api_v1* host);
    ~ViseGameAdapter() override;

    bool initialize();
    void shutdown();

    static void record_early_image(const vise_target_image_info_v1* image);

    // IGameAdapter implementation
    RuntimeSafetyStatus query_runtime_status() override;
    bool set_campaign_save_guard(bool enable) override;
    bool begin_world_load(const LoadRequest& req, std::string* err_out = nullptr) override;
    LoadPollResult poll_world_load(uint64_t request_id) override;
    void cancel_world_load(uint64_t request_id) override;
    std::optional<WorldSaveData> capture_live_world_state(const std::string& world_id) override;
    ExitResult exit_zombie_world() override;

    // Callbacks invoked by VISE host
    void on_tick(double dt_seconds);
    void on_hud(const vise_draw_api_v1* draw);
    void on_key(uint32_t vk_code, int32_t down, uint32_t modifiers);
    int32_t on_pause_select(vise_handle_t entry);
    int32_t on_pause_command(vise_handle_t entry, const vise_pause_command_v1* command);

private:
    struct EntityGuid {
        uint64_t lo = 0;
        uint64_t hi = 0;
        bool valid() const { return lo != 0 || hi != 0; }
        bool operator==(const EntityGuid& o) const { return lo == o.lo && hi == o.hi; }
        bool operator!=(const EntityGuid& o) const { return !(*this == o); }
    };

    const vise_host_api_v1* host_ = nullptr;
    std::unique_ptr<SaveEngine> saves_;
    std::unique_ptr<ZombieMenuFsm> fsm_;

    vise_handle_t tick_handle_{};
    vise_handle_t hud_handle_{};
    vise_handle_t key_handle_{};
    vise_handle_t pause_handle_{};
    vise_handle_t hook_plm_save_{};
    vise_handle_t hook_script_save_{};
    vise_handle_t hook_lowlevel_save_writer_{};
    vise_handle_t hook_script_fade_out_{};
    vise_handle_t hook_engine_fade_toggle_{};
    vise_handle_t hook_boot_autoload_e250_{};
    vise_handle_t hook_boot_slot_select_ce60_{};
    vise_handle_t hook_boot_scr_thread_f4f0_{};
    vise_handle_t hook_cped_apply_damage_{};
    vise_handle_t hook_gameplay_restricted_{};
    bool apply_damage_hook_installed_ = false;
    bool gameplay_restricted_hook_installed_ = false;

    // Native GTA VI GameUI bridge (vise_core_get_gameui_api — notices & native prompt groups, ADR-002!)
    vise_natives_1021::ViseGameUiApiPrefixV1 gameui_{};
    bool gameui_ready_ = false;
    uint32_t active_native_group_id_ = 0;
    int active_native_group_page_ = 0; // 0=none, 1=Pockets, 2=FoodMeds, 3=Build, 4=InsideBag, 5=Trunk, 6=TrunkPut, 7=Stash
    std::vector<int> native_group_choice_map_;
    void ensure_gameui_bridge();
    void close_native_menu_group();
    void open_native_menu_group(HeroId active_hero, int page);
    void poll_native_menu_group(const EntityGuid& player_ped, HeroId active_hero);
    void show_native_hud_toast(const std::string& title, const std::string& body, float sec = 4.0f);

    // Independent capability flags (NEVER coupled to a single test env var!)
    bool dormant_campaign_mode_ = false; // true when ZM_LAUNCH_MODE=campaign -> 100% vanilla GTA VI
    bool dedicated_zombie_launch_ = false; // true when ZM_LAUNCH_MODE=zombie (isolated launcher)
    std::string boot_action_; // "new_game" | "continue" | "load_slot"
    int boot_slot_ = 1;
    bool boot_replace_ = false;
    bool boot_recover_bak_ = false;
    bool boot_action_dispatched_ = false;
    std::vector<int32_t> paused_story_threads_;
    bool story_threads_logged_ = false;
    bool initial_scripts_logged_ = false;
    bool fade_clear_bytes_verified_ = false;
    uint64_t last_fade_clear_ms_ = 0;
    double post_ready_diag_timer_sec_ = -1.0;

    bool build_1021_matched_ = false;
    bool natives_capable_ = false;
    bool pause_menu_capable_ = false;
    bool autosave_bytes_verified_ = false;
    bool save_hooks_installed_ = false;
    uint64_t image_base_ = 0;
    uint64_t save_write_baseline_ = 0;
    bool save_guard_compromised_ = false;

    // Menu & overlay state
    bool overlay_open_ = false;
    bool diagnostic_open_ = false; // F8 diagnostic-only HUD
    bool pause_page_owned_ = false;
    int cursor_index_ = 0;
    int pause_tab_ = 0; // 0=Сохранения, 1=Настройки, 2=Управление
    uint64_t tick_count_ = 0;
    double status_sync_accum_sec_ = 1.0;
    std::atomic<bool> first_hud_logged_{false};
    bool prev_player_dead_ = false;
    bool prev_game_paused_ = false;
    bool pending_clean_exit_confirm_ = false;

    // Cached profile discovery (refreshed at most once per second or on UI actions to prevent tick hitches)
    mutable std::string cached_profile_id_;
    mutable std::vector<std::string> cached_all_profiles_;
    mutable uint64_t last_profile_scan_ms_ = 0;

    // Explicit user-chosen profile when multiple VODKA save folders exist
    std::string user_selected_profile_id_;
    std::vector<std::string> last_discovered_profiles_;

    // Active world load pipeline state
    std::optional<LoadRequest> active_load_;
    LoadStage active_load_stage_ = LoadStage::Idle;
    std::string active_load_detail_;
    double load_elapsed_sec_ = 0.0;
    double load_settle_sec_ = 0.0;
    double col_ready_settle_sec_ = 0.0;
    bool col_became_ready_ = false;
    float curtain_alpha_ = 0.0f;
    bool curtain_fading_out_ = false;
    bool load_scene_started_ = false;
    bool ped_frozen_during_load_ = false;
    int32_t pinned_interior_id_ = 0;
    EntityGuid frozen_ped_{};
    CharacterSnapshot last_known_jason_{};
    CharacterSnapshot last_known_lucia_{};
    bool has_last_known_jason_ = false;
    bool has_last_known_lucia_ = false;

    // Key/gamepad pending input queue (written by key callback & XInput, drained on script tick)
    enum class UiInput { None, OpenEntry, ToggleDiagnostic, ToggleTestPanel, ToggleInventory, OpenBuildWheel, Up, Down, Left, Right, Accept, Back, CleanExitGame, UseMedkit, TriggerTestOutbreak, ToggleNearestDoor, SwapHero, TogglePartnerGuard, LootNearbyWreck, PlaceBarricade, RefuelOrRepairVehicle, SleepInSafehouse, CycleGpsPoi, InvTransfer, InvGivePartner, InvDropBag, WheelSlot1, WheelSlot2, WheelSlot3, WheelSlot4, WheelSlot5, WheelSlot6, WheelSlot7, WheelSlot8, BuildGhostRotLeft, BuildGhostRotRight, BuildGhostConfirm, BuildGhostCancel };
    std::recursive_mutex fsm_mu_;
    std::mutex input_mu_;
    std::vector<UiInput> pending_inputs_;
    uint16_t prev_pad_buttons_ = 0;
    int prev_stick_y_ = 0;

    // v0.1.0 Zombie Outbreak runtime state (ADR-001 core engine + 1.0.2.1 entity bridge)
    struct PendingZombieSpawn {
        uint32_t request_id = 0;
        ZombieTier tier = ZombieTier::Shambler;
        bool spawn_as_armed_survivor = false;
        bool infect_instead_of_instant_turn = false;
        double infect_duration_sec = 12.0;
        double elapsed_sec = 0.0;
        EntityGuid spawned_ped{};
        int ready_settle_ticks = 0;
    };
    ZombieOutbreakEngine zombie_engine_{};
    std::unordered_map<uint64_t, EntityGuid> zombie_guid_map_;
    std::unordered_map<uint64_t, uint64_t> last_task_order_ms_;
    std::unordered_map<uint64_t, uint64_t> last_skin_refresh_ms_;
    std::unordered_set<uint64_t> silenced_ambient_peds_;
    std::unordered_set<uint64_t> allied_civilian_peds_;
    std::unordered_set<uint32_t> hostile_rel_groups_;
    bool live_rel_groups_allied_ = false;
    bool metaped_bag_logged_ = false;
    bool meter_block_logged_ = false;
    float last_synced_inf_meter_ = -1.0f;
    double meter_sync_accum_sec_ = 0.0;
    std::vector<PendingZombieSpawn> pending_zombie_spawns_;
    uint32_t spawn_model_cursor_ = 0;
    uint32_t player_rel_group_hash_ = 0;
    uint32_t zombie_rel_group_hash_ = 0;
    uint32_t survivor_rel_group_hash_ = 0;
    bool zombie_rel_group_ready_ = false;
    double zombie_scan_accum_sec_ = 0.0;
    double heavy_spawn_cooldown_sec_ = 0.0;
    double in_world_elapsed_sec_ = 0.0;
    bool ambient_outbreak_seeded_ = false;
    float bite_flash_alpha_ = 0.0f;
    std::string zombie_alert_text_;
    float zombie_alert_timer_sec_ = 0.0f;
    bool test_panel_open_ = false;
    int test_panel_cursor_ = 0;
    bool show_world_markers_ = false; // Native GTA VI clean HUD by default (toggle ON in [F6] -> Settings for debug)
    bool show_infection_hud_ = true;
    bool scorched_zombies_ = false;
    bool city_blackout_ = false;
    int weather_preset_ = 0; // 0=Default, 1=Fog, 2=Rain, 3=Thunder
    std::atomic<bool> atmosphere_dirty_{false};
    std::atomic<int> deferred_pause_action_{0}; // 0=none, 1=Save, 2=SaveAndExit (runs on next unpaused script tick)
    std::atomic<bool> pending_return_to_pause_entry_{false}; // REVIEW-01 P0-01 FIX

    // REVIEW-01 P1-04 / P1-05 / P2-04 FIX: Managed joinable background JPEG decoder (ZERO synchronous WIC in on_hud!)
    std::atomic<bool> hud_art_stop_{false};
    std::atomic<bool> hud_art_started_{false};
    std::atomic<bool> hud_art_ready_{false};
    std::thread hud_art_thread_;
    std::mutex hud_art_mu_;
    struct HudArtSlot {
        std::vector<uint8_t> rgba;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t canvas_id = 0;
    };
    HudArtSlot hud_art_slots_[4]{}; // 0=mode_zombie, 1..3=load_slide_1..3
    bool hud_art_uploaded_ = false;
    void start_hud_art_decode_async();
    void stop_hud_art_decode_async();
    bool damage_packs_dumped_ = false;
    std::vector<uint32_t> discovered_damage_packs_;
    size_t active_damage_pack_idx_ = 0;
    int32_t safehouse_blip_ = 0;
    int32_t store247_blip_ = 0;
    bool keylento_blips_created_ = false;
    std::unordered_set<uint64_t> script_spawned_ped_keys_;
    struct PendingWeaponRestore {
        HeroId hero = HeroId::Jason;
        std::vector<SavedWeapon> weapons;
        std::vector<bool> granted;
        std::vector<bool> ammo_applied;
        uint32_t equipped_weapon = 0;
        bool equipped_applied = false;
        double elapsed_sec = 0.0;
    };
    std::vector<PendingWeaponRestore> pending_weapon_restores_;
    double restriction_clear_accum_sec_ = 1.0;

    int32_t prev_hero_hp_ = -1;
    uint64_t prev_hero_ped_key_ = 0;
    uint32_t disarm_sweep_tick_ = 0;
    int last_pool_ped_count_ = 0;
    int last_nearby_living_npcs_ = 0;
    bool traffic_policy_applied_ = false;
    bool traffic_sweep_logged_ = false;
    double traffic_sweep_accum_sec_ = 0.0;
    uint64_t last_player_veh_key_ = 0;

    // RE #G / #H / #I Survival World state (Dual Hero Buddy, Day 1 Wrecks, 3D Barricades, ClipSet Dump)
    bool clipsets_dumped_ = false;
    EntityGuid companion_group_{};
    EntityGuid last_bound_partner_{};
    bool partner_guard_mode_ = false;
    double partner_sync_accum_sec_ = 2.0;
    uint64_t last_partner_veh_order_ms_ = 0;
    bool infection_fx_active_ = false;
    std::string interact_prompt_text_;
    std::string partner_status_text_;

    struct PendingTrackedSpawn {
        uint32_t req_id = 0;
        bool is_vehicle = true;
        Vec3f target_pos{};
        float heading_rad = 0.0f;
        int variant_idx = 0;
        double elapsed_sec = 0.0;
    };
    struct OwnedWreck {
        EntityGuid veh{};
        Vec3f pos{};
        bool trunk_opened = false;
        bool looted = false;
        bool is_emergency = false;
        int32_t ptfx_handle = 0;
    };
    struct OwnedBarricade {
        EntityGuid obj{};
        Vec3f pos{};
        uint32_t navmesh_handle = 0xFFFFFFFFu;
        bool emits_fire = false;
        bool emits_light = false;
        int32_t ptfx_handle = 0;
    };
    std::vector<PendingTrackedSpawn> pending_day1_spawns_;
    std::vector<OwnedWreck> owned_wrecks_;
    std::vector<OwnedBarricade> owned_barricades_;
    bool day1_wrecks_seeded_ = false;
    double day1_tick_accum_sec_ = 0.0;
    int barricade_spawn_counter_ = 0;

    // RE #J / #K / #L Vehicle Fuel, Armour, Night Horde, Sleep & Leonida POI GPS state
    bool ptfx_core_requested_ = false;
    int fuel_cans_ = 1;
    bool player_in_vehicle_hud_ = false;
    float player_veh_fuel_pct_ = -1.0f;
    float player_veh_engine_pct_ = 100.0f;
    float player_armour_total_ = 0.0f;
    bool is_night_time_ = false;
    int clock_hour_ = 12;
    int clock_min_ = 0;
    int prev_clock_hour_ = -1;
    int survival_day_ = 1;
    bool can_sleep_now_ = false;
    double fuel_drain_accum_sec_ = 0.0;
    int gps_category_cursor_ = 0; // 0=off, 1=Safehouse, 2=Medical, 3=Food/Gas, 4=Police/Arms
    int32_t gps_poi_blip_ = 0;
    std::string gps_target_label_;
    uint64_t last_sleep_ms_ = 0;

    // RE #S 60 FPS marker cache (10 Hz refresh instead of every frame)
    mutable std::vector<HudRenderSnapshot::WorldMarker> cached_zombie_markers_;
    double marker_refresh_accum_sec_ = 0.2;

    // RE #S Lock-free ECS pre-check helpers (implemented in zm_survival_world.cpp)
    bool is_ped_ecs_ready_safe(EntityGuid ped, bool require_c14 = false, bool require_audio = false) const;
    bool is_veh_c12_ready_safe(EntityGuid veh) const;
    void remove_barricade_navmesh_safe(uint32_t& navmesh_handle) const;

    // v0.3.0 Radial Wheel, Calibrated 3D Bags, Dynamic Trunks & 3D World Prompts
    struct WorldBagProp {
        uint32_t container_id = 0;
        EntityGuid obj{};
        uint32_t spawn_req_id = 0;
        bool attached_to_hero = false;
        bool bone_calibrated = false;
        int32_t attached_bone_idx = 0;
        EntityGuid attached_ped{};
        BagTier tier = BagTier::Backpack;
        double elapsed_sec = 0.0;
    };
    struct WheelSlotAction {
        enum class Kind : int { None = 0, ContainerItem, OpenBag, OpenStash, BagWeaponSlot, ReturnToPockets, BuildItem, UpgradeSafehouse };
        Kind kind = Kind::None;
        uint32_t container_id = 0;
        size_t item_index = 0;
        int build_recipe = 0;
    };
    InventoryEngine inventory_engine_{};
    bool inventory_open_ = false;
    HudRenderSnapshot::WheelMode wheel_mode_ = HudRenderSnapshot::WheelMode::Pockets;
    int wheel_selected_ = 0;
    bool wheel_trunk_put_mode_ = false;
    std::array<HudRenderSnapshot::WheelSector, 8> wheel_sectors_{};
    std::array<WheelSlotAction, 8> wheel_actions_{};
    std::string wheel_title_;
    std::string wheel_subtitle_;
    std::string inv_status_msg_;
    bool inv_partner_nearby_ = false;
    bool inv_near_safehouse_ = false;
    bool show_3d_backpack_ = false; // RE-06: default OFF for attached prop hack; MetaPed story bags used natively!
    bool tab_opens_wheel_ = false;
    bool save_guard_warned_once_ = false;
    std::vector<WorldBagProp> bag_props_;
    double inv_bag_sync_accum_sec_ = 1.0;
    int32_t prev_consume_hp_ = -1;
    int wreck_loot_counter_ = 0;

    // RE #Q Dynamic Vehicle Trunk state (opened by native interaction prompt on trunk!)
    EntityGuid opened_trunk_veh_{};
    uint32_t opened_trunk_container_id_ = 0;
    int32_t notif_soundbank_idx_ = -1;
    uint64_t last_bite_diag_ms_ = 0;

    // ADR-002 Native GTA VI World Interaction Prompts (PLAYER::_REGISTER_STANDALONE_INTERACTION — ZERO custom HUD!)
    struct NativePromptSlot {
        int32_t id = 0;
        EntityGuid attached_ent{};
        Vec3f world_pos{};
        bool use_entity = false;
        std::string text;
        bool was_pressed = false;
    };
    NativePromptSlot native_prompt_bag_{};
    NativePromptSlot native_prompt_wreck_{};
    NativePromptSlot native_prompt_trunk_{};
    NativePromptSlot native_prompt_safehouse_{};
    NativePromptSlot native_prompt_sleep_{};
    NativePromptSlot native_prompt_build_ghost_{};

    // Live 3D Build Ghost Preview state (real GTA VI semi-transparent object moving with player look!)
    struct BuildGhostPreview {
        bool active = false;
        int recipe_idx = -1;
        uint32_t spawn_req_id = 0;
        EntityGuid obj{};
        float yaw_offset_rad = 0.0f;
        Vec3f pos{};
        float heading_rad = 0.0f;
        double elapsed_sec = 0.0;
    };
    BuildGhostPreview build_ghost_{};
    bool begin_build_ghost_preview(const EntityGuid& player_ped, HeroId active_hero, int recipe_idx, std::string& msg_out);
    void tick_build_ghost_preview(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds);
    bool confirm_build_ghost_preview(HeroId active_hero);
    void cancel_build_ghost_preview(bool silent = false);

    // 3D World Key Prompts (refreshed at 10 Hz on script thread — ZERO bottom bars!)
    std::vector<HudRenderSnapshot::WorldKeyPrompt> world_prompts_;
    double prompts_refresh_accum_sec_ = 0.2;
    EntityGuid cached_prompt_trunk_veh_{};
    Vec3f cached_prompt_trunk_pos_{};
    bool cached_prompt_trunk_has_pos_ = false;
    bool cached_prompt_trunk_open_ = false;
    EntityGuid cached_prompt_wreck_veh_{};
    bool cached_prompt_wreck_emergency_ = false;
    bool cached_prompt_wreck_trunk_open_ = false;
    bool cached_prompt_bag_ok_ = false;
    bool cached_prompt_bag_use_ent_ = false;
    EntityGuid cached_prompt_bag_ent_{};
    Vec3f cached_prompt_bag_pos_{};
    bool get_vehicle_trunk_world_pos(EntityGuid veh, Vec3f& out_pos) const;
    bool hero_has_metaped_bag(EntityGuid ped) const;

    // TASK-01 Jason's House Fortification state (Tier 0..3, 30 props, generator, night lights)
    std::shared_ptr<SafehouseBridgeState> safehouse_;

    std::mutex hud_mu_;
    HudRenderSnapshot hud_snap_;

    std::filesystem::path log_path_;

    void write_adapter_log(const std::string& msg) const;
    void install_save_guard_hooks();
    void install_fade_guard_hooks();
    void install_boot_gate_hooks();
    void install_gameplay_re_hooks();
    void poll_apply_damage_hook(const EntityGuid& player_ped, HeroId active_hero);
    void sync_native_infection_meter(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds);
    void sync_boot_gate_selection();
    bool clear_all_screen_fades(const char* reason);
    int32_t read_fade_mgr_category3_count() const;
    void log_visual_diagnostics(const char* tag) const;
    std::string discover_active_profile_id(std::vector<std::string>* all_found_out = nullptr) const;
    static std::string classify_district_1021(float x, float y);

    // Typed 1.0.2.1 native helpers (script thread only!)
    bool invoke_native_checked(uint64_t hash, vise_native_ctx_v1& ctx) const;
    EntityGuid native_player_ped() const;
    EntityGuid native_partner_ped() const;
    bool native_does_entity_exist(EntityGuid e) const;
    bool native_is_entity_dead(EntityGuid e) const;
    bool native_get_entity_coords(EntityGuid e, float& x, float& y, float& z) const;
    float native_get_entity_heading_rad(EntityGuid e) const;
    int32_t native_get_entity_health(EntityGuid e) const;
    int32_t native_get_ped_max_health(EntityGuid e) const;
    int32_t native_get_interior_from_entity(EntityGuid e) const;
    bool native_is_valid_interior(int32_t interior_id) const;
    bool native_is_ped_in_any_vehicle(EntityGuid e) const;
    uint32_t native_get_player_character_hash() const;
    bool native_is_player_switch_in_progress() const;
    bool native_is_loading_screen_active() const;
    int32_t native_get_pause_state_flags() const;
    uint64_t query_story_save_write_count() const;
    bool query_is_mission_active() const;
    EntityGuid resolve_or_spawn_protagonist_ped(HeroId hero, bool allow_spawn) const;
    bool swap_to_protagonist_sync(HeroId target_hero) const;
    void apply_character_state(EntityGuid ped, const CharacterSnapshot& snap, bool snap_ground_if_outdoor) const;
    void suppress_campaign_tick() const;
    void suppress_story_threads();
    void restore_paused_story_threads();
    void try_dispatch_launcher_boot_action();
    void cleanup_active_load_resources();
    void request_clean_process_exit() const;

    void poll_xinput_gamepad();
    void process_ui_inputs();
    void advance_world_load(double dt_seconds);
    void monitor_in_world_events();
    void publish_hud_snapshot();

    // v0.1.0 Zombie Outbreak & Survival runtime bridge (implemented in zm_zombie_runtime.cpp)
    void reset_zombie_runtime_for_world(const std::optional<WorldSaveData>& snap);
    void capture_ped_weapons(EntityGuid ped, CharacterSnapshot& out_snap) const;
    void poll_pending_weapon_restores(double dt_seconds);
    void unlock_key_lento_restrictions(const EntityGuid& player_ped, bool player_in_interior);
    void ensure_zombie_relationship_group(uint32_t live_rel_hash);
    void show_zombie_subtitle(const std::string& utf8_text, int32_t duration_ms = 3800);
    void tick_zombie_outbreak(double dt_seconds);
    void execute_zombie_commands(const std::vector<ZombieCommand>& cmds, const EntityGuid& active_ped, HeroId active_hero);
    void handle_use_medkit_input();
    void handle_test_outbreak_input();
    void execute_test_panel_action(int index);
    bool queue_spawn_test_zombie(ZombieTier tier, float dist_m, bool infect_demo, double infect_dur_sec,
                                 bool spawn_armed_survivor = false);
    void poll_pending_zombie_spawns(double dt_seconds, const EntityGuid& active_ped, HeroId active_hero);
    void collect_zombie_screen_markers(std::vector<HudRenderSnapshot::WorldMarker>& out_markers) const;
    void configure_ped_as_zombie(EntityGuid ped, ZombieTier tier);
    void disarm_zombie_ped(EntityGuid ped, bool full_drop);
    void configure_ped_as_armed_survivor(EntityGuid ped, int32_t weapon_roll, bool allow_give_item);
    void dump_loaded_damage_packs_once();
    void ensure_keylento_survival_blips();
    void remove_keylento_survival_blips();
    void apply_apocalypse_atmosphere_if_dirty();
    void toggle_nearest_safehouse_door();
    void handle_pause_menu_key_immediate(UiInput ev, bool allow_return_to_pause_entry);
    void order_zombie_feast(EntityGuid zombie_ped, const Vec3f& corpse_pos, float move_blend_ratio);
    void apply_sparse_apocalypse_traffic() const;
    void enforce_apocalypse_traffic_and_law(const EntityGuid& player_ped, double dt_seconds);
    void restore_vanilla_traffic_and_law() const;

    // RE #G / #H / #I / #J / #K / #L Survival World systems (implemented in zm_survival_world.cpp)
    void reset_survival_world_systems();
    void dump_clipsets_and_animdicts_once();
    void tick_survival_world_systems(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds);
    void handle_swap_hero_input();
    void handle_toggle_partner_guard();
    void handle_loot_nearby_wreck();
    void handle_place_barricade();
    void handle_refuel_or_repair_vehicle();
    void handle_sleep_in_safehouse();
    void handle_cycle_gps_poi();
    void clear_active_gps_poi();
    void cleanup_day1_wrecks_and_barricades();
    void delete_owned_vehicle_safe(EntityGuid& veh) const;
    void delete_owned_object_safe(EntityGuid& obj) const;
    void stop_ptfx_safe(int32_t& handle) const;
    EntityGuid native_vehicle_ped_is_using(EntityGuid ped) const;
    void cleanup_bag_props();
    void tick_inventory_and_bags(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds);
    void handle_inventory_input(UiInput ev);
    void rebuild_wheel_sectors(HeroId active_hero);
    void poll_wheel_mouse_selection();
    bool try_spawn_build_recipe(const EntityGuid& player_ped, HeroId active_hero, int recipe_idx, std::string& msg_out);
    bool try_apply_ammo_item(const EntityGuid& player_ped, uint32_t container_id, size_t item_idx, std::string& msg_out);
    bool try_toggle_bag_weapon(const EntityGuid& player_ped, uint32_t bag_id, std::string& msg_out);
    bool try_toggle_nearby_vehicle_trunk(const EntityGuid& player_ped);
    bool try_pickup_nearest_bag(const EntityGuid& player_ped, HeroId active_hero);
    void close_active_vehicle_trunk();
    void collect_world_key_prompts(const EntityGuid& player_ped, HeroId active_hero);
    void cleanup_native_interaction_prompts();
    void play_ui_notification_sound();
    void reset_safehouse_systems();
    void tick_safehouse_systems(const EntityGuid& player_ped, double dt_seconds);
    void handle_safehouse_interact();
    bool load_safehouse_kv(const std::string& kv);
    std::string serialize_safehouse_kv() const;
    std::string safehouse_interact_prompt() const;
    bool get_safehouse_prompt_anchor_3d(Vec3f& out_pos, std::string& out_label) const;
    bool try_upgrade_safehouse_from_wheel(const EntityGuid& player_ped, HeroId hero, std::string& msg_out);
    void add_safehouse_scavenged_materials(int wood, int metal, int fuel, int medkits);
    int safehouse_tier() const;
    void mirror_pause_ui_to_hud_snapshot_no_natives(const std::string& instant_notice);
    void apply_ped_bluing_visual(EntityGuid ped, float bluing_progress, int visual_stage);
    void trigger_ped_collapse_ragdoll(EntityGuid ped, int32_t min_ms, int32_t max_ms);
    void play_ped_pain_groan(EntityGuid ped, int32_t pain_id);
    void order_zombie_combat(EntityGuid zombie_ped, EntityGuid target_ped);
    void order_zombie_move_to(EntityGuid zombie_ped, const Vec3f& coord, float move_blend_ratio);
};

} // namespace zm
