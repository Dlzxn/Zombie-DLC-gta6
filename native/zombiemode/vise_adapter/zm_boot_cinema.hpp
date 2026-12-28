#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace zm {

struct BootCinemaSelection {
    int32_t choice = 0; // 0=waiting, 1=campaign, 2=zombie
    std::string action; // "continue" | "new_game" | "load_slot"
    int slot = 1;
    bool replace = false;
    bool recover_bak = false;
};

struct DecodedRgbaImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba; // width * height * 4 (R,G,B,A)
};

// Starts the full-screen GTA VI split-screen mode selector + seamless artwork loading window on its own UI thread.
void boot_cinema_launch(const std::string& profile_hint, const std::filesystem::path& saves_root);

// Thread-safe state queries used by AutoloadTask detour and ViseGameAdapter.
int32_t boot_cinema_get_choice();
bool boot_cinema_is_running();
BootCinemaSelection boot_cinema_take_selection();

// Feeds live world-streaming progress (0..1) and Russian stage description into the loading slideshow.
void boot_cinema_set_loading_status(float progress_01, const std::string& detail_utf8);

// Signals that Key Lento is 100% streamed and ready (starts smooth layered fade-out straight into gameplay!).
void boot_cinema_signal_world_ready(bool failed = false);

// Forces immediate close on plugin shutdown.
void boot_cinema_force_close();

// Decodes a slide artwork from ZombieModeArt/ into RGBA8 for VISE ABI 1.10 in-game DX12 loading canvas.
bool boot_cinema_decode_art_rgba(const wchar_t* filename, uint32_t max_w, uint32_t max_h, DecodedRgbaImage& out);

} // namespace zm
