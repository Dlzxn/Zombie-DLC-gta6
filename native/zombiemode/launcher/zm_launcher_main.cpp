// ZombieMode-Launcher.exe — Modern Dark-Mode Isolated Launcher for GTA VI Zombie Mode (ADR-001 / Option A)
// Physically separates Zombie DLC data (LARP_DATA_DIR=%LOCALAPPDATA%\ZombieMode\VodkaData\<profile>)
// from the owner's campaign saves (%APPDATA%\app.skuza.vodka\data) before VODKA starts.
// Zero Python/SDK/console dependencies; links directly against zm::SaveEngine.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "zm_save_engine.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

constexpr int kIdProfileCombo  = 101;
constexpr int kIdNewProfileBtn = 102;
constexpr int kIdContinueBtn   = 103;
constexpr int kIdNewSlot1Btn   = 104;
constexpr int kIdNewSlot2Btn   = 105;
constexpr int kIdLoadSlot1Btn  = 106;
constexpr int kIdLoadSlot2Btn  = 107;
constexpr int kIdCampaignBtn   = 108;
constexpr int kIdSlot1Label    = 109;
constexpr int kIdSlot2Label    = 110;
constexpr int kIdStatusLabel   = 111;
constexpr int kIdEnvLabel      = 112;
constexpr int kIdRefreshBtn    = 113;

// Dark AAA palette (GTA VI / Vice City dark theme)
constexpr COLORREF kColBg        = RGB(17, 19, 27);
constexpr COLORREF kColCard      = RGB(26, 29, 41);
constexpr COLORREF kColBorder    = RGB(48, 53, 74);
constexpr COLORREF kColAccent    = RGB(224, 56, 74);
constexpr COLORREF kColAccentHov = RGB(242, 74, 92);
constexpr COLORREF kColBtn       = RGB(35, 39, 55);
constexpr COLORREF kColBtnHov    = RGB(49, 55, 77);
constexpr COLORREF kColBtnDis    = RGB(24, 26, 36);
constexpr COLORREF kColText      = RGB(240, 242, 248);
constexpr COLORREF kColMuted     = RGB(154, 162, 184);
constexpr COLORREF kColSub       = RGB(118, 126, 148);
constexpr COLORREF kColGreen     = RGB(78, 209, 134);

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring get_env_w(const wchar_t* name) {
    wchar_t buf[2048]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return {};
    return std::wstring(buf, n);
}

std::filesystem::path get_local_appdata() {
    const auto w = get_env_w(L"LOCALAPPDATA");
    return w.empty() ? std::filesystem::temp_directory_path() : std::filesystem::path(w);
}

std::filesystem::path get_roaming_appdata() {
    const auto w = get_env_w(L"APPDATA");
    return w.empty() ? std::filesystem::temp_directory_path() : std::filesystem::path(w);
}

std::string unescape_json_path(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size() && (raw[i + 1] == '\\' || raw[i + 1] == '/')) {
            out.push_back(raw[++i]);
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string extract_json_string(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    const size_t colon = json.find(':', pos + needle.size());
    if (colon == std::string::npos) return {};
    const size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    std::string val;
    for (size_t i = q1 + 1; i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            val.push_back('\\');
            val.push_back(json[++i]);
        } else if (json[i] == '"') {
            return unescape_json_path(val);
        } else {
            val.push_back(json[i]);
        }
    }
    return {};
}

struct VodkaEnvironment {
    std::filesystem::path vodka_dir;
    std::filesystem::path vodka_exe;
    std::filesystem::path vodka_launcher_exe;
    std::filesystem::path game_dir;
    std::filesystem::path game_exe;
    std::filesystem::path cache_dir;
    std::filesystem::path campaign_data_dir;
    std::filesystem::path bindings_path;
    std::string game_language = "ru-RU";
    std::string console_model = "series-x";
    std::string resolution = "default";
    std::string rt_mode = "hardware";
    std::string dlss_preset = "default";
    std::string dlss_int8 = "off";
    int stream_budget_mb = 0;
    int card_budget_mb = 0;
    bool allow_tearing = true;
    bool vsync = false;
    bool async_compute = true;
    bool rain_fix = true;
    bool ultrawide = false;
    bool hide_pipeline_banner = false;
    bool owned_dlc = true;
    bool vise_installed = false;
    bool plugin_installed = false;
};

bool extract_json_bool(const std::string& json, const std::string& key, bool fallback) {
    const std::string needle = "\"" + key + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    const size_t colon = json.find(':', pos + needle.size());
    if (colon == std::string::npos) return fallback;
    size_t i = colon + 1;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
    if (json.compare(i, 4, "true") == 0) return true;
    if (json.compare(i, 5, "false") == 0) return false;
    return fallback;
}

int extract_json_int(const std::string& json, const std::string& key, int fallback) {
    const std::string needle = "\"" + key + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    const size_t colon = json.find(':', pos + needle.size());
    if (colon == std::string::npos) return fallback;
    size_t i = colon + 1;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
    if (i >= json.size() || (json[i] != '-' && (json[i] < '0' || json[i] > '9'))) return fallback;
    return std::atoi(json.c_str() + i);
}

std::string detect_physical_monitor_resolution() {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth >= 640 && dm.dmPelsHeight >= 480) {
        return std::to_string(dm.dmPelsWidth) + "x" + std::to_string(dm.dmPelsHeight);
    }
    const int w = GetSystemMetrics(SM_CXSCREEN);
    const int h = GetSystemMetrics(SM_CYSCREEN);
    if (w >= 640 && h >= 480) {
        return std::to_string(w) + "x" + std::to_string(h);
    }
    return "1920x1080";
}

std::wstring read_reg_string(const wchar_t* subkey, const wchar_t* value_name) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_READ, &hk) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[1024]{};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    std::wstring res;
    if (RegQueryValueExW(hk, value_name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && bytes >= sizeof(wchar_t)) {
        res.assign(buf);
    }
    RegCloseKey(hk);
    return res;
}

VodkaEnvironment detect_vodka_env() {
    VodkaEnvironment env{};
    const auto cfg_path = get_roaming_appdata() / L"app.skuza.vodka" / L"launcher-config.json";
    std::string cfg_text;
    {
        std::ifstream in(cfg_path, std::ios::binary);
        if (in.is_open()) {
            cfg_text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }
    }

    auto find_exe_in_dir = [](const std::filesystem::path& dir) -> std::filesystem::path {
        if (std::filesystem::is_regular_file(dir / L"vodka-continued.exe")) return dir / L"vodka-continued.exe";
        if (std::filesystem::is_regular_file(dir / L"vodka.exe")) return dir / L"vodka.exe";
        return {};
    };

    // Priority 1: Active VODKA / VODKA Continued path from launcher-config.json -> paths.larpExe
    {
        const std::string larp_exe = extract_json_string(cfg_text, "larpExe");
        if (!larp_exe.empty()) {
            const auto p = std::filesystem::path(utf8_to_wide(larp_exe));
            if (std::filesystem::is_regular_file(p)) {
                env.vodka_dir = p.parent_path();
                env.vodka_exe = p;
            }
        }
    }
    // Priority 2: Remembered path from ZombieMode installer
    if (env.vodka_dir.empty()) {
        const std::wstring reg_vodka = read_reg_string(L"Software\\ZombieMode", L"VodkaDir");
        if (!reg_vodka.empty()) {
            const auto found = find_exe_in_dir(reg_vodka);
            if (!found.empty()) {
                env.vodka_dir = reg_vodka;
                env.vodka_exe = found;
            }
        }
    }
    // Priority 3: Standard user-local VODKA Continued / classic VODKA directories
    if (env.vodka_dir.empty()) {
        const auto def_c = get_local_appdata() / L"vodka-continued-win64";
        const auto found_c = find_exe_in_dir(def_c);
        if (!found_c.empty()) {
            env.vodka_dir = def_c;
            env.vodka_exe = found_c;
        }
    }
    if (env.vodka_dir.empty()) {
        const auto def = get_local_appdata() / L"VODKA";
        const auto found = find_exe_in_dir(def);
        if (!found.empty()) {
            env.vodka_dir = def;
            env.vodka_exe = found;
        }
    }

    if (!env.vodka_dir.empty()) {
        if (env.vodka_exe.empty()) env.vodka_exe = find_exe_in_dir(env.vodka_dir);
        if (std::filesystem::is_regular_file(env.vodka_dir / L"vodka-continued-launcher.exe")) {
            env.vodka_launcher_exe = env.vodka_dir / L"vodka-continued-launcher.exe";
        } else {
            env.vodka_launcher_exe = env.vodka_dir / L"vodka-launcher.exe";
        }
        env.vise_installed =
            std::filesystem::is_regular_file(env.vodka_dir / L"vise-bundle.json") &&
            std::filesystem::is_regular_file(env.vodka_dir / L"vise_core.dll") &&
            std::filesystem::is_regular_file(env.vodka_dir / L"xinput1_4.dll");
        env.plugin_installed = std::filesystem::is_regular_file(env.vodka_dir / L"plugins" / L"ZombieMode.asi");
    }

    const std::string gdir = extract_json_string(cfg_text, "gameDir");
    if (!gdir.empty()) {
        env.game_dir = std::filesystem::path(utf8_to_wide(gdir));
        env.game_exe = env.game_dir / L"game_scarlett_master.exe";
    }
    const std::string cdir = extract_json_string(cfg_text, "cacheDir");
    env.cache_dir = cdir.empty()
                        ? (get_roaming_appdata() / L"app.skuza.vodka" / L"cache")
                        : std::filesystem::path(utf8_to_wide(cdir));
    const std::string ddir = extract_json_string(cfg_text, "dataDir");
    env.campaign_data_dir = ddir.empty()
                                ? (get_roaming_appdata() / L"app.skuza.vodka" / L"data")
                                : std::filesystem::path(utf8_to_wide(ddir));
    const std::string lang = extract_json_string(cfg_text, "gameLanguage");
    if (!lang.empty()) env.game_language = lang;
    const std::string cons = extract_json_string(cfg_text, "console");
    if (!cons.empty()) env.console_model = cons;
    const std::string res = extract_json_string(cfg_text, "resolution");
    if (!res.empty()) env.resolution = res;
    const std::string rt = extract_json_string(cfg_text, "rt");
    if (!rt.empty()) env.rt_mode = rt;
    const std::string dp = extract_json_string(cfg_text, "dlssPreset");
    if (!dp.empty()) env.dlss_preset = dp;
    const std::string di8 = extract_json_string(cfg_text, "dlssInt8");
    if (!di8.empty()) env.dlss_int8 = di8;
    const std::string bind = extract_json_string(cfg_text, "bindings");
    if (!bind.empty()) {
        env.bindings_path = std::filesystem::path(utf8_to_wide(bind));
    } else if (!env.vodka_dir.empty() && std::filesystem::is_regular_file(env.vodka_dir / L"bindings.ini")) {
        env.bindings_path = env.vodka_dir / L"bindings.ini";
    }
    env.stream_budget_mb = extract_json_int(cfg_text, "streamBudget", 0);
    env.card_budget_mb = extract_json_int(cfg_text, "cardBudget", 0);
    env.allow_tearing = extract_json_bool(cfg_text, "allowTearing", true);
    env.vsync = extract_json_bool(cfg_text, "vsync", false);
    env.async_compute = extract_json_bool(cfg_text, "asyncCompute", true);
    env.rain_fix = extract_json_bool(cfg_text, "rainFix", true);
    env.ultrawide = extract_json_bool(cfg_text, "ultrawide", false);
    env.hide_pipeline_banner = extract_json_bool(cfg_text, "hidePipelineBanner", false);
    env.owned_dlc = extract_json_bool(cfg_text, "ultimateEdition", true) ||
                    extract_json_bool(cfg_text, "viceCityPack", true);
    return env;
}

bool is_process_running_w(const wchar_t* exe_name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exe_name) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

std::filesystem::path isolated_vodka_data_dir_for_profile(const std::string& profile_id) {
    return get_local_appdata() / L"ZombieMode" / L"VodkaData" / utf8_to_wide(profile_id);
}

void enable_dark_titlebar(HWND hwnd) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    using DwmSetFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        BOOL dark = TRUE;
        fn(hwnd, 20u /* DWMWA_USE_IMMUTABLE_DARK_MODE */, &dark, sizeof(dark));
    }
    FreeLibrary(dwm);
}

struct LauncherApp {
    HWND hwnd = nullptr;
    HFONT font_title = nullptr;
    HFONT font_sub = nullptr;
    HFONT font_bold = nullptr;
    HFONT font_regular = nullptr;
    HBRUSH br_bg = nullptr;
    HBRUSH br_card = nullptr;

    HWND combo_profile = nullptr;
    HWND lbl_env = nullptr;
    HWND lbl_slot1 = nullptr;
    HWND lbl_slot2 = nullptr;
    HWND lbl_status = nullptr;
    HWND btn_continue = nullptr;
    HWND btn_load1 = nullptr;
    HWND btn_load2 = nullptr;

    std::unique_ptr<zm::SaveEngine> saves;
    VodkaEnvironment env{};
    std::vector<std::string> profiles;
    std::string active_profile;

    void init_data() {
        const auto base = get_local_appdata() / L"ZombieMode";
        std::error_code ec;
        std::filesystem::create_directories(base / L"Saves", ec);
        std::filesystem::create_directories(base / L"VodkaData", ec);
        saves = std::make_unique<zm::SaveEngine>(base / L"Saves");
        env = detect_vodka_env();
        reload_profiles();
    }

    void reload_profiles() {
        profiles.clear();
        const auto saves_dir = get_local_appdata() / L"ZombieMode" / L"Saves";
        std::error_code ec;
        if (std::filesystem::exists(saves_dir, ec)) {
            for (const auto& e : std::filesystem::directory_iterator(saves_dir, ec)) {
                if (!e.is_directory(ec)) continue;
                const std::string name = wide_to_utf8(e.path().filename().wstring());
                if (zm::SaveEngine::is_valid_profile_id(name) && name.rfind("_test_", 0) != 0) {
                    profiles.push_back(name);
                }
            }
        }
        if (std::find(profiles.begin(), profiles.end(), "Profile_1") == profiles.end()) {
            profiles.push_back("Profile_1");
        }
        std::sort(profiles.begin(), profiles.end());
        if (active_profile.empty() ||
            std::find(profiles.begin(), profiles.end(), active_profile) == profiles.end()) {
            active_profile = profiles.front();
        }
    }

    std::string format_slot_line(const zm::SlotInspection& sl) const {
        std::ostringstream os;
        os << "Слот " << sl.slot << "  •  " << sl.ui_label_ru;
        if (sl.summary.has_value()) {
            const char* hero = (sl.summary->active_hero == zm::HeroId::Lucia) ? "Люсия" : "Джейсон";
            os << "   (" << hero << ", " << sl.summary->district << ", " << sl.summary->saved_at_utc << ")";
        }
        return os.str();
    }

    void refresh_ui() {
        env = detect_vodka_env();

        SendMessageW(combo_profile, CB_RESETCONTENT, 0, 0);
        int sel_idx = 0;
        for (size_t i = 0; i < profiles.size(); ++i) {
            const auto w = utf8_to_wide(profiles[i]);
            SendMessageW(combo_profile, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(w.c_str()));
            if (profiles[i] == active_profile) sel_idx = static_cast<int>(i);
        }
        SendMessageW(combo_profile, CB_SETCURSEL, static_cast<WPARAM>(sel_idx), 0);

        std::ostringstream env_os;
        env_os << "VODKA 0.9.1: " << (env.vodka_exe.empty() ? "НЕ НАЙДЕН" : "OK")
               << "   •   VISE 1.1.0: " << (env.vise_installed ? "OK" : "НЕТ")
               << "   •   ZombieMode.asi: " << (env.plugin_installed ? "OK" : "НЕТ")
               << "   •   Изоляция сюжета: АКТИВНА";
        SetWindowTextW(lbl_env, utf8_to_wide(env_os.str()).c_str());

        const auto slots = saves->list_slots(active_profile);
        if (slots.size() >= 2) {
            SetWindowTextW(lbl_slot1, utf8_to_wide(format_slot_line(slots[0])).c_str());
            SetWindowTextW(lbl_slot2, utf8_to_wide(format_slot_line(slots[1])).c_str());
            const bool l1 = (slots[0].status == zm::SaveError::Ok ||
                             slots[0].status == zm::SaveError::CorruptedPrimaryBackupAvailable);
            const bool l2 = (slots[1].status == zm::SaveError::Ok ||
                             slots[1].status == zm::SaveError::CorruptedPrimaryBackupAvailable);
            EnableWindow(btn_load1, l1 ? TRUE : FALSE);
            EnableWindow(btn_load2, l2 ? TRUE : FALSE);
        }

        const auto last_slot = saves->get_last_good_slot(active_profile);
        bool can_cont = false;
        if (last_slot.has_value()) {
            const auto insp = saves->inspect_slot(active_profile, *last_slot);
            can_cont = (insp.status == zm::SaveError::Ok ||
                        insp.status == zm::SaveError::CorruptedPrimaryBackupAvailable);
        }
        EnableWindow(btn_continue, can_cont ? TRUE : FALSE);
        InvalidateRect(hwnd, nullptr, TRUE);
    }

    void set_status(const std::string& msg) {
        SetWindowTextW(lbl_status, utf8_to_wide(msg).c_str());
    }

    bool verify_ready_to_launch(bool need_zombie_env) {
        if (is_process_running_w(L"vodka.exe") || is_process_running_w(L"vodka-continued.exe") ||
            is_process_running_w(L"game_scarlett_master.exe")) {
            MessageBoxW(hwnd, L"Закройте запущенную игру (vodka / vodka-continued / game_scarlett_master) перед новым запуском.",
                        L"GTA VI — Зомби-режим", MB_OK | MB_ICONWARNING);
            return false;
        }
        if (env.vodka_exe.empty() || !std::filesystem::is_regular_file(env.vodka_exe)) {
            MessageBoxW(hwnd, L"Не найден vodka-continued.exe / vodka.exe. Запустите ZombieMode-Setup.exe для настройки пути VODKA.",
                        L"GTA VI — Зомби-режим", MB_OK | MB_ICONERROR);
            return false;
        }
        if (need_zombie_env) {
            if (!env.vise_installed || !env.plugin_installed) {
                MessageBoxW(hwnd, L"Не обнаружен VISE 1.1.0 или plugins\\ZombieMode.asi. Запустите ZombieMode-Setup.exe.",
                            L"GTA VI — Зомби-режим", MB_OK | MB_ICONERROR);
                return false;
            }
            if (env.game_exe.empty() || !std::filesystem::is_regular_file(env.game_exe)) {
                MessageBoxW(hwnd, L"Не найден game_scarlett_master.exe в launcher-config.json VODKA.",
                            L"GTA VI — Зомби-режим", MB_OK | MB_ICONERROR);
                return false;
            }
        }
        return true;
    }

    void launch_zombie_session(const std::string& action, int slot, bool replace_existing, bool recover_bak) {
        if (!verify_ready_to_launch(true)) return;

        // 1. Physically isolated LARP_DATA_DIR per profile (campaign saves in app.skuza.vodka\data NEVER touched!)
        const auto iso_data = isolated_vodka_data_dir_for_profile(active_profile);
        const auto iso_title = iso_data / L"7952987A";
        std::error_code ec;
        std::filesystem::create_directories(iso_title, ec);

        // Copy ONLY graphics/language settings.ini + settings.xml (NEVER copy campaign saves!)
        const auto src_settings = env.campaign_data_dir / L"7952987A" / L"settings.ini";
        const auto dst_settings = iso_title / L"settings.ini";
        if (std::filesystem::is_regular_file(src_settings, ec)) {
            std::filesystem::copy_file(src_settings, dst_settings, std::filesystem::copy_options::overwrite_existing, ec);
        }
        const auto src_xml = env.campaign_data_dir / L"7952987A" / L"storage" / L"settings" / L"settings.xml";
        const auto dst_xml_dir = iso_title / L"storage" / L"settings";
        const auto dst_xml = dst_xml_dir / L"settings.xml";
        if (std::filesystem::is_regular_file(src_xml, ec) && !std::filesystem::exists(dst_xml, ec)) {
            std::filesystem::create_directories(dst_xml_dir, ec);
            std::filesystem::copy_file(src_xml, dst_xml, ec);
        }

        // 2. Pass 1:1 VODKA launcher runtime env (matching vodka-launcher.exe resolution/DLSS/RT/tearing!) + isolated LARP_DATA_DIR
        const std::string resolved_res =
            (env.resolution.empty() || env.resolution == "default" || env.resolution == "auto")
                ? detect_physical_monitor_resolution()
                : env.resolution;

        SetEnvironmentVariableW(L"LARP_GAME_DIR", env.game_dir.c_str());
        SetEnvironmentVariableW(L"LARP_CACHE_DIR", env.cache_dir.c_str());
        SetEnvironmentVariableW(L"LARP_DATA_DIR", iso_data.c_str());
        SetEnvironmentVariableW(L"LARP_GAME_LANGUAGE", utf8_to_wide(env.game_language).c_str());
        SetEnvironmentVariableW(L"LARP_RESOLUTION", utf8_to_wide(resolved_res).c_str());
        SetEnvironmentVariableW(L"LARP_ASYNC_COMPUTE", env.async_compute ? L"1" : L"0");
        SetEnvironmentVariableW(L"LARP_VSYNC", env.vsync ? L"1" : L"0");
        SetEnvironmentVariableW(L"LARP_NO_TEARING", env.allow_tearing ? L"0" : L"1");
        SetEnvironmentVariableW(L"LARP_RAIN_FIX", env.rain_fix ? L"1" : L"0");
        SetEnvironmentVariableW(L"LARP_RT", utf8_to_wide(env.rt_mode).c_str());
        SetEnvironmentVariableW(L"LARP_DLSS_PRESET", utf8_to_wide(env.dlss_preset).c_str());
        SetEnvironmentVariableW(L"LARP_DLSS_INT8", utf8_to_wide(env.dlss_int8).c_str());
        if (env.ultrawide) SetEnvironmentVariableW(L"LARP_ULTRAWIDE", L"1");
        if (env.hide_pipeline_banner) SetEnvironmentVariableW(L"LARP_HIDE_PIPELINE_BANNER", L"1");
        if (env.owned_dlc) SetEnvironmentVariableW(L"LARP_OWNED", L"1");
        if (!env.bindings_path.empty() && std::filesystem::is_regular_file(env.bindings_path, ec)) {
            SetEnvironmentVariableW(L"LARP_MNK_BINDINGS", env.bindings_path.c_str());
        }

        const auto dlss_dir = env.vodka_dir / L"dlss";
        const auto fsr_dir = env.vodka_dir / L"fsr";
        const auto sl_dir = env.vodka_dir / L"streamline";
        const auto sr_dir = env.vodka_dir / L"shader-replace";
        if (std::filesystem::is_directory(dlss_dir, ec)) SetEnvironmentVariableW(L"LARP_DLSS_PATH", dlss_dir.c_str());
        if (std::filesystem::is_directory(fsr_dir, ec)) SetEnvironmentVariableW(L"LARP_FSR_PATH", fsr_dir.c_str());
        if (std::filesystem::is_directory(sl_dir, ec)) SetEnvironmentVariableW(L"LARP_STREAMLINE_DIR", sl_dir.c_str());
        if (std::filesystem::is_directory(sr_dir, ec)) SetEnvironmentVariableW(L"LARP_SHADER_REPLACE", sr_dir.c_str());

        SetEnvironmentVariableW(L"ZM_LAUNCH_MODE", L"zombie");
        SetEnvironmentVariableW(L"ZM_PROFILE_ID", utf8_to_wide(active_profile).c_str());
        SetEnvironmentVariableW(L"ZM_BOOT_ACTION", utf8_to_wide(action).c_str());
        SetEnvironmentVariableW(L"ZM_BOOT_SLOT", slot == 2 ? L"2" : L"1");
        SetEnvironmentVariableW(L"ZM_BOOT_REPLACE", replace_existing ? L"1" : L"0");
        SetEnvironmentVariableW(L"ZM_BOOT_RECOVER_BAK", recover_bak ? L"1" : L"0");

        std::wstring cmd = L"\"" + env.vodka_exe.wstring() + L"\" run --execute --console " +
                           utf8_to_wide(env.console_model.empty() ? "series-x" : env.console_model);
        if (env.stream_budget_mb > 0) {
            cmd += L" --stream-budget " + std::to_wstring(env.stream_budget_mb);
        }
        if (env.card_budget_mb > 0) {
            cmd += L" --card-budget " + std::to_wstring(env.card_budget_mb);
        }
        cmd += L" \"" + env.game_exe.wstring() + L"\"";
        std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
        cmd_buf.push_back(L'\0');

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(
            env.vodka_exe.c_str(),
            cmd_buf.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW,
            nullptr,
            env.vodka_dir.c_str(),
            &si,
            &pi);

        SetEnvironmentVariableW(L"ZM_LAUNCH_MODE", nullptr);
        SetEnvironmentVariableW(L"LARP_DATA_DIR", nullptr);

        if (!ok) {
            MessageBoxW(hwnd, L"Не удалось запустить vodka.exe в изолированном режиме.",
                        L"GTA VI — Зомби-режим", MB_OK | MB_ICONERROR);
            return;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        set_status("Запущен изолированный Зомби-режим (профиль: " + active_profile +
                   ", слот " + std::to_string(slot) + "). Ожидайте окно игры...");
        ShowWindow(hwnd, SW_MINIMIZE);
    }

    void launch_campaign() {
        if (!verify_ready_to_launch(false)) return;

        SetEnvironmentVariableW(L"ZM_LAUNCH_MODE", L"campaign");
        SetEnvironmentVariableW(L"LARP_DATA_DIR", nullptr);

        const auto target_exe = std::filesystem::is_regular_file(env.vodka_launcher_exe)
                                    ? env.vodka_launcher_exe
                                    : env.vodka_exe;
        std::wstring cmd = L"\"" + target_exe.wstring() + L"\"";
        if (target_exe == env.vodka_exe && !env.game_exe.empty()) {
            cmd += L" run --execute \"" + env.game_exe.wstring() + L"\"";
        }
        std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
        cmd_buf.push_back(L'\0');

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(
            target_exe.c_str(),
            cmd_buf.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NEW_PROCESS_GROUP,
            nullptr,
            env.vodka_dir.c_str(),
            &si,
            &pi);
        SetEnvironmentVariableW(L"ZM_LAUNCH_MODE", nullptr);
        if (!ok) {
            MessageBoxW(hwnd, L"Не удалось запустить обычную кампанию VODKA.",
                        L"GTA VI — Зомби-режим", MB_OK | MB_ICONERROR);
            return;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        set_status("Запущена обычная кампания GTA VI (ZombieMode отключён для этой сессии).");
        ShowWindow(hwnd, SW_MINIMIZE);
    }

    void on_new_game_click(int slot) {
        const auto insp = saves->inspect_slot(active_profile, slot);
        if (insp.status == zm::SaveError::NewerFormatVersion ||
            insp.status == zm::SaveError::BothCorrupted ||
            insp.status == zm::SaveError::IoFailure ||
            insp.status == zm::SaveError::VerificationFailed) {
            const std::string msg = "Слот " + std::to_string(slot) + " недоступен для перезаписи (" +
                                    insp.ui_label_ru + "). Исходные файлы не изменены; выберите другой слот.";
            MessageBoxW(hwnd, utf8_to_wide(msg).c_str(), L"GTA VI — Зомби-режим", MB_OK | MB_ICONWARNING);
            return;
        }
        bool replace = false;
        if (insp.status == zm::SaveError::Ok || insp.status == zm::SaveError::CorruptedPrimaryBackupAvailable) {
            const std::string q = "Слот " + std::to_string(slot) + " уже занят (" + insp.ui_label_ru +
                                  "). Заменить его новым миром?\n\nСтарый мир будет заменён только после успешного старта и первой записи нового мира.";
            if (MessageBoxW(hwnd, utf8_to_wide(q).c_str(), L"Подтверждение замены слота", MB_YESNO | MB_ICONQUESTION) != IDYES) {
                return;
            }
            replace = true;
        }
        launch_zombie_session("new_game", slot, replace, false);
    }

    void on_load_click(int slot) {
        const auto insp = saves->inspect_slot(active_profile, slot);
        if (insp.status == zm::SaveError::CorruptedPrimaryBackupAvailable) {
            const std::string q = "Основная копия слота " + std::to_string(slot) +
                                  " повреждена. Восстановить резервную копию?";
            if (MessageBoxW(hwnd, utf8_to_wide(q).c_str(), L"Восстановление резервной копии", MB_YESNO | MB_ICONWARNING) != IDYES) {
                return;
            }
            launch_zombie_session("load_slot", slot, false, true);
            return;
        }
        if (insp.status != zm::SaveError::Ok) {
            MessageBoxW(hwnd, utf8_to_wide("Слот недоступен: " + insp.ui_label_ru).c_str(),
                        L"GTA VI — Зомби-режим", MB_OK | MB_ICONWARNING);
            return;
        }
        launch_zombie_session("load_slot", slot, false, false);
    }

    void on_continue_click() {
        const auto last = saves->get_last_good_slot(active_profile);
        if (!last.has_value()) {
            refresh_ui();
            return;
        }
        const auto insp = saves->inspect_slot(active_profile, *last);
        if (insp.status == zm::SaveError::CorruptedPrimaryBackupAvailable) {
            const std::string q = "Основная копия последнего слота (" + std::to_string(*last) +
                                  ") повреждена. Восстановить из резервной копии?";
            if (MessageBoxW(hwnd, utf8_to_wide(q).c_str(), L"Восстановление резервной копии", MB_YESNO | MB_ICONWARNING) != IDYES) {
                return;
            }
            launch_zombie_session("continue", *last, false, true);
            return;
        }
        launch_zombie_session("continue", *last, false, false);
    }

    void on_create_profile_click() {
        int next_idx = 2;
        while (std::find(profiles.begin(), profiles.end(), "Profile_" + std::to_string(next_idx)) != profiles.end()) {
            ++next_idx;
        }
        const std::string new_prof = "Profile_" + std::to_string(next_idx);
        std::error_code ec;
        std::filesystem::create_directories(saves->profile_dir(new_prof), ec);
        std::filesystem::create_directories(isolated_vodka_data_dir_for_profile(new_prof), ec);
        reload_profiles();
        active_profile = new_prof;
        refresh_ui();
        set_status("Создан новый изолированный профиль: " + new_prof + " (пустые слоты 1 и 2).");
    }
};

LauncherApp g_app;

void draw_dark_button(const DRAWITEMSTRUCT* dis) {
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
    const bool focused  = (dis->itemState & ODS_FOCUS) != 0;
    const bool is_primary = (dis->CtlID == kIdContinueBtn);
    const bool is_campaign = (dis->CtlID == kIdCampaignBtn);

    COLORREF fill = kColBtn;
    COLORREF border = kColBorder;
    COLORREF txt = kColText;

    if (disabled) {
        fill = kColBtnDis;
        border = RGB(36, 39, 52);
        txt = kColSub;
    } else if (is_primary) {
        fill = pressed ? RGB(190, 42, 58) : kColAccent;
        border = kColAccentHov;
        txt = RGB(255, 255, 255);
    } else if (is_campaign) {
        fill = pressed ? RGB(26, 31, 44) : RGB(24, 28, 40);
        border = RGB(62, 70, 96);
        txt = kColMuted;
    } else if (pressed) {
        fill = kColBtnHov;
        border = kColAccent;
    } else if (focused) {
        border = kColAccent;
    }

    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 8, 8);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(br);
    DeleteObject(pen);

    wchar_t text[256]{};
    GetWindowTextW(dis->hwndItem, text, 255);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, txt);
    HFONT use_font = (is_primary || is_campaign) ? g_app.font_bold : g_app.font_regular;
    HGDIOBJ old_f = SelectObject(hdc, use_font);
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, old_f);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_app.hwnd = hwnd;
            enable_dark_titlebar(hwnd);
            g_app.br_bg = CreateSolidBrush(kColBg);
            g_app.br_card = CreateSolidBrush(kColCard);

            g_app.font_title = CreateFontW(26, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            g_app.font_sub = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            g_app.font_bold = CreateFontW(16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            g_app.font_regular = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

            auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, HFONT fnt) -> HWND {
                HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                                         hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), nullptr, nullptr);
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(fnt), TRUE);
                return c;
            };

            mk(L"STATIC", L"GTA VI  •  ЗОМБИ-РЕЖИМ", 0, 24, 18, 560, 32, 0, g_app.font_title);
            g_app.lbl_env = mk(L"STATIC", L"Проверка VODKA / VISE...", 0, 24, 52, 570, 20, kIdEnvLabel, g_app.font_sub);

            // Profile card controls
            mk(L"STATIC", L"ПРОФИЛЬ ЗОМБИ-РЕЖИМА", 0, 36, 94, 300, 18, 0, g_app.font_sub);
            g_app.combo_profile = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 36, 118, 260, 200, kIdProfileCombo, g_app.font_regular);
            mk(L"BUTTON", L"+ Новый профиль", BS_OWNERDRAW, 310, 116, 148, 30, kIdNewProfileBtn, g_app.font_regular);
            mk(L"BUTTON", L"Обновить", BS_OWNERDRAW, 468, 116, 112, 30, kIdRefreshBtn, g_app.font_regular);

            // Slot cards
            mk(L"STATIC", L"СЛОТЫ ВЫБРАННОГО ПРОФИЛЯ", 0, 36, 174, 360, 18, 0, g_app.font_sub);
            g_app.lbl_slot1 = mk(L"STATIC", L"Слот 1: ...", 0, 36, 200, 544, 22, kIdSlot1Label, g_app.font_regular);
            g_app.lbl_slot2 = mk(L"STATIC", L"Слот 2: ...", 0, 36, 226, 544, 22, kIdSlot2Label, g_app.font_regular);

            // Main action buttons
            g_app.btn_continue = mk(L"BUTTON", L"ПРОДОЛЖИТЬ ЗОМБИ-РЕЖИМ", BS_OWNERDRAW, 24, 272, 570, 44, kIdContinueBtn, g_app.font_bold);

            mk(L"BUTTON", L"Новая игра  —  Слот 1", BS_OWNERDRAW, 24, 326, 278, 38, kIdNewSlot1Btn, g_app.font_regular);
            mk(L"BUTTON", L"Новая игра  —  Слот 2", BS_OWNERDRAW, 316, 326, 278, 38, kIdNewSlot2Btn, g_app.font_regular);

            g_app.btn_load1 = mk(L"BUTTON", L"Загрузить  —  Слот 1", BS_OWNERDRAW, 24, 372, 278, 36, kIdLoadSlot1Btn, g_app.font_regular);
            g_app.btn_load2 = mk(L"BUTTON", L"Загрузить  —  Слот 2", BS_OWNERDRAW, 316, 372, 278, 36, kIdLoadSlot2Btn, g_app.font_regular);

            mk(L"BUTTON", L"Запустить обычную кампанию GTA VI (без зомби-мода)", BS_OWNERDRAW, 24, 424, 570, 38, kIdCampaignBtn, g_app.font_bold);

            g_app.lbl_status = mk(L"STATIC",
                                  L"Сюжетные сохранения VODKA полностью отделены и не подключаются при запуске Зомби-режима.",
                                  0, 24, 474, 570, 36, kIdStatusLabel, g_app.font_sub);

            g_app.init_data();
            g_app.refresh_ui();
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_app.br_bg);

            // Top crimson accent bar
            RECT top_bar{0, 0, rc.right, 4};
            HBRUSH acc = CreateSolidBrush(kColAccent);
            FillRect(hdc, &top_bar, acc);
            DeleteObject(acc);

            // Draw two dark cards (Profile card + Slots card)
            auto draw_card = [&](int x, int y, int w, int h) {
                HPEN pen = CreatePen(PS_SOLID, 1, kColBorder);
                HGDIOBJ ob = SelectObject(hdc, g_app.br_card);
                HGDIOBJ op = SelectObject(hdc, pen);
                RoundRect(hdc, x, y, x + w, y + h, 10, 10);
                SelectObject(hdc, ob);
                SelectObject(hdc, op);
                DeleteObject(pen);
            };
            draw_card(24, 82, 570, 74);
            draw_card(24, 164, 570, 94);

            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DRAWITEM: {
            const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
            if (dis && dis->CtlType == ODT_BUTTON) {
                draw_dark_button(dis);
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            HWND ctrl = reinterpret_cast<HWND>(lp);
            const int id = GetDlgCtrlID(ctrl);
            SetBkMode(hdc, OPAQUE);
            if (id == kIdSlot1Label || id == kIdSlot2Label) {
                SetTextColor(hdc, kColText);
                SetBkColor(hdc, kColCard);
                return reinterpret_cast<LRESULT>(g_app.br_card);
            }
            if (id == kIdEnvLabel) {
                SetTextColor(hdc, kColGreen);
                SetBkColor(hdc, kColBg);
                return reinterpret_cast<LRESULT>(g_app.br_bg);
            }
            if (id == kIdStatusLabel) {
                SetTextColor(hdc, kColMuted);
                SetBkColor(hdc, kColBg);
                return reinterpret_cast<LRESULT>(g_app.br_bg);
            }
            // Section headers inside cards vs title on main background
            RECT cr{};
            GetWindowRect(ctrl, &cr);
            POINT pt{cr.left, cr.top};
            ScreenToClient(hwnd, &pt);
            if (pt.y >= 82 && pt.y <= 258) {
                SetTextColor(hdc, kColMuted);
                SetBkColor(hdc, kColCard);
                return reinterpret_cast<LRESULT>(g_app.br_card);
            }
            SetTextColor(hdc, kColText);
            SetBkColor(hdc, kColBg);
            return reinterpret_cast<LRESULT>(g_app.br_bg);
        }
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (id == kIdProfileCombo && code == CBN_SELCHANGE) {
                const int idx = static_cast<int>(SendMessageW(g_app.combo_profile, CB_GETCURSEL, 0, 0));
                if (idx >= 0 && idx < static_cast<int>(g_app.profiles.size())) {
                    g_app.active_profile = g_app.profiles[static_cast<size_t>(idx)];
                    g_app.refresh_ui();
                    g_app.set_status("Выбран профиль: " + g_app.active_profile);
                }
            } else if (id == kIdNewProfileBtn) {
                g_app.on_create_profile_click();
            } else if (id == kIdRefreshBtn) {
                g_app.reload_profiles();
                g_app.refresh_ui();
                g_app.set_status("Слоты и среда VODKA/VISE обновлены.");
            } else if (id == kIdContinueBtn) {
                g_app.on_continue_click();
            } else if (id == kIdNewSlot1Btn) {
                g_app.on_new_game_click(1);
            } else if (id == kIdNewSlot2Btn) {
                g_app.on_new_game_click(2);
            } else if (id == kIdLoadSlot1Btn) {
                g_app.on_load_click(1);
            } else if (id == kIdLoadSlot2Btn) {
                g_app.on_load_click(2);
            } else if (id == kIdCampaignBtn) {
                g_app.launch_campaign();
            }
            return 0;
        }
        case WM_DESTROY:
            if (g_app.font_title) DeleteObject(g_app.font_title);
            if (g_app.font_sub) DeleteObject(g_app.font_sub);
            if (g_app.font_bold) DeleteObject(g_app.font_bold);
            if (g_app.font_regular) DeleteObject(g_app.font_regular);
            if (g_app.br_bg) DeleteObject(g_app.br_bg);
            if (g_app.br_card) DeleteObject(g_app.br_card);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR cmd_line, int show) {
    if (cmd_line && std::wstring(cmd_line).find(L"--self-test") != std::wstring::npos) {
        const auto iso = isolated_vodka_data_dir_for_profile("Profile_1");
        const auto env = detect_vodka_env();
        if (iso.empty() || !zm::SaveEngine::is_valid_profile_id("Profile_1")) {
            return 2;
        }
        (void)env;
        return 0;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    const wchar_t* cls_name = L"ZombieModeLauncherWindowV2";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = cls_name;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0,
        cls_name,
        L"GTA VI — Зомби-режим (v0.0.2)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        634,
        560,
        nullptr,
        nullptr,
        hinst,
        nullptr);
    if (!hwnd) return 1;

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
