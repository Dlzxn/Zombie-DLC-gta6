#include "zm_vise_adapter.hpp"
#include "zm_boot_cinema.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>

namespace zm {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kRadToDeg = 180.0f / kPi;
constexpr float kDegToRad = kPi / 180.0f;

constexpr uint32_t joaat32_lit(const char* s) {
    uint32_t h = 0u;
    while (*s) {
        char c = *s++;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        h += static_cast<uint32_t>(static_cast<unsigned char>(c));
        h += (h << 10u);
        h ^= (h >> 6u);
    }
    h += (h << 3u);
    h ^= (h >> 11u);
    h += (h << 15u);
    return h;
}

// Verified GTA VI 1.0.2.1 mission & prologue script hashes (docs/re-deep/stage-tables-1.0.2.1.md)
constexpr std::array<uint32_t, 52> kStoryMissionScriptHashes = {{
    joaat32_lit("introprologue"),
    joaat32_lit("introcredits"),
    joaat32_lit("gone_fishing"),
    joaat32_lit("introbankaccount"),
    joaat32_lit("introairboat"),
    joaat32_lit("introplaneshepherd"),
    joaat32_lit("introprison"),
    joaat32_lit("gunshoptutorial"),
    joaat32_lit("keysmodshoptutorial"),
    joaat32_lit("keysbossshoprent"),
    joaat32_lit("keysbosscarcollateral"),
    joaat32_lit("keysbossradarstation"),
    joaat32_lit("keysbosscleanup"),
    joaat32_lit("keysbossneighborrent"),
    joaat32_lit("keysbossplanedinnerdate"),
    joaat32_lit("safehousemovefurniture"),
    joaat32_lit("safehouseflatpackfurniture"),
    joaat32_lit("safehousetaxiflashback"),
    joaat32_lit("billionairefun"),
    joaat32_lit("billionairepickup"),
    joaat32_lit("billionairehouseattack"),
    joaat32_lit("billionairewheelchairescape"),
    joaat32_lit("billionairemotel"),
    joaat32_lit("billionairered"),
    joaat32_lit("billionairevisitlawyer"),
    joaat32_lit("billionairemeetboss"),
    joaat32_lit("billionaireconfront"),
    joaat32_lit("billionaireprecinctassault"),
    joaat32_lit("billionairepregnant"),
    joaat32_lit("billionairefinale"),
    joaat32_lit("billionairepenthouse"),
    joaat32_lit("motelwakeup"),
    joaat32_lit("motelcheck"),
    joaat32_lit("motelmontage"),
    joaat32_lit("moteldrivetotown"),
    joaat32_lit("motelshoppinglist"),
    joaat32_lit("motelspeaktomanager"),
    joaat32_lit("motelmanagercops"),
    joaat32_lit("motelmudclub"),
    joaat32_lit("hangoutpartnerkeyscookout"),
    joaat32_lit("hangoutpartnerfreeroamintro"),
    joaat32_lit("mny_car_live"),
    joaat32_lit("slam_dunk"),
    joaat32_lit("credit_check"),
    joaat32_lit("dirtdiggerdatatheft"),
    joaat32_lit("clubmeet"),
    joaat32_lit("clubdeal"),
    joaat32_lit("clubscuffle"),
    joaat32_lit("clubstealcar"),
    joaat32_lit("robbergetvehicle"),
    joaat32_lit("robbergetawaydriver"),
    joaat32_lit("bankheistfinale"),
}};

bool is_known_mission_script_hash(uint32_t h) {
    for (uint32_t m : kStoryMissionScriptHashes) {
        if (m == h) return true;
    }
    return false;
}

// Global armed flag checked by ABI 1.6 detour hooks on GTA VI 1.0.2.1 save routines.
// When false (normal campaign), detours pass straight through to original() untouched.
std::atomic<bool> g_save_guard_armed{false};
std::atomic<bool> g_fade_guard_armed{false};
std::atomic<bool> g_block_story_threads{false};
std::atomic<uint64_t> g_blocked_plm_saves{0};
std::atomic<uint64_t> g_blocked_script_saves{0};
std::atomic<uint64_t> g_blocked_lowlevel_saves{0};
std::atomic<uint64_t> g_blocked_script_fades{0};
std::atomic<uint64_t> g_blocked_engine_fades{0};
std::atomic<uint64_t> g_blocked_story_threads{0};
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

struct AlertButtonConfig1021 {
    uint32_t labels[5]{};
    uint8_t hold_flags = 0u;
    uint8_t pad[3]{};
};
static_assert(sizeof(AlertButtonConfig1021) == 0x18u, "AlertButtonConfig1021 must be 0x18 bytes");

using NativeHandlerFn = void (*)(Gta6NativeCallCtx*);
using LowLevelSaveWriterFn = uint8_t (*)(void* obj);
using EngineFadeToggleFn = void (*)(void* mgr, uint8_t enable);
using FadeMgrClearCategoryFn = void (*)(void* mgr, int32_t category);
using StateMachineTickFn = uint64_t (*)(void* state);
using SlotSelectFn = int32_t (*)(int32_t* out, int32_t count);
using CreateScrThreadFn = uint64_t (*)(uint32_t script_hash, void* arg_obj, uint32_t entry_or_flags);
using AlertPushFn = uint64_t (*)(void* mgr, uint32_t heading, const char* body, const void* buttons, uint8_t priority, uint32_t bg);
using AlertRemoveFn = void (*)(void* mgr, uint64_t handle);

NativeHandlerFn g_orig_plm_save = nullptr;
NativeHandlerFn g_orig_script_save = nullptr;
LowLevelSaveWriterFn g_orig_lowlevel_save_writer = nullptr;
NativeHandlerFn g_orig_initiate_fade_out = nullptr;
EngineFadeToggleFn g_orig_engine_fade_toggle = nullptr;
StateMachineTickFn g_orig_boot_autoload_e250 = nullptr;
SlotSelectFn g_orig_boot_slot_select_ce60 = nullptr;
CreateScrThreadFn g_orig_boot_scr_thread_f4f0 = nullptr;

// Native In-Game Boot Mode Selector state (active when launched from normal vodka-launcher.exe)
enum class BootGateState : int32_t {
    Disabled = 0,          // Launched from ZombieMode-Launcher.exe (mode already chosen externally)
    WaitingForAutoload = 1,// Armed, waiting for AutoloadTask::Update (0x0289E250)
    PromptVisible = 2,     // Full-screen GTA VI split-screen mode selector is visible; autoload paused
    ChosenCampaign = 3,    // User picked Ordinary GTA VI Campaign -> 100% vanilla pass-through
    ChosenZombie = 4,      // User picked Zombie Mode -> SaveGuard + FadeGuard + full-screen loading artwork active
};

std::atomic<int32_t> g_boot_gate_state{static_cast<int32_t>(BootGateState::Disabled)};
std::atomic<uint64_t> g_boot_image_base{0};
std::atomic<bool> g_boot_choice_logged{false};
std::string g_boot_profile_hint;
std::filesystem::path g_boot_saves_root;

uint64_t detour_boot_autoload_e250(void* state) {
    const auto gs = static_cast<BootGateState>(g_boot_gate_state.load(std::memory_order_acquire));

    if (gs == BootGateState::WaitingForAutoload) {
        g_boot_gate_state.store(static_cast<int32_t>(BootGateState::PromptVisible), std::memory_order_release);
        try {
            boot_cinema_launch(g_boot_profile_hint, g_boot_saves_root);
        } catch (...) {
            g_boot_gate_state.store(static_cast<int32_t>(BootGateState::ChosenCampaign), std::memory_order_release);
            return g_orig_boot_autoload_e250 ? g_orig_boot_autoload_e250(state) : 1;
        }
        return 0; // hold autoload pending while full-screen GTA VI Split-Screen Selector is visible!
    }

    if (gs == BootGateState::PromptVisible) {
        const int32_t choice = boot_cinema_get_choice();
        if (choice == 0) {
            return 0; // still waiting for hold-to-confirm selection
        }
        if (choice == 2) {
            // Arm ALL 3 protections BEFORE letting autoload run (full-screen Loading Artwork stays up!)
            g_save_guard_armed.store(true, std::memory_order_release);
            g_fade_guard_armed.store(true, std::memory_order_release);
            g_block_story_threads.store(true, std::memory_order_release);
            g_boot_gate_state.store(static_cast<int32_t>(BootGateState::ChosenZombie), std::memory_order_release);
        } else {
            g_save_guard_armed.store(false, std::memory_order_release);
            g_fade_guard_armed.store(false, std::memory_order_release);
            g_block_story_threads.store(false, std::memory_order_release);
            g_boot_gate_state.store(static_cast<int32_t>(BootGateState::ChosenCampaign), std::memory_order_release);
        }
        return 0;
    }

    return g_orig_boot_autoload_e250 ? g_orig_boot_autoload_e250(state) : 1;
}

int32_t detour_boot_slot_select_ce60(int32_t* out, int32_t count) {
    if (static_cast<BootGateState>(g_boot_gate_state.load(std::memory_order_acquire)) == BootGateState::ChosenZombie) {
        // Tell AutoloadTask (0x0289E250) there is NO campaign save to load!
        if (out && count > 0) {
            out[0] = -1;
        }
        return 0;
    }
    return g_orig_boot_slot_select_ce60 ? g_orig_boot_slot_select_ce60(out, count) : 0;
}

uint64_t detour_boot_scr_thread_f4f0(uint32_t script_hash, void* arg_obj, uint32_t entry_or_flags) {
    if (g_block_story_threads.load(std::memory_order_acquire)) {
        if (script_hash == vise_natives_1021::HASH_STORY_PROGRAM || is_known_mission_script_hash(script_hash)) {
            g_blocked_story_threads.fetch_add(1, std::memory_order_relaxed);
            return 0; // block story_program & prologue/mission scripts before opcode 0!
        }
    }
    return g_orig_boot_scr_thread_f4f0 ? g_orig_boot_scr_thread_f4f0(script_hash, arg_obj, entry_or_flags) : 0;
}

uint8_t detour_lowlevel_save_writer(void* obj) {
    if (g_save_guard_armed.load(std::memory_order_acquire)) {
        g_blocked_lowlevel_saves.fetch_add(1, std::memory_order_relaxed);
        return 0; // refuse low-level Save Game Data blob write while SaveGuard is armed
    }
    return g_orig_lowlevel_save_writer ? g_orig_lowlevel_save_writer(obj) : 0;
}

void detour_plm_queue_savegame_op(Gta6NativeCallCtx* ctx) {
    if (g_save_guard_armed.load(std::memory_order_acquire)) {
        g_blocked_plm_saves.fetch_add(1, std::memory_order_relaxed);
        if (ctx && ctx->result) {
            *ctx->result = 1; // suppress campaign XGameSave container write cleanly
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

void detour_initiate_screen_fade_out(Gta6NativeCallCtx* ctx) {
    if (g_fade_guard_armed.load(std::memory_order_acquire)) {
        g_blocked_script_fades.fetch_add(1, std::memory_order_relaxed);
        return; // suppress boot/prologue black fade-out in isolated ZombieMode launch
    }
    if (g_orig_initiate_fade_out) {
        g_orig_initiate_fade_out(ctx);
    }
}

void detour_engine_fade_toggle(void* mgr, uint8_t enable) {
    if (enable != 0 && g_fade_guard_armed.load(std::memory_order_acquire)) {
        g_blocked_engine_fades.fetch_add(1, std::memory_order_relaxed);
        return; // block engine boot blackout request (0x28DC4BEA), allow enable==0 revoke
    }
    if (g_orig_engine_fade_toggle) {
        g_orig_engine_fade_toggle(mgr, enable);
    }
}

struct alignas(16) AlignedVec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

static_assert(alignof(AlignedVec3) == 16u, "AlignedVec3 must be 16-byte aligned for vmovaps");

uint64_t pack_f32_pair(float lo, float hi) {
    uint32_t a = 0, b = 0;
    std::memcpy(&a, &lo, 4);
    std::memcpy(&b, &hi, 4);
    return static_cast<uint64_t>(a) | (static_cast<uint64_t>(b) << 32u);
}

uint64_t f32_to_cell(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    return static_cast<uint64_t>(bits);
}

float cell_to_f32(uint64_t cell) {
    const uint32_t bits = static_cast<uint32_t>(cell & 0xFFFFFFFFULL);
    float v = 0.0f;
    std::memcpy(&v, &bits, 4);
    return v;
}

bool is_within_leonida(float x, float y, float z) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
    if (x == 0.0f && y == 0.0f && z == 0.0f) return false;
    return x >= vise_natives_1021::kLeonidaMinX && x <= vise_natives_1021::kLeonidaMaxX &&
           y >= vise_natives_1021::kLeonidaMinY && y <= vise_natives_1021::kLeonidaMaxY &&
           z >= -100.0f && z <= 2000.0f;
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

std::string sanitize_profile_token(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('_');
        }
    }
    if (out.size() > 48) out.resize(48);
    return out;
}

std::string read_vodka_active_profile_from_config() {
    const std::string appdata = get_env_utf8(L"APPDATA");
    if (appdata.empty()) return {};
    const auto cfg = std::filesystem::path(appdata) / "app.skuza.vodka" / "launcher-config.json";
    std::ifstream in(cfg, std::ios::binary);
    if (!in.is_open()) return {};
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string key = "\"activeProfile\"";
    const size_t pos = content.find(key);
    if (pos == std::string::npos) return {};
    const size_t colon = content.find(':', pos + key.size());
    if (colon == std::string::npos) return {};
    const size_t q1 = content.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    const size_t q2 = content.find('"', q1 + 1);
    if (q2 == std::string::npos || q2 <= q1 + 1) return {};
    return sanitize_profile_token(content.substr(q1 + 1, q2 - q1 - 1));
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

uint8_t read_u8_safe(uint64_t addr, bool* ok_out) {
    __try {
        const uint8_t v = *reinterpret_cast<const volatile uint8_t*>(addr);
        if (ok_out) *ok_out = true;
        return v;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (ok_out) *ok_out = false;
        return 0;
    }
}

void* read_ptr_safe(uint64_t addr, bool* ok_out) {
    __try {
        void* p = *reinterpret_cast<void* const volatile*>(addr);
        if (ok_out) *ok_out = true;
        return p;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (ok_out) *ok_out = false;
        return nullptr;
    }
}

int32_t read_i32_safe(uint64_t addr, bool* ok_out) {
    __try {
        const int32_t v = *reinterpret_cast<const volatile int32_t*>(addr);
        if (ok_out) *ok_out = true;
        return v;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (ok_out) *ok_out = false;
        return -1;
    }
}

bool call_clear_fade_category_safe(uint64_t fn_addr, void* mgr, int32_t category) {
    __try {
        reinterpret_cast<FadeMgrClearCategoryFn>(fn_addr)(mgr, category);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

BOOL CALLBACK collect_game_windows(HWND hwnd, LPARAM lparam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
        reinterpret_cast<std::vector<HWND>*>(lparam)->push_back(hwnd);
    }
    return TRUE;
}

struct DistrictAnchor {
    const char* name;
    float x;
    float y;
};

// Binary-verified GTA VI 1.0.2.1 Leonida districts & areas (world_poi_catalog.hpp)
constexpr std::array<DistrictAnchor, 22> kLeonidaDistricts = {{
    {"Key Lento", -2350.0f, -5536.6f},
    {"Leonida Keys", -2275.6f, -5709.0f},
    {"East Keys", -998.3f, -5725.0f},
    {"Ocean Beach", 1801.1f, 310.7f},
    {"Washington Beach", 1488.3f, 2146.1f},
    {"Vice Beach", 123.0f, -1631.7f},
    {"Downtown Vice City", -896.9f, 105.8f},
    {"Bayside", -419.9f, 1620.9f},
    {"La Perle", -1134.3f, 1208.3f},
    {"Stockyard", -443.7f, 1766.1f},
    {"Salton", -1572.7f, -1630.2f},
    {"Balsero", -1828.9f, 357.1f},
    {"Belville", -1798.2f, 2701.9f},
    {"South Coast", -3066.6f, -3686.3f},
    {"Hamlet", -2965.9f, -3442.3f},
    {"Emerald Springs", -3374.1f, -3374.1f},
    {"Watson Bay", -4980.5f, -3443.7f},
    {"Grassrivers", -4495.0f, -3739.0f},
    {"Ambrosia", -2703.9f, 4013.3f},
    {"Port Gellhorn", -6373.7f, 3844.0f},
    {"Mount Kalaga", -2868.0f, 6081.0f},
    {"Waning Sands", 313.1f, 3752.3f},
}};

} // namespace

void ViseGameAdapter::record_early_image(const vise_target_image_info_v1* image) {
    if (image) {
        g_early_image_base.store(image->base_address, std::memory_order_release);
        g_early_timestamp_ms.store(GetTickCount64(), std::memory_order_release);
    }
}

std::string ViseGameAdapter::classify_district_1021(float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return "Неизвестный район";
    float best_d2 = 1e30f;
    const char* best_name = nullptr;
    for (const auto& d : kLeonidaDistricts) {
        const float dx = x - d.x;
        const float dy = y - d.y;
        const float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_name = d.name;
        }
    }
    if (best_name && best_d2 <= 2200.0f * 2200.0f) {
        return best_name;
    }
    if ((y <= -4500.0f && x >= -4500.0f) || (x >= 0.0f && y >= -4500.0f && y <= 2500.0f)) {
        return "Vice Beach / Keys";
    }
    if (y < -2200.0f) return "South Coast";
    if (x <= -5600.0f) return "Port Gellhorn";
    if (y >= 2400.0f) return "Leonida Highlands";
    return "Vice City";
}

ViseGameAdapter::ViseGameAdapter(const vise_host_api_v1* host)
    : host_(host) {
    const auto base = get_local_appdata_dir() / L"ZombieMode";
    std::error_code ec;
    std::filesystem::create_directories(base / L"Logs", ec);
    log_path_ = base / L"Logs" / L"vise_adapter.log";

    // Optional isolated save root override for automated/disposable verification runs
    const std::string saves_override = get_env_utf8(L"ZM_SAVES_ROOT");
    const auto saves_dir = saves_override.empty() ? (base / L"Saves") : std::filesystem::path(saves_override);
    g_boot_saves_root = saves_dir;
    saves_ = std::make_unique<SaveEngine>(saves_dir);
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

bool ViseGameAdapter::invoke_native_checked(uint64_t hash, vise_native_ctx_v1& ctx) const {
    if (!host_ || !host_->invoke_native || !natives_capable_) return false;
    ctx.size = sizeof(ctx);
    return host_->invoke_native(host_->ctx, hash, &ctx) == VISE_OK;
}

ViseGameAdapter::EntityGuid ViseGameAdapter::native_player_ped() const {
    vise_native_ctx_v1 ctx{};
    if (invoke_native_checked(vise_natives_1021::PLAYER_PED_ID, ctx) && ctx.return_count >= 2) {
        return {ctx.returns[0], ctx.returns[1]};
    }
    return {};
}

ViseGameAdapter::EntityGuid ViseGameAdapter::native_partner_ped() const {
    vise_native_ctx_v1 ctx{};
    if (invoke_native_checked(vise_natives_1021::GET_PARTNER_PED, ctx) && ctx.return_count >= 2) {
        return {ctx.returns[0], ctx.returns[1]};
    }
    return {};
}

bool ViseGameAdapter::native_does_entity_exist(EntityGuid e) const {
    if (!e.valid()) return false;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    return invoke_native_checked(vise_natives_1021::DOES_ENTITY_EXIST, ctx) &&
           ctx.return_count >= 1 && ctx.returns[0] != 0;
}

bool ViseGameAdapter::native_is_entity_dead(EntityGuid e) const {
    if (!e.valid()) return false;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    if (invoke_native_checked(vise_natives_1021::IS_ENTITY_DEAD, ctx) && ctx.return_count >= 1 && ctx.returns[0] != 0) {
        return true;
    }
    vise_native_ctx_v1 ctx2{};
    ctx2.arg_count = 3;
    ctx2.args[0] = e.lo;
    ctx2.args[1] = e.hi;
    ctx2.args[2] = 1;
    return invoke_native_checked(vise_natives_1021::IS_PED_DEAD_OR_DYING, ctx2) &&
           ctx2.return_count >= 1 && ctx2.returns[0] != 0;
}

bool ViseGameAdapter::native_get_entity_coords(EntityGuid e, float& x, float& y, float& z) const {
    if (!e.valid()) return false;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 3;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    ctx.args[2] = 1; // alive
    if (!invoke_native_checked(vise_natives_1021::GET_ENTITY_COORDS, ctx) || ctx.return_count < 2) {
        return false;
    }
    std::memcpy(&x, reinterpret_cast<const uint8_t*>(&ctx.returns[0]) + 0, 4);
    std::memcpy(&y, reinterpret_cast<const uint8_t*>(&ctx.returns[0]) + 4, 4);
    std::memcpy(&z, reinterpret_cast<const uint8_t*>(&ctx.returns[1]) + 0, 4);
    return is_within_leonida(x, y, z);
}

float ViseGameAdapter::native_get_entity_heading_rad(EntityGuid e) const {
    if (!e.valid()) return 0.0f;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    if (invoke_native_checked(vise_natives_1021::GET_ENTITY_HEADING, ctx) && ctx.return_count >= 1) {
        const float rad = cell_to_f32(ctx.returns[0]);
        if (std::isfinite(rad)) return rad;
    }
    return 0.0f;
}

int32_t ViseGameAdapter::native_get_entity_health(EntityGuid e) const {
    if (!e.valid()) return -1;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    if (invoke_native_checked(vise_natives_1021::GET_ENTITY_HEALTH, ctx) && ctx.return_count >= 1) {
        return static_cast<int32_t>(ctx.returns[0] & 0xFFFFFFFFULL);
    }
    return -1;
}

int32_t ViseGameAdapter::native_get_ped_max_health(EntityGuid e) const {
    if (!e.valid()) return 100;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    if (invoke_native_checked(vise_natives_1021::GET_PED_MAX_HEALTH, ctx) && ctx.return_count >= 1) {
        const int32_t mh = static_cast<int32_t>(ctx.returns[0] & 0xFFFFFFFFULL);
        if (mh > 0 && mh <= 10000) return mh;
    }
    return 100;
}

int32_t ViseGameAdapter::native_get_interior_from_entity(EntityGuid e) const {
    if (!e.valid()) return 0;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 2;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    if (invoke_native_checked(vise_natives_1021::GET_INTERIOR_FROM_ENTITY, ctx) && ctx.return_count >= 1) {
        return static_cast<int32_t>(ctx.returns[0] & 0xFFFFFFFFULL);
    }
    return 0;
}

bool ViseGameAdapter::native_is_valid_interior(int32_t interior_id) const {
    if (interior_id == 0) return false;
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 1;
    ctx.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(interior_id));
    return invoke_native_checked(vise_natives_1021::IS_VALID_INTERIOR, ctx) &&
           ctx.return_count >= 1 && ctx.returns[0] != 0;
}

bool ViseGameAdapter::native_is_ped_in_any_vehicle(EntityGuid e) const {
    if (!e.valid()) return false;
    // RE audit fix: PED::IS_PED_IN_ANY_VEHICLE takes 5 cells (Ped(2), b, b, b) -> b!
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 5;
    ctx.args[0] = e.lo;
    ctx.args[1] = e.hi;
    ctx.args[2] = 0;
    ctx.args[3] = 0;
    ctx.args[4] = 0;
    return invoke_native_checked(vise_natives_1021::IS_PED_IN_ANY_VEHICLE, ctx) &&
           ctx.return_count >= 1 && ctx.returns[0] != 0;
}

uint32_t ViseGameAdapter::native_get_player_character_hash() const {
    vise_native_ctx_v1 ctx{};
    ctx.arg_count = 1;
    ctx.args[0] = 0; // player 0
    if (invoke_native_checked(vise_natives_1021::GET_PLAYER_CHARACTER_HASH, ctx) && ctx.return_count >= 1) {
        return static_cast<uint32_t>(ctx.returns[0] & 0xFFFFFFFFULL);
    }
    return 0;
}

bool ViseGameAdapter::native_is_player_switch_in_progress() const {
    if (image_base_ != 0) {
        bool ok = false;
        const uint8_t raw = read_u8_safe(image_base_ + vise_natives_1021::RVA_PLAYER_SWITCH_IN_PROGRESS, &ok);
        if (ok && raw != 0) return true;
    }
    vise_native_ctx_v1 ctx{};
    return invoke_native_checked(vise_natives_1021::IS_PLAYER_SWITCH_IN_PROGRESS, ctx) &&
           ctx.return_count >= 1 && ctx.returns[0] != 0;
}

bool ViseGameAdapter::native_is_loading_screen_active() const {
    vise_native_ctx_v1 c1{};
    if (invoke_native_checked(vise_natives_1021::GET_IS_LOADING_SCREEN_ACTIVE, c1) &&
        c1.return_count >= 1 && c1.returns[0] != 0) {
        return true;
    }
    vise_native_ctx_v1 c2{};
    if (invoke_native_checked(vise_natives_1021::GET_IS_INITIAL_LOADING_ACTIVE, c2) &&
        c2.return_count >= 1 && c2.returns[0] != 0) {
        return true;
    }
    return false;
}

int32_t ViseGameAdapter::native_get_pause_state_flags() const {
    vise_native_ctx_v1 ctx{};
    if (invoke_native_checked(vise_natives_1021::GET_PAUSE_STATE_FLAGS, ctx) && ctx.return_count >= 1) {
        return static_cast<int32_t>(ctx.returns[0] & 0xFFFFFFFFULL);
    }
    return 0;
}

uint64_t ViseGameAdapter::query_story_save_write_count() const {
    vise_native_ctx_v1 ctx{};
    if (invoke_native_checked(vise_natives_1021::VISE_STORY_SAVE_WRITES, ctx) && ctx.return_count >= 1) {
        return ctx.returns[0];
    }
    return 0;
}

bool ViseGameAdapter::query_is_mission_active() const {
    vise_native_ctx_v1 ctx{};
    if (invoke_native_checked(vise_natives_1021::VISE_IS_MISSION_ACTIVE, ctx) && ctx.return_count >= 1) {
        return ctx.returns[0] != 0;
    }
    return false;
}

ViseGameAdapter::EntityGuid ViseGameAdapter::resolve_or_spawn_protagonist_ped(HeroId hero, bool allow_spawn) const {
    const uint32_t want_hash = (hero == HeroId::Jason)
                                   ? vise_natives_1021::PERSCHAR_PLAYER_JASON
                                   : vise_natives_1021::PERSCHAR_PLAYER_LUCIA;

    const uint32_t cur_hash = native_get_player_character_hash();
    if (cur_hash == want_hash) {
        const auto p = native_player_ped();
        if (native_does_entity_exist(p)) return p;
    }

    vise_native_ctx_v1 ph_ctx{};
    if (invoke_native_checked(vise_natives_1021::GET_PARTNER_PLAYER_CHARACTER_HASH, ph_ctx) &&
        ph_ctx.return_count >= 1 && static_cast<uint32_t>(ph_ctx.returns[0] & 0xFFFFFFFFULL) == want_hash) {
        const auto partner = native_partner_ped();
        if (native_does_entity_exist(partner)) return partner;
    }

    // Query PersChar by hash (read-only lookup first)
    vise_native_ctx_v1 q_ctx{};
    q_ctx.arg_count = 1;
    q_ctx.args[0] = want_hash;
    if (invoke_native_checked(vise_natives_1021::QUERY_PERSCHAR_INDEX_FROM_HASH, q_ctx) && q_ctx.return_count >= 2) {
        const EntityGuid pc{q_ctx.returns[0], q_ctx.returns[1]};
        if (pc.valid()) {
            vise_native_ctx_v1 gp_ctx{};
            gp_ctx.arg_count = 2;
            gp_ctx.args[0] = pc.lo;
            gp_ctx.args[1] = pc.hi;
            if (invoke_native_checked(vise_natives_1021::GET_PERSCHAR_PED_INDEX, gp_ctx) && gp_ctx.return_count >= 2) {
                const EntityGuid ped{gp_ctx.returns[0], gp_ctx.returns[1]};
                if (native_does_entity_exist(ped)) return ped;
            }
            if (allow_spawn) {
                vise_native_ctx_v1 fs_ctx{};
                fs_ctx.arg_count = 2;
                fs_ctx.args[0] = pc.lo;
                fs_ctx.args[1] = pc.hi;
                if (invoke_native_checked(vise_natives_1021::PERSCHAR_FORCE_SPAWN, fs_ctx) && fs_ctx.return_count >= 2) {
                    const EntityGuid ped{fs_ctx.returns[0], fs_ctx.returns[1]};
                    if (native_does_entity_exist(ped)) return ped;
                }
            }
        }
    }
    return {};
}

bool ViseGameAdapter::swap_to_protagonist_sync(HeroId target_hero) const {
    if (native_is_player_switch_in_progress()) return false;
    const uint32_t want_hash = (target_hero == HeroId::Jason)
                                   ? vise_natives_1021::PERSCHAR_PLAYER_JASON
                                   : vise_natives_1021::PERSCHAR_PLAYER_LUCIA;
    if (native_get_player_character_hash() == want_hash) {
        return true;
    }
    const EntityGuid target_ped = resolve_or_spawn_protagonist_ped(target_hero, true);
    if (!native_does_entity_exist(target_ped)) {
        return false;
    }
    // Verified 6-cell ABI for PLAYER::_CHANGE_PLAYER_TO_PED (Path A, zero TLS crash risk)
    vise_native_ctx_v1 sw{};
    sw.arg_count = 6;
    sw.args[0] = 0; // player 0
    sw.args[1] = target_ped.lo;
    sw.args[2] = target_ped.hi;
    sw.args[3] = 0; // bKeepTasks = false
    sw.args[4] = 0; // p3 = false
    sw.args[5] = 0; // p4 = false (refreshes both newPed and oldPed)
    return invoke_native_checked(vise_natives_1021::CHANGE_PLAYER_TO_PED, sw) &&
           sw.return_count >= 1 && sw.returns[0] != 0;
}

void ViseGameAdapter::apply_character_state(EntityGuid ped, const CharacterSnapshot& snap, bool snap_ground_if_outdoor) const {
    if (!native_does_entity_exist(ped)) return;

    float tx = static_cast<float>(snap.x);
    float ty = static_cast<float>(snap.y);
    float tz = static_cast<float>(snap.z);

    // NEVER ground-snap inside any valid interior (even if old save had in_interior=0) — prevents roof spawns!
    bool at_interior = snap.in_interior;
    if (!at_interior) {
        vise_native_ctx_v1 gi{};
        gi.arg_count = 2;
        gi.args[0] = pack_f32_pair(tx, ty);
        gi.args[1] = pack_f32_pair(tz, 0.0f);
        if (invoke_native_checked(vise_natives_1021::GET_INTERIOR_AT_COORDS, gi) && gi.return_count >= 1) {
            const int32_t iid = static_cast<int32_t>(gi.returns[0] & 0xFFFFFFFFULL);
            if (native_is_valid_interior(iid)) {
                at_interior = true;
            }
        }
    }

    if (snap_ground_if_outdoor && !at_interior) {
        float ground_z = tz;
        AlignedVec3 normal{};
        vise_native_ctx_v1 gz{};
        gz.arg_count = 4;
        gz.args[0] = pack_f32_pair(tx, ty);
        gz.args[1] = pack_f32_pair(tz + 1.2f, 0.0f); // short 1.2m probe so roofs/overpasses are never caught
        gz.args[2] = reinterpret_cast<uint64_t>(&ground_z);
        gz.args[3] = reinterpret_cast<uint64_t>(&normal);
        if (invoke_native_checked(vise_natives_1021::GET_GROUND_Z_AND_NORMAL, gz) &&
            gz.return_count >= 1 && gz.returns[0] != 0 && std::isfinite(ground_z) &&
            std::fabs(ground_z - tz) < 2.0f) {
            tz = ground_z + 0.10f;
        }
    }

    // Revive if dead before placing
    if (native_is_entity_dead(ped)) {
        vise_native_ctx_v1 rev{};
        rev.arg_count = 2;
        rev.args[0] = ped.lo;
        rev.args[1] = ped.hi;
        invoke_native_checked(vise_natives_1021::REVIVE_INJURED_PED, rev);
        invoke_native_checked(vise_natives_1021::RESURRECT_PED, rev);
    }

    const float heading_rad = snap.heading * kDegToRad;

    // Request collision at target
    vise_native_ctx_v1 col{};
    col.arg_count = 2;
    col.args[0] = pack_f32_pair(tx, ty);
    col.args[1] = pack_f32_pair(tz, 0.0f);
    invoke_native_checked(vise_natives_1021::REQUEST_COLLISION, col);

    // Verified 8-cell SET_ENTITY_COORDS_HEADING_NO_OFF
    vise_native_ctx_v1 tp{};
    tp.arg_count = 8;
    tp.args[0] = ped.lo;
    tp.args[1] = ped.hi;
    tp.args[2] = pack_f32_pair(tx, ty);
    tp.args[3] = pack_f32_pair(tz, 0.0f);
    tp.args[4] = f32_to_cell(heading_rad);
    tp.args[5] = 0;
    tp.args[6] = 0;
    tp.args[7] = f32_to_cell(0.0f);
    invoke_native_checked(vise_natives_1021::SET_ENTITY_COORDS_HEADING_NO_OFF, tp);

    // Zero velocity
    vise_native_ctx_v1 vel{};
    vel.arg_count = 4;
    vel.args[0] = ped.lo;
    vel.args[1] = ped.hi;
    vel.args[2] = 0;
    vel.args[3] = 0;
    invoke_native_checked(vise_natives_1021::SET_ENTITY_VELOCITY, vel);

    // Clear tasks, ensure visibility
    vise_native_ctx_v1 clr{};
    clr.arg_count = 4;
    clr.args[0] = ped.lo;
    clr.args[1] = ped.hi;
    clr.args[2] = 0;
    clr.args[3] = 0;
    invoke_native_checked(vise_natives_1021::CLEAR_PED_TASKS_IMMEDIATELY, clr);

    vise_native_ctx_v1 vis{};
    vis.arg_count = 4;
    vis.args[0] = ped.lo;
    vis.args[1] = ped.hi;
    vis.args[2] = 1;
    vis.args[3] = 0;
    invoke_native_checked(vise_natives_1021::SET_ENTITY_VISIBLE_REAL, vis);

    vise_native_ctx_v1 alpha{};
    alpha.arg_count = 2;
    alpha.args[0] = ped.lo;
    alpha.args[1] = ped.hi;
    invoke_native_checked(vise_natives_1021::RESET_ENTITY_ALPHA, alpha);

    // Apply saved health (clamped to [1, max_hp]) via verified 7-cell SET_ENTITY_HEALTH
    const int32_t max_hp = native_get_ped_max_health(ped);
    int32_t target_hp = static_cast<int32_t>(std::lround(snap.health));
    if (target_hp <= 0) target_hp = max_hp;
    if (target_hp > max_hp) target_hp = max_hp;

    vise_native_ctx_v1 hp{};
    hp.arg_count = 7;
    hp.args[0] = ped.lo;
    hp.args[1] = ped.hi;
    hp.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(target_hp));
    hp.args[3] = 0;
    hp.args[4] = 0;
    hp.args[5] = 0;
    hp.args[6] = 0;
    invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, hp);
}

void ViseGameAdapter::suppress_campaign_tick() const {
    if (!natives_capable_) return;

    // Keep story mission flag cleared inside ZombieMode session
    vise_native_ctx_v1 mf{};
    mf.arg_count = 1;
    mf.args[0] = 0;
    invoke_native_checked(vise_natives_1021::SET_MISSION_FLAG, mf);

    // Suppress scripted campaign calls/conversations
    vise_native_ctx_v1 conv{};
    conv.arg_count = 2;
    conv.args[0] = 0;
    conv.args[1] = 0;
    invoke_native_checked(vise_natives_1021::STOP_SCRIPTED_CONVERSATION, conv);

    // Disable campaign wanted & police interference during isolated v0.0.2 sandbox
    vise_native_ctx_v1 mw{};
    mw.arg_count = 1;
    mw.args[0] = 0;
    invoke_native_checked(vise_natives_1021::SET_MAX_WANTED_LEVEL, mw);

    const EntityGuid ped = native_player_ped();
    if (native_does_entity_exist(ped)) {
        vise_native_ctx_v1 cw{};
        cw.arg_count = 2;
        cw.args[0] = ped.lo;
        cw.args[1] = ped.hi;
        invoke_native_checked(vise_natives_1021::CLEAR_PLAYER_WANTED_LEVEL, cw);
    }
}

void ViseGameAdapter::suppress_story_threads() {
    if (!natives_capable_) return;

    int32_t this_tid = 0;
    {
        vise_native_ctx_v1 cur{};
        if (invoke_native_checked(vise_natives_1021::GET_ID_OF_THIS_THREAD, cur) && cur.return_count >= 1) {
            this_tid = static_cast<int32_t>(cur.returns[0] & 0xFFFFFFFFULL);
        }
    }

    vise_native_ctx_v1 rst{};
    if (!invoke_native_checked(vise_natives_1021::SCRIPT_THREAD_ITERATOR_RESET, rst)) {
        return;
    }

    int suppressed_story = 0;
    int exited_missions = 0;
    std::ostringstream seen_hashes;
    const bool log_initial = (dedicated_zombie_launch_ && !initial_scripts_logged_);
    for (int guard = 0; guard < 256; ++guard) {
        vise_native_ctx_v1 nxt{};
        if (!invoke_native_checked(vise_natives_1021::SCRIPT_THREAD_ITERATOR_NEXT, nxt) || nxt.return_count < 1) {
            break;
        }
        const int32_t tid = static_cast<int32_t>(nxt.returns[0] & 0xFFFFFFFFULL);
        if (tid <= 0) break;
        if (tid == this_tid) continue; // NEVER pause/exit VISE's own script bridge thread!

        vise_native_ctx_v1 nh{};
        nh.arg_count = 1;
        nh.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(tid));
        if (!invoke_native_checked(vise_natives_1021::GET_NAME_OF_SCRIPT_WITH_THIS_ID, nh) || nh.return_count < 1) {
            continue;
        }
        const uint32_t shash = static_cast<uint32_t>(nh.returns[0] & 0xFFFFFFFFULL);
        if (log_initial) {
            seen_hashes << " 0x" << std::hex << shash << std::dec;
        }

        if (shash == vise_natives_1021::HASH_STORY_PROGRAM) {
            if (std::find(paused_story_threads_.begin(), paused_story_threads_.end(), tid) == paused_story_threads_.end()) {
                vise_native_ctx_v1 p{};
                p.arg_count = 2;
                p.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(tid));
                p.args[1] = 1; // pause story_program controller
                invoke_native_checked(vise_natives_1021::SETUP_SCRIPT_THREAD_PAUSED, p);
                paused_story_threads_.push_back(tid);
                ++suppressed_story;
            }
        } else if (is_known_mission_script_hash(shash)) {
            // Request clean exit WITHOUT pausing first so the thread releases its script resources (fades/cams)
            vise_native_ctx_v1 ex{};
            ex.arg_count = 1;
            ex.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(tid));
            invoke_native_checked(vise_natives_1021::REQUEST_THREAD_EXIT, ex);
            ++exited_missions;
        }
    }

    if (log_initial) {
        initial_scripts_logged_ = true;
        write_adapter_log("RunningScripts on isolated boot:" + seen_hashes.str());
    }

    if ((suppressed_story > 0 || exited_missions > 0) && !story_threads_logged_) {
        story_threads_logged_ = true;
        write_adapter_log(
            "StorySuppression: paused_story_controller=" + std::to_string(suppressed_story) +
            " exited_mission_threads=" + std::to_string(exited_missions));
    }
}

void ViseGameAdapter::restore_paused_story_threads() {
    if (!natives_capable_) {
        paused_story_threads_.clear();
        return;
    }
    for (int32_t tid : paused_story_threads_) {
        vise_native_ctx_v1 p{};
        p.arg_count = 2;
        p.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(tid));
        p.args[1] = 0; // resume
        invoke_native_checked(vise_natives_1021::SETUP_SCRIPT_THREAD_PAUSED, p);
    }
    paused_story_threads_.clear();
    story_threads_logged_ = false;
}

void ViseGameAdapter::try_dispatch_launcher_boot_action() {
    if (!dedicated_zombie_launch_ || boot_action_dispatched_ || !fsm_) {
        return;
    }
    suppress_story_threads();
    suppress_campaign_tick();

    const EntityGuid ped = native_player_ped();
    if (!native_does_entity_exist(ped)) {
        return;
    }

    // Keep screen smoothly masked behind our full-screen loading artwork until the target world finishes streaming!
    // Do NOT reveal Lucia or the unloaded (0,0,1) void before VerifyingReadiness completes!
    curtain_alpha_ = boot_cinema_is_running() ? 0.0f : 1.0f;
    curtain_fading_out_ = false;
    if (boot_cinema_is_running()) {
        boot_cinema_set_loading_status(0.28f, "Запуск мира Key Lento...");
    }

    boot_action_dispatched_ = true;
    fsm_->sync_runtime_state();
    fsm_->select_zombie_mode_from_main();
    write_adapter_log(
        "Boot action dispatch (keeping smooth curtain up): action=" + boot_action_ +
        " slot=" + std::to_string(boot_slot_) +
        " replace=" + (boot_replace_ ? "1" : "0") +
        " recover_bak=" + (boot_recover_bak_ ? "1" : "0"));

    if (boot_action_ == "continue") {
        fsm_->press_continue(boot_recover_bak_);
    } else if (boot_action_ == "load_slot") {
        fsm_->open_load_menu();
        const auto res = fsm_->pick_load_slot(boot_slot_);
        if (res.state == MenuState::BackupRecoveryConfirm && boot_recover_bak_) {
            fsm_->confirm_backup_recovery(true);
        }
    } else if (boot_action_ == "new_game") {
        fsm_->open_new_game();
        const auto res = fsm_->pick_new_game_slot(boot_slot_);
        if (res.state == MenuState::OverwriteConfirm && boot_replace_) {
            fsm_->confirm_overwrite(true);
        }
    } else {
        // Fallback if launched without a chosen slot: dismiss loading screen & open submenu
        vise_native_ctx_v1 nls{};
        nls.arg_count = 1;
        nls.args[0] = 1;
        invoke_native_checked(vise_natives_1021::SET_NO_LOADING_SCREEN, nls);
        vise_native_ctx_v1 sls{};
        invoke_native_checked(vise_natives_1021::SHUTDOWN_LOADING_SCREEN, sls);
        clear_all_screen_fades("boot_fallback_menu");
        boot_cinema_signal_world_ready(false);
        curtain_alpha_ = 0.0f;
        overlay_open_ = true;
        cursor_index_ = fsm_->default_submenu_index();
    }
}

void ViseGameAdapter::cleanup_active_load_resources() {
    if (load_scene_started_) {
        vise_native_ctx_v1 stop{};
        invoke_native_checked(vise_natives_1021::LOAD_SCENE_STOP, stop);
        load_scene_started_ = false;
    }
    {
        vise_native_ctx_v1 cf{};
        invoke_native_checked(vise_natives_1021::CLEAR_FOCUS, cf);
    }
    if (ped_frozen_during_load_ && native_does_entity_exist(frozen_ped_)) {
        vise_native_ctx_v1 uf{};
        uf.arg_count = 3;
        uf.args[0] = frozen_ped_.lo;
        uf.args[1] = frozen_ped_.hi;
        uf.args[2] = 0;
        invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, uf);
    }
    ped_frozen_during_load_ = false;
    frozen_ped_ = {};

    if (pinned_interior_id_ != 0) {
        vise_native_ctx_v1 up{};
        up.arg_count = 1;
        up.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(pinned_interior_id_));
        invoke_native_checked(vise_natives_1021::UNPIN_INTERIOR, up);
        pinned_interior_id_ = 0;
    }

    // Ensure gameplay camera, player control, post-FX, and screen fade are restored
    vise_native_ctx_v1 cam{};
    cam.arg_count = 6;
    cam.args[0] = 0;
    cam.args[1] = 0;
    cam.args[2] = 0;
    cam.args[3] = 1;
    cam.args[4] = 0;
    cam.args[5] = 0;
    invoke_native_checked(vise_natives_1021::RENDER_SCRIPT_CAMS, cam);

    vise_native_ctx_v1 pfx{};
    invoke_native_checked(vise_natives_1021::ANIMPOSTFX_STOP_ALL, pfx);
    vise_native_ctx_v1 tc{};
    invoke_native_checked(vise_natives_1021::CLEAR_TIMECYCLE_MODIFIER, tc);
    vise_native_ctx_v1 gcr{};
    invoke_native_checked(vise_natives_1021::TRIGGER_GAMEPLAY_CAM_RESET, gcr);

    vise_native_ctx_v1 ctrl{};
    ctrl.arg_count = 3;
    ctrl.args[0] = 0;
    ctrl.args[1] = 1;
    ctrl.args[2] = 0;
    invoke_native_checked(vise_natives_1021::SET_PLAYER_CONTROL, ctrl);

    if (dedicated_zombie_launch_) {
        clear_all_screen_fades("cleanup_load");
    }
}

void ViseGameAdapter::request_clean_process_exit() const {
    std::vector<HWND> windows;
    EnumWindows(&collect_game_windows, reinterpret_cast<LPARAM>(&windows));
    for (HWND hwnd : windows) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    write_adapter_log("Clean process exit requested (windows=" + std::to_string(windows.size()) + ").");
    HMODULE pinned = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&collect_game_windows),
        &pinned);
    const DWORD grace_ms = windows.empty() ? 0u : 10000u;
    try {
        std::thread([grace_ms]() {
            if (grace_ms > 0u) Sleep(grace_ms);
            ExitProcess(0u);
        }).detach();
    } catch (...) {
        if (windows.empty()) ExitProcess(0u);
    }
}

void ViseGameAdapter::install_save_guard_hooks() {
    if (!host_ || !host_->register_hook || !build_1021_matched_ || image_base_ == 0) {
        return;
    }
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

    static constexpr std::array<uint8_t, 12> kSaveNativeWrapperPrologue{
        0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89};

    vise_hook_desc_v1 plm_desc{};
    plm_desc.size = sizeof(plm_desc);
    plm_desc.target_rva = vise_natives_1021::RVA_PLM_QUEUE_SAVEGAME_OP;
    plm_desc.detour = reinterpret_cast<void*>(&detour_plm_queue_savegame_op);
    plm_desc.original = reinterpret_cast<void**>(&g_orig_plm_save);
    plm_desc.expected = kSaveNativeWrapperPrologue.data();
    plm_desc.expected_len = static_cast<uint32_t>(kSaveNativeWrapperPrologue.size());
    const vise_status_t s1 = host_->register_hook(host_->ctx, &plm_desc, &hook_plm_save_);

    vise_hook_desc_v1 auto_desc{};
    auto_desc.size = sizeof(auto_desc);
    auto_desc.target_rva = vise_natives_1021::RVA_REQUEST_SCRIPT_SAVE;
    auto_desc.detour = reinterpret_cast<void*>(&detour_request_script_save);
    auto_desc.original = reinterpret_cast<void**>(&g_orig_script_save);
    auto_desc.expected = kSaveNativeWrapperPrologue.data();
    auto_desc.expected_len = static_cast<uint32_t>(kSaveNativeWrapperPrologue.size());
    const vise_status_t s2 = host_->register_hook(host_->ctx, &auto_desc, &hook_script_save_);

    static constexpr std::array<uint8_t, 16> kLowLevelWriterPrologue{
        0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x50, 0x01, 0x00, 0x00, 0x48, 0x8D, 0x5C, 0x24, 0x28, 0x48};
    vise_hook_desc_v1 low_desc{};
    low_desc.size = sizeof(low_desc);
    low_desc.target_rva = vise_natives_1021::RVA_SAVE_DATA_WRITER_D1EA0;
    low_desc.detour = reinterpret_cast<void*>(&detour_lowlevel_save_writer);
    low_desc.original = reinterpret_cast<void**>(&g_orig_lowlevel_save_writer);
    low_desc.expected = kLowLevelWriterPrologue.data();
    low_desc.expected_len = static_cast<uint32_t>(kLowLevelWriterPrologue.size());
    const vise_status_t s3 = host_->register_hook(host_->ctx, &low_desc, &hook_lowlevel_save_writer_);

    // REVIEW-01 P0-06 + P1-02 FIX: Require ALL 3 save guard hooks (with verified byte prologues!) to succeed!
    save_hooks_installed_ = (s1 == VISE_OK && s2 == VISE_OK && s3 == VISE_OK);
    if (!save_hooks_installed_) {
        save_guard_compromised_ = true;
    }
    write_adapter_log(
        "SaveGuardExtension: plm_hook=" + std::to_string(static_cast<int>(s1)) +
        " script_save_hook=" + std::to_string(static_cast<int>(s2)) +
        " lowlevel_writer_hook=" + std::to_string(static_cast<int>(s3)) +
        " active=" + (save_hooks_installed_ ? "YES" : "NO"));
}

void ViseGameAdapter::install_fade_guard_hooks() {
    if (!host_ || !build_1021_matched_ || image_base_ == 0) {
        return;
    }

    // Verify exact 1.0.2.1 bytes of FadeRequestMgr::ClearCategory (0x02B1D110) and g_fadeRequestMgr ref (0x03CE1605)
    static constexpr std::array<uint8_t, 16> kClearCategoryPrologue{
        0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48};
    static constexpr std::array<uint8_t, 7> kFadeMgrMovRef{
        0x48, 0x8B, 0x3D, 0x1C, 0xB3, 0xD0, 0x06};

    const bool clear_ok = bytes_equal_safe(
        image_base_ + vise_natives_1021::RVA_FADE_MGR_CLEAR_CATEGORY,
        kClearCategoryPrologue.data(),
        kClearCategoryPrologue.size());
    const bool mgr_ok = bytes_equal_safe(
        image_base_ + vise_natives_1021::RVA_INITIATE_SCREEN_FADE_MGR_REF,
        kFadeMgrMovRef.data(),
        kFadeMgrMovRef.size());
    fade_clear_bytes_verified_ = (clear_ok && mgr_ok);

    vise_status_t sf_status = VISE_ERR_NOT_SUPPORTED;
    vise_status_t ef_status = VISE_ERR_NOT_SUPPORTED;
    if (host_->register_hook) {
        static constexpr std::array<uint8_t, 13> kInitFadeStubPrologue{
            0x56, 0x57, 0x48, 0x83, 0xEC, 0x48, 0x83, 0x79, 0x10, 0x00, 0x48, 0x89, 0xCE};
        vise_hook_desc_v1 sf_desc{};
        sf_desc.size = sizeof(sf_desc);
        sf_desc.target_rva = vise_natives_1021::RVA_INITIATE_SCREEN_FADE_OUT_STUB;
        sf_desc.detour = reinterpret_cast<void*>(&detour_initiate_screen_fade_out);
        sf_desc.original = reinterpret_cast<void**>(&g_orig_initiate_fade_out);
        sf_desc.expected = kInitFadeStubPrologue.data();
        sf_desc.expected_len = static_cast<uint32_t>(kInitFadeStubPrologue.size());
        sf_status = host_->register_hook(host_->ctx, &sf_desc, &hook_script_fade_out_);

        static constexpr std::array<uint8_t, 12> kEngineFadePrologue{
            0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00, 0x84, 0xD2};
        vise_hook_desc_v1 ef_desc{};
        ef_desc.size = sizeof(ef_desc);
        ef_desc.target_rva = vise_natives_1021::RVA_ENGINE_FADE_TOGGLE;
        ef_desc.detour = reinterpret_cast<void*>(&detour_engine_fade_toggle);
        ef_desc.original = reinterpret_cast<void**>(&g_orig_engine_fade_toggle);
        ef_desc.expected = kEngineFadePrologue.data();
        ef_desc.expected_len = static_cast<uint32_t>(kEngineFadePrologue.size());
        ef_status = host_->register_hook(host_->ctx, &ef_desc, &hook_engine_fade_toggle_);
    }

    // Arm immediately ONLY on dedicated external zombie launch; in normal VODKA launch, BootGate arms it only if user picks Zombie Mode!
    g_fade_guard_armed.store(dedicated_zombie_launch_, std::memory_order_release);
    write_adapter_log(
        "FadeGuardExtension: clear_verified=" + std::string(fade_clear_bytes_verified_ ? "YES" : "NO") +
        " script_fade_hook=" + std::to_string(static_cast<int>(sf_status)) +
        " engine_fade_hook=" + std::to_string(static_cast<int>(ef_status)) +
        " armed=" + (dedicated_zombie_launch_ ? "YES" : "STANDBY"));
}

void ViseGameAdapter::install_boot_gate_hooks() {
    if (!host_ || !host_->register_hook || !build_1021_matched_ || image_base_ == 0) {
        return;
    }
    g_boot_image_base.store(image_base_, std::memory_order_release);
    g_boot_choice_logged.store(false, std::memory_order_release);
    g_boot_profile_hint = discover_active_profile_id();

    // Always install scrThread filter (armed only when g_block_story_threads == true)
    static constexpr std::array<uint8_t, 16> kScrThread{
        0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x40, 0xC5, 0xF8};
    vise_hook_desc_v1 st_desc{};
    st_desc.size = sizeof(st_desc);
    st_desc.target_rva = vise_natives_1021::RVA_CREATE_SCR_THREAD_F4F0;
    st_desc.detour = reinterpret_cast<void*>(&detour_boot_scr_thread_f4f0);
    st_desc.original = reinterpret_cast<void**>(&g_orig_boot_scr_thread_f4f0);
    st_desc.expected = kScrThread.data();
    st_desc.expected_len = static_cast<uint32_t>(kScrThread.size());
    const auto s_st = host_->register_hook(host_->ctx, &st_desc, &hook_boot_scr_thread_f4f0_);

    if (dedicated_zombie_launch_) {
        g_block_story_threads.store(true, std::memory_order_release);
        g_boot_gate_state.store(static_cast<int32_t>(BootGateState::Disabled), std::memory_order_release);
        write_adapter_log("BootGate: external launcher mode; scrThread_hook=" + std::to_string(static_cast<int>(s_st)));
        return;
    }

    static constexpr std::array<uint8_t, 15> kE250{
        0x56, 0x48, 0x83, 0xEC, 0x40, 0x8B, 0x41, 0x10, 0x48, 0x89, 0xCE, 0x48, 0x83, 0xF8, 0x04};
    vise_hook_desc_v1 e2_desc{};
    e2_desc.size = sizeof(e2_desc);
    e2_desc.target_rva = vise_natives_1021::RVA_AUTOLOAD_SM_E250;
    e2_desc.detour = reinterpret_cast<void*>(&detour_boot_autoload_e250);
    e2_desc.original = reinterpret_cast<void**>(&g_orig_boot_autoload_e250);
    e2_desc.expected = kE250.data();
    e2_desc.expected_len = static_cast<uint32_t>(kE250.size());
    const auto s_e2 = host_->register_hook(host_->ctx, &e2_desc, &hook_boot_autoload_e250_);

    static constexpr std::array<uint8_t, 16> kCE60{
        0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0xC8};
    vise_hook_desc_v1 ce_desc{};
    ce_desc.size = sizeof(ce_desc);
    ce_desc.target_rva = vise_natives_1021::RVA_SLOT_SELECT_CE60;
    ce_desc.detour = reinterpret_cast<void*>(&detour_boot_slot_select_ce60);
    ce_desc.original = reinterpret_cast<void**>(&g_orig_boot_slot_select_ce60);
    ce_desc.expected = kCE60.data();
    ce_desc.expected_len = static_cast<uint32_t>(kCE60.size());
    const auto s_ce = host_->register_hook(host_->ctx, &ce_desc, &hook_boot_slot_select_ce60_);

    const bool gate_ready = (s_e2 == VISE_OK && s_ce == VISE_OK && save_hooks_installed_);
    g_block_story_threads.store(false, std::memory_order_release);
    g_boot_gate_state.store(
        static_cast<int32_t>(gate_ready ? BootGateState::WaitingForAutoload : BootGateState::Disabled),
        std::memory_order_release);
    write_adapter_log(
        "BootGate(topmost selector): ready=" + std::string(gate_ready ? "YES" : "NO") +
        " e250=" + std::to_string(static_cast<int>(s_e2)) +
        " ce60=" + std::to_string(static_cast<int>(s_ce)) +
        " scrThread=" + std::to_string(static_cast<int>(s_st)));
}

void ViseGameAdapter::sync_boot_gate_selection() {
    if (g_boot_choice_logged.load(std::memory_order_acquire)) return;
    const auto gs = static_cast<BootGateState>(g_boot_gate_state.load(std::memory_order_acquire));
    if (gs == BootGateState::ChosenCampaign) {
        g_boot_choice_logged.store(true, std::memory_order_release);
        write_adapter_log("BootGate selection: ORDINARY CAMPAIGN chosen. Passing through 100% vanilla.");
    } else if (gs == BootGateState::ChosenZombie) {
        g_boot_choice_logged.store(true, std::memory_order_release);
        dedicated_zombie_launch_ = true;
        {
            const auto sel = boot_cinema_take_selection();
            boot_action_ = sel.action;
            boot_slot_ = sel.slot;
            boot_replace_ = sel.replace;
            boot_recover_bak_ = sel.recover_bak;
        }
        curtain_alpha_ = boot_cinema_is_running() ? 0.0f : 1.0f;
        curtain_fading_out_ = false;
        boot_cinema_set_loading_status(0.18f, "Изоляция сюжетных скриптов...");
        write_adapter_log(
            "BootGate selection: ZOMBIE DLC chosen (action=" + boot_action_ +
            " slot=" + std::to_string(boot_slot_) +
            " blocked_story_threads=" + std::to_string(g_blocked_story_threads.load()) +
            ", SaveGuard+FadeGuard ARMED, campaign autoload skipped, CinemaLoading active).");
    }
}

int32_t ViseGameAdapter::read_fade_mgr_category3_count() const {
    if (!fade_clear_bytes_verified_ || image_base_ == 0) return -1;
    bool ok = false;
    void* mgr = read_ptr_safe(image_base_ + vise_natives_1021::RVA_FADE_MGR_PTR, &ok);
    if (!ok || !mgr) return -1;
    // Category 3 slot is at offset 3 * 16 = 0x30, count u32 is at +0x04 -> offset 0x34
    return read_i32_safe(reinterpret_cast<uint64_t>(mgr) + 0x34ULL, &ok);
}

bool ViseGameAdapter::clear_all_screen_fades(const char* reason) {
    if (!fade_clear_bytes_verified_ || image_base_ == 0) return false;
    bool ok = false;
    void* mgr = read_ptr_safe(image_base_ + vise_natives_1021::RVA_FADE_MGR_PTR, &ok);
    if (!ok || !mgr) return false;

    const int32_t before = read_fade_mgr_category3_count();
    const bool called = call_clear_fade_category_safe(
        image_base_ + vise_natives_1021::RVA_FADE_MGR_CLEAR_CATEGORY, mgr, 3);
    const int32_t after = read_fade_mgr_category3_count();
    last_fade_clear_ms_ = GetTickCount64();
    if (before > 0 || !called) {
        write_adapter_log(
            std::string("ClearScreenFades(") + (reason ? reason : "?") + "): ok=" + (called ? "1" : "0") +
            " cat3_before=" + std::to_string(before) + " cat3_after=" + std::to_string(after));
    }
    return called;
}

void ViseGameAdapter::log_visual_diagnostics(const char* tag) const {
    auto query_bool = [&](uint64_t h) -> int {
        vise_native_ctx_v1 c{};
        if (!invoke_native_checked(h, c) || c.return_count < 1) return -1;
        return c.returns[0] != 0 ? 1 : 0;
    };
    auto query_ctrl = [&]() -> int {
        vise_native_ctx_v1 c{};
        c.arg_count = 1;
        c.args[0] = 0;
        if (!invoke_native_checked(vise_natives_1021::IS_PLAYER_CONTROL_ON, c) || c.return_count < 1) return -1;
        return c.returns[0] != 0 ? 1 : 0;
    };
    bool ok_flag = false;
    const int direct_flag = (image_base_ != 0)
                                ? static_cast<int>(read_u8_safe(image_base_ + vise_natives_1021::RVA_SCREEN_FADE_DIRECT_FLAG, &ok_flag))
                                : -1;
    write_adapter_log(
        std::string("VisualDiag[") + (tag ? tag : "?") + "]: faded_out=" +
        std::to_string(query_bool(vise_natives_1021::IS_SCREEN_FADED_OUT)) +
        " faded_in=" + std::to_string(query_bool(vise_natives_1021::IS_SCREEN_FADED_IN)) +
        " fading_out=" + std::to_string(query_bool(vise_natives_1021::IS_SCREEN_FADING_OUT)) +
        " fading_in=" + std::to_string(query_bool(vise_natives_1021::IS_SCREEN_FADING_IN)) +
        " direct_fade_flag=" + std::to_string(ok_flag ? direct_flag : -1) +
        " fade_cat3=" + std::to_string(read_fade_mgr_category3_count()) +
        " loading=" + std::to_string(native_is_loading_screen_active() ? 1 : 0) +
        " gameplay_cam=" + std::to_string(query_bool(vise_natives_1021::IS_GAMEPLAY_CAM_RENDERING)) +
        " control=" + std::to_string(query_ctrl()) +
        " cutscene=" + std::to_string(query_bool(vise_natives_1021::IS_CUTSCENE_PLAYING)) +
        " blocked_fades=" + std::to_string(g_blocked_script_fades.load()) + "/" +
        std::to_string(g_blocked_engine_fades.load()));
}

std::string ViseGameAdapter::discover_active_profile_id(std::vector<std::string>* all_found_out) const {
    const uint64_t now_ms = GetTickCount64();
    if (last_profile_scan_ms_ != 0 && (now_ms - last_profile_scan_ms_) < 1000u) {
        if (all_found_out) *all_found_out = cached_all_profiles_;
        if (cached_all_profiles_.size() > 1 && !user_selected_profile_id_.empty() &&
            std::find(cached_all_profiles_.begin(), cached_all_profiles_.end(), user_selected_profile_id_) != cached_all_profiles_.end()) {
            return user_selected_profile_id_;
        }
        return cached_profile_id_;
    }

    if (all_found_out) all_found_out->clear();
    std::vector<std::string> found;
    std::string resolved;

    const std::string env_override = get_env_utf8(L"ZM_PROFILE_ID");
    if (SaveEngine::is_valid_profile_id(env_override)) {
        found.push_back(env_override);
        resolved = env_override;
    } else {
        std::filesystem::path saves_root;
        const std::string larp_data = get_env_utf8(L"LARP_DATA_DIR");
        const bool using_custom_data_dir = !larp_data.empty();
        if (using_custom_data_dir) {
            saves_root = std::filesystem::path(larp_data) / "7952987A" / "saves";
        } else {
            const std::string roaming = get_env_utf8(L"APPDATA");
            if (!roaming.empty()) {
                saves_root = std::filesystem::path(roaming) / "app.skuza.vodka" / "data" / "7952987A" / "saves";
            }
        }

        std::error_code ec;
        if (!saves_root.empty() && std::filesystem::exists(saves_root, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(saves_root, ec)) {
                if (!entry.is_directory(ec)) continue;
                const std::string name = entry.path().filename().string();
                if (SaveEngine::is_valid_profile_id(name)) {
                    found.push_back(name);
                }
            }
            std::sort(found.begin(), found.end());
        }

        if (found.size() == 1) {
            resolved = found[0];
        } else if (found.size() > 1) {
            if (!user_selected_profile_id_.empty() &&
                std::find(found.begin(), found.end(), user_selected_profile_id_) != found.end()) {
                resolved = user_selected_profile_id_;
            }
        } else {
            if (!using_custom_data_dir) {
                const std::string cfg_prof = read_vodka_active_profile_from_config();
                if (SaveEngine::is_valid_profile_id(cfg_prof)) {
                    found.push_back(cfg_prof);
                    resolved = cfg_prof;
                }
            }
            if (resolved.empty() && !user_selected_profile_id_.empty() && SaveEngine::is_valid_profile_id(user_selected_profile_id_)) {
                resolved = user_selected_profile_id_;
            }
            if (resolved.empty() && using_custom_data_dir) {
                const std::string leaf = sanitize_profile_token(std::filesystem::path(larp_data).filename().string());
                resolved = SaveEngine::is_valid_profile_id(leaf) ? ("profile_" + leaf) : "profile_empty";
                found.push_back(resolved);
            }
        }
    }

    cached_all_profiles_ = found;
    cached_profile_id_ = resolved;
    last_profile_scan_ms_ = now_ms;
    if (all_found_out) *all_found_out = found;
    return resolved;
}

bool ViseGameAdapter::initialize() {
    if (!host_) return false;

    const std::string launch_mode = get_env_utf8(L"ZM_LAUNCH_MODE");
    if (launch_mode == "campaign") {
        dormant_campaign_mode_ = true;
        write_adapter_log("Campaign launch mode (ZM_LAUNCH_MODE=campaign): ZombieMode staying 100% dormant.");
        return true;
    }
    if (launch_mode == "zombie") {
        dedicated_zombie_launch_ = true;
        boot_action_ = get_env_utf8(L"ZM_BOOT_ACTION");
        const std::string slot_str = get_env_utf8(L"ZM_BOOT_SLOT");
        boot_slot_ = (slot_str == "2") ? 2 : 1;
        boot_replace_ = (get_env_utf8(L"ZM_BOOT_REPLACE") == "1");
        boot_recover_bak_ = (get_env_utf8(L"ZM_BOOT_RECOVER_BAK") == "1");
        write_adapter_log(
            "Dedicated isolated Zombie DLC launch detected: action=" + boot_action_ +
            " slot=" + std::to_string(boot_slot_) +
            " profile_env=" + get_env_utf8(L"ZM_PROFILE_ID"));
    }

    int32_t has_natives = 0;
    int32_t has_pause = 0;
    if (host_->query_capability) {
        host_->query_capability(host_->ctx, make_view("natives"), &has_natives);
        host_->query_capability(host_->ctx, make_view("pause_menu"), &has_pause);
    }
    natives_capable_ = (has_natives != 0);
    pause_menu_capable_ = (has_pause != 0);

    vise_target_image_info_v1 img{};
    img.size = sizeof(img);
    if (host_->target_image && host_->target_image(host_->ctx, &img) == VISE_OK) {
        image_base_ = img.base_address;
        const std::string bld(img.build.data ? img.build.data : "", img.build.len);
        build_1021_matched_ = (bld == "1.0.2.1");
        std::ostringstream hex_base;
        hex_base << std::hex << image_base_;
        write_adapter_log(
            "VISE target_image matched: build=" + bld +
            " base=0x" + hex_base.str() +
            " abi=1." + std::to_string(host_->abi_minor) +
            " natives=" + std::to_string(has_natives) +
            " pause_menu=" + std::to_string(has_pause));
    } else {
        write_adapter_log("VISE target_image unavailable at init; staying fail-closed.");
    }

    install_save_guard_hooks();
    install_fade_guard_hooks();
    install_boot_gate_hooks();

    fsm_ = std::make_unique<ZombieMenuFsm>(*saves_, *this);
    if (dedicated_zombie_launch_ && save_hooks_installed_) {
        // Arm SaveGuard AFTER fsm_ initial sync so it stays locked for the isolated DLC launch
        set_campaign_save_guard(true);
    }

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
        pdesc.label = make_view("Зомби-режим");
        pdesc.on_select = &pause_select_trampoline;
        pdesc.on_command = &pause_cmd_trampoline;
        pdesc.user = this;
        const vise_status_t ps = host_->register_pause_entry(host_->ctx, &pdesc, &pause_handle_);
        write_adapter_log("VISE register_pause_entry('Зомби-режим') status=" + std::to_string(static_cast<int>(ps)));
    }

    publish_hud_snapshot();
    write_adapter_log(
        "ZombieMode v0.0.2-vise initialized (early_ts=" + std::to_string(g_early_timestamp_ms.load()) +
        ", init_ts=" + std::to_string(GetTickCount64()) +
        ", profile=" + fsm_->active_profile_id() + ").");
    return true;
}

void ViseGameAdapter::start_hud_art_decode_async() {
    if (hud_art_started_.exchange(true, std::memory_order_acq_rel)) return;
    hud_art_stop_.store(false, std::memory_order_release);
    hud_art_thread_ = std::thread([this]() {
        const wchar_t* names[4] = {L"mode_zombie.jpg", L"load_slide_1.jpg", L"load_slide_2.jpg", L"load_slide_3.jpg"};
        const uint32_t max_w[4] = {640u, 1280u, 1280u, 1280u};
        const uint32_t max_h[4] = {360u, 720u, 720u, 720u};
        for (int i = 0; i < 4; ++i) {
            if (hud_art_stop_.load(std::memory_order_acquire)) return;
            DecodedRgbaImage img{};
            if (boot_cinema_decode_art_rgba(names[i], max_w[i], max_h[i], img) && !img.rgba.empty()) {
                std::lock_guard<std::mutex> lk(hud_art_mu_);
                hud_art_slots_[i].rgba = std::move(img.rgba);
                hud_art_slots_[i].width = img.width;
                hud_art_slots_[i].height = img.height;
            }
        }
        hud_art_ready_.store(true, std::memory_order_release);
    });
}

void ViseGameAdapter::stop_hud_art_decode_async() {
    hud_art_stop_.store(true, std::memory_order_release);
    if (hud_art_thread_.joinable() && hud_art_thread_.get_id() != std::this_thread::get_id()) {
        hud_art_thread_.join();
    }
    std::lock_guard<std::mutex> lk(hud_art_mu_);
    for (auto& sl : hud_art_slots_) {
        sl.rgba.clear();
        sl.rgba.shrink_to_fit();
        sl.canvas_id = 0;
    }
    hud_art_uploaded_ = false;
    hud_art_ready_.store(false, std::memory_order_release);
    hud_art_started_.store(false, std::memory_order_release);
}

void ViseGameAdapter::shutdown() {
    if (dormant_campaign_mode_) {
        host_ = nullptr;
        return;
    }
    // Clean up GPS POI, Key Lento radar blips, Day-1 wrecks/barricades, 3D bags, restore traffic/law caps & city lights!
    clear_active_gps_poi();
    cleanup_day1_wrecks_and_barricades();
    cleanup_bag_props();
    close_active_vehicle_trunk();
    reset_safehouse_systems();
    restore_vanilla_traffic_and_law();
    remove_keylento_survival_blips();
    if (city_blackout_ && natives_capable_) {
        vise_native_ctx_v1 bl{};
        bl.arg_count = 1;
        bl.args[0] = 0;
        invoke_native_checked(vise_natives_1021::GRAPHICS_DISABLE_LODLIGHTS, bl);
    }
    restore_paused_story_threads();
    cleanup_active_load_resources();
    boot_cinema_force_close();
    stop_hud_art_decode_async();
    g_boot_gate_state.store(static_cast<int32_t>(BootGateState::Disabled), std::memory_order_release);
    g_block_story_threads.store(false, std::memory_order_release);
    g_fade_guard_armed.store(false, std::memory_order_release);
    g_save_guard_armed.store(false, std::memory_order_release);
    if (!host_) return;
    auto unreg = [&](vise_handle_t& h) {
        if (h.id && host_->unregister_hook) {
            host_->unregister_hook(host_->ctx, h);
            h = {};
        }
    };
    unreg(hook_boot_scr_thread_f4f0_);
    unreg(hook_boot_slot_select_ce60_);
    unreg(hook_boot_autoload_e250_);
    unreg(hook_engine_fade_toggle_);
    unreg(hook_script_fade_out_);
    unreg(hook_lowlevel_save_writer_);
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
        "Shutdown complete. ticks=" + std::to_string(tick_count_) +
        " blocked_plm_saves=" + std::to_string(g_blocked_plm_saves.load()) +
        " blocked_script_saves=" + std::to_string(g_blocked_script_saves.load()) +
        " blocked_lowlevel_saves=" + std::to_string(g_blocked_lowlevel_saves.load()) +
        " blocked_story_threads=" + std::to_string(g_blocked_story_threads.load()));
    host_ = nullptr;
}

RuntimeSafetyStatus ViseGameAdapter::query_runtime_status() {
    RuntimeSafetyStatus st{};
    st.vise_connected = (host_ != nullptr);
    st.compatible_build = build_1021_matched_;
    st.game_build = build_1021_matched_ ? "1.0.2.1" : "unsupported";
    st.vise_version = "ABI 1." + std::to_string(host_ ? host_->abi_minor : 0);

    std::vector<std::string> all_found;
    st.active_profile_id = discover_active_profile_id(&all_found);
    last_discovered_profiles_ = all_found;

    // Condition A: verified 1.0.2.1 binary bytes + active ABI 1.6 save-guard detours + zero leaked writes
    st.condition_a_save_guard_verified = (build_1021_matched_ && autosave_bytes_verified_ && save_hooks_installed_);
    st.campaign_autosave_blocked = st.condition_a_save_guard_verified;
    st.save_guard_compromised = save_guard_compromised_;
    st.observed_campaign_writes = query_story_save_write_count();

    // Condition B: visible HUD + keyboard/gamepad + tick handlers registered independently of any test flag
    st.condition_b_main_menu_verified = (hud_handle_.id != 0 && key_handle_.id != 0 && tick_handle_.id != 0);

    // Condition C (build/session capability): verified 1.0.2.1 build + VISE natives + active script tick + SaveGuard
    // Note: per-session world readiness (interior, collisions, both heroes, camera, control) is verified live in advance_world_load().
    st.condition_c_autonomous_world_verified =
        (build_1021_matched_ && natives_capable_ && st.condition_a_save_guard_verified && tick_count_ > 0);

    if (!st.compatible_build) {
        st.block_reason = "Неподдерживаемая сборка игры (требуется GTA VI 1.0.2.1)";
    } else if (!st.condition_a_save_guard_verified) {
        st.block_reason = "Условие A: хуки защиты сохранений кампании не установлены";
    } else if (st.save_guard_compromised) {
        st.block_reason = "Обнаружена несанкционированная запись в кампанию — режим остановлен";
    } else if (!SaveEngine::is_valid_profile_id(st.active_profile_id)) {
        st.block_reason = "Выберите профиль, чтобы открыть сохранения";
    } else if (!st.condition_b_main_menu_verified) {
        st.block_reason = "Условие B: интерфейс входа (HUD/ввод VISE) не готов";
    } else if (!st.condition_c_autonomous_world_verified) {
        st.block_reason = "Условие C: ожидание активного скриптового потока GTA VI 1.0.2.1";
    }
    return st;
}

bool ViseGameAdapter::set_campaign_save_guard(bool enable) {
    if (enable && (!save_hooks_installed_ || save_guard_compromised_)) {
        return false;
    }
    if (!enable && dedicated_zombie_launch_ && save_hooks_installed_ && !save_guard_compromised_) {
        // Keep campaign SaveGuard permanently armed during dedicated isolated Zombie DLC sessions
        return true;
    }
    if (enable) {
        save_write_baseline_ = query_story_save_write_count();
    }
    g_save_guard_armed.store(enable, std::memory_order_release);
    write_adapter_log(std::string("Campaign save guard ") + (enable ? "ARMED" : "DISARMED") +
                      " (baseline_writes=" + std::to_string(save_write_baseline_) + ")");
    return true;
}

bool ViseGameAdapter::begin_world_load(const LoadRequest& req, std::string* err_out) {
    if (!build_1021_matched_ || !natives_capable_ || !save_hooks_installed_) {
        if (err_out) *err_out = "Среда GTA VI 1.0.2.1 / VISE / SaveGuard не готова к запуску мира";
        return false;
    }
    if (!g_save_guard_armed.load(std::memory_order_acquire)) {
        if (err_out) *err_out = "Защита сохранений кампании (SaveGuard) не активна";
        return false;
    }
    if (save_guard_compromised_) {
        if (err_out) *err_out = "Защита сохранений кампании нарушена";
        return false;
    }

    cleanup_active_load_resources();
    active_load_ = req;
    active_load_stage_ = LoadStage::SuppressingCampaign;
    active_load_detail_ = "Подготовка мира...";
    load_elapsed_sec_ = 0.0;
    load_settle_sec_ = 0.0;
    col_ready_settle_sec_ = 0.0;
    col_became_ready_ = false;
    curtain_alpha_ = 1.0f;
    curtain_fading_out_ = false;
    overlay_open_ = false;
    pending_clean_exit_confirm_ = false;
    reset_zombie_runtime_for_world(req.restore_snapshot);
    write_adapter_log(
        "begin_world_load req=" + std::to_string(req.request_id) +
        " profile=" + req.profile_id +
        " slot=" + std::to_string(req.slot) +
        " new_game=" + (req.is_new_game ? "1" : "0") +
        " world_id=" + req.world_id);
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
        write_adapter_log(
            "world_load READY req=" + std::to_string(request_id) +
            " confirmed_snapshot=" + (r.confirmed_snapshot.has_value() ? "YES" : "NO"));
        active_load_.reset();
        active_load_stage_ = LoadStage::Idle;
    }
    return r;
}

void ViseGameAdapter::cancel_world_load(uint64_t request_id) {
    if (active_load_.has_value() && active_load_->request_id == request_id) {
        cleanup_active_load_resources();
        active_load_.reset();
        active_load_stage_ = LoadStage::Idle;
        active_load_detail_.clear();
        write_adapter_log("cancel_world_load req=" + std::to_string(request_id));
    }
}

std::optional<WorldSaveData> ViseGameAdapter::capture_live_world_state(const std::string& world_id) {
    if (!host_ || !host_->invoke_native || !natives_capable_) return std::nullopt;

    const EntityGuid active_ped = native_player_ped();
    if (!native_does_entity_exist(active_ped)) {
        return std::nullopt;
    }

    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    if (!native_get_entity_coords(active_ped, ax, ay, az)) {
        return std::nullopt;
    }

    const int32_t active_hp = native_get_entity_health(active_ped);
    if (active_hp < 0) {
        return std::nullopt;
    }

    // Identify real active protagonist (Jason vs Lucia) from GTA VI 1.0.2.1
    const uint32_t char_hash = native_get_player_character_hash();
    HeroId active_hero = HeroId::Jason;
    if (char_hash == vise_natives_1021::PERSCHAR_PLAYER_LUCIA) {
        active_hero = HeroId::Lucia;
    } else if (char_hash == vise_natives_1021::PERSCHAR_PLAYER_JASON) {
        active_hero = HeroId::Jason;
    } else if (char_hash != 0) {
        // Non-protagonist disguise: do not corrupt protagonist snapshot
        write_adapter_log("capture_live_world_state refused: unexpected player_character_hash=0x" +
                          ([](uint32_t v) { std::ostringstream s; s << std::hex << v; return s.str(); })(char_hash));
        return std::nullopt;
    }

    const float active_hdg_deg = native_get_entity_heading_rad(active_ped) * kRadToDeg;
    int32_t active_int = native_get_interior_from_entity(active_ped);
    if (!native_is_valid_interior(active_int)) {
        vise_native_ctx_v1 gi{};
        gi.arg_count = 2;
        gi.args[0] = pack_f32_pair(ax, ay);
        gi.args[1] = pack_f32_pair(az, 0.0f);
        if (invoke_native_checked(vise_natives_1021::GET_INTERIOR_AT_COORDS, gi) && gi.return_count >= 1) {
            active_int = static_cast<int32_t>(gi.returns[0] & 0xFFFFFFFFULL);
        }
    }
    const bool active_in_interior = native_is_valid_interior(active_int);

    CharacterSnapshot active_snap{};
    active_snap.health = static_cast<float>(active_hp);
    active_snap.x = static_cast<double>(ax);
    active_snap.y = static_cast<double>(ay);
    active_snap.z = static_cast<double>(az);
    active_snap.heading = active_hdg_deg;
    active_snap.in_interior = active_in_interior;
    capture_ped_weapons(active_ped, active_snap);

    // Read real partner ped state (Jason or Lucia) without fabricating arbitrary coordinates
    const HeroId partner_hero = (active_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
    const EntityGuid partner_ped = resolve_or_spawn_protagonist_ped(partner_hero, false);
    CharacterSnapshot partner_snap{};
    bool partner_live_ok = false;
    if (native_does_entity_exist(partner_ped) && !(partner_ped == active_ped)) {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        const int32_t php = native_get_entity_health(partner_ped);
        if (native_get_entity_coords(partner_ped, px, py, pz) && php >= 0) {
            partner_snap.health = static_cast<float>(php);
            partner_snap.x = static_cast<double>(px);
            partner_snap.y = static_cast<double>(py);
            partner_snap.z = static_cast<double>(pz);
            partner_snap.heading = native_get_entity_heading_rad(partner_ped) * kRadToDeg;
            partner_snap.in_interior = native_is_valid_interior(native_get_interior_from_entity(partner_ped));
            capture_ped_weapons(partner_ped, partner_snap);
            partner_live_ok = true;
        }
    }

    if (!partner_live_ok) {
        if (partner_hero == HeroId::Lucia && has_last_known_lucia_) {
            partner_snap = last_known_lucia_;
        } else if (partner_hero == HeroId::Jason && has_last_known_jason_) {
            partner_snap = last_known_jason_;
        } else {
            // Safe house fallback only on initial new-game bootstrap before partner streams in
            partner_snap.health = static_cast<float>(native_get_ped_max_health(active_ped));
            partner_snap.x = (partner_hero == HeroId::Lucia) ? vise_natives_1021::kChapter1HouseLuciaX : vise_natives_1021::kChapter1HouseJasonX;
            partner_snap.y = (partner_hero == HeroId::Lucia) ? vise_natives_1021::kChapter1HouseLuciaY : vise_natives_1021::kChapter1HouseJasonY;
            partner_snap.z = (partner_hero == HeroId::Lucia) ? vise_natives_1021::kChapter1HouseLuciaZ : vise_natives_1021::kChapter1HouseJasonZ;
            partner_snap.heading = (partner_hero == HeroId::Lucia) ? vise_natives_1021::kChapter1HouseLuciaHdgDeg : vise_natives_1021::kChapter1HouseJasonHdgDeg;
            partner_snap.in_interior = true;
        }
    }

    WorldSaveData snap{};
    snap.world_id = world_id;
    snap.format_version = kSaveFormatVersion;
    snap.saved_at_utc = SaveEngine::current_utc_iso();
    snap.active_hero = active_hero;
    if (active_hero == HeroId::Jason) {
        snap.jason = active_snap;
        snap.lucia = partner_snap;
    } else {
        snap.lucia = active_snap;
        snap.jason = partner_snap;
    }

    last_known_jason_ = snap.jason;
    last_known_lucia_ = snap.lucia;
    has_last_known_jason_ = true;
    has_last_known_lucia_ = true;

    vise_native_ctx_v1 hr_ctx{}, mn_ctx{};
    if (invoke_native_checked(vise_natives_1021::GET_CLOCK_HOURS, hr_ctx) &&
        invoke_native_checked(vise_natives_1021::GET_CLOCK_MINUTES, mn_ctx) &&
        hr_ctx.return_count >= 1 && mn_ctx.return_count >= 1) {
        snap.game_time_minutes = static_cast<int32_t>((hr_ctx.returns[0] & 0xFF) * 60 + (mn_ctx.returns[0] & 0xFF));
    }

    snap.district = classify_district_1021(ax, ay);
    snap.saved_from_vehicle = native_is_ped_in_any_vehicle(active_ped);
    snap.jason.infection_pct = zombie_engine_.hero_infection_pct(HeroId::Jason);
    snap.lucia.infection_pct = zombie_engine_.hero_infection_pct(HeroId::Lucia);
    snap.medkits = zombie_engine_.medkit_count();
    snap.fuel_cans = fuel_cans_;
    snap.survival_day = survival_day_;
    snap.inventory_blob = inventory_engine_.serialize_blob();
    snap.safehouse_kv = serialize_safehouse_kv();
    return snap;
}

ExitResult ViseGameAdapter::exit_zombie_world() {
    // Clean up GPS POI, Key Lento radar blips, Day-1 wrecks/barricades, 3D bags, safehouse, restore traffic/law caps & city lights!
    clear_active_gps_poi();
    cleanup_day1_wrecks_and_barricades();
    cleanup_bag_props();
    close_active_vehicle_trunk();
    reset_safehouse_systems();
    inventory_open_ = false;
    restore_vanilla_traffic_and_law();
    remove_keylento_survival_blips();
    if (city_blackout_ && natives_capable_) {
        vise_native_ctx_v1 bl{};
        bl.arg_count = 1;
        bl.args[0] = 0;
        invoke_native_checked(vise_natives_1021::GRAPHICS_DISABLE_LODLIGHTS, bl);
    }
    restore_paused_story_threads();
    cleanup_active_load_resources();

    // Restore normal campaign runtime settings before leaving ZombieMode session
    if (natives_capable_) {
        vise_native_ctx_v1 mw{};
        mw.arg_count = 1;
        mw.args[0] = 6; // restore default max wanted level
        invoke_native_checked(vise_natives_1021::SET_MAX_WANTED_LEVEL, mw);

        vise_native_ctx_v1 hrm{};
        hrm.arg_count = 2;
        hrm.args[0] = 0;
        hrm.args[1] = f32_to_cell(1.0f); // restore default health recharge multiplier
        invoke_native_checked(vise_natives_1021::PLAYER_SET_HEALTH_RECHARGE_MULT, hrm);

        vise_native_ctx_v1 cap{};
        cap.arg_count = 1;
        cap.args[0] = f32_to_cell(1.0f); // restore default vehicle traffic density cap
        invoke_native_checked(vise_natives_1021::VEH_SET_DENSITY_MULT_CAP, cap);
    }

    if (pause_page_owned_ && host_ && host_->set_pause_page_active && pause_handle_.id != 0) {
        host_->set_pause_page_active(host_->ctx, pause_handle_, 0);
        pause_page_owned_ = false;
    }

    pending_clean_exit_confirm_ = true;
    overlay_open_ = true;
    write_adapter_log("exit_zombie_world: session cleaned up; offering clean game exit after confirmed save.");
    return {
        false,
        false,
        "Мир сохранён и сессия очищена. Нажмите Enter/A для штатного закрытия игры или Esc/B для возврата в меню."
    };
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

    // LB + RB opens/focuses Zombie Mode entry from main menu or in-world without F8
    const bool lb_rb_combo = ((cur & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) ==
                              (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) &&
                             ((pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)) != 0);
    // LB + X uses a medkit in-world (placeholder until full bag UI)
    const bool lb_x_combo = ((cur & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0) && ((pressed & XINPUT_GAMEPAD_X) != 0);

    std::lock_guard<std::mutex> lk(input_mu_);
    if (lb_rb_combo && !overlay_open_) {
        pending_inputs_.push_back(UiInput::OpenEntry);
        return;
    }
    if (lb_x_combo && !overlay_open_ && !test_panel_open_) {
        pending_inputs_.push_back(UiInput::UseMedkit);
        return;
    }
    if (!overlay_open_ && !test_panel_open_) return;

    if ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) || (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)) pending_inputs_.push_back(UiInput::Left);
    if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) || (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)) pending_inputs_.push_back(UiInput::Right);
    if ((pressed & XINPUT_GAMEPAD_DPAD_UP) || stick_up) pending_inputs_.push_back(UiInput::Up);
    if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) || stick_down) pending_inputs_.push_back(UiInput::Down);
    if (pressed & XINPUT_GAMEPAD_A) pending_inputs_.push_back(UiInput::Accept);
    if (pressed & XINPUT_GAMEPAD_B) pending_inputs_.push_back(UiInput::Back);
}

void ViseGameAdapter::mirror_pause_ui_to_hud_snapshot_no_natives(const std::string& instant_notice) {
    // STRICTLY ZERO native calls — 100% safe to invoke from on_key / on_pause_select / on_pause_command!
    std::lock_guard<std::mutex> lk(hud_mu_);
    if (fsm_) {
        hud_snap_.state = fsm_->state();
        hud_snap_.slots = fsm_->cached_slots();
        hud_snap_.active_slot = fsm_->active_slot().value_or(0);
    }
    hud_snap_.overlay_visible = overlay_open_;
    hud_snap_.clean_exit_confirm = pending_clean_exit_confirm_;
    hud_snap_.cursor_index = cursor_index_;
    hud_snap_.pause_tab = pause_tab_;
    hud_snap_.show_world_markers = show_world_markers_;
    hud_snap_.show_infection_hud = show_infection_hud_;
    hud_snap_.scorched_zombies = scorched_zombies_;
    hud_snap_.city_blackout = city_blackout_;
    hud_snap_.weather_preset = weather_preset_;
    hud_snap_.show_3d_backpack = show_3d_backpack_;
    hud_snap_.tab_opens_wheel = tab_opens_wheel_;
    hud_snap_.test_panel_open = test_panel_open_ && !overlay_open_ && (hud_snap_.state == MenuState::InWorld);
    if (!show_world_markers_) {
        hud_snap_.zombie_markers.clear();
    }
    if (!instant_notice.empty()) {
        hud_snap_.notice = instant_notice;
    }
}

void ViseGameAdapter::handle_pause_menu_key_immediate(UiInput ev, bool allow_return_to_pause_entry) {
    // Guarded by fsm_mu_ so on_key / on_pause_command NEVER race with on_tick on fsm_ or menu fields!
    std::lock_guard<std::recursive_mutex> fsm_lk(fsm_mu_);
    if (!fsm_ || !overlay_open_ || fsm_->state() != MenuState::PauseMenu) return;

    auto release_pause_ownership = [&]() {
        if (pause_page_owned_ && host_ && pause_handle_.id != 0) {
            // REVIEW-01 P0-01 FIX: Always invoke return_to_pause_entry (immediately if legal from on_command/tick,
            // or arm pending_return_to_pause_entry_ so the next on_pause_command/tick restores native pause focus!)
            if (allow_return_to_pause_entry && host_->return_to_pause_entry) {
                host_->return_to_pause_entry(host_->ctx, pause_handle_);
                pending_return_to_pause_entry_.store(false, std::memory_order_release);
            } else {
                pending_return_to_pause_entry_.store(true, std::memory_order_release);
            }
            if (host_->set_pause_page_active) {
                host_->set_pause_page_active(host_->ctx, pause_handle_, 0);
            }
            pause_page_owned_ = false;
        }
    };

    auto max_idx_for_tab = [](int tab) -> int {
        if (tab == 0) return 7; // QuickSave, Save1, Save2, Load1, Load2, New1, New2, Save&Exit
        if (tab == 1) return 7; // Markers, HUD, Scorched, Weather, Blackout, TestPanel, 3D Backpack, Tab Wheel
        return 0;               // Controls reference tab
    };

    const int kMaxIdx = max_idx_for_tab(pause_tab_);
    std::string instant_notice;
    if (ev == UiInput::Left) {
        pause_tab_ = (pause_tab_ + 2) % 3;
        cursor_index_ = 0;
    } else if (ev == UiInput::Right) {
        pause_tab_ = (pause_tab_ + 1) % 3;
        cursor_index_ = 0;
    } else if (ev == UiInput::Up) {
        if (kMaxIdx > 0) cursor_index_ = (cursor_index_ > 0) ? (cursor_index_ - 1) : kMaxIdx;
    } else if (ev == UiInput::Down) {
        if (kMaxIdx > 0) cursor_index_ = (cursor_index_ < kMaxIdx) ? (cursor_index_ + 1) : 0;
    } else if (ev == UiInput::Back) {
        fsm_->press_back();
        overlay_open_ = false;
        release_pause_ownership();
    } else if (ev == UiInput::Accept) {
        if (pause_tab_ == 0) {
            // GTA VI Save / Load Tab (REVIEW-01 P0-01 FIX: ALWAYS close pause page immediately so GTA VI can resume script ticks!)
            if (cursor_index_ == 0) {
                deferred_pause_action_.store(1, std::memory_order_release);
                instant_notice = pause_page_owned_
                                     ? "Быстрое сохранение поставлено в очередь — выйдите из паузы GTA VI (Esc)"
                                     : "Выполняется быстрое сохранение...";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 1) {
                deferred_pause_action_.store(11, std::memory_order_release);
                instant_notice = pause_page_owned_
                                     ? "Сохранение в Слот 1 поставлено в очередь — выйдите из паузы GTA VI (Esc)"
                                     : "Сохранение в Слот 1...";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 2) {
                deferred_pause_action_.store(12, std::memory_order_release);
                instant_notice = pause_page_owned_
                                     ? "Сохранение в Слот 2 поставлено в очередь — выйдите из паузы GTA VI (Esc)"
                                     : "Сохранение в Слот 2...";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 3) {
                deferred_pause_action_.store(21, std::memory_order_release);
                instant_notice = "Загрузка Слота 1 начнётся сразу после закрытия паузы";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 4) {
                deferred_pause_action_.store(22, std::memory_order_release);
                instant_notice = "Загрузка Слота 2 начнётся сразу после закрытия паузы";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 5) {
                deferred_pause_action_.store(31, std::memory_order_release);
                instant_notice = "Новая игра (Слот 1) начнётся сразу после закрытия паузы";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 6) {
                deferred_pause_action_.store(32, std::memory_order_release);
                instant_notice = "Новая игра (Слот 2) начнётся сразу после закрытия паузы";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 7) {
                deferred_pause_action_.store(2, std::memory_order_release);
                instant_notice = "Сохранение и выход поставлены в очередь — выйдите из паузы GTA VI (Esc)";
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            }
        } else if (pause_tab_ == 1) {
            // GTA VI Settings Tab
            if (cursor_index_ == 0) {
                show_world_markers_ = !show_world_markers_;
                instant_notice = show_world_markers_ ? "3D-маркеры над людьми: ВКЛ" : "3D-маркеры над людьми: ВЫКЛ";
            } else if (cursor_index_ == 1) {
                show_infection_hud_ = !show_infection_hud_;
                instant_notice = show_infection_hud_ ? "HUD заражения и аптечек: ВКЛ" : "HUD заражения и аптечек: ВЫКЛ";
            } else if (cursor_index_ == 2) {
                scorched_zombies_ = !scorched_zombies_;
                atmosphere_dirty_.store(true, std::memory_order_release);
                instant_notice = scorched_zombies_ ? "Обгорелая кожа зомби: ВКЛ" : "Обгорелая кожа зомби: ВЫКЛ";
            } else if (cursor_index_ == 3) {
                weather_preset_ = (weather_preset_ + 1) % 4;
                atmosphere_dirty_.store(true, std::memory_order_release);
                static constexpr const char* kW[4] = {"Обычная", "Туман", "Дождь", "Гроза"};
                instant_notice = std::string("Погода апокалипсиса: ") + kW[weather_preset_];
            } else if (cursor_index_ == 4) {
                city_blackout_ = !city_blackout_;
                atmosphere_dirty_.store(true, std::memory_order_release);
                instant_notice = city_blackout_ ? "Блэкаут города (свет выкл): ВКЛ" : "Блэкаут города: ВЫКЛ";
            } else if (cursor_index_ == 5) {
                test_panel_open_ = !test_panel_open_;
                fsm_->press_back();
                overlay_open_ = false;
                release_pause_ownership();
            } else if (cursor_index_ == 6) {
                show_3d_backpack_ = !show_3d_backpack_;
                inv_bag_sync_accum_sec_ = 2.0; // apply immediately on next script tick
                instant_notice = show_3d_backpack_ ? "3D-рюкзак на спине: ВКЛ" : "3D-рюкзак на спине: ВЫКЛ";
            } else if (cursor_index_ == 7) {
                tab_opens_wheel_ = !tab_opens_wheel_;
                instant_notice = tab_opens_wheel_ ? "Колесо выживания по Tab: ВКЛ" : "Колесо выживания по Tab: ВЫКЛ ([I] / [U])";
            }
        }
    }

    // Immediately mirror UI state into hud_snap_ (ZERO native calls — 100% thread-safe while paused!)
    mirror_pause_ui_to_hud_snapshot_no_natives(instant_notice);
}

void ViseGameAdapter::on_key(uint32_t vk_code, int32_t down, uint32_t modifiers) {
    if (!down || (modifiers & VISE_KEY_MOD_REPEAT)) return;

    // REVIEW-01 P1-03 FIX: Hold fsm_mu_ across ALL reads of overlay_open_, test_panel_open_, inventory_open_, and fsm_!
    std::lock_guard<std::recursive_mutex> fsm_lk(fsm_mu_);
    if (overlay_open_ && fsm_ && fsm_->state() == MenuState::PauseMenu) {
        if (vk_code == VK_LEFT || vk_code == 'A' || vk_code == 'Q') { handle_pause_menu_key_immediate(UiInput::Left, false); return; }
        if (vk_code == VK_RIGHT || vk_code == 'D' || vk_code == 'E') { handle_pause_menu_key_immediate(UiInput::Right, false); return; }
        if (vk_code == VK_UP || vk_code == 'W') { handle_pause_menu_key_immediate(UiInput::Up, false); return; }
        if (vk_code == VK_DOWN || vk_code == 'S') { handle_pause_menu_key_immediate(UiInput::Down, false); return; }
        if (vk_code == VK_RETURN || vk_code == VK_SPACE) { handle_pause_menu_key_immediate(UiInput::Accept, false); return; }
        if (vk_code == VK_ESCAPE || vk_code == VK_BACK || vk_code == VK_F6) { handle_pause_menu_key_immediate(UiInput::Back, false); return; }
    }

    std::lock_guard<std::mutex> lk(input_mu_);

    // F8 is STRICTLY diagnostic-only (never required to enter Zombie Mode!)
    if (vk_code == VK_F8) {
        pending_inputs_.push_back(UiInput::ToggleDiagnostic);
        return;
    }

    // I (or Tab when enabled in Settings) toggles the v0.3.0 GTA VI Radial Survival Wheel
    if (!overlay_open_ && (vk_code == 'I' || (tab_opens_wheel_ && vk_code == VK_TAB))) {
        pending_inputs_.push_back(UiInput::ToggleInventory);
        return;
    }

    // U opens/closes the Build Radial Wheel directly in-world
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'U') {
        pending_inputs_.push_back(UiInput::OpenBuildWheel);
        return;
    }

    // v0.3.0 Radial Wheel navigation keys (Mouse angle + 1..8 + Q/E tabs + Enter/T/P/X)
    if (!overlay_open_ && inventory_open_) {
        if (vk_code >= '1' && vk_code <= '8') {
            pending_inputs_.push_back(static_cast<UiInput>(
                static_cast<int>(UiInput::WheelSlot1) + static_cast<int>(vk_code - '1')));
            return;
        }
        if (vk_code == VK_LEFT || vk_code == 'A' || vk_code == 'Q') { pending_inputs_.push_back(UiInput::Left); return; }
        if (vk_code == VK_RIGHT || vk_code == 'D' || vk_code == 'E') { pending_inputs_.push_back(UiInput::Right); return; }
        if (vk_code == VK_UP || vk_code == 'W') { pending_inputs_.push_back(UiInput::Up); return; }
        if (vk_code == VK_DOWN || vk_code == 'S') { pending_inputs_.push_back(UiInput::Down); return; }
        if (vk_code == VK_RETURN || vk_code == VK_SPACE) { pending_inputs_.push_back(UiInput::Accept); return; }
        if (vk_code == 'T') { pending_inputs_.push_back(UiInput::InvTransfer); return; }
        if (vk_code == 'P') { pending_inputs_.push_back(UiInput::InvGivePartner); return; }
        if (vk_code == 'X') { pending_inputs_.push_back(UiInput::InvDropBag); return; }
        if (vk_code == VK_ESCAPE || vk_code == VK_BACK) { pending_inputs_.push_back(UiInput::Back); return; }
        return;
    }

    // F5 toggles the interactive Zombie Test Panel in-world
    if (!overlay_open_ && vk_code == VK_F5) {
        pending_inputs_.push_back(UiInput::ToggleTestPanel);
        return;
    }

    // F6 opens/closes the Zombie Mode Pause & Settings menu directly in-world
    if (vk_code == VK_F6) {
        if (overlay_open_) {
            pending_inputs_.push_back(UiInput::Back);
        } else {
            pending_inputs_.push_back(UiInput::OpenEntry);
        }
        return;
    }

    // Z opens the visible "Зомби-режим" entry when in main menu (not accidentally while walking in-world)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'Z' && fsm_ && fsm_->state() == MenuState::MainMenu) {
        pending_inputs_.push_back(UiInput::OpenEntry);
        return;
    }

    // H uses 1 medkit in-world (completely zeroes green bite meter + heals HP)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'H') {
        pending_inputs_.push_back(UiInput::UseMedkit);
        return;
    }

    // L locks/unlocks the nearest safehouse / 247 door (RE #D VISE::_DOOR_FIND_NEAREST + _REQUEST_SET_DOOR_FLAGS)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'L') {
        pending_inputs_.push_back(UiInput::ToggleNearestDoor);
        return;
    }

    // F7 switches active hero (Jason <-> Lucia, RE #H PLAYER::_CHANGE_PLAYER_TO_PED)
    if (!overlay_open_ && !test_panel_open_ && vk_code == VK_F7) {
        pending_inputs_.push_back(UiInput::SwapHero);
        return;
    }

    // B toggles companion partner between Follow/Buddy and Guard Safehouse (RE #H)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'B') {
        pending_inputs_.push_back(UiInput::TogglePartnerGuard);
        return;
    }

    // E loots the nearest Day-1 abandoned wrecked vehicle (RE #I)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'E') {
        pending_inputs_.push_back(UiInput::LootNearbyWreck);
        return;
    }

    // K places a 3D buildable barricade in front of the player (RE #I VISE::_CREATE_OBJECT_TRACKED)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'K') {
        pending_inputs_.push_back(UiInput::PlaceBarricade);
        return;
    }

    // R refuels + partially repairs player's current vehicle using 1 jerrycan/toolkit (RE #J)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'R') {
        pending_inputs_.push_back(UiInput::RefuelOrRepairVehicle);
        return;
    }

    // N sleeps +8 hours safely inside a safehouse interior (RE #L CLOCK::ADD_TO_CLOCK_TIME without SKIP_TIME)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'N') {
        pending_inputs_.push_back(UiInput::SleepInSafehouse);
        return;
    }

    // G cycles GPS route to the nearest Leonida POI (Safehouse / Medical / 24-7 & Gas / Police & Arms, RE #L)
    if (!overlay_open_ && !test_panel_open_ && vk_code == 'G') {
        pending_inputs_.push_back(UiInput::CycleGpsPoi);
        return;
    }

    // F9 triggers an on-demand nearby outbreak wave for live playtesting
    if (!overlay_open_ && !test_panel_open_ && vk_code == VK_F9) {
        pending_inputs_.push_back(UiInput::TriggerTestOutbreak);
        return;
    }

    if (overlay_open_ || test_panel_open_) {
        if (vk_code == VK_UP || (overlay_open_ && vk_code == 'W')) pending_inputs_.push_back(UiInput::Up);
        else if (vk_code == VK_DOWN || (overlay_open_ && vk_code == 'S')) pending_inputs_.push_back(UiInput::Down);
        else if (vk_code == VK_RETURN || (overlay_open_ && vk_code == VK_SPACE)) pending_inputs_.push_back(UiInput::Accept);
        else if (vk_code == VK_ESCAPE || vk_code == VK_BACK) pending_inputs_.push_back(UiInput::Back);
    }
}

int32_t ViseGameAdapter::on_pause_select(vise_handle_t entry) {
    // Runs on GTA VI UI/pause thread: NEVER call publish_hud_snapshot() (which invokes game natives)!
    std::lock_guard<std::recursive_mutex> fsm_lk(fsm_mu_);
    if (!fsm_) return 0;
    test_panel_open_ = false;
    overlay_open_ = true;
    pending_clean_exit_confirm_ = false;
    if (fsm_->state() == MenuState::InWorld) {
        fsm_->open_pause();
        pause_tab_ = 0;
        cursor_index_ = 0;
    } else if (fsm_->state() == MenuState::MainMenu) {
        fsm_->select_zombie_mode_from_main();
        cursor_index_ = fsm_->default_submenu_index();
    }
    if (host_ && host_->set_pause_page_active) {
        host_->set_pause_page_active(host_->ctx, entry, 1);
        pause_page_owned_ = true;
    }
    write_adapter_log("Pause entry selected -> state=" + std::to_string(static_cast<int>(fsm_->state())));
    mirror_pause_ui_to_hud_snapshot_no_natives("");
    return 1;
}

int32_t ViseGameAdapter::on_pause_command(vise_handle_t entry, const vise_pause_command_v1* command) {
    std::lock_guard<std::recursive_mutex> fsm_lk(fsm_mu_);
    // REVIEW-01 P0-01 + P1-14 FIX: Complete deferred return_to_pause_entry & strictly return 0 for unhandled commands!
    if (pending_return_to_pause_entry_.exchange(false, std::memory_order_acq_rel)) {
        if (host_ && host_->return_to_pause_entry && entry.id != 0) {
            host_->return_to_pause_entry(host_->ctx, entry);
        }
    }
    if (!overlay_open_ || !command) return 0;

    if (command->kind == 1) {
        if (fsm_ && fsm_->state() == MenuState::PauseMenu) {
            handle_pause_menu_key_immediate(UiInput::Accept, true);
        } else {
            std::lock_guard<std::mutex> lk(input_mu_);
            pending_inputs_.push_back(UiInput::Accept);
        }
        return 1;
    }
    if (command->kind == 2) {
        if (fsm_ && fsm_->state() == MenuState::PauseMenu) {
            handle_pause_menu_key_immediate(UiInput::Back, true);
            return 1;
        }
    }
    // Per VISE ABI vise.h:299-306: return 0 for ALL unhandled commands so GTA VI can close Pause cleanly!
    return 0;
}

void ViseGameAdapter::process_ui_inputs() {
    std::vector<UiInput> batch;
    {
        std::lock_guard<std::mutex> lk(input_mu_);
        batch.swap(pending_inputs_);
    }
    if (!fsm_) return;

    auto max_cursor_for_state = [&]() -> int {
        if (pending_clean_exit_confirm_) return 1;
        switch (fsm_->state()) {
            case MenuState::ZombieSubmenu: return 3;
            case MenuState::NewGameSlotSelect: return 2; // Slot 1, Slot 2, Back
            case MenuState::LoadSlotSelect: return 2;    // Slot 1, Slot 2, Back
            case MenuState::OverwriteConfirm: return 1;
            case MenuState::BackupRecoveryConfirm: return 1;
            case MenuState::PauseMenu: return 8;         // Save, Save&Exit, Markers, HUD, Scorched, Weather, Blackout, F5, Back
            case MenuState::DeathPrompt: return 1;       // Reload active world, Back
            case MenuState::ProfileRequired:
                return last_discovered_profiles_.empty() ? 0 : static_cast<int>(last_discovered_profiles_.size());
            default: return 0;
        }
    };

    // Complete any pending native pause return cleanly on script tick (REVIEW-01 P0-01 FIX)
    if (pending_return_to_pause_entry_.exchange(false, std::memory_order_acq_rel)) {
        if (host_ && host_->return_to_pause_entry && pause_handle_.id != 0) {
            host_->return_to_pause_entry(host_->ctx, pause_handle_);
        }
    }

    // Drain any Pause Menu save/load/new-game/exit action queued while GTA VI's script thread was paused!
    const int dpa = deferred_pause_action_.exchange(0, std::memory_order_acq_rel);
    if (dpa == 1) {
        write_adapter_log("DeferredPauseAction=1 (QuickSave) begin");
        if (fsm_->state() == MenuState::InWorld) fsm_->open_pause();
        if (fsm_->state() == MenuState::PauseMenu) {
            const auto out = fsm_->pause_save();
            if (!overlay_open_) fsm_->press_back();
            write_adapter_log("DeferredPauseAction=1 (QuickSave) accepted=" + std::string(out.accepted ? "YES" : "NO") +
                              " msg=" + out.message);
            show_zombie_subtitle(out.accepted ? "Быстрое сохранение выполнено (герои, стволы, инвентарь, убежище)!"
                                              : ("Ошибка сохранения: " + out.message), 3400);
        }
    } else if (dpa == 2) {
        write_adapter_log("DeferredPauseAction=2 (SaveAndExit) begin");
        if (fsm_->state() == MenuState::InWorld) fsm_->open_pause();
        if (fsm_->state() == MenuState::PauseMenu) {
            overlay_open_ = true;
            const auto out = fsm_->pause_save_and_exit();
            write_adapter_log("DeferredPauseAction=2 (SaveAndExit) accepted=" + std::string(out.accepted ? "YES" : "NO") +
                              " msg=" + out.message);
            cursor_index_ = 0;
        }
    } else if (dpa == 11 || dpa == 12) {
        // REVIEW-01 P0-03 + P2-07 FIX: Save via FSM pause_save_to_slot (preserves .bak & binds active_slot_/world_id!)
        const int target_slot = (dpa == 11) ? 1 : 2;
        write_adapter_log("DeferredPauseAction=" + std::to_string(dpa) + " (SaveSlot " + std::to_string(target_slot) + ") begin");
        const auto out = fsm_->pause_save_to_slot(target_slot);
        write_adapter_log("DeferredPauseAction=" + std::to_string(dpa) + " accepted=" + std::string(out.accepted ? "YES" : "NO") +
                          " msg=" + out.message);
        show_zombie_subtitle(out.accepted ? ("Мир сохранён в Слот " + std::to_string(target_slot) + "!")
                                          : out.message, 3400);
    } else if (dpa == 21 || dpa == 22) {
        const int target_slot = (dpa == 21) ? 1 : 2;
        const auto insp = saves_->inspect_slot(fsm_->active_profile_id(), target_slot);
        if (insp.status == SaveError::Ok || insp.status == SaveError::CorruptedPrimaryBackupAvailable) {
            curtain_alpha_ = 1.0f;
            curtain_fading_out_ = false;
            overlay_open_ = false;
            fsm_->open_load_menu();
            const auto res = fsm_->pick_load_slot(target_slot);
            if (res.state == MenuState::BackupRecoveryConfirm) {
                curtain_alpha_ = 0.0f;
                overlay_open_ = true;
                cursor_index_ = 0;
            }
        } else {
            show_zombie_subtitle("Слот " + std::to_string(target_slot) + " пуст — нечего загружать", 2800);
        }
    } else if (dpa == 31 || dpa == 32) {
        // REVIEW-01 P0-02 FIX: NEVER auto-confirm overwrite! Show OverwriteConfirm dialog cleanly!
        const int target_slot = (dpa == 31) ? 1 : 2;
        fsm_->open_new_game();
        const auto res = fsm_->pick_new_game_slot(target_slot);
        if (res.state == MenuState::Loading) {
            curtain_alpha_ = 1.0f;
            curtain_fading_out_ = false;
            overlay_open_ = false;
        } else if (res.state == MenuState::OverwriteConfirm) {
            curtain_alpha_ = 0.0f;
            overlay_open_ = true;
            cursor_index_ = 1; // Default cursor on "Отмена" for safety!
        } else {
            curtain_alpha_ = 0.0f;
            overlay_open_ = true;
            cursor_index_ = 0;
        }
    }

    for (UiInput ev : batch) {
        if (ev == UiInput::ToggleDiagnostic) {
            diagnostic_open_ = !diagnostic_open_;
            continue;
        }
        if (ev == UiInput::ToggleInventory || ev == UiInput::OpenBuildWheel) {
            handle_inventory_input(ev);
            continue;
        }
        if (ev == UiInput::ToggleTestPanel) {
            if (fsm_->state() == MenuState::InWorld && !overlay_open_) {
                inventory_open_ = false;
                test_panel_open_ = !test_panel_open_;
            }
            continue;
        }
        if (ev == UiInput::UseMedkit) {
            handle_use_medkit_input();
            continue;
        }
        if (ev == UiInput::TriggerTestOutbreak) {
            handle_test_outbreak_input();
            continue;
        }
        if (ev == UiInput::ToggleNearestDoor) {
            toggle_nearest_safehouse_door();
            continue;
        }
        if (ev == UiInput::SwapHero) {
            handle_swap_hero_input();
            continue;
        }
        if (ev == UiInput::TogglePartnerGuard) {
            handle_toggle_partner_guard();
            continue;
        }
        if (ev == UiInput::LootNearbyWreck) {
            handle_loot_nearby_wreck();
            continue;
        }
        if (ev == UiInput::PlaceBarricade) {
            handle_place_barricade();
            continue;
        }
        if (ev == UiInput::RefuelOrRepairVehicle) {
            handle_refuel_or_repair_vehicle();
            continue;
        }
        if (ev == UiInput::SleepInSafehouse) {
            handle_sleep_in_safehouse();
            continue;
        }
        if (ev == UiInput::CycleGpsPoi) {
            handle_cycle_gps_poi();
            continue;
        }
        if (ev == UiInput::OpenEntry) {
            test_panel_open_ = false;
            inventory_open_ = false;
            overlay_open_ = true;
            pending_clean_exit_confirm_ = false;
            if (fsm_->state() == MenuState::MainMenu) {
                fsm_->select_zombie_mode_from_main();
                cursor_index_ = fsm_->default_submenu_index();
            } else if (fsm_->state() == MenuState::InWorld) {
                fsm_->open_pause();
                pause_tab_ = 0;
                cursor_index_ = 0;
            }
            write_adapter_log("Zombie Mode menu opened (state=" + std::to_string(static_cast<int>(fsm_->state())) + ")");
            continue;
        }
        if (overlay_open_ && fsm_->state() == MenuState::PauseMenu &&
            (ev == UiInput::Left || ev == UiInput::Right || ev == UiInput::Up ||
             ev == UiInput::Down || ev == UiInput::Accept || ev == UiInput::Back)) {
            handle_pause_menu_key_immediate(ev, true);
            continue;
        }
        // v0.2.0 Container Inventory & Physical Bags MVP navigation
        if (!overlay_open_ && inventory_open_) {
            handle_inventory_input(ev);
            continue;
        }
        // Interactive F5 Zombie Test Panel navigation (when main menu overlay is closed)
        if (!overlay_open_ && test_panel_open_) {
            constexpr int kTestPanelCount = 11;
            if (ev == UiInput::Up) {
                test_panel_cursor_ = (test_panel_cursor_ > 0) ? (test_panel_cursor_ - 1) : (kTestPanelCount - 1);
            } else if (ev == UiInput::Down) {
                test_panel_cursor_ = (test_panel_cursor_ + 1) % kTestPanelCount;
            } else if (ev == UiInput::Accept) {
                execute_test_panel_action(test_panel_cursor_);
            } else if (ev == UiInput::Back) {
                test_panel_open_ = false;
            }
            continue;
        }
        if (!overlay_open_ || fsm_->is_input_locked()) {
            continue;
        }

        const int max_idx = max_cursor_for_state();
        if (ev == UiInput::Up) {
            cursor_index_ = (cursor_index_ > 0) ? (cursor_index_ - 1) : max_idx;
        } else if (ev == UiInput::Down) {
            cursor_index_ = (cursor_index_ < max_idx) ? (cursor_index_ + 1) : 0;
        } else if (ev == UiInput::Back) {
            if (pending_clean_exit_confirm_) {
                pending_clean_exit_confirm_ = false;
                cursor_index_ = fsm_->default_submenu_index();
                continue;
            }
            fsm_->press_back();
            cursor_index_ = (fsm_->state() == MenuState::ZombieSubmenu) ? fsm_->default_submenu_index() : 0;
            if (fsm_->state() == MenuState::MainMenu || fsm_->state() == MenuState::InWorld) {
                overlay_open_ = false;
                if (pause_page_owned_ && host_ && pause_handle_.id != 0) {
                    if (host_->set_pause_page_active) {
                        host_->set_pause_page_active(host_->ctx, pause_handle_, 0);
                    }
                    if (host_->return_to_pause_entry) {
                        host_->return_to_pause_entry(host_->ctx, pause_handle_);
                    }
                    pause_page_owned_ = false;
                }
            }
        } else if (ev == UiInput::Accept) {
            if (pending_clean_exit_confirm_) {
                if (cursor_index_ == 0) {
                    request_clean_process_exit();
                } else {
                    pending_clean_exit_confirm_ = false;
                    cursor_index_ = fsm_->default_submenu_index();
                }
                continue;
            }

            switch (fsm_->state()) {
                case MenuState::ProfileRequired:
                    if (!last_discovered_profiles_.empty() &&
                        cursor_index_ >= 0 &&
                        cursor_index_ < static_cast<int>(last_discovered_profiles_.size())) {
                        user_selected_profile_id_ = last_discovered_profiles_[static_cast<size_t>(cursor_index_)];
                        write_adapter_log("User selected active profile: " + user_selected_profile_id_);
                        fsm_->sync_runtime_state();
                        cursor_index_ = fsm_->default_submenu_index();
                    } else {
                        fsm_->press_back();
                        overlay_open_ = false;
                    }
                    break;
                case MenuState::ZombieSubmenu:
                    if (cursor_index_ == 0) fsm_->press_continue(false);
                    else if (cursor_index_ == 1) { fsm_->open_new_game(); cursor_index_ = 0; }
                    else if (cursor_index_ == 2) { fsm_->open_load_menu(); cursor_index_ = 0; }
                    else { fsm_->press_back(); overlay_open_ = false; }
                    break;
                case MenuState::NewGameSlotSelect:
                    if (cursor_index_ == 0 || cursor_index_ == 1) {
                        fsm_->pick_new_game_slot(cursor_index_ + 1);
                        cursor_index_ = 0;
                    } else {
                        fsm_->press_back();
                        cursor_index_ = fsm_->default_submenu_index();
                    }
                    break;
                case MenuState::LoadSlotSelect:
                    if (cursor_index_ == 0 || cursor_index_ == 1) {
                        fsm_->pick_load_slot(cursor_index_ + 1);
                        cursor_index_ = 0;
                    } else {
                        fsm_->press_back();
                        cursor_index_ = fsm_->default_submenu_index();
                    }
                    break;
                case MenuState::OverwriteConfirm:
                    fsm_->confirm_overwrite(cursor_index_ == 0);
                    cursor_index_ = 0;
                    break;
                case MenuState::BackupRecoveryConfirm:
                    fsm_->confirm_backup_recovery(cursor_index_ == 0);
                    cursor_index_ = 0;
                    break;
                case MenuState::PauseMenu:
                    if (cursor_index_ == 0) {
                        fsm_->pause_save();
                    } else if (cursor_index_ == 1) {
                        fsm_->pause_save_and_exit();
                        cursor_index_ = 0;
                    } else if (cursor_index_ == 2) {
                        show_world_markers_ = !show_world_markers_;
                        show_zombie_subtitle(
                            show_world_markers_ ? "Надписи над людьми (3D-маркеры): ВКЛ"
                                                : "Надписи над людьми (3D-маркеры): ВЫКЛ",
                            2400);
                    } else if (cursor_index_ == 3) {
                        show_infection_hud_ = !show_infection_hud_;
                        show_zombie_subtitle(
                            show_infection_hud_ ? "HUD заражения и аптечек: ВКЛ"
                                                : "HUD заражения и аптечек: ВЫКЛ",
                            2400);
                    } else if (cursor_index_ == 4) {
                        scorched_zombies_ = !scorched_zombies_;
                        atmosphere_dirty_.store(true, std::memory_order_release);
                        show_zombie_subtitle(
                            scorched_zombies_ ? "Тёмный трупный вид зомби: ВКЛ"
                                              : "Тёмный трупный вид зомби: ВЫКЛ",
                            2400);
                    } else if (cursor_index_ == 5) {
                        weather_preset_ = (weather_preset_ + 1) % 4;
                        atmosphere_dirty_.store(true, std::memory_order_release);
                        static constexpr const char* kW[4] = {"Обычная", "Туман", "Дождь", "Гроза"};
                        show_zombie_subtitle(std::string("Погода апокалипсиса: ") + kW[weather_preset_], 2400);
                    } else if (cursor_index_ == 6) {
                        city_blackout_ = !city_blackout_;
                        atmosphere_dirty_.store(true, std::memory_order_release);
                        show_zombie_subtitle(
                            city_blackout_ ? "Блэкаут города: ВКЛ" : "Блэкаут города: ВЫКЛ",
                            2400);
                    } else if (cursor_index_ == 7) {
                        test_panel_open_ = !test_panel_open_;
                        fsm_->press_back();
                        overlay_open_ = false;
                        if (pause_page_owned_ && host_ && pause_handle_.id != 0) {
                            if (host_->set_pause_page_active) host_->set_pause_page_active(host_->ctx, pause_handle_, 0);
                            if (host_->return_to_pause_entry) host_->return_to_pause_entry(host_->ctx, pause_handle_);
                            pause_page_owned_ = false;
                        }
                    } else {
                        fsm_->press_back();
                        overlay_open_ = false;
                        if (pause_page_owned_ && host_ && pause_handle_.id != 0) {
                            if (host_->set_pause_page_active) host_->set_pause_page_active(host_->ctx, pause_handle_, 0);
                            if (host_->return_to_pause_entry) host_->return_to_pause_entry(host_->ctx, pause_handle_);
                            pause_page_owned_ = false;
                        }
                    }
                    break;
                case MenuState::DeathPrompt:
                    if (cursor_index_ == 0) {
                        // RE Report #R [PROVEN]: Immediately resurrect dead player ped so vanilla hospital respawn never hijacks!
                        const EntityGuid p = native_player_ped();
                        if (native_does_entity_exist(p)) {
                            vise_native_ctx_v1 rev{};
                            rev.arg_count = 2;
                            rev.args[0] = p.lo; rev.args[1] = p.hi;
                            invoke_native_checked(vise_natives_1021::RESURRECT_PED, rev);

                            vise_native_ctx_v1 clr{};
                            clr.arg_count = 4;
                            clr.args[0] = p.lo; clr.args[1] = p.hi;
                            clr.args[2] = 0; clr.args[3] = 0;
                            invoke_native_checked(vise_natives_1021::CLEAR_PED_TASKS_IMMEDIATELY, clr);
                        }
                        clear_all_screen_fades("death_prompt_reload");
                        fsm_->death_reload_active_world(false);
                    } else {
                        const EntityGuid p = native_player_ped();
                        if (native_does_entity_exist(p)) {
                            vise_native_ctx_v1 frz{};
                            frz.arg_count = 3;
                            frz.args[0] = p.lo; frz.args[1] = p.hi; frz.args[2] = 0;
                            invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, frz);
                        }
                        fsm_->press_back();
                        cursor_index_ = fsm_->default_submenu_index();
                    }
                    break;
                case MenuState::BlockedSafety:
                    fsm_->press_back();
                    overlay_open_ = false;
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

    if (load_elapsed_sec_ > 24.0) {
        cleanup_active_load_resources();
        curtain_alpha_ = 0.0f;
        curtain_fading_out_ = false;
        active_load_stage_ = LoadStage::TimedOut;
        active_load_detail_ = "Таймаут подготовки мира и коллизий (24 с)";
        write_adapter_log("advance_world_load TIMED OUT at stage=" + std::to_string(static_cast<int>(active_load_stage_)));
        return;
    }

    if (save_guard_compromised_ || !g_save_guard_armed.load(std::memory_order_acquire)) {
        cleanup_active_load_resources();
        active_load_stage_ = LoadStage::Failed;
        active_load_detail_ = "Потеряна защита сохранений кампании во время загрузки";
        return;
    }

    // Target coordinates & snapshots (either restored save or Chapter 1 Jason's Keys House)
    HeroId target_hero = HeroId::Jason;
    CharacterSnapshot jason_target{};
    CharacterSnapshot lucia_target{};
    int32_t target_time_min = 480; // 08:00
    if (active_load_->restore_snapshot.has_value()) {
        const auto& snap = *active_load_->restore_snapshot;
        target_hero = snap.active_hero;
        jason_target = snap.jason;
        lucia_target = snap.lucia;
        target_time_min = snap.game_time_minutes;
    } else {
        target_hero = HeroId::Jason;
        jason_target = {100.0f, vise_natives_1021::kChapter1HouseJasonX, vise_natives_1021::kChapter1HouseJasonY,
                        vise_natives_1021::kChapter1HouseJasonZ, vise_natives_1021::kChapter1HouseJasonHdgDeg, true};
        lucia_target = {100.0f, vise_natives_1021::kChapter1HouseLuciaX, vise_natives_1021::kChapter1HouseLuciaY,
                        vise_natives_1021::kChapter1HouseLuciaZ, vise_natives_1021::kChapter1HouseLuciaHdgDeg, true};
    }
    const CharacterSnapshot& primary_target = (target_hero == HeroId::Jason) ? jason_target : lucia_target;
    const float tx = static_cast<float>(primary_target.x);
    const float ty = static_cast<float>(primary_target.y);
    const float tz = static_cast<float>(primary_target.z);

    if (active_load_stage_ == LoadStage::SuppressingCampaign) {
        suppress_story_threads();
        suppress_campaign_tick();

        // Wait until title has an active player ped (in dedicated isolated mode, dismiss loading screen directly!)
        const EntityGuid ped = native_player_ped();
        if (!native_does_entity_exist(ped)) {
            active_load_detail_ = "Ожидание инициализации персонажа...";
            return;
        }
        if (dedicated_zombie_launch_ && native_is_loading_screen_active()) {
            vise_native_ctx_v1 nls{};
            nls.arg_count = 1;
            nls.args[0] = 1;
            invoke_native_checked(vise_natives_1021::SET_NO_LOADING_SCREEN, nls);
            vise_native_ctx_v1 sls{};
            invoke_native_checked(vise_natives_1021::SHUTDOWN_LOADING_SCREEN, sls);
        } else if (!dedicated_zombie_launch_ && native_is_loading_screen_active()) {
            active_load_detail_ = "Ожидание завершения экрана загрузки...";
            return;
        }

        // Freeze ped + start streaming sphere at target location (NO screen fade-out — avoids 1.0.2.1 fade lock!)
        frozen_ped_ = ped;
        vise_native_ctx_v1 fr{};
        fr.arg_count = 3;
        fr.args[0] = ped.lo;
        fr.args[1] = ped.hi;
        fr.args[2] = 1;
        invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, fr);
        ped_frozen_during_load_ = true;

        vise_native_ctx_v1 foc{};
        foc.arg_count = 4;
        foc.args[0] = pack_f32_pair(tx, ty);
        foc.args[1] = pack_f32_pair(std::max(tz, 50.0f), 0.0f);
        foc.args[2] = 0;
        foc.args[3] = 0;
        invoke_native_checked(vise_natives_1021::SET_FOCUS_POS_AND_VEL, foc);

        vise_native_ctx_v1 col{};
        col.arg_count = 2;
        col.args[0] = pack_f32_pair(tx, ty);
        col.args[1] = pack_f32_pair(tz, 0.0f);
        invoke_native_checked(vise_natives_1021::REQUEST_COLLISION, col);

        vise_native_ctx_v1 active_sc{};
        if (invoke_native_checked(vise_natives_1021::IS_LOAD_SCENE_ACTIVE, active_sc) &&
            active_sc.return_count >= 1 && active_sc.returns[0] != 0) {
            vise_native_ctx_v1 stop{};
            invoke_native_checked(vise_natives_1021::LOAD_SCENE_STOP, stop);
        }

        vise_native_ctx_v1 ls{};
        ls.arg_count = 4;
        ls.args[0] = pack_f32_pair(tx, ty);
        ls.args[1] = pack_f32_pair(std::max(tz, 50.0f), 0.0f);
        ls.args[2] = f32_to_cell(140.0f); // wide 140m streaming sphere so neighborhood + props finish loading cleanly
        ls.args[3] = 0;
        load_scene_started_ = invoke_native_checked(vise_natives_1021::LOAD_SCENE_START_SPHERE, ls) &&
                              ls.return_count >= 1 && ls.returns[0] != 0;

        // Pin target interior (e.g. Jason's Keys House MLO) if present
        vise_native_ctx_v1 gi{};
        gi.arg_count = 2;
        gi.args[0] = pack_f32_pair(tx, ty);
        gi.args[1] = pack_f32_pair(tz, 0.0f);
        if (invoke_native_checked(vise_natives_1021::GET_INTERIOR_AT_COORDS, gi) && gi.return_count >= 1) {
            const int32_t iid = static_cast<int32_t>(gi.returns[0] & 0xFFFFFFFFULL);
            if (native_is_valid_interior(iid)) {
                pinned_interior_id_ = iid;
                vise_native_ctx_v1 pin{};
                pin.arg_count = 1;
                pin.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(iid));
                invoke_native_checked(vise_natives_1021::PIN_INTERIOR_IN_MEMORY, pin);
            }
        }

        active_load_stage_ = LoadStage::StreamingWorldAndInterior;
        active_load_detail_ = "Подготовка геометрии, интерьера и коллизий...";
        return;
    }

    if (active_load_stage_ == LoadStage::StreamingWorldAndInterior) {
        suppress_campaign_tick();

        vise_native_ctx_v1 col{};
        col.arg_count = 2;
        col.args[0] = pack_f32_pair(tx, ty);
        col.args[1] = pack_f32_pair(tz, 0.0f);
        invoke_native_checked(vise_natives_1021::REQUEST_COLLISION, col);

        bool scene_ok = !load_scene_started_;
        if (load_scene_started_) {
            vise_native_ctx_v1 loaded{};
            scene_ok = invoke_native_checked(vise_natives_1021::IS_LOAD_SCENE_LOADED, loaded) &&
                       loaded.return_count >= 1 && loaded.returns[0] != 0;
        }
        bool interior_ok = true;
        if (pinned_interior_id_ != 0) {
            vise_native_ctx_v1 ir{};
            ir.arg_count = 1;
            ir.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(pinned_interior_id_));
            interior_ok = invoke_native_checked(vise_natives_1021::IS_INTERIOR_READY, ir) &&
                          ir.return_count >= 1 && ir.returns[0] != 0;
        }

        // Probe ground Z while streaming so outdoor/house coordinates always land on solid ground
        float probe_gz = tz;
        AlignedVec3 probe_norm{};
        vise_native_ctx_v1 gz{};
        gz.arg_count = 4;
        gz.args[0] = pack_f32_pair(tx, ty);
        gz.args[1] = pack_f32_pair(tz + 50.0f, 0.0f);
        gz.args[2] = reinterpret_cast<uint64_t>(&probe_gz);
        gz.args[3] = reinterpret_cast<uint64_t>(&probe_norm);
        const bool ground_ready = invoke_native_checked(vise_natives_1021::GET_GROUND_Z_AND_NORMAL, gz) &&
                                  gz.return_count >= 1 && gz.returns[0] != 0 && std::isfinite(probe_gz);

        if ((scene_ok && interior_ok && load_elapsed_sec_ >= 1.5 && (ground_ready || load_elapsed_sec_ >= 3.0)) ||
            load_elapsed_sec_ >= 9.5) {
            active_load_stage_ = LoadStage::PlacingCharacters;
            active_load_detail_ = "Подготовка персонажей...";
        }
        return;
    }

    if (active_load_stage_ == LoadStage::PlacingCharacters) {
        suppress_campaign_tick();

        // Switch to target protagonist if needed (Path A safe sync)
        (void)swap_to_protagonist_sync(target_hero);

        const EntityGuid active_ped = native_player_ped();
        if (!native_does_entity_exist(active_ped)) {
            active_load_stage_ = LoadStage::Failed;
            active_load_detail_ = "Не удалось получить активного персонажа после подготовки сцены";
            cleanup_active_load_resources();
            return;
        }

        // Apply active hero coords, heading, visibility, and health
        // IMPORTANT: NEVER ground-snap interior coordinates (tz+5m hits the house roof at z=10.34m instead of floor z=7.10m!)
        apply_character_state(active_ped, primary_target, !primary_target.in_interior);

        // Place partner hero (Lucia or Jason) at saved/house position and restore partner health
        const HeroId partner_hero = (target_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
        const CharacterSnapshot& partner_target = (partner_hero == HeroId::Jason) ? jason_target : lucia_target;
        const EntityGuid partner_ped = resolve_or_spawn_protagonist_ped(partner_hero, true);
        if (native_does_entity_exist(partner_ped) && !(partner_ped == active_ped)) {
            apply_character_state(partner_ped, partner_target, !partner_target.in_interior);
        }

        // Apply saved game clock (RE #L [PROVEN]: bTriggerSkipTimeEvent=false avoids firing story SKIP_TIME event!)
        const int32_t clamped_min = std::max(0, std::min(1439, target_time_min));
        vise_native_ctx_v1 clk{};
        clk.arg_count = 4;
        clk.args[0] = static_cast<uint64_t>(clamped_min / 60);
        clk.args[1] = static_cast<uint64_t>(clamped_min % 60);
        clk.args[2] = 0;
        clk.args[3] = 0; // bTriggerSkipTimeEvent = false!
        invoke_native_checked(vise_natives_1021::SET_CLOCK_TIME, clk);

        // Keep ped frozen through VerifyingReadiness until collisions at target are confirmed loaded!
        frozen_ped_ = active_ped;
        {
            vise_native_ctx_v1 fr{};
            fr.arg_count = 3;
            fr.args[0] = active_ped.lo;
            fr.args[1] = active_ped.hi;
            fr.args[2] = 1;
            invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, fr);
            ped_frozen_during_load_ = true;
        }
        {
            vise_native_ctx_v1 cf{};
            invoke_native_checked(vise_natives_1021::CLEAR_FOCUS, cf);
        }

        if (dedicated_zombie_launch_) {
            vise_native_ctx_v1 nls{};
            nls.arg_count = 1;
            nls.args[0] = 1;
            invoke_native_checked(vise_natives_1021::SET_NO_LOADING_SCREEN, nls);
            vise_native_ctx_v1 sls{};
            invoke_native_checked(vise_natives_1021::SHUTDOWN_LOADING_SCREEN, sls);
            clear_all_screen_fades("placing_chars");
        }

        vise_native_ctx_v1 cr{};
        invoke_native_checked(vise_natives_1021::DISPATCH_CAMERA_RESET, cr);

        load_settle_sec_ = 0.0;
        col_ready_settle_sec_ = 0.0;
        col_became_ready_ = false;
        active_load_stage_ = LoadStage::VerifyingReadiness;
        active_load_detail_ = "Прогрузка окружения и текстур...";
        return;
    }

    if (active_load_stage_ == LoadStage::VerifyingReadiness) {
        suppress_campaign_tick();
        load_settle_sec_ += dt_seconds;

        // Continuously request collision at target until HAS_COLLISION_LOADED_AROUND_ENTITY == 1
        vise_native_ctx_v1 col_req{};
        col_req.arg_count = 2;
        col_req.args[0] = pack_f32_pair(tx, ty);
        col_req.args[1] = pack_f32_pair(tz, 0.0f);
        invoke_native_checked(vise_natives_1021::REQUEST_COLLISION, col_req);

        if (load_settle_sec_ < 0.35) {
            return;
        }

        const EntityGuid active_ped = native_player_ped();
        float lx = 0.0f, ly = 0.0f, lz = 0.0f;
        const bool coords_ok = native_get_entity_coords(active_ped, lx, ly, lz);
        const bool alive_ok = native_does_entity_exist(active_ped) && !native_is_entity_dead(active_ped);
        const float dx = lx - tx;
        const float dy = ly - ty;
        const bool near_target = coords_ok && ((dx * dx + dy * dy) <= 25.0f * 25.0f);

        vise_native_ctx_v1 col_ok{};
        col_ok.arg_count = 2;
        col_ok.args[0] = active_ped.lo;
        col_ok.args[1] = active_ped.hi;
        const bool has_col = invoke_native_checked(vise_natives_1021::HAS_COLLISION_LOADED_AROUND_ENTITY, col_ok) &&
                             col_ok.return_count >= 1 && col_ok.returns[0] != 0;

        if (has_col) {
            if (!col_became_ready_) {
                col_became_ready_ = true;
                col_ready_settle_sec_ = 0.0;
            }
            col_ready_settle_sec_ += dt_seconds;
        }

        // Wait for collisions + 2.0s visual streaming settle behind the smooth curtain so objects/textures never pop in!
        const bool visual_settled = (col_became_ready_ && col_ready_settle_sec_ >= 2.0) || load_settle_sec_ >= 7.5;
        if (alive_ok && near_target && visual_settled) {
            cleanup_active_load_resources();
            if (dedicated_zombie_launch_) {
                clear_all_screen_fades("world_ready");
            }
            overlay_open_ = false;
            prev_player_dead_ = false;
            if (boot_cinema_is_running()) {
                // Full-screen Cinema Loading Slideshow handles the smooth layered fade-out straight into Key Lento!
                curtain_alpha_ = 0.0f;
                curtain_fading_out_ = false;
                boot_cinema_signal_world_ready(false);
            } else {
                curtain_fading_out_ = true; // smooth cinematic fade-in for in-game reloads!
            }
            active_load_stage_ = LoadStage::Ready;
            active_load_detail_ = "Мир готов";
            post_ready_diag_timer_sec_ = 2.0;
            write_adapter_log(
                "World verified READY at (" + std::to_string(lx) + ", " + std::to_string(ly) + ", " +
                std::to_string(lz) + ") col=" + (has_col ? "1" : "0") + " settle=" + std::to_string(col_ready_settle_sec_));
            log_visual_diagnostics("ready");
        } else if (load_settle_sec_ >= 10.0) {
            cleanup_active_load_resources();
            curtain_alpha_ = 0.0f;
            curtain_fading_out_ = false;
            boot_cinema_signal_world_ready(true);
            active_load_stage_ = LoadStage::Failed;
            active_load_detail_ = "Не подтверждено размещение героя или коллизии после загрузки";
            write_adapter_log("VerifyingReadiness FAILED: alive=" + std::to_string(alive_ok ? 1 : 0) +
                              " near=" + std::to_string(near_target ? 1 : 0));
        }
    }
}

void ViseGameAdapter::monitor_in_world_events() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld) {
        prev_player_dead_ = false;
        prev_game_paused_ = false;
        return;
    }

    suppress_story_threads();
    suppress_campaign_tick();

    // If any lingering boot/script fade reappeared while in ZombieMode world, clear it cleanly
    if (dedicated_zombie_launch_) {
        const uint64_t now_ms = GetTickCount64();
        if (now_ms - last_fade_clear_ms_ >= 500u) {
            vise_native_ctx_v1 fo{};
            const bool faded_out = invoke_native_checked(vise_natives_1021::IS_SCREEN_FADED_OUT, fo) &&
                                   fo.return_count >= 1 && fo.returns[0] != 0;
            if (faded_out || read_fade_mgr_category3_count() > 0) {
                clear_all_screen_fades("in_world_watchdog");
                vise_native_ctx_v1 sls{};
                invoke_native_checked(vise_natives_1021::SHUTDOWN_LOADING_SCREEN, sls);
            }
            // Restore player control if intro cutscene left control locked after ending
            if (!overlay_open_) {
                vise_native_ctx_v1 cs{};
                const bool in_cutscene = invoke_native_checked(vise_natives_1021::IS_CUTSCENE_PLAYING, cs) &&
                                         cs.return_count >= 1 && cs.returns[0] != 0;
                vise_native_ctx_v1 pc{};
                pc.arg_count = 1;
                pc.args[0] = 0;
                const bool ctrl_on = invoke_native_checked(vise_natives_1021::IS_PLAYER_CONTROL_ON, pc) &&
                                     pc.return_count >= 1 && pc.returns[0] != 0;
                if (!in_cutscene && !ctrl_on) {
                    vise_native_ctx_v1 sc{};
                    sc.arg_count = 3;
                    sc.args[0] = 0;
                    sc.args[1] = 1;
                    sc.args[2] = 0;
                    invoke_native_checked(vise_natives_1021::SET_PLAYER_CONTROL, sc);
                }
            }
            last_fade_clear_ms_ = now_ms;
        }
    }

    const EntityGuid ped = native_player_ped();
    // RE Report #R [PROVEN]: 4-layer vanilla death/hospital interception (IS_PED_DEAD_OR_DYING + IS_ENTITY_DEAD + Fade clear!)
    bool is_dead = false;
    if (native_does_entity_exist(ped)) {
        is_dead = native_is_entity_dead(ped);
        if (!is_dead) {
            vise_native_ctx_v1 dd{};
            dd.arg_count = 3;
            dd.args[0] = ped.lo; dd.args[1] = ped.hi; dd.args[2] = 1;
            is_dead = invoke_native_checked(vise_natives_1021::IS_PED_DEAD_OR_DYING, dd) &&
                      dd.return_count >= 1 && (dd.returns[0] & 0xFFULL) != 0;
        }
    }
    if (is_dead && !prev_player_dead_) {
        prev_player_dead_ = true;
        // Immediately prevent vanilla hospital respawn sequence by resurrecting + clearing tasks & fade before opening DeathPrompt!
        clear_all_screen_fades("death_intercept_re_r");
        vise_native_ctx_v1 rev{};
        rev.arg_count = 2;
        rev.args[0] = ped.lo; rev.args[1] = ped.hi;
        invoke_native_checked(vise_natives_1021::RESURRECT_PED, rev);
        vise_native_ctx_v1 frz{};
        frz.arg_count = 3;
        frz.args[0] = ped.lo; frz.args[1] = ped.hi; frz.args[2] = 1;
        invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, frz);
        write_adapter_log("Player death intercepted (RE #R hospital bypass) -> opening DeathPrompt for active slot.");
        fsm_->on_player_death();
        overlay_open_ = true;
        cursor_index_ = 0;
        return;
    }
    prev_player_dead_ = is_dead;

    const bool paused_now = (native_get_pause_state_flags() != 0);
    // When native VISE Pause Menu entry ('Зомби-режим') is registered, DO NOT hijack Esc/Pause automatically!
    // Let the player navigate GTA VI's native Pause Menu cleanly and click 'Зомби-режим' (or press [F6] in-world).
    if (!pause_menu_capable_ && paused_now && !prev_game_paused_ && !overlay_open_) {
        prev_game_paused_ = true;
        fsm_->open_pause();
        overlay_open_ = true;
        cursor_index_ = 0;
        write_adapter_log("Game pause detected (no native pause entry) -> opening ZombieMode PauseMenu.");
    } else if (!paused_now) {
        prev_game_paused_ = false;
        // If native Pause Menu was dismissed while our pause page was owned, cleanly close our sidebar too
        if (pause_page_owned_ && overlay_open_ && fsm_->state() == MenuState::PauseMenu) {
            fsm_->press_back();
            overlay_open_ = false;
            if (host_ && host_->set_pause_page_active && pause_handle_.id != 0) {
                host_->set_pause_page_active(host_->ctx, pause_handle_, 0);
            }
            pause_page_owned_ = false;
        }
    }
}

void ViseGameAdapter::on_tick(double dt_seconds) {
    std::lock_guard<std::recursive_mutex> fsm_lk(fsm_mu_);
    ++tick_count_;
    sync_boot_gate_selection();
    if (tick_count_ == 1) {
        write_adapter_log(
            "First VISE script tick received (mission_active=" +
            std::to_string(query_is_mission_active() ? 1 : 0) +
            ", loading=" + std::to_string(native_is_loading_screen_active() ? 1 : 0) +
            ", ped_valid=" + std::to_string(native_player_ped().valid() ? 1 : 0) + ").");
    }

    // Continuous Condition A integrity watch + warn user if they hit GTA VI's vanilla Save / Bed Save
    if (g_save_guard_armed.load(std::memory_order_acquire)) {
        const uint64_t writes_now = query_story_save_write_count();
        if (writes_now > save_write_baseline_) {
            save_guard_compromised_ = true;
            write_adapter_log("CRITICAL: campaign save write counter increased while SaveGuard armed! Halting writes.");
        }
        static uint64_t s_prev_blocked_saves = 0;
        const uint64_t blocked_now = g_blocked_plm_saves.load(std::memory_order_relaxed) +
                                     g_blocked_script_saves.load(std::memory_order_relaxed) +
                                     g_blocked_lowlevel_saves.load(std::memory_order_relaxed);
        if (blocked_now > s_prev_blocked_saves) {
            s_prev_blocked_saves = blocked_now;
            if (fsm_ && fsm_->state() == MenuState::InWorld) {
                write_adapter_log("SaveGuard intercepted vanilla GTA VI save attempt (total_blocked=" +
                                  std::to_string(blocked_now) + ").");
                if (!save_guard_warned_once_) {
                    save_guard_warned_once_ = true;
                    show_zombie_subtitle("SaveGuard активен — сюжетка защищена. Сохраняйте Зомби-DLC через [F6].", 3600);
                }
            }
        }
    }

    poll_xinput_gamepad();
    const bool had_ui_input = [&]() {
        std::lock_guard<std::mutex> lk(input_mu_);
        return !pending_inputs_.empty();
    }();
    try_dispatch_launcher_boot_action();
    process_ui_inputs();
    advance_world_load(dt_seconds);
    monitor_in_world_events();
    tick_zombie_outbreak(dt_seconds);

    // Smooth 1.2s cubic ease-out fade-in transition once world is fully loaded
    if (curtain_fading_out_ && curtain_alpha_ > 0.0f) {
        const float step = static_cast<float>(std::clamp(dt_seconds, 0.0, 0.1)) / 1.2f;
        curtain_alpha_ = std::max(0.0f, curtain_alpha_ - step);
        if (curtain_alpha_ <= 0.001f) {
            curtain_alpha_ = 0.0f;
            curtain_fading_out_ = false;
        }
    }

    if (post_ready_diag_timer_sec_ > 0.0) {
        post_ready_diag_timer_sec_ -= dt_seconds;
        if (post_ready_diag_timer_sec_ <= 0.0) {
            post_ready_diag_timer_sec_ = -1.0;
            log_visual_diagnostics("ready+2s");
        }
    }

    status_sync_accum_sec_ += dt_seconds;
    if (fsm_) {
        if (fsm_->state() == MenuState::Loading) {
            fsm_->poll_loading();
        } else if (had_ui_input || status_sync_accum_sec_ >= 1.0) {
            status_sync_accum_sec_ = 0.0;
            fsm_->sync_runtime_state();
        }
    }
    publish_hud_snapshot();
}

void ViseGameAdapter::publish_hud_snapshot() {
    if (!fsm_) return;
    HudRenderSnapshot s{};
    s.state = fsm_->state();
    s.overlay_visible = overlay_open_;
    s.entry_badge_visible = (!overlay_open_ && s.state == MenuState::MainMenu);
    s.diagnostic_visible = diagnostic_open_;
    s.cursor_index = cursor_index_;
    s.profile_id = fsm_->active_profile_id();
    s.discovered_profiles = last_discovered_profiles_;
    s.notice = pending_clean_exit_confirm_
                   ? "Мир сохранён. Выберите «Закрыть игру» для штатного выхода или «Назад»."
                   : fsm_->last_notice();
    s.safety = fsm_->runtime_status();
    s.slots = fsm_->cached_slots();
    s.can_continue = fsm_->can_continue();
    s.tick_count = tick_count_;
    s.blocked_plm_saves = g_blocked_plm_saves.load(std::memory_order_relaxed);
    s.blocked_script_saves = g_blocked_script_saves.load(std::memory_order_relaxed);
    if (fsm_->pending_load().has_value()) {
        s.load_stage = fsm_->pending_load()->stage;
        s.load_detail = active_load_detail_;
        s.is_loading_world = true;
        if (active_load_stage_ == LoadStage::SuppressingCampaign) s.load_progress = 0.24f;
        else if (active_load_stage_ == LoadStage::StreamingWorldAndInterior) s.load_progress = 0.56f;
        else if (active_load_stage_ == LoadStage::PlacingCharacters) s.load_progress = 0.78f;
        else if (active_load_stage_ == LoadStage::VerifyingReadiness) {
            s.load_progress = std::min(0.98f, 0.80f + static_cast<float>(col_ready_settle_sec_ / 2.2) * 0.18f);
        } else {
            s.load_progress = 1.0f;
        }
        if (boot_cinema_is_running()) {
            boot_cinema_set_loading_status(s.load_progress, s.load_detail);
        }
    }
    // Smooth cubic ease-out curve for the fade-in curtain
    const float lin = std::clamp(curtain_alpha_, 0.0f, 1.0f);
    s.curtain_alpha = lin * lin * (3.0f - 2.0f * lin);

    const HeroId cur_hero = (natives_capable_ &&
                             native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                ? HeroId::Lucia
                                : HeroId::Jason;
    s.zombie_stats = zombie_engine_.stats(cur_hero);
    s.bite_flash_alpha = bite_flash_alpha_;
    s.zombie_alert_text = zombie_alert_text_;
    s.zombie_alert_alpha = std::clamp(zombie_alert_timer_sec_, 0.0f, 1.0f);
    s.show_world_markers = show_world_markers_;
    s.show_infection_hud = show_infection_hud_;
    s.scorched_zombies = scorched_zombies_;
    s.city_blackout = city_blackout_;
    s.weather_preset = weather_preset_;
    s.test_panel_open = test_panel_open_ && !overlay_open_ && (s.state == MenuState::InWorld);
    s.test_panel_cursor = test_panel_cursor_;
    s.pool_ped_count = last_pool_ped_count_;
    s.nearby_living_npcs = last_nearby_living_npcs_;
    s.pending_spawns = static_cast<int>(pending_zombie_spawns_.size());
    s.interact_prompt = interact_prompt_text_;
    s.partner_status = partner_status_text_;
    s.pause_tab = pause_tab_;
    s.active_slot = fsm_->active_slot().value_or(0);
    s.clean_exit_confirm = pending_clean_exit_confirm_;
    s.active_hero_name = (cur_hero == HeroId::Lucia) ? "Люсия" : "Джейсон";
    s.in_vehicle = player_in_vehicle_hud_;
    s.veh_fuel_pct = player_veh_fuel_pct_;
    s.veh_engine_pct = player_veh_engine_pct_;
    s.fuel_cans = fuel_cans_;
    s.hero_armour_total = player_armour_total_;
    s.is_night_time = is_night_time_;
    s.clock_hour = clock_hour_;
    s.clock_min = clock_min_;
    s.survival_day = survival_day_;
    s.gps_target_label = gps_target_label_;
    s.safehouse_tier = safehouse_tier();
    s.world_prompts = world_prompts_;
    s.wheel_open = inventory_open_ && !overlay_open_ && (s.state == MenuState::InWorld);
    s.wheel_mode = wheel_mode_;
    s.wheel_selected = wheel_selected_;
    s.wheel_trunk_put_mode = wheel_trunk_put_mode_;
    s.wheel_title = wheel_title_;
    s.wheel_subtitle = wheel_subtitle_;
    s.wheel_status = inv_status_msg_;
    s.wheel_sectors = wheel_sectors_;
    s.show_3d_backpack = show_3d_backpack_;
    s.tab_opens_wheel = tab_opens_wheel_;
    const auto& ac = inventory_engine_.active_consumption();
    s.consume_active = ac.active;
    s.consume_progress = ac.progress();
    if (ac.active) {
        const ItemSpec sp = InventoryEngine::item_spec(ac.item_type);
        s.consume_label = std::string(sp.is_drink ? "Пьём: " : "Используем: ") + sp.name_ru;
    }
    if (natives_capable_) {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (native_get_entity_coords(native_player_ped(), px, py, pz)) {
            s.active_district = classify_district_1021(px, py);
        }
    }
    // RE Report #S §4.2 [PROVEN]: Throttle 3D->2D WORLD_TO_SCREEN marker refresh to 10 Hz (0.10s) for 60 FPS!
    marker_refresh_accum_sec_ += 0.0167;
    if (!show_world_markers_ || overlay_open_ || s.state != MenuState::InWorld) {
        cached_zombie_markers_.clear();
    } else if (marker_refresh_accum_sec_ >= 0.10) {
        marker_refresh_accum_sec_ = 0.0;
        collect_zombie_screen_markers(cached_zombie_markers_);
    }
    s.zombie_markers = cached_zombie_markers_;

    if (diagnostic_open_ && natives_capable_) {
        const EntityGuid ped = native_player_ped();
        float x = 0, y = 0, z = 0;
        if (native_get_entity_coords(ped, x, y, z)) {
            char buf[220]{};
            const uint32_t ch = native_get_player_character_hash();
            const char* who = (ch == vise_natives_1021::PERSCHAR_PLAYER_LUCIA) ? "Lucia" : "Jason";
            std::snprintf(buf, sizeof(buf), "%s | HP:%d | Z:%d Turn:%d Inf:%.0f%% Med:%d | %s",
                          who, native_get_entity_health(ped),
                          s.zombie_stats.active_zombies, s.zombie_stats.turning_npcs,
                          s.zombie_stats.active_hero_bite_pct, s.zombie_stats.medkits,
                          classify_district_1021(x, y).c_str());
            s.live_telemetry = buf;
        }
    }

    std::lock_guard<std::mutex> lk(hud_mu_);
    hud_snap_ = std::move(s);
}

void ViseGameAdapter::on_hud(const vise_draw_api_v1* draw) {
    if (!draw || !draw->draw_rect || !draw->draw_text) return;

    if (!first_hud_logged_.exchange(true, std::memory_order_acq_rel)) {
        write_adapter_log(
            "First VISE HUD frame rendered (ts=" + std::to_string(GetTickCount64()) +
            ", viewport=" + std::to_string(static_cast<int>(draw->viewport_width)) + "x" +
            std::to_string(static_cast<int>(draw->viewport_height)) + ").");
    }

    HudRenderSnapshot snap;
    {
        std::lock_guard<std::mutex> lk(hud_mu_);
        snap = hud_snap_;
    }

    const float vh = (draw->viewport_height > 200.0f) ? draw->viewport_height : 1080.0f;
    const float vw = (draw->viewport_width > 320.0f) ? draw->viewport_width : 1920.0f;
    const float sc = vh / 1024.0f;

    auto draw_str = [&](float x, float y, const std::string& text, float px, int weight,
                        float r, float g, float b, float a, int32_t align = VISE_TEXT_ALIGN_LEFT) {
        if (draw->size >= offsetof(vise_draw_api_v1, measure_text_px) + sizeof(void*) && draw->draw_text_px) {
            draw->draw_text_px(draw->ctx, x, y, make_view(text), std::max(12.0f, px), weight, r, g, b, a, align);
        } else {
            draw->draw_text(draw->ctx, x, y, make_view(text), std::max(0.8f, px / 20.0f), r, g, b, a, align);
        }
    };

    // 0. Full-screen smooth Rockstar-style artwork loading & cinematic fade-in curtain
    //    (used for in-game save loads / external launcher; initial VODKA launch uses BootCinema full-screen slideshow!)
    if (snap.curtain_alpha > 0.005f && !boot_cinema_is_running()) {
        draw->draw_rect(draw->ctx, 0.0f, 0.0f, vw, vh, 0.03f, 0.04f, 0.06f, snap.curtain_alpha, 0.0f);

        // VISE ABI 1.10 DX12 RGBA canvas loading slideshow (cross-fading GTA VI artwork slides!)
        const bool has_canvas_api =
            (draw->size >= offsetof(vise_draw_api_v1, destroy_canvas) + sizeof(void*)) &&
            draw->create_canvas && draw->update_canvas && draw->draw_canvas;
        if (has_canvas_api) {
            // REVIEW-01 P1-04 / P1-05 FIX: NEVER decode JPEGs synchronously on DX12 Present thread!
            start_hud_art_decode_async();
            if (!hud_art_uploaded_ && hud_art_ready_.load(std::memory_order_acquire)) {
                std::lock_guard<std::mutex> lk(hud_art_mu_);
                hud_art_uploaded_ = true;
                for (int i = 0; i < 4; ++i) {
                    auto& sl = hud_art_slots_[i];
                    if (!sl.rgba.empty() && sl.width > 0 && sl.height > 0) {
                        const uint32_t cid = draw->create_canvas(draw->ctx, sl.width, sl.height);
                        if (cid != 0 && draw->update_canvas(draw->ctx, cid, sl.rgba.data(), sl.rgba.size(), sl.width * 4u) == 0) {
                            sl.canvas_id = cid;
                        }
                        sl.rgba.clear();
                        sl.rgba.shrink_to_fit();
                    }
                }
            }
            uint32_t ready_slides[3]{};
            int slide_cnt = 0;
            for (int i = 1; i <= 3; ++i) {
                if (hud_art_slots_[i].canvas_id != 0) {
                    ready_slides[slide_cnt++] = hud_art_slots_[i].canvas_id;
                }
            }
            if (slide_cnt > 0) {
                const float t_sec = static_cast<float>(GetTickCount64() % 600000ULL) * 0.001f;
                const int idx = static_cast<int>(t_sec / 5.0f) % slide_cnt;
                const float frac = std::fmod(t_sec, 5.0f) / 5.0f;
                const float zoom = 1.03f + 0.05f * frac;
                const float dw = vw * zoom;
                const float dh = vh * zoom;
                const float ox = -(dw - vw) * (0.35f + 0.30f * frac);
                const float oy = -(dh - vh) * 0.5f;
                draw->draw_canvas(draw->ctx, ready_slides[idx],
                                  ox, oy, dw, dh, 1.0f, 1.0f, 1.0f, snap.curtain_alpha);
                if (draw->draw_rect_gradient) {
                    draw->draw_rect_gradient(draw->ctx, 0.0f, vh * 0.58f, vw, vh * 0.42f,
                                             0.02f, 0.03f, 0.05f, 0.0f,
                                             0.02f, 0.03f, 0.05f, 0.94f * snap.curtain_alpha,
                                             VISE_GRADIENT_VERTICAL);
                }
            }
        }

        if (snap.is_loading_world && snap.curtain_alpha > 0.35f) {
            const float a = snap.curtain_alpha;
            const float bar_w = 360.0f * sc;
            const float bar_h = 5.0f * sc;
            const float bx = vw - bar_w - 56.0f * sc;
            const float by = vh - 60.0f * sc;
            draw_str(56.0f * sc, by - 44.0f * sc, "GTA VI  •  ЗОМБИ-DLC (KEY LENTO)",
                     20.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.30f, 0.94f, 0.54f, a);
            draw_str(56.0f * sc, by - 16.0f * sc,
                     "СОВЕТ: Аптечка [H] полностью обнуляет зелёную шкалу укусов; [L] у двери запирает убежище.",
                     15.5f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.88f, 0.91f, 0.95f, a);
            draw_str(bx, by - 46.0f * sc, "ЗОМБИ-DLC", 24.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.96f, 0.96f, 0.98f, a);
            draw_str(bx, by - 22.0f * sc, snap.load_detail.empty() ? std::string("Загрузка мира...") : snap.load_detail,
                     15.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.84f, 0.90f, a);
            draw->draw_rect(draw->ctx, bx, by, bar_w, bar_h, 1.0f, 1.0f, 1.0f, 0.20f * a, 2.0f * sc);
            draw->draw_rect(draw->ctx, bx, by, bar_w * std::clamp(snap.load_progress, 0.08f, 1.0f), bar_h,
                            0.24f, 0.88f, 0.48f, 0.96f * a, 2.0f * sc);
        }
    }

    // 1. Always-visible native-matched main-menu entry badge when closed (no F8 required!)
    if (snap.entry_badge_visible && snap.curtain_alpha <= 0.05f) {
        const float bx = 32.0f * sc;
        const float by = vh - 118.0f * sc;
        const float bw = 390.0f * sc;
        const float bh = 74.0f * sc;
        draw->draw_rect(draw->ctx, bx, by, bw, bh, 32.0f / 255.0f, 32.0f / 255.0f, 44.0f / 255.0f, 0.90f, 6.0f * sc);
        if (draw->draw_rect_outline) {
            draw->draw_rect_outline(draw->ctx, bx, by, bw, bh, 0.88f, 0.25f, 0.25f, 0.92f, 6.0f * sc, 1.5f * sc);
        }
        draw_str(bx + 16.0f * sc, by + 12.0f * sc, "ЗОМБИ-РЕЖИМ", 24.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.98f, 0.98f, 1.0f, 1.0f);
        draw_str(bx + 16.0f * sc, by + 44.0f * sc, "Нажмите [Z] или [LB+RB] (также в меню паузы)", 16.0f * sc,
                 VISE_TEXT_WEIGHT_REGULAR, 0.80f, 0.82f, 0.88f, 0.95f);
    }

    // 1b. Live v0.1.0 Zombie Survival HUD (3D overhead markers + green bite meter + medkit/noise pill + bite flash)
    if (snap.state == MenuState::InWorld && !snap.overlay_visible && snap.curtain_alpha <= 0.10f) {
        // 3D->2D overhead status badges above nearby zombies, feasting horde, downed corpses & survivors
        for (const auto& m : snap.zombie_markers) {
            const float mx = m.sx * vw;
            const float my = m.sy * vh;
            if (m.stage == PedInfectionStage::BittenTurning) {
                const float mw = 166.0f * sc;
                const float mh = 34.0f * sc;
                const float bx = mx - mw * 0.5f;
                const float by = my - mh;
                const float p = std::clamp(m.progress, 0.0f, 1.0f);
                draw->draw_rect(draw->ctx, bx, by, mw, mh, 0.05f, 0.10f + 0.12f * p, 0.22f + 0.30f * p, 0.86f, 4.0f * sc);
                char txt[48]{};
                std::snprintf(txt, sizeof(txt), "ПОВАЛЕН • %dс", m.remaining_sec);
                draw_str(mx, by + 4.0f * sc, txt, 13.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                         0.55f, 0.86f, 1.0f, 1.0f, VISE_TEXT_ALIGN_CENTER);
                draw->draw_rect(draw->ctx, bx + 8.0f * sc, by + 23.0f * sc, mw - 16.0f * sc, 5.0f * sc,
                                0.08f, 0.12f, 0.20f, 0.90f, 2.0f * sc);
                draw->draw_rect(draw->ctx, bx + 8.0f * sc, by + 23.0f * sc, (mw - 16.0f * sc) * p, 5.0f * sc,
                                0.25f, 0.72f, 1.0f, 0.98f, 2.0f * sc);
            } else if (m.stage == PedInfectionStage::WoundedSurvivor || m.stage == PedInfectionStage::Healthy) {
                char txt[48]{};
                if (m.stage == PedInfectionStage::WoundedSurvivor) {
                    std::snprintf(txt, sizeof(txt), "ВЫЖИВШИЙ (%d/%d ук.)", m.bites_taken, m.bites_needed);
                } else {
                    std::snprintf(txt, sizeof(txt), "ВЫЖИВШИЙ");
                }
                const float mw = (m.stage == PedInfectionStage::WoundedSurvivor ? 168.0f : 104.0f) * sc;
                const float mh = 22.0f * sc;
                const float bx = mx - mw * 0.5f;
                const float by = my - mh;
                draw->draw_rect(draw->ctx, bx, by, mw, mh, 0.06f, 0.09f, 0.14f, 0.80f, 4.0f * sc);
                draw_str(mx, by + 3.0f * sc, txt, 12.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD,
                         0.52f, 0.82f, 1.0f, 0.95f, VISE_TEXT_ALIGN_CENTER);
            } else {
                const char* base_lbl = (m.tier == ZombieTier::Heavy)    ? "ТЯЖЁЛЫЙ"
                                     : (m.tier == ZombieTier::Sprinter) ? "БЕГУНОК"
                                     : (m.tier == ZombieTier::Fast)     ? "БЫСТРЫЙ"
                                                                        : "ОБЫЧНЫЙ";
                std::string lbl = (m.ai_state == ZombieAiState::Feasting)
                                      ? (std::string(base_lbl) + " • ЕСТ ТРУП")
                                      : (std::string("ЗОМБИ • ") + base_lbl);
                const float mw = (m.ai_state == ZombieAiState::Feasting ? 186.0f : 148.0f) * sc;
                const float mh = 22.0f * sc;
                const float bx = mx - mw * 0.5f;
                const float by = my - mh;
                const float r = (m.tier == ZombieTier::Heavy) ? 0.92f
                              : (m.tier == ZombieTier::Sprinter ? 0.96f
                              : (m.tier == ZombieTier::Fast ? 0.78f : 0.24f));
                const float g = (m.tier == ZombieTier::Heavy) ? 0.24f
                              : (m.tier == ZombieTier::Sprinter ? 0.62f
                              : (m.tier == ZombieTier::Fast ? 0.94f : 0.84f));
                const float b = (m.tier == ZombieTier::Heavy) ? 0.36f : 0.28f;
                draw->draw_rect(draw->ctx, bx, by, mw, mh, 0.06f, 0.08f, 0.08f, 0.82f, 4.0f * sc);
                if (draw->draw_rect_outline) {
                    draw->draw_rect_outline(draw->ctx, bx, by, mw, mh, r, g, b, 0.92f, 4.0f * sc, 1.2f * sc);
                }
                draw_str(mx, by + 3.0f * sc, lbl, 12.0f * sc, VISE_TEXT_WEIGHT_BOLD, r, g, b, 1.0f, VISE_TEXT_ALIGN_CENTER);
            }
        }

        // Brief bite screen-edge warning vignette when bitten
        if (snap.bite_flash_alpha > 0.01f) {
            const float a = snap.bite_flash_alpha * 0.28f;
            const float t = 18.0f * sc;
            draw->draw_rect(draw->ctx, 0.0f, 0.0f, vw, t, 0.18f, 0.85f, 0.30f, a, 0.0f);
            draw->draw_rect(draw->ctx, 0.0f, vh - t, vw, t, 0.18f, 0.85f, 0.30f, a, 0.0f);
            draw->draw_rect(draw->ctx, 0.0f, 0.0f, t, vh, 0.18f, 0.85f, 0.30f, a, 0.0f);
            draw->draw_rect(draw->ctx, vw - t, 0.0f, t, vh, 0.18f, 0.85f, 0.30f, a, 0.0f);
        }

        // Green Bite Meter (appears whenever hero is infected > 0% and Infection HUD is enabled)
        const float inf_pct = std::clamp(snap.zombie_stats.active_hero_bite_pct, 0.0f, 100.0f);
        if (snap.show_infection_hud && inf_pct > 0.01f) {
            const float bx = 32.0f * sc;
            const float bw = 310.0f * sc;
            const float bh = 66.0f * sc;
            const float by = vh - 295.0f * sc;
            draw->draw_rect(draw->ctx, bx, by, bw, bh, 0.06f, 0.09f, 0.07f, 0.88f, 6.0f * sc);
            if (draw->draw_rect_outline) {
                const bool critical = (inf_pct >= 70.0f);
                draw->draw_rect_outline(draw->ctx, bx, by, bw, bh,
                                        critical ? 0.95f : 0.22f, critical ? 0.32f : 0.86f,
                                        critical ? 0.20f : 0.34f, 0.95f, 6.0f * sc, 1.8f * sc);
            }
            char lbl[64]{};
            std::snprintf(lbl, sizeof(lbl), "ЗАРАЖЕНИЕ (УКУСЫ): %.0f%%", inf_pct);
            draw_str(bx + 14.0f * sc, by + 10.0f * sc, lbl, 16.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                     0.42f, 0.96f, 0.48f, 1.0f);

            const float bar_x = bx + 14.0f * sc;
            const float bar_y = by + 35.0f * sc;
            const float bar_w = bw - 28.0f * sc;
            const float bar_h = 10.0f * sc;
            draw->draw_rect(draw->ctx, bar_x, bar_y, bar_w, bar_h, 0.15f, 0.22f, 0.17f, 0.90f, 3.0f * sc);
            draw->draw_rect(draw->ctx, bar_x, bar_y, bar_w * (inf_pct / 100.0f), bar_h,
                            0.18f, 0.88f, 0.32f, 0.98f, 3.0f * sc);
            draw_str(bx + 14.0f * sc, by + 48.0f * sc,
                     "[H] Аптечка — полностью обнуляет шкалу (" + std::to_string(snap.zombie_stats.medkits) + ")",
                     12.5f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.82f, 0.90f, 0.84f, 0.92f);
        }

        // Compact survival status pill (bottom-right: Medkits, Cans, Day/Night Clock, Armour, Noise, Partner & GPS)
        if (snap.show_infection_hud) {
            const float pw = 356.0f * sc;
            const float ph = snap.gps_target_label.empty() ? (74.0f * sc) : (94.0f * sc);
            const float px = vw - pw - 28.0f * sc;
            const float py = vh - ph - 28.0f * sc;
            draw->draw_rect(draw->ctx, px, py, pw, ph, 0.07f, 0.09f, 0.12f, 0.85f, 6.0f * sc);
            if (snap.is_night_time && draw->draw_rect_outline) {
                draw->draw_rect_outline(draw->ctx, px, py, pw, ph, 0.92f, 0.24f, 0.28f, 0.78f, 6.0f * sc, 1.3f * sc);
            }
            char day_hdr[128]{};
            if (snap.safehouse_tier > 0) {
                std::snprintf(day_hdr, sizeof(day_hdr), "%s %d • %02d:%02d • Дом:T%d • %s",
                              snap.is_night_time ? "НОЧЬ" : "ДЕНЬ",
                              snap.survival_day, snap.clock_hour, snap.clock_min, snap.safehouse_tier,
                              snap.active_district.empty() ? "Key Lento" : snap.active_district.c_str());
            } else {
                std::snprintf(day_hdr, sizeof(day_hdr), "%s %d  •  %02d:%02d  •  %s",
                              snap.is_night_time ? "НОЧЬ (ОПАСНО)" : "ДЕНЬ",
                              snap.survival_day, snap.clock_hour, snap.clock_min,
                              snap.active_district.empty() ? "Key Lento" : snap.active_district.c_str());
            }
            draw_str(px + 12.0f * sc, py + 7.0f * sc, day_hdr, 12.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                     snap.is_night_time ? 0.98f : 0.94f,
                     snap.is_night_time ? 0.36f : 0.86f,
                     snap.is_night_time ? 0.36f : 0.56f, 0.98f);

            char stbuf[128]{};
            if (snap.hero_armour_total > 1.0f) {
                std::snprintf(stbuf, sizeof(stbuf), "Апт:%d [H] • Кан:%d [R] • Броня:%.0f • З:%d",
                              snap.zombie_stats.medkits, snap.fuel_cans, snap.hero_armour_total, snap.zombie_stats.active_zombies);
            } else {
                std::snprintf(stbuf, sizeof(stbuf), "Аптечки:%d [H] • Канистры:%d [R] • Зомби:%d",
                              snap.zombie_stats.medkits, snap.fuel_cans, snap.zombie_stats.active_zombies);
            }
            draw_str(px + 12.0f * sc, py + 26.0f * sc, stbuf, 14.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD,
                     0.92f, 0.95f, 0.98f, 0.96f);

            // Subtle noise bar + partner/controls hint
            const float nx = px + 12.0f * sc;
            const float ny = py + 52.0f * sc;
            const float nw = 78.0f * sc;
            const float nh = 6.0f * sc;
            draw->draw_rect(draw->ctx, nx, ny, nw, nh, 1.0f, 1.0f, 1.0f, 0.16f, 2.0f * sc);
            const float nl = std::clamp(snap.zombie_stats.player_noise_level, 0.05f, 1.0f);
            draw->draw_rect(draw->ctx, nx, ny, nw * nl, nh,
                            nl > 0.7f ? 0.95f : 0.85f, nl > 0.7f ? 0.35f : 0.78f, 0.30f, 0.92f, 2.0f * sc);
            draw_str(nx + nw + 10.0f * sc, py + 47.0f * sc,
                     snap.partner_status.empty()
                         ? std::string("[I] Колесо • [U] Стройка • [F6]")
                         : (snap.partner_status + " • [I] • [U]"),
                     12.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.68f, 0.82f, 0.78f, 0.92f);

            if (!snap.gps_target_label.empty()) {
                draw_str(px + 12.0f * sc, py + 69.0f * sc, "GPS [G]: " + snap.gps_target_label,
                         12.5f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.42f, 0.96f, 0.62f, 0.96f);
            }

            // Live Vehicle Fuel & Engine Health bar (RE #J [PROVEN]) when inside a car!
            if (snap.in_vehicle && snap.veh_fuel_pct >= 0.0f) {
                const float fw = 248.0f * sc;
                const float fh = 54.0f * sc;
                const float fx = px - fw - 14.0f * sc;
                const float fy = vh - fh - 28.0f * sc;
                const bool low_f = (snap.veh_fuel_pct <= 20.0f);
                draw->draw_rect(draw->ctx, fx, fy, fw, fh, 0.07f, 0.09f, 0.12f, 0.86f, 6.0f * sc);
                if (low_f && draw->draw_rect_outline) {
                    draw->draw_rect_outline(draw->ctx, fx, fy, fw, fh, 0.96f, 0.34f, 0.22f, 0.95f, 6.0f * sc, 1.5f * sc);
                }
                char ftxt[80]{};
                std::snprintf(ftxt, sizeof(ftxt), "БАК: %.0f%%   •   ДВИГ: %.0f%%",
                              snap.veh_fuel_pct, snap.veh_engine_pct);
                draw_str(fx + 12.0f * sc, fy + 8.0f * sc, ftxt, 13.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                         low_f ? 0.98f : 0.92f, low_f ? 0.42f : 0.94f, low_f ? 0.30f : 0.96f, 1.0f);
                const float bbx = fx + 12.0f * sc;
                const float bby = fy + 31.0f * sc;
                const float bbw = fw - 24.0f * sc;
                draw->draw_rect(draw->ctx, bbx, bby, bbw, 7.0f * sc, 1.0f, 1.0f, 1.0f, 0.16f, 3.0f * sc);
                draw->draw_rect(draw->ctx, bbx, bby, bbw * std::clamp(snap.veh_fuel_pct / 100.0f, 0.0f, 1.0f), 7.0f * sc,
                                low_f ? 0.95f : 0.96f, low_f ? 0.28f : 0.74f, low_f ? 0.20f : 0.22f, 0.98f, 3.0f * sc);
                draw_str(fx + 12.0f * sc, fy + 40.0f * sc, "[R] Заправить и починить", 11.0f * sc,
                         VISE_TEXT_WEIGHT_REGULAR, 0.68f, 0.76f, 0.84f, 0.90f);
            }
        }

        // R04 Interruptible Food / Meds consumption progress bar (bottom-center)
        if (snap.consume_active) {
            const float cw = 390.0f * sc;
            const float ch = 54.0f * sc;
            const float cx = (vw - cw) * 0.5f;
            const float cy = vh - 196.0f * sc;
            draw->draw_rect(draw->ctx, cx, cy, cw, ch, 0.06f, 0.10f, 0.08f, 0.92f, 7.0f * sc);
            if (draw->draw_rect_outline) {
                draw->draw_rect_outline(draw->ctx, cx, cy, cw, ch, 0.34f, 0.96f, 0.58f, 0.95f, 7.0f * sc, 1.5f * sc);
            }
            char cbuf[128]{};
            std::snprintf(cbuf, sizeof(cbuf), "%s  (%d%%)", snap.consume_label.c_str(),
                          static_cast<int>(snap.consume_progress * 100.0f));
            draw_str(vw * 0.5f, cy + 8.0f * sc, cbuf, 14.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                     0.90f, 0.99f, 0.93f, 1.0f, VISE_TEXT_ALIGN_CENTER);
            const float bx = cx + 16.0f * sc;
            const float by = cy + 31.0f * sc;
            const float bw = cw - 32.0f * sc;
            draw->draw_rect(draw->ctx, bx, by, bw, 7.0f * sc, 1.0f, 1.0f, 1.0f, 0.16f, 3.0f * sc);
            draw->draw_rect(draw->ctx, bx, by, bw * std::clamp(snap.consume_progress, 0.0f, 1.0f), 7.0f * sc,
                            0.26f, 0.92f, 0.50f, 0.98f, 3.0f * sc);
            draw_str(vw * 0.5f, cy + 40.0f * sc, "Движение или удар отменит без потери предмета",
                     11.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.72f, 0.84f, 0.78f, 0.92f, VISE_TEXT_ALIGN_CENTER);
        }

        // v0.3.0 Native GTA VI 3D On-Object Key Icons ([E] / [I] / [N] projected directly onto objects — ZERO bottom bars!)
        if (!snap.wheel_open && !snap.world_prompts.empty()) {
            for (const auto& wp : snap.world_prompts) {
                const float px = std::clamp(wp.sx * vw, 86.0f * sc, vw - 220.0f * sc);
                const float py = std::clamp(wp.sy * vh, 64.0f * sc, vh - 86.0f * sc);
                const float cap = 28.0f * sc;
                const float bx = px - cap * 0.5f;
                const float by = py - cap * 0.5f;

                // Crisp GTA VI keycap square directly on the 3D world object
                draw->draw_rect(draw->ctx, bx, by, cap, cap,
                                wp.ready ? 0.96f : 0.14f, wp.ready ? 0.98f : 0.16f, wp.ready ? 0.97f : 0.20f,
                                wp.ready ? 0.96f : 0.82f, 5.0f * sc);
                if (draw->draw_rect_outline) {
                    draw->draw_rect_outline(draw->ctx, bx, by, cap, cap,
                                            wp.ready ? 0.22f : 0.55f, wp.ready ? 0.92f : 0.60f, wp.ready ? 0.50f : 0.66f,
                                            wp.ready ? 0.98f : 0.60f, 5.0f * sc, 1.8f * sc);
                }
                draw_str(px, by + 5.0f * sc, wp.key_cap, 15.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                         wp.ready ? 0.05f : 0.88f, wp.ready ? 0.07f : 0.90f, wp.ready ? 0.07f : 0.94f,
                         1.0f, VISE_TEXT_ALIGN_CENTER);

                // Compact translucent label pill docked tightly beside the keycap
                if (!wp.label.empty()) {
                    const float lbl_w = std::clamp(static_cast<float>(wp.label.size()) * 6.8f * sc + 18.0f * sc,
                                                   84.0f * sc, 236.0f * sc);
                    const float lx = bx + cap + 5.0f * sc;
                    const float ly = by + 1.0f * sc;
                    const float lh = cap - 2.0f * sc;
                    draw->draw_rect(draw->ctx, lx, ly, lbl_w, lh, 0.05f, 0.07f, 0.09f, wp.ready ? 0.86f : 0.68f, 4.0f * sc);
                    if (wp.ready) {
                        draw->draw_rect(draw->ctx, lx, ly + 3.0f * sc, 3.0f * sc, lh - 6.0f * sc,
                                        0.24f, 0.94f, 0.52f, 0.96f, 1.5f * sc);
                    }
                    draw_str(lx + 9.0f * sc, ly + 5.0f * sc, wp.label, 12.5f * sc, VISE_TEXT_WEIGHT_SEMIBOLD,
                             wp.ready ? 0.94f : 0.72f, wp.ready ? 0.97f : 0.76f, wp.ready ? 0.96f : 0.82f, 0.98f);
                }
            }
        }

        // v0.3.0 GTA VI Radial TAB Wheel (КАРМАНЫ / СУМКА / ПИЩА И МЕД / СТРОИТЕЛЬСТВО / БАГАЖНИК / СКЛАД)
        if (snap.wheel_open) {
            const float cx = vw * 0.5f;
            const float cy = vh * 0.52f;
            const float radius = 248.0f * sc;
            const float sec_w = 156.0f * sc;
            const float sec_h = 68.0f * sc;
            const float hub_w = 278.0f * sc;
            const float hub_h = 158.0f * sc;

            // Subtle dark radial dim across viewport
            draw->draw_rect(draw->ctx, 0.0f, 0.0f, vw, vh, 0.02f, 0.03f, 0.04f, 0.44f, 0.0f);

            // Top Wheel Tab Strip (for main 3 tabs) OR contextual sub-wheel pill (InsideBag / VehicleTrunk / Stash)
            const float tab_y = cy - radius - 96.0f * sc;
            const bool is_main_tabs = (snap.wheel_mode == HudRenderSnapshot::WheelMode::Pockets ||
                                       snap.wheel_mode == HudRenderSnapshot::WheelMode::FoodMeds ||
                                       snap.wheel_mode == HudRenderSnapshot::WheelMode::Build);
            if (is_main_tabs) {
                static constexpr const char* kWheelTabs[3] = {"КАРМАНЫ", "ПИЩА И МЕД", "СТРОИТЕЛЬСТВО"};
                const float tw = 178.0f * sc;
                const float th = 34.0f * sc;
                const float gap = 8.0f * sc;
                const float total_w = 3.0f * tw + 2.0f * gap;
                const float tx0 = cx - total_w * 0.5f;
                const int active_tab = static_cast<int>(snap.wheel_mode);
                for (int ti = 0; ti < 3; ++ti) {
                    const float tx = tx0 + static_cast<float>(ti) * (tw + gap);
                    const bool act = (ti == active_tab);
                    draw->draw_rect(draw->ctx, tx, tab_y, tw, th,
                                    act ? 0.96f : 0.08f, act ? 0.99f : 0.10f, act ? 0.97f : 0.14f,
                                    act ? 0.96f : 0.84f, 5.0f * sc);
                    if (act) {
                        draw->draw_rect(draw->ctx, tx, tab_y + th - 3.5f * sc, tw, 3.5f * sc,
                                        0.22f, 0.94f, 0.50f, 1.0f, 0.0f);
                    }
                    draw_str(tx + tw * 0.5f, tab_y + 8.0f * sc, kWheelTabs[ti], 14.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                             act ? 0.06f : 0.80f, act ? 0.08f : 0.84f, act ? 0.08f : 0.88f, 1.0f, VISE_TEXT_ALIGN_CENTER);
                }
                draw_str(tx0 - 14.0f * sc, tab_y + 9.0f * sc, "[Q]", 13.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                         0.62f, 0.72f, 0.78f, 0.92f, VISE_TEXT_ALIGN_RIGHT);
                draw_str(tx0 + total_w + 14.0f * sc, tab_y + 9.0f * sc, "[E]", 13.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                         0.62f, 0.72f, 0.78f, 0.92f, VISE_TEXT_ALIGN_LEFT);
            } else {
                const float pw = 420.0f * sc;
                const float ph = 36.0f * sc;
                draw->draw_rect(draw->ctx, cx - pw * 0.5f, tab_y, pw, ph, 0.07f, 0.12f, 0.10f, 0.92f, 6.0f * sc);
                if (draw->draw_rect_outline) {
                    draw->draw_rect_outline(draw->ctx, cx - pw * 0.5f, tab_y, pw, ph,
                                            0.26f, 0.94f, 0.54f, 0.90f, 6.0f * sc, 1.5f * sc);
                }
                std::string hdr = snap.wheel_title;
                if (snap.wheel_mode == HudRenderSnapshot::WheelMode::VehicleTrunk) {
                    hdr += snap.wheel_trunk_put_mode ? "  •  [T] Положить в багажник" : "  •  [T] Забрать из багажника";
                } else {
                    hdr += "  •  [Esc] Назад в карманы";
                }
                draw_str(cx, tab_y + 9.0f * sc, hdr, 14.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                         0.46f, 0.98f, 0.64f, 1.0f, VISE_TEXT_ALIGN_CENTER);
            }

            // Radial pointer line from center hub to currently selected sector
            const int sel_idx = std::clamp(snap.wheel_selected, 0, 7);
            if (draw->draw_line) {
                const float sel_ang = static_cast<float>(sel_idx) * (2.0f * kPi / 8.0f);
                const float lx = cx + std::sin(sel_ang) * (radius - 36.0f * sc);
                const float ly = cy - std::cos(sel_ang) * (radius - 36.0f * sc);
                draw->draw_line(draw->ctx, cx, cy, lx, ly, 0.30f, 0.96f, 0.56f, 0.55f, 2.5f * sc);
            }

            // 8 Radial Sectors arranged clockwise starting at 12 o'clock
            for (int i = 0; i < 8; ++i) {
                const auto& sec = snap.wheel_sectors[static_cast<size_t>(i)];
                const float ang = static_cast<float>(i) * (2.0f * kPi / 8.0f);
                const float sx = cx + std::sin(ang) * radius - sec_w * 0.5f;
                const float sy = cy - std::cos(ang) * radius - sec_h * 0.5f;
                const bool sel = (i == sel_idx);

                const float bg_r = sel ? 0.95f : (sec.accent ? 0.08f : 0.07f);
                const float bg_g = sel ? 0.98f : (sec.accent ? 0.16f : 0.09f);
                const float bg_b = sel ? 0.97f : (sec.accent ? 0.13f : 0.13f);
                const float bg_a = sel ? 0.97f : (sec.filled ? 0.90f : 0.62f);
                draw->draw_rect(draw->ctx, sx, sy, sec_w, sec_h, bg_r, bg_g, bg_b, bg_a, 8.0f * sc);
                if (draw->draw_rect_outline) {
                    const float or_ = sel ? 0.22f : (sec.accent ? 0.30f : 0.42f);
                    const float og_ = sel ? 0.94f : (sec.accent ? 0.88f : 0.48f);
                    const float ob_ = sel ? 0.52f : (sec.accent ? 0.56f : 0.58f);
                    const float oa_ = sel ? 1.00f : (sec.filled ? 0.65f : 0.26f);
                    draw->draw_rect_outline(draw->ctx, sx, sy, sec_w, sec_h, or_, og_, ob_, oa_,
                                            8.0f * sc, sel ? 2.4f * sc : 1.2f * sc);
                }

                // Slot index badge (1..8)
                char idx_buf[4]{};
                std::snprintf(idx_buf, sizeof(idx_buf), "%d", i + 1);
                draw->draw_rect(draw->ctx, sx + 7.0f * sc, sy + 7.0f * sc, 20.0f * sc, 20.0f * sc,
                                sel ? 0.08f : 0.15f, sel ? 0.14f : 0.18f, sel ? 0.11f : 0.24f, 0.92f, 4.0f * sc);
                draw_str(sx + 17.0f * sc, sy + 9.0f * sc, idx_buf, 11.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                         sel ? 0.44f : 0.72f, sel ? 0.98f : 0.80f, sel ? 0.62f : 0.88f, 1.0f, VISE_TEXT_ALIGN_CENTER);

                // Count / Cost pill on top-right
                if (!sec.count_str.empty()) {
                    draw_str(sx + sec_w - 9.0f * sc, sy + 9.0f * sc, sec.count_str, 12.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                             sec.available ? (sel ? 0.08f : 0.42f) : (sel ? 0.72f : 0.94f),
                             sec.available ? (sel ? 0.48f : 0.96f) : (sel ? 0.20f : 0.44f),
                             sec.available ? (sel ? 0.26f : 0.60f) : (sel ? 0.18f : 0.36f),
                             1.0f, VISE_TEXT_ALIGN_RIGHT);
                }

                // Sector title
                const float txt_a = sec.filled ? (sec.available ? 1.0f : 0.62f) : 0.42f;
                draw_str(sx + sec_w * 0.5f, sy + 35.0f * sc, sec.filled ? sec.title : "—", 14.5f * sc,
                         (sel || sec.accent) ? VISE_TEXT_WEIGHT_BOLD : VISE_TEXT_WEIGHT_SEMIBOLD,
                         sel ? 0.05f : 0.94f, sel ? 0.08f : 0.96f, sel ? 0.08f : 0.98f, txt_a, VISE_TEXT_ALIGN_CENTER);
            }

            // Center Hub Info Panel
            const float hx = cx - hub_w * 0.5f;
            const float hy = cy - hub_h * 0.5f;
            draw->draw_rect(draw->ctx, hx, hy, hub_w, hub_h, 0.05f, 0.07f, 0.10f, 0.94f, 12.0f * sc);
            if (draw->draw_rect_outline) {
                draw->draw_rect_outline(draw->ctx, hx, hy, hub_w, hub_h, 0.26f, 0.92f, 0.54f, 0.85f, 12.0f * sc, 1.8f * sc);
            }
            const auto& cur = snap.wheel_sectors[static_cast<size_t>(sel_idx)];
            draw_str(cx, hy + 12.0f * sc, snap.wheel_title, 12.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                     0.44f, 0.96f, 0.62f, 0.96f, VISE_TEXT_ALIGN_CENTER);
            draw_str(cx, hy + 30.0f * sc, snap.wheel_subtitle, 11.5f * sc, VISE_TEXT_WEIGHT_REGULAR,
                     0.66f, 0.76f, 0.84f, 0.90f, VISE_TEXT_ALIGN_CENTER);
            draw->draw_rect(draw->ctx, hx + 18.0f * sc, hy + 50.0f * sc, hub_w - 36.0f * sc, 1.2f * sc,
                            1.0f, 1.0f, 1.0f, 0.16f, 0.0f);
            draw_str(cx, hy + 59.0f * sc, cur.filled ? cur.full_name : "Свободная ячейка", 16.0f * sc,
                     VISE_TEXT_WEIGHT_BOLD, 0.96f, 0.98f, 1.0f, 1.0f, VISE_TEXT_ALIGN_CENTER);
            if (!cur.desc.empty()) {
                draw_str(cx, hy + 84.0f * sc, cur.desc, 12.0f * sc, VISE_TEXT_WEIGHT_REGULAR,
                         0.76f, 0.84f, 0.90f, 0.94f, VISE_TEXT_ALIGN_CENTER);
            }
            if (!snap.wheel_status.empty()) {
                draw_str(cx, hy + 114.0f * sc, snap.wheel_status, 12.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                         0.44f, 0.98f, 0.62f, 0.98f, VISE_TEXT_ALIGN_CENTER);
            } else {
                draw_str(cx, hy + 118.0f * sc,
                         "[Enter] Выбрать  •  [T] Переложить  •  [X] Бросить сумку",
                         11.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.62f, 0.70f, 0.78f, 0.92f, VISE_TEXT_ALIGN_CENTER);
            }

            // Compact bottom legend strip beneath the wheel
            const float leg_y = cy + radius + 54.0f * sc;
            draw_str(cx, leg_y,
                     "Мышь / [1-8] Сектор  •  [Q / E] Вкладка  •  [Enter] Исп. / Открыть  •  [T] Сумка<->Карманы  •  [P] Напарнику  •  [I / Esc] Закрыть",
                     12.5f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.78f, 0.84f, 0.90f, 0.94f, VISE_TEXT_ALIGN_CENTER);
        }

        // Interactive [F5] Zombie Test Panel (right side — keeps street view completely clear!)
        if (snap.test_panel_open) {
            static constexpr const char* kTestItems[11] = {
                "1. Спавн зомби — Обычный (еле плетётся)",
                "2. Спавн зомби — Быстрый (бегает)",
                "3. Спавн зомби — Бегунок (спринт!)",
                "4. Спавн зомби — Тяжёлый (огромный, 2 в голову)",
                "5. Спавн мирного выжившего (пистолет / бита)",
                "6. Повалить NPC перед собой (едят труп -> 15с)",
                "7. Тест укуса по герою (+24% шкалы и -15 HP)",
                "8. Использовать аптечку (обнулить шкалу до 0%)",
                "9. Выдать +3 аптечки",
                "10. Тест шума (выстрел 85 м — привлечь орду)",
                "11. Сбросить заражение и очистить список",
            };
            const float tw = 490.0f * sc;
            const float th = 552.0f * sc;
            const float tx = vw - tw - 28.0f * sc;
            const float ty = 92.0f * sc;
            draw->draw_rect(draw->ctx, tx, ty, tw, th, 0.07f, 0.08f, 0.11f, 0.92f, 8.0f * sc);
            if (draw->draw_rect_outline) {
                draw->draw_rect_outline(draw->ctx, tx, ty, tw, th, 0.28f, 0.84f, 0.42f, 0.85f, 8.0f * sc, 1.5f * sc);
            }

            float ry = ty + 14.0f * sc;
            draw_str(tx + 16.0f * sc, ry, "ПАНЕЛЬ ТЕСТОВ ЗОМБИ [F5]", 20.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                     0.42f, 0.96f, 0.52f, 1.0f);
            ry += 28.0f * sc;

            char stats_line[180]{};
            std::snprintf(stats_line, sizeof(stats_line),
                          "Зомби: %d (едят: %d) • Выживших: %d • Повалено: %d • Зараж.: %.0f%%",
                          snap.zombie_stats.active_zombies, snap.zombie_stats.feasting_zombies,
                          snap.zombie_stats.armed_survivors, snap.zombie_stats.turning_npcs,
                          snap.zombie_stats.active_hero_bite_pct);
            draw_str(tx + 16.0f * sc, ry, stats_line, 13.5f * sc, VISE_TEXT_WEIGHT_REGULAR,
                     0.78f, 0.84f, 0.90f, 0.96f);
            ry += 24.0f * sc;
            draw->draw_rect(draw->ctx, tx + 16.0f * sc, ry, tw - 32.0f * sc, 1.2f * sc, 1.0f, 1.0f, 1.0f, 0.20f, 0.0f);
            ry += 10.0f * sc;

            const float item_h = 37.0f * sc;
            for (int i = 0; i < 11; ++i) {
                const bool sel = (snap.test_panel_cursor == i);
                if (sel) {
                    draw->draw_rect(draw->ctx, tx + 12.0f * sc, ry, tw - 24.0f * sc, item_h - 3.0f * sc,
                                    0.94f, 0.97f, 0.95f, 0.95f, 4.0f * sc);
                }
                draw_str(tx + 22.0f * sc, ry + 8.0f * sc, kTestItems[i], 15.0f * sc,
                         sel ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                         sel ? 0.06f : 0.90f, sel ? 0.10f : 0.92f, sel ? 0.08f : 0.95f, 1.0f);
                ry += item_h;
            }

            ry += 8.0f * sc;
            draw_str(tx + 16.0f * sc, ry, "↑/↓ выбор • Enter запуск • Esc/F5 закрыть (можно ходить WASD!)",
                     13.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.64f, 0.70f, 0.78f, 0.92f);
        }

        // Top-center subtle alert banner (mirrors VISE subtitle for guaranteed visibility)
        if (snap.zombie_alert_alpha > 0.02f && !snap.zombie_alert_text.empty()) {
            const float a = snap.zombie_alert_alpha;
            const float aw = 560.0f * sc;
            const float ah = 40.0f * sc;
            const float ax = (vw - aw) * 0.5f;
            const float ay = 34.0f * sc;
            draw->draw_rect(draw->ctx, ax, ay, aw, ah, 0.06f, 0.08f, 0.10f, 0.84f * a, 6.0f * sc);
            draw_str(vw * 0.5f, ay + 10.0f * sc, snap.zombie_alert_text, 16.5f * sc,
                     VISE_TEXT_WEIGHT_SEMIBOLD, 0.95f, 0.97f, 0.98f, a, VISE_TEXT_ALIGN_CENTER);
        }
    }

    // 2. Compact diagnostic panel toggled ONLY by F8
    if (snap.diagnostic_visible) {
        const float dw = 480.0f * sc;
        const float dh = 132.0f * sc;
        const float dx = vw - dw - 24.0f * sc;
        const float dy = 24.0f * sc;
        draw->draw_rect(draw->ctx, dx, dy, dw, dh, 0.05f, 0.06f, 0.08f, 0.88f, 6.0f * sc);
        draw_str(dx + 14.0f * sc, dy + 10.0f * sc,
                 "DIAG [F8] | Build: " + snap.safety.game_build + " | " + snap.safety.vise_version +
                     " | Ticks: " + std::to_string(snap.tick_count),
                 16.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.95f, 0.82f, 0.40f, 1.0f);
        draw_str(dx + 14.0f * sc, dy + 36.0f * sc,
                 std::string("A(Guard):") + (snap.safety.condition_a_save_guard_verified ? "OK" : "NO") +
                     " B(Menu):" + (snap.safety.condition_b_main_menu_verified ? "OK" : "NO") +
                     " C(World):" + (snap.safety.condition_c_autonomous_world_verified ? "OK" : "NO") +
                     " | Blocked:" + std::to_string(snap.blocked_plm_saves) + "/" + std::to_string(snap.blocked_script_saves),
                 15.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.92f, 0.78f, 1.0f);
        draw_str(dx + 14.0f * sc, dy + 62.0f * sc,
                 "Profile: " + (snap.profile_id.empty() ? "(none)" : snap.profile_id),
                 15.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.84f, 0.86f, 0.92f, 1.0f);
        if (!snap.live_telemetry.empty()) {
            draw_str(dx + 14.0f * sc, dy + 88.0f * sc, snap.live_telemetry,
                     15.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.72f, 0.88f, 0.98f, 1.0f);
        }
    }

    if (!snap.overlay_visible) {
        return;
    }

    // 3A. Full-Screen Native GTA VI Style Save/Load & Pause Menu (when in PauseMenu!)
    if (snap.state == MenuState::PauseMenu && !snap.clean_exit_confirm) {
        // Full-screen dark translucent GTA VI Pause backdrop
        draw->draw_rect(draw->ctx, 0.0f, 0.0f, vw, vh, 0.03f, 0.04f, 0.06f, 0.88f, 0.0f);
        if (draw->draw_rect_gradient) {
            draw->draw_rect_gradient(draw->ctx, 0.0f, 0.0f, vw, vh * 0.25f,
                                     0.04f, 0.09f, 0.07f, 0.65f,
                                     0.03f, 0.04f, 0.06f, 0.0f, VISE_GRADIENT_VERTICAL);
        }

        const float pad_x = std::max(56.0f * sc, (vw - 1420.0f * sc) * 0.5f);
        const float cw = vw - 2.0f * pad_x;
        const float top_y = 44.0f * sc;

        // Top Header: GRAND THEFT AUTO VI • ЗОМБИ-DLC + live hero summary
        draw_str(pad_x, top_y, "GRAND THEFT AUTO VI", 30.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.97f, 0.98f, 1.0f, 1.0f);
        const float badge_x = pad_x + 318.0f * sc;
        draw->draw_rect(draw->ctx, badge_x, top_y + 4.0f * sc, 136.0f * sc, 28.0f * sc, 0.08f, 0.34f, 0.18f, 0.95f, 4.0f * sc);
        draw_str(badge_x + 68.0f * sc, top_y + 9.0f * sc, "ЗОМБИ-DLC", 15.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                 0.42f, 0.98f, 0.60f, 1.0f, VISE_TEXT_ALIGN_CENTER);

        char hdr_right[180]{};
        std::snprintf(hdr_right, sizeof(hdr_right), "%s  •  %s  •  Аптечки: %d  •  Зараж.: %.0f%%  •  SaveGuard: OK",
                      snap.active_hero_name.empty() ? "Джейсон" : snap.active_hero_name.c_str(),
                      snap.active_district.empty() ? "Key Lento" : snap.active_district.c_str(),
                      snap.zombie_stats.medkits, snap.zombie_stats.active_hero_bite_pct);
        draw_str(pad_x + cw, top_y + 8.0f * sc, hdr_right, 16.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD,
                 0.78f, 0.85f, 0.88f, 0.96f, VISE_TEXT_ALIGN_RIGHT);

        // Horizontal GTA VI Tab Bar
        const float tab_y = top_y + 52.0f * sc;
        const float tab_h = 44.0f * sc;
        static constexpr const char* kTabs[3] = {"СОХРАНЕНИЯ", "НАСТРОЙКИ", "УПРАВЛЕНИЕ"};
        const float tab_w = 240.0f * sc;
        for (int ti = 0; ti < 3; ++ti) {
            const float tx = pad_x + static_cast<float>(ti) * (tab_w + 8.0f * sc);
            const bool active = (snap.pause_tab == ti);
            draw->draw_rect(draw->ctx, tx, tab_y, tab_w, tab_h,
                            active ? 0.96f : 0.10f, active ? 0.98f : 0.12f, active ? 0.97f : 0.16f,
                            active ? 0.96f : 0.72f, 3.0f * sc);
            if (active) {
                draw->draw_rect(draw->ctx, tx, tab_y + tab_h - 4.0f * sc, tab_w, 4.0f * sc,
                                0.24f, 0.92f, 0.50f, 1.0f, 0.0f);
            }
            draw_str(tx + tab_w * 0.5f, tab_y + 11.0f * sc, kTabs[ti], 17.5f * sc, VISE_TEXT_WEIGHT_BOLD,
                     active ? 0.06f : 0.82f, active ? 0.08f : 0.85f, active ? 0.08f : 0.90f, 1.0f, VISE_TEXT_ALIGN_CENTER);
        }
        draw_str(pad_x + cw, tab_y + 13.0f * sc, "[← / →] Сменить вкладку", 14.5f * sc, VISE_TEXT_WEIGHT_REGULAR,
                 0.62f, 0.68f, 0.76f, 0.90f, VISE_TEXT_ALIGN_RIGHT);

        // Content area below tabs
        const float body_y = tab_y + tab_h + 22.0f * sc;
        const float body_h = vh - body_y - 96.0f * sc;
        const float left_w = cw * 0.37f;
        const float gap_x = 26.0f * sc;
        const float right_x = pad_x + left_w + gap_x;
        const float right_w = cw - left_w - gap_x;

        // Background-decoded DX12 preview art canvas (ZERO synchronous disk I/O or COM/WIC on DX12 Present thread!)
        uint32_t preview_canvas_id = 0;
        const bool has_canvas_api =
            (draw->size >= offsetof(vise_draw_api_v1, destroy_canvas) + sizeof(void*)) &&
            draw->create_canvas && draw->update_canvas && draw->draw_canvas;
        if (has_canvas_api) {
            // REVIEW-01 P1-04 / P1-05 FIX: Reuse managed joinable hud_art_slots_ (zero detached threads!)
            start_hud_art_decode_async();
            if (!hud_art_uploaded_ && hud_art_ready_.load(std::memory_order_acquire)) {
                std::lock_guard<std::mutex> lk(hud_art_mu_);
                hud_art_uploaded_ = true;
                for (int i = 0; i < 4; ++i) {
                    auto& sl = hud_art_slots_[i];
                    if (!sl.rgba.empty() && sl.width > 0 && sl.height > 0) {
                        const uint32_t cid = draw->create_canvas(draw->ctx, sl.width, sl.height);
                        if (cid != 0 && draw->update_canvas(draw->ctx, cid, sl.rgba.data(), sl.rgba.size(), sl.width * 4u) == 0) {
                            sl.canvas_id = cid;
                        }
                        sl.rgba.clear();
                        sl.rgba.shrink_to_fit();
                    }
                }
            }
            const int art_pick = (snap.pause_tab == 0 && (snap.cursor_index == 2 || snap.cursor_index == 4 || snap.cursor_index == 6))
                                     ? 2
                                     : (snap.pause_tab == 0 ? 1 : 0);
            preview_canvas_id = hud_art_slots_[art_pick].canvas_id ? hud_art_slots_[art_pick].canvas_id : hud_art_slots_[0].canvas_id;
        }

        auto find_slot = [&](int num) -> const SlotInspection* {
            for (const auto& sl : snap.slots) {
                if (sl.slot == num) return &sl;
            }
            return nullptr;
        };

        auto format_utc = [](const std::string& raw) -> std::string {
            if (raw.size() >= 16) return raw.substr(0, 10) + "  " + raw.substr(11, 5);
            return raw.empty() ? std::string("—") : raw;
        };

        if (snap.pause_tab == 0) {
            // === TAB 0: GTA VI SAVE / LOAD ===
            const SlotInspection* s1 = find_slot(1);
            const SlotInspection* s2 = find_slot(2);
            const bool s1_loadable = s1 && (s1->status == SaveError::Ok || s1->status == SaveError::CorruptedPrimaryBackupAvailable);
            const bool s2_loadable = s2 && (s2->status == SaveError::Ok || s2->status == SaveError::CorruptedPrimaryBackupAvailable);

            struct SaveMenuRow {
                std::string label;
                std::string tag;
                bool disabled;
            };
            const SaveMenuRow rows[8] = {
                {"Быстрое сохранение", snap.active_slot > 0 ? ("Слот " + std::to_string(snap.active_slot)) : "Активный", false},
                {"Сохранить в Слот 1", s1_loadable ? "Перезаписать" : "Пустой", false},
                {"Сохранить в Слот 2", s2_loadable ? "Перезаписать" : "Пустой", false},
                {"Загрузить Слот 1", s1_loadable ? "Готов" : "Пуст", !s1_loadable},
                {"Загрузить Слот 2", s2_loadable ? "Готов" : "Пуст", !s2_loadable},
                {"Новая игра — Слот 1", "День 1", false},
                {"Новая игра — Слот 2", "День 1", false},
                {"Сохранить и выйти", "Завершить", false},
            };

            float ry = body_y;
            const float rh = 56.0f * sc;
            for (int i = 0; i < 8; ++i) {
                const bool sel = (snap.cursor_index == i);
                draw->draw_rect(draw->ctx, pad_x, ry, left_w, rh - 5.0f * sc,
                                sel ? 0.96f : 0.09f, sel ? 0.98f : 0.11f, sel ? 0.97f : 0.15f,
                                sel ? 0.96f : 0.80f, 4.0f * sc);
                if (sel) {
                    draw->draw_rect(draw->ctx, pad_x, ry + 5.0f * sc, 5.0f * sc, rh - 15.0f * sc,
                                    0.22f, 0.92f, 0.50f, 1.0f, 0.0f);
                }
                const float alpha = rows[i].disabled ? 0.42f : 1.0f;
                draw_str(pad_x + 20.0f * sc, ry + 14.0f * sc, rows[i].label, 19.0f * sc,
                         sel ? VISE_TEXT_WEIGHT_BOLD : VISE_TEXT_WEIGHT_SEMIBOLD,
                         sel ? 0.06f : 0.94f, sel ? 0.08f : 0.96f, sel ? 0.08f : 0.98f, alpha);
                draw_str(pad_x + left_w - 18.0f * sc, ry + 16.0f * sc, rows[i].tag, 14.5f * sc,
                         VISE_TEXT_WEIGHT_SEMIBOLD,
                         sel ? 0.14f : 0.56f, sel ? 0.48f : 0.72f, sel ? 0.28f : 0.70f, alpha, VISE_TEXT_ALIGN_RIGHT);
                ry += rh;
            }

            // Right side: GTA VI Artwork Preview Banner + Two Rich Save Slot Cards!
            draw->draw_rect(draw->ctx, right_x, body_y, right_w, body_h, 0.07f, 0.09f, 0.12f, 0.88f, 6.0f * sc);
            if (draw->draw_rect_outline) {
                draw->draw_rect_outline(draw->ctx, right_x, body_y, right_w, body_h, 0.28f, 0.90f, 0.52f, 0.35f, 6.0f * sc, 1.2f * sc);
            }

            const float ban_h = std::min(220.0f * sc, body_h * 0.38f);
            if (preview_canvas_id != 0) {
                draw->draw_canvas(draw->ctx, preview_canvas_id, right_x, body_y, right_w, ban_h, 1.0f, 1.0f, 1.0f, 0.95f);
            }
            if (draw->draw_rect_gradient) {
                draw->draw_rect_gradient(draw->ctx, right_x, body_y + ban_h * 0.25f, right_w, ban_h * 0.75f,
                                         0.07f, 0.09f, 0.12f, 0.0f,
                                         0.07f, 0.09f, 0.12f, 0.98f, VISE_GRADIENT_VERTICAL);
            }
            draw_str(right_x + 26.0f * sc, body_y + ban_h - 68.0f * sc, "СОХРАНЕНИЯ ВЫЖИВАНИЯ",
                     28.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.98f, 0.99f, 1.0f, 1.0f);
            draw_str(right_x + 26.0f * sc, body_y + ban_h - 32.0f * sc,
                     "Профиль " + snap.profile_id + "  •  Полностью изолированы от сюжетной кампании GTA VI",
                     15.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.68f, 0.88f, 0.76f, 0.95f);

            // Render Slot 1 & Slot 2 GTA VI Detail Cards!
            const int focused_slot =
                (snap.cursor_index == 1 || snap.cursor_index == 3 || snap.cursor_index == 5) ? 1
              : (snap.cursor_index == 2 || snap.cursor_index == 4 || snap.cursor_index == 6) ? 2
                                                                                              : snap.active_slot;
            float card_y = body_y + ban_h + 18.0f * sc;
            const float card_h = std::min(156.0f * sc, (body_h - ban_h - 48.0f * sc) * 0.5f);
            for (int slot_num = 1; slot_num <= 2; ++slot_num) {
                const SlotInspection* sl = find_slot(slot_num);
                const bool hi = (focused_slot == slot_num);
                const bool is_active = (snap.active_slot == slot_num);
                const float cx = right_x + 24.0f * sc;
                const float card_w = right_w - 48.0f * sc;

                draw->draw_rect(draw->ctx, cx, card_y, card_w, card_h,
                                hi ? 0.10f : 0.06f, hi ? 0.16f : 0.08f, hi ? 0.14f : 0.11f, 0.95f, 6.0f * sc);
                if (draw->draw_rect_outline) {
                    draw->draw_rect_outline(draw->ctx, cx, card_y, card_w, card_h,
                                            hi ? 0.28f : 0.35f, hi ? 0.94f : 0.40f, hi ? 0.54f : 0.48f,
                                            hi ? 0.92f : 0.32f, 6.0f * sc, hi ? 2.0f * sc : 1.0f * sc);
                }

                // Slot header + pill badge
                draw_str(cx + 20.0f * sc, card_y + 14.0f * sc, "СЛОТ " + std::to_string(slot_num),
                         22.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.98f, 0.99f, 1.0f, 1.0f);

                const std::string badge_txt = is_active ? "АКТИВНЫЙ МИР"
                                            : (sl && sl->status == SaveError::Ok) ? "СОХРАНЕНО"
                                            : (sl && sl->status == SaveError::CorruptedPrimaryBackupAvailable) ? "РЕЗЕРВНАЯ КОПИЯ"
                                                                                                               : "ПУСТОЙ СЛОТ";
                const float bdg_w = 156.0f * sc;
                draw->draw_rect(draw->ctx, cx + card_w - bdg_w - 18.0f * sc, card_y + 14.0f * sc, bdg_w, 26.0f * sc,
                                is_active ? 0.10f : 0.14f, is_active ? 0.42f : 0.18f, is_active ? 0.22f : 0.24f, 0.95f, 4.0f * sc);
                draw_str(cx + card_w - bdg_w * 0.5f - 18.0f * sc, card_y + 18.0f * sc, badge_txt,
                         13.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                         is_active ? 0.44f : 0.80f, is_active ? 0.98f : 0.86f, is_active ? 0.62f : 0.92f,
                         1.0f, VISE_TEXT_ALIGN_CENTER);

                if (sl && sl->summary.has_value()) {
                    const auto& w = *sl->summary;
                    const char* hname = (w.active_hero == HeroId::Lucia) ? "Люсия" : "Джейсон";
                    const size_t weap_cnt = w.jason.weapons.size() + w.lucia.weapons.size();
                    const float inf_v = (w.active_hero == HeroId::Lucia) ? w.lucia.infection_pct : w.jason.infection_pct;
                    char l1[160]{};
                    std::snprintf(l1, sizeof(l1), "%s  •  %s  •  Сохранено: %s",
                                  hname, w.district.c_str(), format_utc(w.saved_at_utc).c_str());
                    draw_str(cx + 20.0f * sc, card_y + 52.0f * sc, l1, 16.5f * sc, VISE_TEXT_WEIGHT_SEMIBOLD,
                             0.84f, 0.90f, 0.94f, 1.0f);

                    char l2[160]{};
                    std::snprintf(l2, sizeof(l2), "Аптечки: %d шт.   •   Заражение: %.0f%%   •   Оружия сохранено: %zu",
                                  w.medkits, inf_v, weap_cnt);
                    draw_str(cx + 20.0f * sc, card_y + 84.0f * sc, l2, 15.0f * sc, VISE_TEXT_WEIGHT_REGULAR,
                             0.56f, 0.88f, 0.68f, 0.96f);

                    draw_str(cx + 20.0f * sc, card_y + 114.0f * sc,
                             "Автозапуск загружает последний активный слот автоматически",
                             13.5f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.56f, 0.62f, 0.70f, 0.92f);
                } else {
                    draw_str(cx + 20.0f * sc, card_y + 58.0f * sc,
                             "Свободный слот выживания — можно сохранить текущий мир или начать День 1",
                             15.5f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.62f, 0.68f, 0.76f, 0.92f);
                }
                card_y += card_h + 14.0f * sc;
            }
        } else if (snap.pause_tab == 1) {
            // === TAB 1: GTA VI SETTINGS ===
            static constexpr const char* kWeatherLabels[4] = {"Обычная", "Туман", "Дождь", "Гроза"};
            const int wi = std::clamp(snap.weather_preset, 0, 3);
            struct SetRow {
                std::string label;
                std::string val;
                std::string desc;
                bool on;
            };
            const SetRow srows[8] = {
                {"3D-маркеры над людьми", snap.show_world_markers ? "ВКЛ" : "ВЫКЛ",
                 "Показывает классы зомби (Обычный, Быстрый, Бегунок, Тяжёлый), таймер превращения и вооружённых выживших.",
                 snap.show_world_markers},
                {"HUD заражения и аптечек", snap.show_infection_hud ? "ВКЛ" : "ВЫКЛ",
                 "Отображает зелёную шкалу укусов, счётчик аптечек [H], индикатор шума и статус напарника.",
                 snap.show_infection_hud},
                {"Обгорелая кожа зомби", snap.scorched_zombies ? "ВКЛ" : "ВЫКЛ",
                 "Усиленный тёмный трупный вид (RenderScorched) поверх трупной синевы ECS_04E726B0 и крови.",
                 snap.scorched_zombies},
                {"Погода апокалипсиса", std::string("< ") + kWeatherLabels[wi] + " >",
                 "Переключает атмосферу Key Lento: Обычная -> Туман -> Дождь -> Гроза (нажмите Enter для смены).",
                 wi != 0},
                {"Блэкаут города", snap.city_blackout ? "ВКЛ" : "ВЫКЛ",
                 "Отключает уличное освещение и огни города для хардкорного ночного выживания.",
                 snap.city_blackout},
                {"Панель тестов зомби [F5]", "ОТКРЫТЬ",
                 "Закрывает меню и открывает компактную правую панель спавна зомби, тестов укуса и шума.",
                 true},
                {"3D-рюкзак на спине", snap.show_3d_backpack ? "ВКЛ" : "ВЫКЛ",
                 "Отображает 3D-рюкзак за спиной героя (автокалибровка в радианах). Отключите, если хотите скрыть модель.",
                 snap.show_3d_backpack},
                {"Колесо выживания по Tab", snap.tab_opens_wheel ? "ВКЛ" : "ВЫКЛ",
                 "Позволяет открывать радиальное колесо карманов/сумки/стройки клавишей Tab (кроме [I] и [U]).",
                 snap.tab_opens_wheel},
            };

            float ry = body_y;
            const float rh = 52.0f * sc;
            for (int i = 0; i < 8; ++i) {
                const bool sel = (snap.cursor_index == i);
                draw->draw_rect(draw->ctx, pad_x, ry, left_w, rh - 5.0f * sc,
                                sel ? 0.96f : 0.09f, sel ? 0.98f : 0.11f, sel ? 0.97f : 0.15f,
                                sel ? 0.96f : 0.80f, 4.0f * sc);
                if (sel) {
                    draw->draw_rect(draw->ctx, pad_x, ry + 5.0f * sc, 5.0f * sc, rh - 15.0f * sc,
                                    0.22f, 0.92f, 0.50f, 1.0f, 0.0f);
                }
                draw_str(pad_x + 20.0f * sc, ry + 13.0f * sc, srows[i].label, 17.5f * sc,
                         sel ? VISE_TEXT_WEIGHT_BOLD : VISE_TEXT_WEIGHT_SEMIBOLD,
                         sel ? 0.06f : 0.94f, sel ? 0.08f : 0.96f, sel ? 0.08f : 0.98f, 1.0f);
                draw_str(pad_x + left_w - 18.0f * sc, ry + 14.0f * sc, srows[i].val, 15.0f * sc,
                         VISE_TEXT_WEIGHT_BOLD,
                         srows[i].on ? (sel ? 0.08f : 0.34f) : (sel ? 0.45f : 0.60f),
                         srows[i].on ? (sel ? 0.52f : 0.95f) : (sel ? 0.45f : 0.64f),
                         srows[i].on ? (sel ? 0.28f : 0.56f) : (sel ? 0.48f : 0.70f),
                         1.0f, VISE_TEXT_ALIGN_RIGHT);
                ry += rh;
            }

            // Right preview card for active setting
            const int si = std::clamp(snap.cursor_index, 0, 7);
            draw->draw_rect(draw->ctx, right_x, body_y, right_w, body_h, 0.07f, 0.09f, 0.12f, 0.88f, 6.0f * sc);
            const float ban_h = std::min(240.0f * sc, body_h * 0.42f);
            if (preview_canvas_id != 0) {
                draw->draw_canvas(draw->ctx, preview_canvas_id, right_x, body_y, right_w, ban_h, 1.0f, 1.0f, 1.0f, 0.92f);
            }
            draw_str(right_x + 28.0f * sc, body_y + ban_h + 26.0f * sc, srows[si].label,
                     26.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.97f, 0.99f, 1.0f, 1.0f);
            draw_str(right_x + 28.0f * sc, body_y + ban_h + 68.0f * sc, srows[si].desc,
                     17.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.80f, 0.86f, 0.90f, 0.96f);
        } else {
            // === TAB 2: GTA VI CONTROLS ===
            draw->draw_rect(draw->ctx, pad_x, body_y, cw, body_h, 0.07f, 0.09f, 0.12f, 0.88f, 6.0f * sc);
            draw_str(pad_x + 32.0f * sc, body_y + 24.0f * sc, "УПРАВЛЕНИЕ ЗОМБИ-DLC",
                     26.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.42f, 0.96f, 0.58f, 1.0f);
            static constexpr const char* kKeys[13][2] = {
                {"[I]", "Радиальное колесо выживания: Карманы -> Сумка (с 1 слотом оружия!) -> Пища и Мед -> Стройка"},
                {"[U]", "Сразу открыть радиальное колесо СТРОИТЕЛЬСТВА (баррикады, костёр, фонарь, апгрейд Дома Джейсона)"},
                {"[E]", "3D-взаимодействие на объектах: открыть багажник, укрепить Дом Джейсона, подобрать сумку, обыскать авто"},
                {"[I] у авто", "После [E] на багажнике на нём появится 3D [I] — колесо предметов багажника ([Enter] забрать, [T] положить)"},
                {"[Enter]", "В колесе: применить патроны к стволу в руках, съесть/выпить, открыть сумку, убрать/достать 1 оружие, построить"},
                {"[H]", "Быстро использовать аптечку — обнуляет зелёную шкалу укусов, лечит HP и выносливость"},
                {"[R]", "В машине: заправить бак (+45%) и починить двигатель и шины из канистры/ремкомплекта"},
                {"[G]", "GPS-маршрут к ближайшему POI Леониды (Убежище -> Больница -> 24/7 -> Полиция/Оружие)"},
                {"[N]", "У дома Джейсона (3D [N]): поспать 8 часов, восстановить силы, переждать ночь и сохранить мир"},
                {"[F7] / [B]", "[F7] Переключить героя (Джейсон <-> Люсия) • [B] Напарник: «Охранять позицию» <-> «Следовать»"},
                {"[L]", "Запереть или отпереть ближайшую дверь убежища / магазина 24/7"},
                {"[F5]", "Открыть / закрыть интерактивную панель тестов зомби"},
                {"[F6] / [F8]", "[F6] Меню сохранений, настроек (Tab-колесо, 3D-рюкзак) • [F8] Диагностика"},
            };
            float ky = body_y + 62.0f * sc;
            for (int i = 0; i < 13; ++i) {
                draw->draw_rect(draw->ctx, pad_x + 32.0f * sc, ky, 72.0f * sc, 28.0f * sc, 0.14f, 0.22f, 0.18f, 0.95f, 4.0f * sc);
                draw_str(pad_x + 68.0f * sc, ky + 4.0f * sc, kKeys[i][0], 15.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                         0.44f, 0.98f, 0.62f, 1.0f, VISE_TEXT_ALIGN_CENTER);
                draw_str(pad_x + 122.0f * sc, ky + 4.0f * sc, kKeys[i][1], 15.5f * sc, VISE_TEXT_WEIGHT_REGULAR,
                         0.90f, 0.93f, 0.96f, 1.0f);
                ky += 35.0f * sc;
            }
        }

        // Bottom Rockstar Legend Bar
        const float foot_y = vh - 68.0f * sc;
        draw->draw_rect(draw->ctx, pad_x, foot_y - 10.0f * sc, cw, 1.5f * sc, 1.0f, 1.0f, 1.0f, 0.20f, 0.0f);
        draw_str(pad_x, foot_y + 6.0f * sc,
                 "[← / →] Вкладка   •   [↑ / ↓] Выбор   •   [Enter] Применить   •   [Esc / F6] Вернуться в игру",
                 16.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.72f, 0.76f, 0.84f, 0.95f);
        if (!snap.notice.empty()) {
            draw_str(pad_x + cw, foot_y + 6.0f * sc, snap.notice, 16.0f * sc, VISE_TEXT_WEIGHT_BOLD,
                     0.42f, 0.96f, 0.58f, 1.0f, VISE_TEXT_ALIGN_RIGHT);
        }
        return;
    }

    // 3B. Fallback sidebar for DeathPrompt / OverwriteConfirm / CleanExitConfirm / Submenu states
    const float sidebar_w = std::min(vw * 0.42f, 540.0f * sc);
    draw->draw_rect(draw->ctx, 0.0f, 0.0f, sidebar_w, vh, 32.0f / 255.0f, 32.0f / 255.0f, 44.0f / 255.0f, 0.96f, 0.0f);

    const float mx = 32.0f * sc;
    const float cw = sidebar_w - 2.0f * mx;
    float cy = 42.0f * sc;

    draw_str(mx, cy, "ЗОМБИ-РЕЖИМ", 40.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.96f, 0.96f, 0.98f, 1.0f);
    cy += 54.0f * sc;
    draw_str(mx, cy, "Профиль: " + (snap.profile_id.empty() ? std::string("не выбран") : snap.profile_id),
             19.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.82f, 0.90f, 1.0f);
    cy += 34.0f * sc;
    draw->draw_rect(draw->ctx, mx, cy, cw, std::max(1.0f, 1.5f * sc), 1.0f, 1.0f, 1.0f, 0.24f, 0.0f);
    cy += 22.0f * sc;

    const bool compact_rows = (snap.state == MenuState::PauseMenu);
    const float row_h = (compact_rows ? 46.0f : 56.0f) * sc;
    auto draw_row = [&](int idx, const std::string& title, const std::string& sub, bool disabled = false) {
        const bool sel = (snap.cursor_index == idx);
        const float sub_pad = compact_rows ? 18.0f : 22.0f;
        const float h = sub.empty() ? row_h : (row_h + sub_pad * sc);
        if (sel) {
            draw->draw_rect(draw->ctx, mx, cy, cw, h - 4.0f * sc, 0.97f, 0.97f, 0.98f, 0.96f, 3.0f * sc);
        }
        const float tr = disabled ? 0.45f : (sel ? 0.08f : 0.93f);
        const float tg = disabled ? 0.45f : (sel ? 0.08f : 0.93f);
        const float tb = disabled ? 0.48f : (sel ? 0.10f : 0.96f);
        draw_str(mx + 16.0f * sc, cy + (compact_rows ? 8.0f : 12.0f) * sc, title, (compact_rows ? 20.0f : 23.0f) * sc,
                 sel ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR, tr, tg, tb, 1.0f);
        if (!sub.empty()) {
            draw_str(mx + 16.0f * sc, cy + (compact_rows ? 34.0f : 40.0f) * sc, sub, (compact_rows ? 14.5f : 16.0f) * sc,
                     VISE_TEXT_WEIGHT_REGULAR, sel ? 0.22f : 0.72f, sel ? 0.22f : 0.75f, sel ? 0.26f : 0.82f, 1.0f);
        }
        cy += h + 3.0f * sc;
    };

    if (snap.clean_exit_confirm) {
        draw_str(mx, cy, "Сохранение подтверждено.", 22.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.55f, 0.95f, 0.62f, 1.0f);
        cy += 38.0f * sc;
        draw_row(0, "Закрыть игру", "Штатное завершение процесса без потери сохранений");
        draw_row(1, "Назад в меню режима", "Остаться в окне игры");
    } else if (snap.state == MenuState::ProfileRequired) {
        draw_str(mx, cy, "Выберите активный профиль:", 22.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 0.86f, 0.45f, 1.0f);
        cy += 38.0f * sc;
        for (size_t i = 0; i < snap.discovered_profiles.size(); ++i) {
            draw_row(static_cast<int>(i), snap.discovered_profiles[i], "Изолированные слоты этого профиля");
        }
        draw_row(static_cast<int>(snap.discovered_profiles.size()), "Назад", "");
    } else if (snap.state == MenuState::ZombieSubmenu) {
        draw_row(0, "Продолжить", snap.can_continue ? "Последний исправный мир профиля" : "Нет исправного сохранения", !snap.can_continue);
        draw_row(1, "Новая игра", "Выбрать слот 1 или 2 (старт в доме первой главы)");
        draw_row(2, "Загрузить", "Открыть конкретный слот 1 или 2");
        draw_row(3, "Назад", "Вернуться без запуска кампании");
    } else if (snap.state == MenuState::NewGameSlotSelect || snap.state == MenuState::LoadSlotSelect) {
        draw_str(mx, cy,
                 snap.state == MenuState::NewGameSlotSelect ? "Новая игра — выберите слот:" : "Загрузить — выберите слот:",
                 22.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 0.90f, 0.55f, 1.0f);
        cy += 38.0f * sc;
        for (size_t i = 0; i < snap.slots.size(); ++i) {
            const auto& sl = snap.slots[i];
            std::string sub = sl.ui_label_ru;
            if (sl.summary.has_value()) {
                const char* hero = (sl.summary->active_hero == HeroId::Lucia) ? "Люсия" : "Джейсон";
                sub += " • " + std::string(hero) + " • " + sl.summary->district + " • " + sl.summary->saved_at_utc;
            }
            draw_row(static_cast<int>(i), "Слот " + std::to_string(sl.slot), sub);
        }
        draw_row(2, "Назад", "");
    } else if (snap.state == MenuState::OverwriteConfirm) {
        draw_str(mx, cy, "Слот занят. Заменить его новым миром?", 21.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 0.72f, 0.38f, 1.0f);
        cy += 40.0f * sc;
        draw_row(0, "Подтвердить замену", "Старый мир заменится только после успешного старта нового");
        draw_row(1, "Отмена", "Сохранить текущий мир в слоте без изменений");
    } else if (snap.state == MenuState::BackupRecoveryConfirm) {
        draw_str(mx, cy, "Основная копия повреждена. Восстановить резервную?", 20.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 0.72f, 0.38f, 1.0f);
        cy += 40.0f * sc;
        draw_row(0, "Восстановить резервную копию", "");
        draw_row(1, "Отмена", "");
    } else if (snap.state == MenuState::Loading) {
        draw_str(mx, cy, "Загрузка зомби-мира...", 24.0f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.95f, 0.88f, 0.45f, 1.0f);
        cy += 40.0f * sc;
        draw_str(mx, cy, snap.load_detail.empty() ? snap.notice : snap.load_detail, 18.0f * sc,
                 VISE_TEXT_WEIGHT_REGULAR, 0.86f, 0.88f, 0.94f, 1.0f);
    } else if (snap.state == MenuState::PauseMenu) {
        static constexpr const char* kWeatherLabels[4] = {"Обычная", "Туман", "Дождь", "Гроза"};
        const int wi = std::clamp(snap.weather_preset, 0, 3);
        draw_row(0, "Сохранить мир", "Позиции героев, все стволы, патроны, заражение и аптечки");
        draw_row(1, "Сохранить и выйти", "Сохранить и безопасно завершить сессию");
        draw_row(2,
                 std::string("Надписи над людьми: ") + (snap.show_world_markers ? "ВКЛ" : "ВЫКЛ"),
                 "Показывать/скрывать 3D-метки над зомби, трупами и выжившими");
        draw_row(3,
                 std::string("HUD заражения и аптечек: ") + (snap.show_infection_hud ? "ВКЛ" : "ВЫКЛ"),
                 "Зелёная шкала укусов, счётчик аптечек и индикатор шума");
        draw_row(4,
                 std::string("Тёмный трупный вид зомби: ") + (snap.scorched_zombies ? "ВКЛ" : "ВЫКЛ"),
                 "Режим Scorched + грязь/влага/пот + damagePack (RE #A)");
        draw_row(5,
                 std::string("Погода апокалипсиса: ") + kWeatherLabels[wi],
                 "Обычная -> Туман -> Дождь -> Гроза (RE #C)");
        draw_row(6,
                 std::string("Блэкаут города: ") + (snap.city_blackout ? "ВКЛ" : "ВЫКЛ"),
                 "Отключить уличные фонари и огни города (RE #C)");
        draw_row(7,
                 std::string("Панель тестов [F5]: ") + (snap.test_panel_open ? "ОТКРЫТА" : "ЗАКРЫТА"),
                 "Боковая панель спавна и отладки ([L] — запереть дверь рядом)");
        draw_row(8, "Продолжить игру", "Закрыть меню настроек (или нажмите Esc / F6)");
    } else if (snap.state == MenuState::DeathPrompt) {
        draw_str(mx, cy, "Герой погиб", 26.0f * sc, VISE_TEXT_WEIGHT_BOLD, 0.95f, 0.32f, 0.32f, 1.0f);
        cy += 42.0f * sc;
        draw_row(0, "Загрузить последний чекпоинт этого мира", "Восстановит именно активный слот");
        draw_row(1, "Выйти в меню режима", "Без перехода в обычную кампанию");
    } else {
        draw_str(mx, cy, snap.notice, 20.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 1.0f, 0.78f, 0.42f, 1.0f);
        cy += 46.0f * sc;
        draw_row(0, "Назад", "");
    }

    // Footer status & controls
    const float fy = vh - 96.0f * sc;
    draw->draw_rect(draw->ctx, mx, fy - 12.0f * sc, cw, std::max(1.0f, 1.5f * sc), 1.0f, 1.0f, 1.0f, 0.24f, 0.0f);
    draw_str(mx, fy, snap.notice, 17.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.84f, 0.86f, 0.92f, 1.0f);
    draw_str(mx, fy + 34.0f * sc, "Управление: Стрелки/D-Pad • Enter/A — Выбор • Esc/B — Назад",
             16.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.65f, 0.68f, 0.76f, 1.0f);
}

} // namespace zm
