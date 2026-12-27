#include "zm_vise_adapter.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <xinput.h>

#include <array>
#include <cstring>
#include <fstream>
#include <sstream>

namespace zm {

namespace {

// Global armed flag checked by ABI 1.6 detour hooks on GTA VI 1.0.2.1 save routines.
// When false (normal campaign), detours pass straight through to original() untouched.
std::atomic<bool> g_save_guard_armed{false};
std::atomic<uint64_t> g_blocked_plm_saves{0};
std::atomic<uint64_t> g_blocked_script_saves{0};
std::atomic<uint64_t> g_early_image_base{0};
std::atomic<uint64_t> g_early_timestamp_ms{0};

struct Gta6NativeCallCtx {
    uint64_t* result;
    int32_t arg_count;
    int32_t pad0;
    uint64_t* args;
    int32_t data_count;
    int32_t pad1;
};

using NativeHandlerFn = void (*)(Gta6NativeCallCtx*);
NativeHandlerFn g_orig_plm_save = nullptr;
NativeHandlerFn g_orig_script_save = nullptr;

void detour_plm_queue_savegame_op(Gta6NativeCallCtx* ctx) {
    if (g_save_guard_armed.load(std::memory_order_acquire)) {
        g_blocked_plm_saves.fetch_add(1, std::memory_order_relaxed);
        if (ctx && ctx->result) {
            *ctx->result = 1; // report handled without writing to campaign XGameSave container
        }
        return;
    }
    if (g_orig_plm_save) {
        g_orig_plm_save(ctx);
    }
}

void detour_request_script_save(Gta6NativeCallCtx* ctx) {
    if (g_save_guard_armed.load(std::memory_order_acquire)) {
        g_blocked_script_saves.fetch_add(1, std::memory_order_relaxed);
        if (ctx && ctx->result) {
            *ctx->result = 1; // suppress free-roam/script autosave during ZombieMode
        }
        return;
    }
    if (g_orig_script_save) {
        g_orig_script_save(ctx);
    }
}

vise_str_view_t make_view(const char* s) {
    return {s, s ? std::strlen(s) : 0u};
}

vise_str_view_t make_view(const std::string& s) {
    return {s.c_str(), s.size()};
}

std::string get_env_utf8(const wchar_t* name) {
    wchar_t buf[1024]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), out.data(), needed, nullptr, nullptr);
    return out;
}

std::filesystem::path get_local_appdata_dir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return std::filesystem::path(buf);
    }
    return std::filesystem::temp_directory_path();
}

void VISE_CALL tick_trampoline(void* user, double dt) {
    if (user) static_cast<ViseGameAdapter*>(user)->on_tick(dt);
}

void VISE_CALL hud_trampoline(void* user, const vise_draw_api_v1* draw) {
    if (user) static_cast<ViseGameAdapter*>(user)->on_hud(draw);
}

void VISE_CALL key_trampoline(void* user, uint32_t vk, int32_t down, uint32_t mods) {
    if (user) static_cast<ViseGameAdapter*>(user)->on_key(vk, down, mods);
}

int32_t VISE_CALL pause_select_trampoline(void* user, vise_handle_t entry) {
    return user ? static_cast<ViseGameAdapter*>(user)->on_pause_select(entry) : 0;
}

int32_t VISE_CALL pause_cmd_trampoline(void* user, vise_handle_t entry, const vise_pause_command_v1* cmd) {
    return user ? static_cast<ViseGameAdapter*>(user)->on_pause_command(entry, cmd) : 0;
}

bool bytes_equal_safe(uint64_t addr, const uint8_t* expected, size_t len) {
    __try {
        return std::memcmp(reinterpret_cast<const void*>(addr), expected, len) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

void ViseGameAdapter::record_early_image(const vise_target_image_info_v1* image) {
    if (image) {
        g_early_image_base.store(image->base_address, std::memory_order_release);
        g_early_timestamp_ms.store(GetTickCount64(), std::memory_order_release);
    }
}

ViseGameAdapter::ViseGameAdapter(const vise_host_api_v1* host)
    : host_(host) {
    const auto base = get_local_appdata_dir() / L"ZombieMode";
    std::error_code ec;
    std::filesystem::create_directories(base / L"Logs", ec);
    log_path_ = base / L"Logs" / L"vise_adapter.log";
    saves_ = std::make_unique<SaveEngine>(base / L"Saves");
}

ViseGameAdapter::~ViseGameAdapter() {
    shutdown();
}

void ViseGameAdapter::write_adapter_log(const std::string& msg) const {
    if (host_ && host_->log) {
        const std::string tagged = "[ZombieMode] " + msg;
        host_->log(host_->ctx, VISE_LOG_INFO, make_view(tagged));
    }
    std::ofstream out(log_path_, std::ios::app | std::ios::binary);
    if (out.is_open()) {
        out << "[" << SaveEngine::current_utc_iso() << "] " << msg << "\n";
    }
}

void ViseGameAdapter::install_save_guard_hooks() {
    if (!host_ || !host_->register_hook || !build_1021_matched_ || image_base_ == 0) {
        return;
    }
    // Verify the exact 13-byte autosave job check prologue from GTA VI 1.0.2.1 (VISE core_dll.cpp)
    static constexpr std::array<uint8_t, 13> kAutosaveJobCheck{
        0x48, 0x8B, 0x0D, 0x8D, 0x71, 0xFF, 0x04, 0xB0, 0x01, 0x83, 0x79, 0x08, 0x01};
    autosave_bytes_verified_ = bytes_equal_safe(
        image_base_ + vise_natives_1021::RVA_AUTOSAVE_JOB_CHECK,
        kAutosaveJobCheck.data(),
        kAutosaveJobCheck.size());

    if (!autosave_bytes_verified_) {
        write_adapter_log("SaveGuardExtension: autosave_job_check bytes did NOT match 1.0.2.1; staying fail-closed.");
        return;
    }

    vise_hook_desc_v1 plm_desc{};
    plm_desc.size = sizeof(plm_desc);
    plm_desc.target_rva = vise_natives_1021::RVA_PLM_QUEUE_SAVEGAME_OP;
    plm_desc.detour = reinterpret_cast<void*>(&detour_plm_queue_savegame_op);
    plm_desc.original = reinterpret_cast<void**>(&g_orig_plm_save);
    const vise_status_t s1 = host_->register_hook(host_->ctx, &plm_desc, &hook_plm_save_);

    vise_hook_desc_v1 auto_desc{};
    auto_desc.size = sizeof(auto_desc);
    auto_desc.target_rva = vise_natives_1021::RVA_REQUEST_SCRIPT_SAVE;
    auto_desc.detour = reinterpret_cast<void*>(&detour_request_script_save);
    auto_desc.original = reinterpret_cast<void**>(&g_orig_script_save);
    const vise_status_t s2 = host_->register_hook(host_->ctx, &auto_desc, &hook_script_save_);

    save_hooks_installed_ = (s1 == VISE_OK && s2 == VISE_OK);
    write_adapter_log(
        "SaveGuardExtension: plm_hook=" + std::to_string(static_cast<int>(s1)) +
        " script_save_hook=" + std::to_string(static_cast<int>(s2)) +
        " active=" + (save_hooks_installed_ ? "YES" : "NO"));
}

std::string ViseGameAdapter::discover_active_profile_id() const {
    const std::string env_override = get_env_utf8(L"ZM_PROFILE_ID");
    if (SaveEngine::is_valid_profile_id(env_override)) {
        return env_override;
    }

    std::filesystem::path saves_root;
    const std::string larp_data = get_env_utf8(L"LARP_DATA_DIR");
    if (!larp_data.empty()) {
        saves_root = std::filesystem::path(larp_data) / "7952987A" / "saves";
    } else {
        const std::string roaming = get_env_utf8(L"APPDATA");
        if (!roaming.empty()) {
            saves_root = std::filesystem::path(roaming) / "app.skuza.vodka" / "data" / "7952987A" / "saves";
        }
    }

    std::error_code ec;
    if (saves_root.empty() || !std::filesystem::exists(saves_root, ec)) {
        return {};
    }

    std::vector<std::string> found;
    for (const auto& entry : std::filesystem::directory_iterator(saves_root, ec)) {
        if (!entry.is_directory(ec)) continue;
        const std::string name = entry.path().filename().string();
        if (SaveEngine::is_valid_profile_id(name)) {
            found.push_back(name);
        }
    }
    // Only auto-bind when unambiguous (strictly 1 profile directory); never open a shared default!
    if (found.size() == 1) {
        return found[0];
    }
    return {};
}

uint64_t ViseGameAdapter::query_story_save_write_count() const {
    if (!host_ || !host_->invoke_native) return 0;
    vise_native_ctx_v1 ctx{};
    ctx.size = sizeof(ctx);
    if (host_->invoke_native(host_->ctx, vise_natives_1021::VISE_STORY_SAVE_WRITES, &ctx) == VISE_OK &&
        ctx.return_count >= 1) {
        return ctx.returns[0];
    }
    return 0;
}

bool ViseGameAdapter::query_is_mission_active() const {
    if (!host_ || !host_->invoke_native) return false;
    vise_native_ctx_v1 ctx{};
    ctx.size = sizeof(ctx);
    if (host_->invoke_native(host_->ctx, vise_natives_1021::VISE_IS_MISSION_ACTIVE, &ctx) == VISE_OK &&
        ctx.return_count >= 1) {
        return ctx.returns[0] != 0;
    }
    return false;
}

bool ViseGameAdapter::initialize() {
    if (!host_) return false;

    vise_target_image_info_v1 img{};
    img.size = sizeof(img);
    if (host_->target_image && host_->target_image(host_->ctx, &img) == VISE_OK) {
        image_base_ = img.base_address;
        const std::string bld(img.build.data ? img.build.data : "", img.build.len);
        build_1021_matched_ = (bld == "1.0.2.1");
        write_adapter_log("VISE target_image matched: build=" + bld + " base=0x" +
                          ([](uint64_t v) { std::ostringstream s; s << std::hex << v; return s.str(); })(image_base_));
    } else {
        write_adapter_log("VISE target_image unavailable at init; staying fail-closed.");
    }

    // ADR-001 Step 2 Extension: install verified 1.0.2.1 save-guard detours via VISE ABI 1.6 register_hook
    install_save_guard_hooks();

    // Isolated Condition C test harness is allowed ONLY in disposable environment with custom LARP_DATA_DIR
    const std::string harness_flag = get_env_utf8(L"ZM_ISOLATED_C_TEST");
    const std::string larp_data = get_env_utf8(L"LARP_DATA_DIR");
    if (harness_flag == "1" && !larp_data.empty() && larp_data.find("app.skuza.vodka") == std::string::npos && save_hooks_installed_) {
        isolated_c_harness_enabled_ = true;
        write_adapter_log("ISOLATED C-TEST HARNESS ENABLED (disposable LARP_DATA_DIR + verified SaveGuard active).");
    }

    fsm_ = std::make_unique<ZombieMenuFsm>(*saves_, *this);

    if (host_->register_tick) {
        host_->register_tick(host_->ctx, &tick_trampoline, this, &tick_handle_);
    }
    if (host_->register_hud) {
        host_->register_hud(host_->ctx, &hud_trampoline, this, &hud_handle_);
    }
    if (host_->register_key) {
        host_->register_key(host_->ctx, &key_trampoline, this, &key_handle_);
    }
    if (host_->register_pause_entry) {
        vise_pause_entry_desc_v1 pdesc{};
        pdesc.size = VISE_PAUSE_ENTRY_DESC_V15_SIZE;
        pdesc.flags = VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL;
        pdesc.label = make_view("Zombie Mode");
        pdesc.on_select = &pause_select_trampoline;
        pdesc.on_command = &pause_cmd_trampoline;
        pdesc.user = this;
        const vise_status_t ps = host_->register_pause_entry(host_->ctx, &pdesc, &pause_handle_);
        write_adapter_log("VISE register_pause_entry status=" + std::to_string(static_cast<int>(ps)));
    }

    publish_hud_snapshot();
    write_adapter_log(
        "ZombieMode VISE adapter initialized (early_ts=" + std::to_string(g_early_timestamp_ms.load()) +
        ", init_ts=" + std::to_string(GetTickCount64()) + ").");
    return true;
}

void ViseGameAdapter::shutdown() {
    g_save_guard_armed.store(false, std::memory_order_release);
    if (!host_) return;
    if (pause_handle_.id && host_->unregister_pause_entry) {
        host_->unregister_pause_entry(host_->ctx, pause_handle_);
        pause_handle_ = {};
    }
    if (key_handle_.id && host_->unregister_key) {
        host_->unregister_key(host_->ctx, key_handle_);
        key_handle_ = {};
    }
    if (hud_handle_.id && host_->unregister_hud) {
        host_->unregister_hud(host_->ctx, hud_handle_);
        hud_handle_ = {};
    }
    if (tick_handle_.id && host_->unregister_tick) {
        host_->unregister_tick(host_->ctx, tick_handle_);
        tick_handle_ = {};
    }
    if (hook_plm_save_.id && host_->unregister_hook) {
        host_->unregister_hook(host_->ctx, hook_plm_save_);
        hook_plm_save_ = {};
    }
    if (hook_script_save_.id && host_->unregister_hook) {
        host_->unregister_hook(host_->ctx, hook_script_save_);
        hook_script_save_ = {};
    }
    write_adapter_log(
        "Shutdown complete. blocked_plm_saves=" + std::to_string(g_blocked_plm_saves.load()) +
        " blocked_script_saves=" + std::to_string(g_blocked_script_saves.load()));
    host_ = nullptr;
}

RuntimeSafetyStatus ViseGameAdapter::query_runtime_status() {
    RuntimeSafetyStatus st{};
    st.vise_connected = (host_ != nullptr);
    st.compatible_build = build_1021_matched_;
    st.game_build = build_1021_matched_ ? "1.0.2.1" : "unsupported";
    st.vise_version = "ABI 1." + std::to_string(host_ ? host_->abi_minor : 0);
    st.active_profile_id = discover_active_profile_id();
    st.condition_a_save_guard_verified = (build_1021_matched_ && autosave_bytes_verified_ && save_hooks_installed_);
    st.campaign_autosave_blocked = st.condition_a_save_guard_verified;
    st.save_guard_compromised = save_guard_compromised_;
    st.observed_campaign_writes = query_story_save_write_count();

    // Honest live status for B and C (NEVER hardcoded true for end users!)
    st.condition_b_main_menu_verified = isolated_c_harness_enabled_;
    st.condition_c_autonomous_world_verified = isolated_c_harness_enabled_;

    if (!st.compatible_build) {
        st.block_reason = "Неподдерживаемая сборка игры (требуется GTA VI 1.0.2.1)";
    } else if (!st.condition_a_save_guard_verified) {
        st.block_reason = "Условие A: хуки защиты сохранений кампании не установлены";
    } else if (st.save_guard_compromised) {
        st.block_reason = "Обнаружена несанкционированная запись в кампанию — режим остановлен";
    } else if (!SaveEngine::is_valid_profile_id(st.active_profile_id)) {
        st.block_reason = "Выберите профиль, чтобы открыть сохранения";
    } else if (!st.condition_b_main_menu_verified || !st.condition_c_autonomous_world_verified) {
        st.block_reason = "Условия B/C требуют подтверждения в одноразовой тестовой среде (ZM_ISOLATED_C_TEST=1)";
    }
    return st;
}

bool ViseGameAdapter::set_campaign_save_guard(bool enable) {
    if (enable && (!save_hooks_installed_ || save_guard_compromised_)) {
        return false;
    }
    if (enable) {
        save_write_baseline_ = query_story_save_write_count();
    }
    g_save_guard_armed.store(enable, std::memory_order_release);
    write_adapter_log(std::string("Campaign save guard ") + (enable ? "ARMED" : "DISARMED"));
    return true;
}

bool ViseGameAdapter::begin_world_load(const LoadRequest& req, std::string* err_out) {
    if (!isolated_c_harness_enabled_) {
        if (err_out) *err_out = "Вход в мир заблокирован до подтверждения условий B/C в изолированном прогоне";
        return false;
    }
    if (!g_save_guard_armed.load(std::memory_order_acquire)) {
        if (err_out) *err_out = "SaveGuard не активен";
        return false;
    }
    active_load_ = req;
    active_load_stage_ = LoadStage::SuppressingCampaign;
    active_load_detail_ = "Отключение сюжетных триггеров и загрузка сцены...";
    load_elapsed_sec_ = 0.0;
    write_adapter_log("begin_world_load req=" + std::to_string(req.request_id) + " slot=" + std::to_string(req.slot));
    return true;
}

LoadPollResult ViseGameAdapter::poll_world_load(uint64_t request_id) {
    LoadPollResult r{};
    r.request_id = active_load_.has_value() ? active_load_->request_id : 0;
    if (!active_load_.has_value() || active_load_->request_id != request_id) {
        r.stage = LoadStage::Cancelled;
        r.detail = "Запрос отменён или устарел";
        return r;
    }
    r.stage = active_load_stage_;
    r.detail = active_load_detail_;
    if (active_load_stage_ == LoadStage::Ready) {
        r.confirmed_snapshot = capture_live_world_state(active_load_->world_id);
        active_load_.reset();
        active_load_stage_ = LoadStage::Idle;
    }
    return r;
}

void ViseGameAdapter::cancel_world_load(uint64_t request_id) {
    if (active_load_.has_value() && active_load_->request_id == request_id) {
        if (host_ && host_->invoke_native) {
            vise_native_ctx_v1 stop{};
            stop.size = sizeof(stop);
            host_->invoke_native(host_->ctx, vise_natives_1021::LOAD_SCENE_STOP, &stop);
        }
        active_load_.reset();
        active_load_stage_ = LoadStage::Idle;
        write_adapter_log("cancel_world_load req=" + std::to_string(request_id));
    }
}

std::optional<WorldSaveData> ViseGameAdapter::capture_live_world_state(const std::string& world_id) {
    if (!host_ || !host_->invoke_native) return std::nullopt;

    vise_native_ctx_v1 ped_ctx{};
    ped_ctx.size = sizeof(ped_ctx);
    if (host_->invoke_native(host_->ctx, vise_natives_1021::PLAYER_PED_ID, &ped_ctx) != VISE_OK ||
        ped_ctx.return_count < 2 || (ped_ctx.returns[0] == 0 && ped_ctx.returns[1] == 0)) {
        return std::nullopt;
    }

    vise_native_ctx_v1 pos_ctx{};
    pos_ctx.size = sizeof(pos_ctx);
    pos_ctx.arg_count = 3;
    pos_ctx.args[0] = ped_ctx.returns[0];
    pos_ctx.args[1] = ped_ctx.returns[1];
    pos_ctx.args[2] = 1; // alive
    if (host_->invoke_native(host_->ctx, vise_natives_1021::GET_ENTITY_COORDS, &pos_ctx) != VISE_OK ||
        pos_ctx.return_count < 2) {
        return std::nullopt;
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    std::memcpy(&px, reinterpret_cast<const uint8_t*>(&pos_ctx.returns[0]) + 0, 4);
    std::memcpy(&py, reinterpret_cast<const uint8_t*>(&pos_ctx.returns[0]) + 4, 4);
    std::memcpy(&pz, reinterpret_cast<const uint8_t*>(&pos_ctx.returns[1]) + 0, 4);

    // Guard against uninitialized zero coordinates (v0.0.2 §4)
    if (px == 0.0f && py == 0.0f && pz == 0.0f) {
        return std::nullopt;
    }

    WorldSaveData snap{};
    snap.world_id = world_id;
    snap.format_version = kSaveFormatVersion;
    snap.saved_at_utc = SaveEngine::current_utc_iso();
    snap.active_hero = HeroId::Jason;
    snap.jason = {100.0f, px, py, pz, 0.0f, false};
    snap.lucia = {100.0f, static_cast<double>(px) + 1.5, py, pz, 0.0f, false};

    vise_native_ctx_v1 hr_ctx{}, mn_ctx{};
    hr_ctx.size = sizeof(hr_ctx);
    mn_ctx.size = sizeof(mn_ctx);
    if (host_->invoke_native(host_->ctx, vise_natives_1021::GET_CLOCK_HOURS, &hr_ctx) == VISE_OK &&
        host_->invoke_native(host_->ctx, vise_natives_1021::GET_CLOCK_MINUTES, &mn_ctx) == VISE_OK) {
        snap.game_time_minutes = static_cast<int32_t>((hr_ctx.returns[0] & 0xFF) * 60 + (mn_ctx.returns[0] & 0xFF));
    }

    vise_native_ctx_v1 veh_ctx{};
    veh_ctx.size = sizeof(veh_ctx);
    veh_ctx.arg_count = 3;
    veh_ctx.args[0] = ped_ctx.returns[0];
    veh_ctx.args[1] = ped_ctx.returns[1];
    veh_ctx.args[2] = 0;
    if (host_->invoke_native(host_->ctx, vise_natives_1021::IS_PED_IN_ANY_VEHICLE, &veh_ctx) == VISE_OK) {
        snap.saved_from_vehicle = (veh_ctx.returns[0] != 0);
    }

    return snap;
}

ExitResult ViseGameAdapter::exit_zombie_world() {
    // Safe return to GTA VI's pre-campaign main menu is not yet verified in 1.0.2.1;
    // return safe_main_menu_supported=false so UI explicitly guides clean game exit after confirmed save.
    return {false, false, "Safe main menu return unverified; prompt clean game exit after save"};
}

void ViseGameAdapter::poll_xinput_gamepad() {
    XINPUT_STATE st{};
    if (XInputGetState(0, &st) != ERROR_SUCCESS) {
        return;
    }
    const uint16_t cur = st.Gamepad.wButtons;
    const uint16_t pressed = static_cast<uint16_t>(cur & ~prev_pad_buttons_);
    prev_pad_buttons_ = cur;

    int stick_y = 0;
    if (st.Gamepad.sThumbLY > 18000) stick_y = 1;
    else if (st.Gamepad.sThumbLY < -18000) stick_y = -1;
    const bool stick_up = (stick_y == 1 && prev_stick_y_ != 1);
    const bool stick_down = (stick_y == -1 && prev_stick_y_ != -1);
    prev_stick_y_ = stick_y;

    if (!overlay_open_) return;

    std::lock_guard<std::mutex> lk(input_mu_);
    if ((pressed & XINPUT_GAMEPAD_DPAD_UP) || stick_up) pending_inputs_.push_back(UiInput::Up);
    if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) || stick_down) pending_inputs_.push_back(UiInput::Down);
    if (pressed & XINPUT_GAMEPAD_A) pending_inputs_.push_back(UiInput::Accept);
    if (pressed & XINPUT_GAMEPAD_B) pending_inputs_.push_back(UiInput::Back);
}

void ViseGameAdapter::on_key(uint32_t vk_code, int32_t down, uint32_t modifiers) {
    if (!down || (modifiers & VISE_KEY_MOD_REPEAT)) return;
    std::lock_guard<std::mutex> lk(input_mu_);
    if (vk_code == VK_F8) {
        pending_inputs_.push_back(UiInput::ToggleOverlay);
    } else if (overlay_open_) {
        if (vk_code == VK_UP) pending_inputs_.push_back(UiInput::Up);
        else if (vk_code == VK_DOWN) pending_inputs_.push_back(UiInput::Down);
        else if (vk_code == VK_RETURN) pending_inputs_.push_back(UiInput::Accept);
        else if (vk_code == VK_ESCAPE || vk_code == VK_BACK) pending_inputs_.push_back(UiInput::Back);
    }
}

int32_t ViseGameAdapter::on_pause_select(vise_handle_t entry) {
    if (!fsm_) return 0;
    overlay_open_ = true;
    if (fsm_->state() == MenuState::InWorld) {
        fsm_->open_pause();
    } else if (fsm_->state() == MenuState::MainMenu) {
        fsm_->select_zombie_mode_from_main();
    }
    if (host_ && host_->set_pause_page_active) {
        host_->set_pause_page_active(host_->ctx, entry, 1);
    }
    publish_hud_snapshot();
    return 1;
}

int32_t ViseGameAdapter::on_pause_command(vise_handle_t entry, const vise_pause_command_v1* /*command*/) {
    if (!overlay_open_) return 0;
    if (fsm_ && fsm_->state() == MenuState::PauseMenu) {
        fsm_->press_back();
        overlay_open_ = false;
        if (host_ && host_->set_pause_page_active) {
            host_->set_pause_page_active(host_->ctx, entry, 0);
        }
        if (host_ && host_->return_to_pause_entry) {
            host_->return_to_pause_entry(host_->ctx, entry);
        }
        publish_hud_snapshot();
        return 1;
    }
    return 0;
}

void ViseGameAdapter::process_ui_inputs() {
    std::vector<UiInput> batch;
    {
        std::lock_guard<std::mutex> lk(input_mu_);
        batch.swap(pending_inputs_);
    }
    if (!fsm_) return;

    for (UiInput ev : batch) {
        if (ev == UiInput::ToggleOverlay) {
            overlay_open_ = !overlay_open_;
            if (overlay_open_ && fsm_->state() == MenuState::MainMenu) {
                fsm_->select_zombie_mode_from_main();
                cursor_index_ = fsm_->default_submenu_index();
            }
            continue;
        }
        if (!overlay_open_ || fsm_->is_input_locked()) {
            continue;
        }
        if (ev == UiInput::Up) {
            cursor_index_ = (cursor_index_ > 0) ? (cursor_index_ - 1) : 0;
        } else if (ev == UiInput::Down) {
            cursor_index_ = (cursor_index_ < 3) ? (cursor_index_ + 1) : 3;
        } else if (ev == UiInput::Back) {
            fsm_->press_back();
            if (fsm_->state() == MenuState::MainMenu) {
                overlay_open_ = false;
            }
        } else if (ev == UiInput::Accept) {
            switch (fsm_->state()) {
                case MenuState::ZombieSubmenu:
                    if (cursor_index_ == 0) fsm_->press_continue(false);
                    else if (cursor_index_ == 1) { fsm_->open_new_game(); cursor_index_ = 0; }
                    else if (cursor_index_ == 2) { fsm_->open_load_menu(); cursor_index_ = 0; }
                    else { fsm_->press_back(); overlay_open_ = false; }
                    break;
                case MenuState::NewGameSlotSelect:
                    fsm_->pick_new_game_slot(cursor_index_ == 0 ? 1 : 2);
                    break;
                case MenuState::LoadSlotSelect:
                    fsm_->pick_load_slot(cursor_index_ == 0 ? 1 : 2);
                    break;
                case MenuState::OverwriteConfirm:
                    fsm_->confirm_overwrite(cursor_index_ == 0);
                    break;
                case MenuState::BackupRecoveryConfirm:
                    fsm_->confirm_backup_recovery(cursor_index_ == 0);
                    break;
                case MenuState::PauseMenu:
                    if (cursor_index_ == 0) fsm_->pause_save();
                    else if (cursor_index_ == 1) fsm_->pause_save_and_exit();
                    else { fsm_->press_back(); overlay_open_ = false; }
                    break;
                case MenuState::DeathPrompt:
                    if (cursor_index_ == 0) fsm_->death_reload_active_world(false);
                    else fsm_->press_back();
                    break;
                default:
                    break;
            }
        }
    }
}

void ViseGameAdapter::advance_world_load(double dt_seconds) {
    if (!active_load_.has_value()) return;
    load_elapsed_sec_ += dt_seconds;
    if (load_elapsed_sec_ > 20.0) {
        active_load_stage_ = LoadStage::TimedOut;
        active_load_detail_ = "Таймаут загрузки мира (20 с)";
        return;
    }

    if (active_load_stage_ == LoadStage::SuppressingCampaign) {
        if (host_ && host_->invoke_native) {
            vise_native_ctx_v1 mf{};
            mf.size = sizeof(mf);
            mf.arg_count = 1;
            mf.args[0] = 0; // clear mission flag
            host_->invoke_native(host_->ctx, vise_natives_1021::SET_MISSION_FLAG, &mf);
        }
        active_load_stage_ = LoadStage::VerifyingReadiness;
        active_load_detail_ = "Проверка готовности игрока и коллизий...";
    } else if (active_load_stage_ == LoadStage::VerifyingReadiness) {
        if (!query_is_mission_active() && capture_live_world_state(active_load_->world_id).has_value()) {
            active_load_stage_ = LoadStage::Ready;
            active_load_detail_ = "Мир готов";
        }
    }
}

void ViseGameAdapter::on_tick(double dt_seconds) {
    ++tick_count_;
    if (tick_count_ == 1) {
        write_adapter_log("First VISE script tick received (mission_active=" +
                          std::to_string(query_is_mission_active() ? 1 : 0) + ").");
    }

    // Continuous Condition A integrity watch while save guard is armed
    if (g_save_guard_armed.load(std::memory_order_acquire)) {
        const uint64_t writes_now = query_story_save_write_count();
        if (writes_now > save_write_baseline_) {
            save_guard_compromised_ = true;
            write_adapter_log("CRITICAL: campaign save write counter increased while SaveGuard armed! Halting writes.");
        }
    }

    poll_xinput_gamepad();
    process_ui_inputs();
    advance_world_load(dt_seconds);

    if (fsm_) {
        fsm_->sync_runtime_state();
        if (fsm_->state() == MenuState::Loading) {
            fsm_->poll_loading();
        }
    }
    publish_hud_snapshot();
}

void ViseGameAdapter::publish_hud_snapshot() {
    if (!fsm_) return;
    HudRenderSnapshot s{};
    s.state = fsm_->state();
    s.overlay_visible = overlay_open_;
    s.cursor_index = cursor_index_;
    s.profile_id = fsm_->active_profile_id();
    s.notice = fsm_->last_notice();
    s.safety = fsm_->runtime_status();
    s.slots = fsm_->cached_slots();
    s.can_continue = fsm_->can_continue();
    if (fsm_->pending_load().has_value()) {
        s.load_stage = fsm_->pending_load()->stage;
    }
    std::lock_guard<std::mutex> lk(hud_mu_);
    hud_snap_ = std::move(s);
}

void ViseGameAdapter::on_hud(const vise_draw_api_v1* draw) {
    if (!draw || !draw->draw_rect || !draw->draw_text) return;

    HudRenderSnapshot snap;
    {
        std::lock_guard<std::mutex> lk(hud_mu_);
        snap = hud_snap_;
    }

    if (!snap.overlay_visible) {
        return;
    }

    const float x = 48.0f;
    const float y = 48.0f;
    const float w = 520.0f;
    const float h = 360.0f;
    draw->draw_rect(draw->ctx, x, y, w, h, 0.06f, 0.07f, 0.09f, 0.92f, 8.0f);
    if (draw->draw_rect_outline) {
        draw->draw_rect_outline(draw->ctx, x, y, w, h, 0.85f, 0.22f, 0.22f, 0.95f, 8.0f, 2.0f);
    }

    float cy = y + 20.0f;
    auto line = [&](const std::string& text, float r, float g, float b, float scale = 1.0f) {
        draw->draw_text(draw->ctx, x + 20.0f, cy, make_view(text), scale, r, g, b, 1.0f, VISE_TEXT_ALIGN_LEFT);
        cy += 24.0f * scale;
    };

    line("ZOMBIE MODE (v0.0.2 / VISE Adapter)", 0.95f, 0.30f, 0.30f, 1.15f);
    line("Profile: " + (snap.profile_id.empty() ? std::string("(not selected)") : snap.profile_id), 0.85f, 0.85f, 0.90f, 0.95f);
    line(std::string("A SaveGuard: ") + (snap.safety.condition_a_save_guard_verified ? "OK" : "BLOCKED") +
             " | B Menu: " + (snap.safety.condition_b_main_menu_verified ? "OK" : "UNVERIFIED") +
             " | C World: " + (snap.safety.condition_c_autonomous_world_verified ? "OK" : "UNVERIFIED"),
         0.80f, 0.86f, 0.72f, 0.85f);
    cy += 8.0f;

    if (snap.state == MenuState::ZombieSubmenu) {
        const char* items[4] = {"Continue", "New Game", "Load Slot", "Back"};
        for (int i = 0; i < 4; ++i) {
            const bool sel = (snap.cursor_index == i);
            const bool disabled = (i == 0 && !snap.can_continue);
            line((sel ? "> " : "  ") + std::string(items[i]) + (disabled ? " (unavailable)" : ""),
                 disabled ? 0.45f : (sel ? 1.0f : 0.9f),
                 disabled ? 0.45f : (sel ? 0.85f : 0.9f),
                 disabled ? 0.45f : (sel ? 0.35f : 0.9f));
        }
    } else if (snap.state == MenuState::NewGameSlotSelect || snap.state == MenuState::LoadSlotSelect) {
        line(snap.state == MenuState::NewGameSlotSelect ? "Select Slot (New Game):" : "Select Slot (Load):", 1.0f, 0.9f, 0.6f);
        for (size_t i = 0; i < snap.slots.size(); ++i) {
            const auto& sl = snap.slots[i];
            const bool sel = (snap.cursor_index == static_cast<int>(i));
            std::string desc = (sel ? "> Slot " : "  Slot ") + std::to_string(sl.slot) + ": " + sl.ui_label_ru;
            if (sl.summary.has_value()) {
                desc += " [" + sl.summary->district + " | " + sl.summary->saved_at_utc + "]";
            }
            line(desc, sel ? 1.0f : 0.85f, sel ? 0.85f : 0.85f, sel ? 0.35f : 0.90f, 0.9f);
        }
    } else if (snap.state == MenuState::PauseMenu) {
        const char* items[3] = {"Save", "Save and Exit", "Back"};
        for (int i = 0; i < 3; ++i) {
            const bool sel = (snap.cursor_index == i);
            line((sel ? "> " : "  ") + std::string(items[i]), sel ? 1.0f : 0.9f, sel ? 0.85f : 0.9f, sel ? 0.35f : 0.9f);
        }
    } else {
        line(snap.notice, 1.0f, 0.78f, 0.42f, 0.92f);
    }

    cy = y + h - 46.0f;
    line(snap.notice, 0.78f, 0.82f, 0.88f, 0.82f);
    line("Controls: Up/Down or D-Pad, Enter/A = Accept, Esc/B = Back", 0.60f, 0.65f, 0.72f, 0.80f);
}

} // namespace zm
