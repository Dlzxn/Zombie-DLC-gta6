#pragma once

#include "vise_abi_v1.h"
#include "zm_game_adapter.hpp"
#include "zm_menu_fsm.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace zm {

// Snapshot passed from script tick thread -> overlay HUD render thread (ZERO native calls on HUD thread).
struct HudRenderSnapshot {
    MenuState state = MenuState::MainMenu;
    bool overlay_visible = false;
    int cursor_index = 0;
    std::string profile_id;
    std::string notice;
    RuntimeSafetyStatus safety{};
    std::vector<SlotInspection> slots;
    bool can_continue = false;
    LoadStage load_stage = LoadStage::Idle;
    std::string build_banner = "ZombieMode v0.0.2-vise (VISE Adapter)";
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
    const vise_host_api_v1* host_ = nullptr;
    std::unique_ptr<SaveEngine> saves_;
    std::unique_ptr<ZombieMenuFsm> fsm_;

    vise_handle_t tick_handle_{};
    vise_handle_t hud_handle_{};
    vise_handle_t key_handle_{};
    vise_handle_t pause_handle_{};
    vise_handle_t hook_plm_save_{};
    vise_handle_t hook_script_save_{};

    bool build_1021_matched_ = false;
    bool autosave_bytes_verified_ = false;
    bool save_hooks_installed_ = false;
    bool isolated_c_harness_enabled_ = false;
    uint64_t image_base_ = 0;
    uint64_t save_write_baseline_ = 0;
    bool save_guard_compromised_ = false;
    bool overlay_open_ = false;
    int cursor_index_ = 0;
    uint64_t tick_count_ = 0;
    double load_elapsed_sec_ = 0.0;

    std::optional<LoadRequest> active_load_;
    LoadStage active_load_stage_ = LoadStage::Idle;
    std::string active_load_detail_;

    // Key/gamepad pending input queue (written by key callback & XInput, drained on script tick)
    enum class UiInput { None, ToggleOverlay, Up, Down, Accept, Back };
    std::mutex input_mu_;
    std::vector<UiInput> pending_inputs_;
    uint16_t prev_pad_buttons_ = 0;
    int prev_stick_y_ = 0;

    std::mutex hud_mu_;
    HudRenderSnapshot hud_snap_;

    std::filesystem::path log_path_;

    void write_adapter_log(const std::string& msg) const;
    void install_save_guard_hooks();
    std::string discover_active_profile_id() const;
    uint64_t query_story_save_write_count() const;
    bool query_is_mission_active() const;
    void poll_xinput_gamepad();
    void process_ui_inputs();
    void advance_world_load(double dt_seconds);
    void publish_hud_snapshot();
};

} // namespace zm
