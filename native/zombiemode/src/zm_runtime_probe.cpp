#include "zm_runtime_probe.hpp"
#include "zm_save_engine.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace zm {

namespace {

std::atomic<bool> g_stop_requested{false};
HANDLE g_probe_thread = nullptr;

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string get_env_utf8(const wchar_t* name) {
    wchar_t buf[1024]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) {
        return "(not set)";
    }
    return wide_to_utf8(std::wstring(buf, n));
}

std::filesystem::path get_probe_log_path() {
    wchar_t local_app[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app, MAX_PATH);
    std::filesystem::path base = (n > 0 && n < MAX_PATH) ? std::filesystem::path(local_app) : std::filesystem::temp_directory_path();
    const auto dir = base / L"ZombieMode" / L"Logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / L"probe.log";
}

void append_log(const std::filesystem::path& path, const std::string& line) {
    std::ofstream out(path, std::ios::app | std::ios::binary);
    if (!out.is_open()) return;
    out << "[" << SaveEngine::current_utc_iso() << "] " << line << "\n";
}

uint64_t snapshot_campaign_saves_fingerprint(const std::filesystem::path& saves_root, size_t& file_count_out, std::vector<std::string>& profile_ids_out) {
    file_count_out = 0;
    profile_ids_out.clear();
    uint64_t fnv = 14695981039346656037ULL;
    std::error_code ec;
    if (!std::filesystem::exists(saves_root, ec)) {
        return 0;
    }

    for (const auto& entry : std::filesystem::directory_iterator(saves_root, ec)) {
        if (entry.is_directory(ec)) {
            profile_ids_out.push_back(wide_to_utf8(entry.path().filename().wstring()));
        }
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(saves_root, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        ++file_count_out;
        const std::string rel = wide_to_utf8(entry.path().lexically_relative(saves_root).wstring());
        const uint64_t sz = entry.file_size(ec);
        const auto mtime = entry.last_write_time(ec).time_since_epoch().count();
        for (unsigned char c : rel) {
            fnv ^= c;
            fnv *= 1099511628211ULL;
        }
        fnv ^= sz;
        fnv *= 1099511628211ULL;
        fnv ^= static_cast<uint64_t>(mtime);
        fnv *= 1099511628211ULL;
    }
    return fnv;
}

std::string scan_loaded_modules_summary() {
    HMODULE mods[512]{};
    DWORD needed = 0;
    std::ostringstream ss;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) {
        return "EnumProcessModules failed";
    }
    const DWORD count = (needed / sizeof(HMODULE)) < 512 ? (needed / sizeof(HMODULE)) : 512;
    bool found_title = false;
    bool found_vise = false;
    bool found_vicehook = false;
    for (DWORD i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH]{};
        if (GetModuleFileNameW(mods[i], path, MAX_PATH) == 0) continue;
        const std::string name = wide_to_utf8(std::filesystem::path(path).filename().wstring());
        if (name.find("game_scarlett") != std::string::npos || name.find("larp-image-") != std::string::npos) {
            found_title = true;
            ss << "title_module=" << name << "@0x" << std::hex << reinterpret_cast<uintptr_t>(mods[i]) << std::dec << " ";
        } else if (name.find("vise_core") != std::string::npos) {
            found_vise = true;
        } else if (name.find("vicehook") != std::string::npos) {
            found_vicehook = true;
        }
    }
    ss << "title_mapped=" << (found_title ? "yes" : "no")
       << " vise_present=" << (found_vise ? "yes" : "no")
       << " vicehook_present=" << (found_vicehook ? "yes" : "no");
    return ss.str();
}

DWORD WINAPI probe_worker(LPVOID) {
    const auto log_path = get_probe_log_path();
    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    const std::string host_exe = wide_to_utf8(std::wstring(exe_path));

    append_log(log_path, "=== ZombieMode Native Probe v0.0.2-probe ===");
    append_log(log_path, "host_exe=" + host_exe + " pid=" + std::to_string(GetCurrentProcessId()));
    append_log(log_path, "env LARP_DATA_DIR=" + get_env_utf8(L"LARP_DATA_DIR"));
    append_log(log_path, "env LARP_MODS_DIR=" + get_env_utf8(L"LARP_MODS_DIR"));
    append_log(log_path, "env LARP_NO_MODS=" + get_env_utf8(L"LARP_NO_MODS"));
    append_log(log_path, "SAFETY_GATE=FAIL_CLOSED (Conditions A/B/C not yet live-verified; modified world launch blocked; campaign untouched)");

    // Read-only campaign saves baseline fingerprint (never writes to campaign saves!)
    std::filesystem::path saves_root;
    const std::string larp_data = get_env_utf8(L"LARP_DATA_DIR");
    if (larp_data != "(not set)") {
        saves_root = std::filesystem::path(larp_data) / "7952987A" / "saves";
    } else {
        wchar_t roaming[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"APPDATA", roaming, MAX_PATH) > 0) {
            saves_root = std::filesystem::path(roaming) / L"app.skuza.vodka" / L"data" / L"7952987A" / L"saves";
        }
    }

    size_t count_before = 0;
    std::vector<std::string> profiles;
    const uint64_t fp_before = snapshot_campaign_saves_fingerprint(saves_root, count_before, profiles);
    std::ostringstream pss;
    for (size_t i = 0; i < profiles.size(); ++i) {
        if (i) pss << ",";
        pss << profiles[i];
    }
    append_log(
        log_path,
        "campaign_saves_readonly_baseline files=" + std::to_string(count_before) +
            " profiles=[" + pss.str() + "] fingerprint=" + std::to_string(fp_before));

    // Bounded observation window (max 15 seconds, 5 checks x 3s — no infinite polling)
    for (int step = 1; step <= 5 && !g_stop_requested.load(); ++step) {
        Sleep(3000);
        if (g_stop_requested.load()) break;
        append_log(log_path, "module_probe[" + std::to_string(step) + "/5] " + scan_loaded_modules_summary());
    }

    append_log(log_path, "probe_worker complete (standing by passively until process exit).");
    return 0;
}

} // namespace

void start_runtime_probe_async() {
    g_stop_requested.store(false);
    g_probe_thread = CreateThread(nullptr, 0, probe_worker, nullptr, 0, nullptr);
}

void stop_runtime_probe() {
    g_stop_requested.store(true);
    if (g_probe_thread != nullptr) {
        WaitForSingleObject(g_probe_thread, 1500);
        CloseHandle(g_probe_thread);
        g_probe_thread = nullptr;
    }
}

} // namespace zm

extern "C" {

__declspec(dllexport) const char* __cdecl ZM_GetBuildInfo() {
    return "ZombieMode v0.0.2-probe (GTA VI 1.0.2.1 / VODKA 0.9.1 / fail-closed)";
}

__declspec(dllexport) int __cdecl ZM_GetFailClosedStatus() {
    // 1 = fail-closed active (Conditions A/B/C unconfirmed live; world launch blocked)
    return 1;
}

}
