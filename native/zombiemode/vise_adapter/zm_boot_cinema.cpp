#include "zm_boot_cinema.hpp"
#include "zm_save_engine.hpp"

// Note: Do NOT define NOMINMAX before <gdiplus.h> (MSVC GDI+ headers rely on min/max).
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <xinput.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace zm {

namespace {

std::atomic<int32_t> g_cinema_choice{0}; // 0=waiting, 1=campaign, 2=zombie
std::atomic<bool> g_cinema_running{false};
std::atomic<bool> g_cinema_force_close{false};
std::atomic<bool> g_cinema_world_ready{false};
std::atomic<bool> g_cinema_world_failed{false};
std::atomic<int32_t> g_cinema_progress_pm{80}; // permille 0..1000

std::mutex g_cinema_mu;
BootCinemaSelection g_cinema_sel{};
std::string g_cinema_loading_detail = "Инициализация Зомби-DLC...";
std::string g_cinema_profile_hint = "Profile_1";
std::filesystem::path g_cinema_saves_root;

std::mutex g_gdip_decode_mu;

std::filesystem::path get_local_appdata_cinema() {
    wchar_t buf[32768]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 32768);
    if (n > 0 && n < 32768) {
        return std::filesystem::path(buf);
    }
    return std::filesystem::temp_directory_path();
}

std::filesystem::path find_art_directory() {
    HMODULE hmod = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&find_art_directory),
            &hmod) && hmod) {
        wchar_t mod_path[32768]{};
        const DWORD n = GetModuleFileNameW(hmod, mod_path, 32768);
        if (n > 0 && n < 32768) {
            const auto candidate = std::filesystem::path(mod_path).parent_path() / L"ZombieModeArt";
            std::error_code ec;
            if (std::filesystem::is_directory(candidate, ec)) {
                return candidate;
            }
        }
    }
    const auto fallback = get_local_appdata_cinema() / L"VODKA" / L"plugins" / L"ZombieModeArt";
    std::error_code ec;
    if (std::filesystem::is_directory(fallback, ec)) {
        return fallback;
    }
    return {};
}

std::wstring utf8_to_wide_cinema(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

HWND find_game_window_cinema() {
    struct Ctx { DWORD pid; HWND best; } ctx{GetCurrentProcessId(), nullptr};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == c->pid && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
                RECT r{};
                GetWindowRect(hwnd, &r);
                if ((r.right - r.left) >= 640 && (r.bottom - r.top) >= 360) {
                    c->best = hwnd;
                    return FALSE;
                }
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

std::unique_ptr<Gdiplus::Bitmap> load_cached_art_bitmap(const std::filesystem::path& path, int max_w, int max_h) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(path, ec)) {
        return nullptr;
    }
    std::unique_ptr<Gdiplus::Bitmap> raw(Gdiplus::Bitmap::FromFile(path.c_str(), FALSE));
    if (!raw || raw->GetLastStatus() != Gdiplus::Ok) {
        return nullptr;
    }
    const int src_w = static_cast<int>(raw->GetWidth());
    const int src_h = static_cast<int>(raw->GetHeight());
    if (src_w <= 0 || src_h <= 0) return nullptr;

    float scale = 1.0f;
    if (src_w > max_w) scale = (std::min)(scale, static_cast<float>(max_w) / static_cast<float>(src_w));
    if (src_h > max_h) scale = (std::min)(scale, static_cast<float>(max_h) / static_cast<float>(src_h));
    const int dst_w = (std::max)(1, static_cast<int>(std::lround(src_w * scale)));
    const int dst_h = (std::max)(1, static_cast<int>(std::lround(src_h * scale)));

    auto cached = std::make_unique<Gdiplus::Bitmap>(dst_w, dst_h, PixelFormat32bppPARGB);
    if (!cached || cached->GetLastStatus() != Gdiplus::Ok) return nullptr;
    Gdiplus::Graphics g(cached.get());
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.DrawImage(raw.get(), 0, 0, dst_w, dst_h);
    return cached;
}

void draw_cover_ken_burns(
    Gdiplus::Graphics& g,
    Gdiplus::Bitmap* bmp,
    const Gdiplus::RectF& dst,
    float zoom,
    float pan_x,
    float pan_y,
    float alpha) {
    if (!bmp || alpha <= 0.005f) return;
    const float bw = static_cast<float>(bmp->GetWidth());
    const float bh = static_cast<float>(bmp->GetHeight());
    if (bw <= 1.0f || bh <= 1.0f || dst.Width <= 1.0f || dst.Height <= 1.0f) return;

    const float dst_aspect = dst.Width / dst.Height;
    const float src_aspect = bw / bh;
    float crop_w = bw;
    float crop_h = bh;
    if (src_aspect > dst_aspect) {
        crop_w = bh * dst_aspect;
    } else {
        crop_h = bw / dst_aspect;
    }
    const float z = clampf(zoom, 1.0f, 1.35f);
    crop_w /= z;
    crop_h /= z;

    const float max_ox = (std::max)(0.0f, (bw - crop_w) * 0.5f);
    const float max_oy = (std::max)(0.0f, (bh - crop_h) * 0.5f);
    const float sx = clampf((bw - crop_w) * 0.5f + pan_x * max_ox, 0.0f, (std::max)(0.0f, bw - crop_w));
    const float sy = clampf((bh - crop_h) * 0.5f + pan_y * max_oy, 0.0f, (std::max)(0.0f, bh - crop_h));

    if (alpha >= 0.995f) {
        g.DrawImage(bmp, dst, sx, sy, crop_w, crop_h, Gdiplus::UnitPixel);
    } else {
        Gdiplus::ImageAttributes ia;
        Gdiplus::ColorMatrix cm = {{
            {1.0f, 0.0f, 0.0f, 0.0f, 0.0f},
            {0.0f, 1.0f, 0.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f, clampf(alpha, 0.0f, 1.0f), 0.0f},
            {0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
        }};
        ia.SetColorMatrix(&cm, Gdiplus::ColorMatrixFlagsDefault, Gdiplus::ColorAdjustTypeBitmap);
        g.DrawImage(bmp, dst, sx, sy, crop_w, crop_h, Gdiplus::UnitPixel, &ia);
    }
}

enum class CinemaPage {
    ModeSelect = 0,       // Full-screen GTA VI split-screen (Left=Story, Right=Zombie DLC, Hold to select!)
    ZombieMain = 1,       // Продолжить / Новая игра / Загрузить / Назад (over live Zombie art!)
    NewGameSlots = 2,     // Слот 1 / Слот 2 / Назад
    LoadSlots = 3,        // Слот 1 / Слот 2 / Назад
    ConfirmOverwrite = 4, // Заменить / Отмена
    ConfirmBackup = 5,    // Восстановить / Отмена
    LoadingWorld = 6,     // Full-screen GTA loading artwork slideshow (hides Lucia & unloaded void 100%!)
};

struct CinemaMenuItem {
    std::wstring title;
    std::wstring subtitle;
    bool disabled = false;
    bool accent_zombie = false;
    RECT rect{};
};

static constexpr const wchar_t* kLoadingTips[5] = {
    L"СОВЕТ: Обычные зомби медлительны, но Бегунки догонят даже на спринте — держите дистанцию.",
    L"СОВЕТ: Тяжёлых зомби почти не берут выстрелы в корпус — вторая пуля в голову убивает наверняка.",
    L"СОВЕТ: Одна аптечка [H] полностью обнуляет зелёную шкалу укусов и спасает от превращения.",
    L"СОВЕТ: Нажмите [L] у двери убежища в Key Lento, чтобы запереть дом Джейсона на засов.",
    L"СОВЕТ: Около 20% жителей вооружены и отстреливаются от орды — их выстрелы привлекают зомби.",
};

struct CinemaUiState {
    CinemaPage page = CinemaPage::ModeSelect;
    int width = 1280;
    int height = 720;
    HWND hwnd = nullptr;
    HWND game_hwnd = nullptr;

    // Off-screen 32-bit DIB backbuffer for zero-flicker 60 FPS painting
    HDC mem_dc = nullptr;
    HBITMAP mem_bmp = nullptr;
    HGDIOBJ mem_old_bmp = nullptr;

    // Pre-scaled artwork bitmaps
    std::unique_ptr<Gdiplus::Bitmap> bmp_story;
    std::unique_ptr<Gdiplus::Bitmap> bmp_zombie;
    std::array<std::unique_ptr<Gdiplus::Bitmap>, 4> loading_slides;
    int loading_slide_count = 0;

    // Animation & timing
    uint64_t opened_ms = 0;
    uint64_t last_tick_ms = 0;
    double elapsed_sec = 0.0;
    double loading_elapsed_sec = 0.0;

    // Split-screen mode selector dynamics
    int focused_side = 1; // 0 = Story (Left), 1 = Zombie DLC (Right)
    int holding_side = -1; // -1 = none, 0 = holding Left, 1 = holding Right
    float hold_progress = 0.0f; // 0..1 (reaches 1.0 in ~0.68s -> confirms!)
    float split_ratio = 0.50f;  // smooth animated center divider ratio
    bool mouse_down_mode = false;
    int mouse_down_side = -1;

    // Layered fade-out state (smooth alpha 255 -> 0 when Story chosen or World READY!)
    bool fading_out = false;
    float window_alpha = 1.0f;
    double ready_hold_sec = 0.0;
    float displayed_load_progress = 0.08f;

    // Slot submenu state
    int selected = 0;
    int hovered = -1;
    int pending_slot = 1;
    bool pending_from_continue = false;
    uint16_t prev_pad = 0xFFFFu;
    int prev_stick_y = 0;
    std::string profile_id;
    std::unique_ptr<SaveEngine> saves;
    std::vector<SlotInspection> slots;
    std::optional<int> last_good_slot;
    std::vector<CinemaMenuItem> items;
    std::wstring panel_title;
    std::wstring panel_subtitle;
    std::wstring error_banner;

    void create_backbuffer(int w, int h) {
        destroy_backbuffer();
        width = (std::max)(640, w);
        height = (std::max)(360, h);
        HDC screen_dc = GetDC(nullptr);
        mem_dc = CreateCompatibleDC(screen_dc);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        mem_bmp = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        mem_old_bmp = SelectObject(mem_dc, mem_bmp);
        ReleaseDC(nullptr, screen_dc);
    }

    void destroy_backbuffer() {
        if (mem_dc) {
            if (mem_old_bmp) SelectObject(mem_dc, mem_old_bmp);
            if (mem_bmp) DeleteObject(mem_bmp);
            DeleteDC(mem_dc);
        }
        mem_dc = nullptr;
        mem_bmp = nullptr;
        mem_old_bmp = nullptr;
    }

    void load_artworks() {
        const auto art_dir = find_art_directory();
        if (art_dir.empty()) return;
        bmp_story = load_cached_art_bitmap(art_dir / L"mode_story.jpg", 1600, 900);
        bmp_zombie = load_cached_art_bitmap(art_dir / L"mode_zombie.jpg", 1600, 900);

        const wchar_t* slide_names[4] = {
            L"load_slide_1.jpg",
            L"load_slide_2.jpg",
            L"load_slide_3.jpg",
            L"mode_zombie.jpg",
        };
        loading_slide_count = 0;
        for (int i = 0; i < 4; ++i) {
            auto b = load_cached_art_bitmap(art_dir / slide_names[i], 1600, 900);
            if (b) {
                loading_slides[static_cast<size_t>(loading_slide_count++)] = std::move(b);
            }
        }
    }

    void release_artworks() {
        bmp_story.reset();
        bmp_zombie.reset();
        for (auto& s : loading_slides) s.reset();
        loading_slide_count = 0;
    }

    void refresh_slots() {
        if (!saves) {
            std::filesystem::path root;
            {
                std::lock_guard<std::mutex> lk(g_cinema_mu);
                root = g_cinema_saves_root;
                profile_id = g_cinema_profile_hint;
            }
            if (root.empty()) root = get_local_appdata_cinema() / L"ZombieMode" / L"Saves";
            if (profile_id.empty()) profile_id = "Profile_1";
            saves = std::make_unique<SaveEngine>(root);
        }
        slots = saves->list_slots(profile_id);
        last_good_slot = saves->get_last_good_slot(profile_id);
    }

    std::wstring short_slot_sub(const SlotInspection& sl) const {
        if (sl.status == SaveError::EmptySlot) return L"Пустой слот";
        if (sl.summary.has_value()) {
            const std::string hero = (sl.summary->active_hero == HeroId::Lucia) ? "Люсия" : "Джейсон";
            std::string t = sl.summary->saved_at_utc;
            if (t.size() >= 16) t = t.substr(0, 10) + " " + t.substr(11, 5);
            std::string s = hero + "  •  " + sl.summary->district + "  •  " + t;
            if (sl.status == SaveError::CorruptedPrimaryBackupAvailable) s += "  (резервная копия)";
            return utf8_to_wide_cinema(s);
        }
        return utf8_to_wide_cinema(sl.ui_label_ru);
    }

    void rebuild_items() {
        items.clear();
        error_banner.clear();
        if (page == CinemaPage::ZombieMain) {
            refresh_slots();
            panel_title = L"ЗОМБИ-DLC";
            panel_subtitle = L"Изолированные сохранения выживания";
            std::wstring cont_sub = L"Нет активного сохранения";
            bool can_cont = false;
            if (last_good_slot.has_value()) {
                can_cont = true;
                for (const auto& sl : slots) {
                    if (sl.slot == *last_good_slot) {
                        cont_sub = L"Слот " + std::to_wstring(sl.slot) + L"  •  " + short_slot_sub(sl);
                        break;
                    }
                }
            }
            items.push_back({L"Продолжить", cont_sub, !can_cont, true, {}});
            items.push_back({L"Новая игра", L"Начать День 1 в Key Lento", false, false, {}});
            items.push_back({L"Загрузить сохранение", L"Выбрать слот выживания", false, false, {}});
            items.push_back({L"Назад к выбору режима", L"", false, false, {}});
        } else if (page == CinemaPage::NewGameSlots || page == CinemaPage::LoadSlots) {
            refresh_slots();
            panel_title = (page == CinemaPage::NewGameSlots) ? L"НОВАЯ ИГРА" : L"ЗАГРУЗИТЬ";
            panel_subtitle = (page == CinemaPage::NewGameSlots)
                                 ? L"Выберите слот для нового мира выживания"
                                 : L"Выберите сохранённый мир выживания";
            for (const auto& sl : slots) {
                const bool dis = (page == CinemaPage::LoadSlots &&
                                  sl.status != SaveError::Ok &&
                                  sl.status != SaveError::CorruptedPrimaryBackupAvailable);
                items.push_back({L"Слот " + std::to_wstring(sl.slot), short_slot_sub(sl), dis, sl.slot == 1, {}});
            }
            items.push_back({L"Назад", L"", false, false, {}});
        } else if (page == CinemaPage::ConfirmOverwrite) {
            panel_title = L"ЗАМЕНИТЬ СЛОТ " + std::to_wstring(pending_slot) + L"?";
            panel_subtitle = L"Текущее сохранение в этом слоте будет перезаписано";
            items.push_back({L"Заменить и начать заново", L"", false, true, {}});
            items.push_back({L"Отмена", L"", false, false, {}});
        } else if (page == CinemaPage::ConfirmBackup) {
            panel_title = L"ВОССТАНОВИТЬ КОПИЮ?";
            panel_subtitle = L"Основной файл повреждён, но резервная копия цела";
            items.push_back({L"Загрузить резервную копию", L"", false, true, {}});
            items.push_back({L"Отмена", L"", false, false, {}});
        }

        // Right-side translucent glass card geometry scaled to current screen
        const float sc = clampf(static_cast<float>(height) / 1080.0f, 0.72f, 1.45f);
        const int card_w = static_cast<int>(520.0f * sc);
        const int card_right = width - static_cast<int>(84.0f * sc);
        const int card_left = card_right - card_w;
        const int pad_x = static_cast<int>(36.0f * sc);
        const int row_h = static_cast<int>(74.0f * sc);
        const int back_h = static_cast<int>(54.0f * sc);
        const int gap = static_cast<int>(12.0f * sc);

        int total_h = static_cast<int>(136.0f * sc);
        for (const auto& it : items) {
            total_h += (it.subtitle.empty() ? back_h : row_h) + gap;
        }
        const int card_top = (std::max)(static_cast<int>(60.0f * sc), (height - total_h) / 2);
        int y = card_top + static_cast<int>(118.0f * sc);
        for (auto& it : items) {
            const int h = it.subtitle.empty() ? back_h : row_h;
            it.rect = {card_left + pad_x, y, card_right - pad_x, y + h};
            y += h + gap;
        }

        if (selected < 0 || selected >= static_cast<int>(items.size()) || items[static_cast<size_t>(selected)].disabled) {
            selected = 0;
            for (size_t i = 0; i < items.size(); ++i) {
                if (!items[i].disabled) {
                    selected = static_cast<int>(i);
                    break;
                }
            }
        }
        hovered = -1;
    }
};

CinemaUiState* g_ui = nullptr;

void begin_zombie_loading_screen(CinemaUiState& ui, const std::string& action, int slot, bool replace, bool recover_bak) {
    {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        g_cinema_sel.choice = 2;
        g_cinema_sel.action = action;
        g_cinema_sel.slot = slot;
        g_cinema_sel.replace = replace;
        g_cinema_sel.recover_bak = recover_bak;
        g_cinema_loading_detail = "Запуск изолированного Зомби-DLC...";
    }
    g_cinema_world_ready.store(false, std::memory_order_release);
    g_cinema_world_failed.store(false, std::memory_order_release);
    g_cinema_progress_pm.store(80, std::memory_order_release);

    // Stay full-screen & transition straight into GTA VI Artwork Loading Slideshow!
    // Unblock AutoloadTask NOW while our loading art completely masks Lucia & the unloaded void!
    ui.page = CinemaPage::LoadingWorld;
    ui.loading_elapsed_sec = 0.0;
    ui.displayed_load_progress = 0.08f;
    ui.ready_hold_sec = 0.0;
    ui.fading_out = false;
    ui.window_alpha = 1.0f;
    g_cinema_choice.store(2, std::memory_order_release);
}

void begin_story_mode_fadeout(CinemaUiState& ui) {
    {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        g_cinema_sel.choice = 1;
    }
    g_cinema_choice.store(1, std::memory_order_release);
    ui.fading_out = true;
}

void activate_submenu_item(CinemaUiState& ui, int idx) {
    if (idx < 0 || idx >= static_cast<int>(ui.items.size())) return;
    if (ui.items[static_cast<size_t>(idx)].disabled) return;

    if (ui.page == CinemaPage::ZombieMain) {
        if (idx == 0 && ui.last_good_slot.has_value()) {
            const int s = *ui.last_good_slot;
            for (const auto& sl : ui.slots) {
                if (sl.slot == s && sl.status == SaveError::CorruptedPrimaryBackupAvailable) {
                    ui.pending_slot = s;
                    ui.pending_from_continue = true;
                    ui.page = CinemaPage::ConfirmBackup;
                    ui.selected = 0;
                    ui.rebuild_items();
                    return;
                }
            }
            begin_zombie_loading_screen(ui, "continue", s, false, false);
        } else if (idx == 1) {
            ui.page = CinemaPage::NewGameSlots;
            ui.selected = 0;
            ui.rebuild_items();
        } else if (idx == 2) {
            ui.page = CinemaPage::LoadSlots;
            ui.selected = 0;
            ui.rebuild_items();
        } else if (idx == 3) {
            ui.page = CinemaPage::ModeSelect;
            ui.focused_side = 1;
            ui.holding_side = -1;
            ui.hold_progress = 0.0f;
        }
        return;
    }

    if (ui.page == CinemaPage::NewGameSlots) {
        if (idx == 0 || idx == 1) {
            const int slot = idx + 1;
            const auto& sl = ui.slots[static_cast<size_t>(idx)];
            if (sl.status == SaveError::NewerFormatVersion || sl.status == SaveError::BothCorrupted ||
                sl.status == SaveError::IoFailure || sl.status == SaveError::VerificationFailed) {
                ui.error_banner = L"Слот " + std::to_wstring(slot) + L" недоступен — выберите другой";
                return;
            }
            if (sl.status == SaveError::Ok || sl.status == SaveError::CorruptedPrimaryBackupAvailable) {
                ui.pending_slot = slot;
                ui.page = CinemaPage::ConfirmOverwrite;
                ui.selected = 0;
                ui.rebuild_items();
                return;
            }
            begin_zombie_loading_screen(ui, "new_game", slot, false, false);
        } else {
            ui.page = CinemaPage::ZombieMain;
            ui.selected = 1;
            ui.rebuild_items();
        }
        return;
    }

    if (ui.page == CinemaPage::LoadSlots) {
        if (idx == 0 || idx == 1) {
            const int slot = idx + 1;
            const auto& sl = ui.slots[static_cast<size_t>(idx)];
            if (sl.status == SaveError::CorruptedPrimaryBackupAvailable) {
                ui.pending_slot = slot;
                ui.pending_from_continue = false;
                ui.page = CinemaPage::ConfirmBackup;
                ui.selected = 0;
                ui.rebuild_items();
                return;
            }
            begin_zombie_loading_screen(ui, "load_slot", slot, false, false);
        } else {
            ui.page = CinemaPage::ZombieMain;
            ui.selected = 2;
            ui.rebuild_items();
        }
        return;
    }

    if (ui.page == CinemaPage::ConfirmOverwrite) {
        if (idx == 0) {
            begin_zombie_loading_screen(ui, "new_game", ui.pending_slot, true, false);
        } else {
            ui.page = CinemaPage::NewGameSlots;
            ui.selected = ui.pending_slot - 1;
            ui.rebuild_items();
        }
        return;
    }

    if (ui.page == CinemaPage::ConfirmBackup) {
        if (idx == 0) {
            begin_zombie_loading_screen(ui, ui.pending_from_continue ? "continue" : "load_slot",
                                        ui.pending_slot, false, true);
        } else {
            ui.page = ui.pending_from_continue ? CinemaPage::ZombieMain : CinemaPage::LoadSlots;
            ui.selected = 0;
            ui.rebuild_items();
        }
    }
}

void submenu_go_back(CinemaUiState& ui) {
    if (ui.page == CinemaPage::ModeSelect || ui.page == CinemaPage::LoadingWorld) return;
    if (ui.page == CinemaPage::ZombieMain) {
        ui.page = CinemaPage::ModeSelect;
        ui.focused_side = 1;
        ui.holding_side = -1;
        ui.hold_progress = 0.0f;
    } else if (ui.page == CinemaPage::NewGameSlots || ui.page == CinemaPage::LoadSlots) {
        ui.page = CinemaPage::ZombieMain;
        ui.selected = 0;
        ui.rebuild_items();
    } else if (ui.page == CinemaPage::ConfirmOverwrite) {
        ui.page = CinemaPage::NewGameSlots;
        ui.selected = ui.pending_slot - 1;
        ui.rebuild_items();
    } else if (ui.page == CinemaPage::ConfirmBackup) {
        ui.page = ui.pending_from_continue ? CinemaPage::ZombieMain : CinemaPage::LoadSlots;
        ui.selected = 0;
        ui.rebuild_items();
    }
}

void submenu_move_cursor(CinemaUiState& ui, int dir) {
    const int n = static_cast<int>(ui.items.size());
    if (n <= 1) return;
    for (int step = 0; step < n; ++step) {
        ui.selected = (ui.selected + dir + n) % n;
        if (!ui.items[static_cast<size_t>(ui.selected)].disabled) break;
    }
    ui.hovered = -1;
}

void draw_shadow_text(
    Gdiplus::Graphics& g,
    const std::wstring& txt,
    const Gdiplus::Font& font,
    const Gdiplus::RectF& rect,
    const Gdiplus::StringFormat& fmt,
    const Gdiplus::Color& col,
    float shadow_px = 2.0f) {
    Gdiplus::SolidBrush sb(Gdiplus::Color(static_cast<BYTE>(col.GetA() * 0.72f), 6, 8, 12));
    Gdiplus::RectF sr = rect;
    sr.X += shadow_px;
    sr.Y += shadow_px;
    g.DrawString(txt.c_str(), -1, &font, sr, &fmt, &sb);
    Gdiplus::SolidBrush tb(col);
    g.DrawString(txt.c_str(), -1, &font, rect, &fmt, &tb);
}

void render_mode_select(Gdiplus::Graphics& g, CinemaUiState& ui) {
    const float W = static_cast<float>(ui.width);
    const float H = static_cast<float>(ui.height);
    const float sc = clampf(H / 1080.0f, 0.72f, 1.45f);
    const float t = static_cast<float>(ui.elapsed_sec);

    const float slash = 54.0f * sc;
    const float split_x = W * ui.split_ratio;

    // 1. LEFT HALF — STORY MODE (clipped polygon)
    {
        Gdiplus::GraphicsState st = g.Save();
        Gdiplus::PointF left_poly[4] = {
            {0.0f, 0.0f},
            {split_x + slash, 0.0f},
            {split_x - slash, H},
            {0.0f, H},
        };
        Gdiplus::GraphicsPath lp;
        lp.AddPolygon(left_poly, 4);
        g.SetClip(&lp);

        const bool active = (ui.focused_side == 0);
        const bool holding = (ui.holding_side == 0 && ui.hold_progress > 0.01f);
        const float zoom = 1.07f + 0.035f * std::sin(t * 0.28f) + (active ? 0.03f : 0.0f) + (holding ? ui.hold_progress * 0.05f : 0.0f);
        const float px = 0.25f * std::sin(t * 0.19f);
        const float py = 0.18f * std::cos(t * 0.16f);

        if (ui.bmp_story) {
            draw_cover_ken_burns(g, ui.bmp_story.get(), {0.0f, 0.0f, W * 0.68f, H}, zoom, px, py, 1.0f);
        } else {
            Gdiplus::LinearGradientBrush fb(
                Gdiplus::PointF(0, 0), Gdiplus::PointF(W * 0.6f, H),
                Gdiplus::Color(255, 224, 92, 138), Gdiplus::Color(255, 38, 22, 62));
            g.FillRectangle(&fb, 0.0f, 0.0f, W, H);
        }

        // Dim inactive side; brighten focused/holding side
        const BYTE dim_a = holding ? 22 : (active ? 44 : 138);
        Gdiplus::SolidBrush dim(Gdiplus::Color(dim_a, 10, 8, 18));
        g.FillRectangle(&dim, 0.0f, 0.0f, W, H);

        // Warm sunset bottom readability gradient
        Gdiplus::LinearGradientBrush vg(
            Gdiplus::PointF(0, H * 0.45f), Gdiplus::PointF(0, H),
            Gdiplus::Color(0, 14, 10, 22), Gdiplus::Color(232, 14, 10, 22));
        g.FillRectangle(&vg, 0.0f, H * 0.45f, W, H * 0.55f);

        g.Restore(st);
    }

    // 2. RIGHT HALF — ZOMBIE DLC (clipped polygon)
    {
        Gdiplus::GraphicsState st = g.Save();
        Gdiplus::PointF right_poly[4] = {
            {split_x + slash, 0.0f},
            {W, 0.0f},
            {W, H},
            {split_x - slash, H},
        };
        Gdiplus::GraphicsPath rp;
        rp.AddPolygon(right_poly, 4);
        g.SetClip(&rp);

        const bool active = (ui.focused_side == 1);
        const bool holding = (ui.holding_side == 1 && ui.hold_progress > 0.01f);
        const float zoom = 1.07f + 0.035f * std::cos(t * 0.25f) + (active ? 0.03f : 0.0f) + (holding ? ui.hold_progress * 0.05f : 0.0f);
        const float px = -0.25f * std::cos(t * 0.17f);
        const float py = 0.18f * std::sin(t * 0.15f);

        if (ui.bmp_zombie) {
            draw_cover_ken_burns(g, ui.bmp_zombie.get(), {W * 0.32f, 0.0f, W * 0.68f, H}, zoom, px, py, 1.0f);
        } else {
            Gdiplus::LinearGradientBrush fb(
                Gdiplus::PointF(W * 0.4f, 0), Gdiplus::PointF(W, H),
                Gdiplus::Color(255, 22, 68, 48), Gdiplus::Color(255, 16, 12, 18));
            g.FillRectangle(&fb, 0.0f, 0.0f, W, H);
        }

        const BYTE dim_a = holding ? 18 : (active ? 42 : 142);
        Gdiplus::SolidBrush dim(Gdiplus::Color(dim_a, 6, 14, 10));
        g.FillRectangle(&dim, 0.0f, 0.0f, W, H);

        Gdiplus::LinearGradientBrush vg(
            Gdiplus::PointF(0, H * 0.45f), Gdiplus::PointF(0, H),
            Gdiplus::Color(0, 8, 14, 12), Gdiplus::Color(238, 6, 12, 10));
        g.FillRectangle(&vg, 0.0f, H * 0.45f, W, H * 0.55f);

        g.Restore(st);
    }

    // 3. Top vignette + Center diagonal neon divider
    {
        Gdiplus::LinearGradientBrush tg(
            Gdiplus::PointF(0, 0), Gdiplus::PointF(0, H * 0.22f),
            Gdiplus::Color(210, 6, 8, 14), Gdiplus::Color(0, 6, 8, 14));
        g.FillRectangle(&tg, 0.0f, 0.0f, W, H * 0.22f);

        const Gdiplus::Color glow_col = (ui.focused_side == 0)
                                            ? Gdiplus::Color(150, 255, 128, 186)
                                            : Gdiplus::Color(165, 72, 245, 134);
        Gdiplus::Pen glow_pen(glow_col, 9.0f * sc);
        g.DrawLine(&glow_pen, split_x + slash, 0.0f, split_x - slash, H);

        Gdiplus::Pen core_pen(Gdiplus::Color(240, 248, 252, 255), 2.5f * sc);
        g.DrawLine(&core_pen, split_x + slash, 0.0f, split_x - slash, H);
    }

    // 4. Typography & Hold-to-Confirm rings/bars on BOTH halves
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f_top(&ff, 22.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_top_sub(&ff, 14.0f * sc, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font f_pill(&ff, 13.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_title(&ff, 54.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_sub(&ff, 18.0f * sc, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font f_hint(&ff, 16.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_pct(&ff, 20.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

    Gdiplus::StringFormat fmt_c;
    fmt_c.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt_c.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::StringFormat fmt_l;
    fmt_l.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt_l.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::StringFormat fmt_r;
    fmt_r.SetAlignment(Gdiplus::StringAlignmentFar);
    fmt_r.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    // Top centered header pill
    {
        const float bw = 460.0f * sc;
        const float bh = 62.0f * sc;
        const float bx = (W - bw) * 0.5f;
        const float by = 24.0f * sc;
        Gdiplus::SolidBrush bg(Gdiplus::Color(186, 10, 12, 20));
        g.FillRectangle(&bg, bx, by, bw, bh);
        Gdiplus::Pen bp(Gdiplus::Color(90, 255, 255, 255), 1.2f * sc);
        g.DrawRectangle(&bp, bx, by, bw, bh);
        draw_shadow_text(g, L"GRAND THEFT AUTO VI", f_top, {bx, by + 6.0f * sc, bw, 28.0f * sc}, fmt_c,
                         Gdiplus::Color(250, 250, 252, 255), 1.5f);
        draw_shadow_text(g, L"ЗАЖМИТЕ ВЛЕВО ИЛИ ВПРАВО ДЛЯ ВЫБОРА РЕЖИМА", f_top_sub, {bx, by + 34.0f * sc, bw, 22.0f * sc}, fmt_c,
                         Gdiplus::Color(210, 195, 204, 224), 1.0f);
    }

    auto draw_side_hud = [&](int side) {
        const bool is_left = (side == 0);
        const bool active = (ui.focused_side == side);
        const float hp = (ui.holding_side == side) ? ui.hold_progress : 0.0f;
        const float margin = 68.0f * sc;
        const float box_w = 560.0f * sc;
        const float x0 = is_left ? margin : (W - margin - box_w);
        const float base_y = H - 235.0f * sc;
        const Gdiplus::StringFormat& afmt = is_left ? fmt_l : fmt_r;
        const Gdiplus::Color accent = is_left ? Gdiplus::Color(255, 255, 134, 178)
                                              : Gdiplus::Color(255, 76, 240, 132);
        const BYTE text_a = active ? 255 : 175;

        // Category pill
        const float pw = 270.0f * sc;
        const float ph = 28.0f * sc;
        const float px = is_left ? x0 : (x0 + box_w - pw);
        Gdiplus::SolidBrush pbg(Gdiplus::Color(active ? 210 : 120, is_left ? 95 : 18, is_left ? 28 : 74, is_left ? 58 : 38));
        g.FillRectangle(&pbg, px, base_y, pw, ph);
        Gdiplus::Pen pp(Gdiplus::Color(active ? 235 : 110, accent.GetR(), accent.GetG(), accent.GetB()), 1.4f * sc);
        g.DrawRectangle(&pp, px, base_y, pw, ph);
        draw_shadow_text(g, is_left ? L"ОРИГИНАЛЬНАЯ КАМПАНИЯ" : L"РЕЖИМ ВЫЖИВАНИЯ",
                         f_pill, {px, base_y, pw, ph}, fmt_c,
                         Gdiplus::Color(text_a, 248, 252, 255), 1.0f);

        // Main Title
        draw_shadow_text(g, is_left ? L"СЮЖЕТНЫЙ РЕЖИМ" : L"ЗОМБИ-DLC",
                         f_title, {x0, base_y + 34.0f * sc, box_w, 66.0f * sc}, afmt,
                         Gdiplus::Color(text_a, 255, 255, 255), 3.0f * sc);

        // Subtitle
        draw_shadow_text(g, is_left ? L"Классическая GTA VI • Сюжетные сейвы защищены"
                                    : L"Охваченный эпидемией Key Lento • Отдельные слоты",
                         f_sub, {x0, base_y + 104.0f * sc, box_w, 28.0f * sc}, afmt,
                         Gdiplus::Color(static_cast<BYTE>(active ? 232 : 145), 215, 224, 236), 1.5f);

        // Hold ring + prompt bar
        const float ring_d = 46.0f * sc;
        const float ry = base_y + 144.0f * sc;
        const float rx = is_left ? x0 : (x0 + box_w - ring_d);

        // Ring background
        Gdiplus::SolidBrush rbg(Gdiplus::Color(180, 12, 16, 22));
        g.FillEllipse(&rbg, rx, ry, ring_d, ring_d);
        Gdiplus::Pen rtrack(Gdiplus::Color(active ? 115 : 55, 255, 255, 255), 3.5f * sc);
        g.DrawEllipse(&rtrack, rx + 3.0f * sc, ry + 3.0f * sc, ring_d - 6.0f * sc, ring_d - 6.0f * sc);

        if (hp > 0.005f) {
            Gdiplus::Pen rprog(accent, 4.5f * sc);
            rprog.SetStartCap(Gdiplus::LineCapRound);
            rprog.SetEndCap(Gdiplus::LineCapRound);
            g.DrawArc(&rprog, rx + 3.0f * sc, ry + 3.0f * sc, ring_d - 6.0f * sc, ring_d - 6.0f * sc,
                      -90.0f, 360.0f * clampf(hp, 0.0f, 1.0f));
        }

        // Arrow or percentage inside ring
        std::wstring ring_lbl = is_left ? L"←" : L"→";
        if (hp > 0.05f) {
            wchar_t pb[16]{};
            std::swprintf(pb, 16, L"%d", static_cast<int>(std::lround(hp * 100.0f)));
            ring_lbl = pb;
        }
        draw_shadow_text(g, ring_lbl, f_pct, {rx, ry, ring_d, ring_d}, fmt_c,
                         Gdiplus::Color(text_a, 255, 255, 255), 1.0f);

        // Prompt label beside ring
        const float lx = is_left ? (rx + ring_d + 16.0f * sc) : x0;
        const float lw = box_w - ring_d - 16.0f * sc;
        const std::wstring prompt_txt =
            (hp > 0.02f)
                ? (is_left ? L"УДЕРЖИВАЙТЕ... ВХОД В СЮЖЕТ" : L"УДЕРЖИВАЙТЕ... ВХОД В ЗОМБИ-DLC")
                : (is_left ? L"ЗАЖМИТЕ  [← / A / ЛКМ]  —  СЮЖЕТ" : L"ЗАЖМИТЕ  [→ / D / ЛКМ]  —  ЗОМБИ-DLC");
        draw_shadow_text(g, prompt_txt, f_hint, {lx, ry + 4.0f * sc, lw, 24.0f * sc}, afmt,
                         hp > 0.02f ? accent : Gdiplus::Color(text_a, 238, 244, 252), 1.5f);

        // Sleek bottom hold progress bar
        const float bar_y = ry + 32.0f * sc;
        const float bar_h = 6.0f * sc;
        Gdiplus::SolidBrush btr(Gdiplus::Color(active ? 95 : 42, 255, 255, 255));
        g.FillRectangle(&btr, lx, bar_y, lw, bar_h);
        if (hp > 0.005f) {
            const float fw = lw * clampf(hp, 0.0f, 1.0f);
            const float fx = is_left ? lx : (lx + lw - fw);
            Gdiplus::SolidBrush bfl(accent);
            g.FillRectangle(&bfl, fx, bar_y, fw, bar_h);
        }
    };

    draw_side_hud(0);
    draw_side_hud(1);
}

void render_zombie_submenu(Gdiplus::Graphics& g, CinemaUiState& ui) {
    const float W = static_cast<float>(ui.width);
    const float H = static_cast<float>(ui.height);
    const float sc = clampf(H / 1080.0f, 0.72f, 1.45f);
    const float t = static_cast<float>(ui.elapsed_sec);

    // Full-screen live animated Zombie DLC art background
    const float zoom = 1.06f + 0.03f * std::sin(t * 0.22f);
    const float px = 0.20f * std::cos(t * 0.14f);
    const float py = 0.12f * std::sin(t * 0.12f);
    if (ui.bmp_zombie) {
        draw_cover_ken_burns(g, ui.bmp_zombie.get(), {0.0f, 0.0f, W, H}, zoom, px, py, 1.0f);
    } else {
        Gdiplus::SolidBrush bg(Gdiplus::Color(255, 10, 16, 14));
        g.FillRectangle(&bg, 0.0f, 0.0f, W, H);
    }

    // Smooth dark side gradient toward right menu panel
    Gdiplus::LinearGradientBrush shade(
        Gdiplus::PointF(0, 0), Gdiplus::PointF(W, 0),
        Gdiplus::Color(95, 6, 10, 10), Gdiplus::Color(228, 8, 12, 14));
    g.FillRectangle(&shade, 0.0f, 0.0f, W, H);

    // Left hero branding caption
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f_big(&ff, 58.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_tag(&ff, 18.0f * sc, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt_l;
    fmt_l.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt_l.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    draw_shadow_text(g, L"ЗОМБИ-DLC", f_big, {76.0f * sc, H - 172.0f * sc, 600.0f * sc, 72.0f * sc}, fmt_l,
                     Gdiplus::Color(250, 245, 252, 248), 3.0f * sc);
    draw_shadow_text(g, L"Сюжетные сохранения полностью изолированы и защищены",
                     f_tag, {78.0f * sc, H - 102.0f * sc, 640.0f * sc, 30.0f * sc}, fmt_l,
                     Gdiplus::Color(215, 130, 232, 168), 1.5f);

    // Right frosted dark panel
    const float card_w = 520.0f * sc;
    const float card_right = W - 84.0f * sc;
    const float card_left = card_right - card_w;
    int top_y = static_cast<int>(120.0f * sc);
    int bot_y = static_cast<int>(H - 120.0f * sc);
    if (!ui.items.empty()) {
        top_y = ui.items.front().rect.top - static_cast<int>(118.0f * sc);
        bot_y = ui.items.back().rect.bottom + static_cast<int>(64.0f * sc);
    }
    const float card_h = static_cast<float>(bot_y - top_y);

    Gdiplus::SolidBrush cbg(Gdiplus::Color(226, 12, 16, 20));
    g.FillRectangle(&cbg, card_left, static_cast<float>(top_y), card_w, card_h);
    Gdiplus::Pen cbd(Gdiplus::Color(125, 72, 224, 128), 1.5f * sc);
    g.DrawRectangle(&cbd, card_left, static_cast<float>(top_y), card_w, card_h);

    // Top emerald accent bar
    Gdiplus::SolidBrush acc(Gdiplus::Color(255, 58, 224, 122));
    g.FillRectangle(&acc, card_left, static_cast<float>(top_y), card_w, 4.5f * sc);

    Gdiplus::Font f_hdr(&ff, 28.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_sub(&ff, 14.5f * sc, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font f_it(&ff, 21.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_its(&ff, 13.5f * sc, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

    draw_shadow_text(g, ui.panel_title, f_hdr,
                     {card_left + 36.0f * sc, static_cast<float>(top_y) + 24.0f * sc, card_w - 72.0f * sc, 38.0f * sc},
                     fmt_l, Gdiplus::Color(255, 246, 250, 252), 1.5f);
    draw_shadow_text(g, ui.panel_subtitle, f_sub,
                     {card_left + 36.0f * sc, static_cast<float>(top_y) + 64.0f * sc, card_w - 72.0f * sc, 24.0f * sc},
                     fmt_l, Gdiplus::Color(200, 162, 180, 174), 1.0f);

    const int hi = (ui.hovered >= 0) ? ui.hovered : ui.selected;
    for (size_t i = 0; i < ui.items.size(); ++i) {
        const auto& it = ui.items[i];
        const bool active = (hi == static_cast<int>(i)) && !it.disabled;
        const Gdiplus::RectF r(
            static_cast<float>(it.rect.left),
            static_cast<float>(it.rect.top),
            static_cast<float>(it.rect.right - it.rect.left),
            static_cast<float>(it.rect.bottom - it.rect.top));

        const Gdiplus::Color rbg = active
                                       ? (it.accent_zombie ? Gdiplus::Color(235, 24, 62, 42) : Gdiplus::Color(225, 34, 44, 58))
                                       : Gdiplus::Color(175, 20, 24, 30);
        const Gdiplus::Color rbd = active
                                       ? (it.accent_zombie ? Gdiplus::Color(255, 74, 240, 134) : Gdiplus::Color(240, 224, 232, 246))
                                       : Gdiplus::Color(85, 72, 82, 96);
        Gdiplus::SolidBrush rb(rbg);
        g.FillRectangle(&rb, r);
        Gdiplus::Pen rp(rbd, active ? 2.0f * sc : 1.0f * sc);
        g.DrawRectangle(&rp, r);

        if (active) {
            Gdiplus::SolidBrush strip(it.accent_zombie ? Gdiplus::Color(255, 74, 240, 134) : Gdiplus::Color(255, 240, 245, 255));
            g.FillRectangle(&strip, r.X, r.Y + 6.0f * sc, 4.5f * sc, r.Height - 12.0f * sc);
        }

        const Gdiplus::Color tcol = it.disabled ? Gdiplus::Color(115, 135, 145, 155) : Gdiplus::Color(255, 246, 250, 254);
        const Gdiplus::Color scol = it.disabled ? Gdiplus::Color(95, 115, 125, 135) : Gdiplus::Color(215, 174, 192, 186);

        if (it.subtitle.empty()) {
            draw_shadow_text(g, it.title, f_it, {r.X + 20.0f * sc, r.Y, r.Width - 36.0f * sc, r.Height}, fmt_l, tcol, 1.0f);
        } else {
            draw_shadow_text(g, it.title, f_it, {r.X + 20.0f * sc, r.Y + 10.0f * sc, r.Width - 36.0f * sc, 28.0f * sc}, fmt_l, tcol, 1.0f);
            draw_shadow_text(g, it.subtitle, f_its, {r.X + 20.0f * sc, r.Y + 40.0f * sc, r.Width - 36.0f * sc, 24.0f * sc}, fmt_l, scol, 1.0f);
        }
    }

    if (!ui.error_banner.empty()) {
        draw_shadow_text(g, ui.error_banner, f_its,
                         {card_left + 36.0f * sc, static_cast<float>(bot_y) - 52.0f * sc, card_w - 72.0f * sc, 22.0f * sc},
                         fmt_l, Gdiplus::Color(255, 255, 120, 120), 1.0f);
    }

    draw_shadow_text(g, L"Enter / ЛКМ / A — Выбор    •    Esc / B — Назад", f_its,
                     {card_left + 36.0f * sc, static_cast<float>(bot_y) - 32.0f * sc, card_w - 72.0f * sc, 22.0f * sc},
                     fmt_l, Gdiplus::Color(180, 165, 178, 188), 1.0f);
}

void render_loading_slideshow(Gdiplus::Graphics& g, CinemaUiState& ui) {
    const float W = static_cast<float>(ui.width);
    const float H = static_cast<float>(ui.height);
    const float sc = clampf(H / 1080.0f, 0.72f, 1.45f);
    const float t = static_cast<float>(ui.loading_elapsed_sec);

    Gdiplus::SolidBrush black(Gdiplus::Color(255, 8, 10, 14));
    g.FillRectangle(&black, 0.0f, 0.0f, W, H);

    // 1. Cross-fading GTA VI artwork slides with slow Ken Burns pan/zoom
    constexpr float kSlideDur = 5.2f;
    constexpr float kFadeDur = 0.95f;
    if (ui.loading_slide_count > 0) {
        const int idx = static_cast<int>(t / kSlideDur) % ui.loading_slide_count;
        const int next_idx = (idx + 1) % ui.loading_slide_count;
        const float local_t = std::fmod(t, kSlideDur);

        const float frac = local_t / kSlideDur;
        const float dir = (idx % 2 == 0) ? 1.0f : -1.0f;
        draw_cover_ken_burns(g, ui.loading_slides[static_cast<size_t>(idx)].get(),
                             {0.0f, 0.0f, W, H},
                             1.04f + 0.08f * frac,
                             dir * (-0.30f + 0.60f * frac),
                             0.12f * std::sin(frac * 3.14159f),
                             1.0f);

        if (ui.loading_slide_count > 1 && local_t >= (kSlideDur - kFadeDur)) {
            const float blend = clampf((local_t - (kSlideDur - kFadeDur)) / kFadeDur, 0.0f, 1.0f);
            const float next_dir = (next_idx % 2 == 0) ? 1.0f : -1.0f;
            draw_cover_ken_burns(g, ui.loading_slides[static_cast<size_t>(next_idx)].get(),
                                 {0.0f, 0.0f, W, H},
                                 1.04f,
                                 next_dir * -0.30f,
                                 0.0f,
                                 blend);
        }
    }

    // 2. Cinematic bottom & top dark gradients
    Gdiplus::LinearGradientBrush bg_bot(
        Gdiplus::PointF(0, H * 0.56f), Gdiplus::PointF(0, H),
        Gdiplus::Color(0, 6, 9, 12), Gdiplus::Color(242, 6, 9, 12));
    g.FillRectangle(&bg_bot, 0.0f, H * 0.56f, W, H * 0.44f);

    Gdiplus::LinearGradientBrush bg_top(
        Gdiplus::PointF(0, 0), Gdiplus::PointF(0, H * 0.16f),
        Gdiplus::Color(150, 6, 9, 12), Gdiplus::Color(0, 6, 9, 12));
    g.FillRectangle(&bg_top, 0.0f, 0.0f, W, H * 0.16f);

    // 3. Bottom-left rotating survival tip + DLC branding
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f_brand(&ff, 20.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_tip(&ff, 17.0f * sc, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font f_stage(&ff, 16.5f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_pct(&ff, 15.0f * sc, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt_l;
    fmt_l.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt_l.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::StringFormat fmt_r;
    fmt_r.SetAlignment(Gdiplus::StringAlignmentFar);
    fmt_r.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    const int tip_idx = static_cast<int>(t / kSlideDur) % 5;
    draw_shadow_text(g, L"GTA VI  •  ЗОМБИ-DLC (KEY LENTO)", f_brand,
                     {64.0f * sc, H - 118.0f * sc, 780.0f * sc, 28.0f * sc}, fmt_l,
                     Gdiplus::Color(245, 78, 240, 138), 1.5f);
    draw_shadow_text(g, kLoadingTips[tip_idx], f_tip,
                     {64.0f * sc, H - 84.0f * sc, W * 0.56f, 44.0f * sc}, fmt_l,
                     Gdiplus::Color(232, 224, 232, 238), 1.5f);

    // 4. Bottom-right spinning GTA VI ring + stage text + glowing progress bar
    std::string detail_utf8;
    {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        detail_utf8 = g_cinema_loading_detail;
    }
    const std::wstring detail_w = utf8_to_wide_cinema(detail_utf8.empty() ? "Загрузка мира..." : detail_utf8);
    const float prog = clampf(ui.displayed_load_progress, 0.05f, 1.0f);

    const float bar_w = 360.0f * sc;
    const float bar_h = 5.5f * sc;
    const float bx = W - 64.0f * sc - bar_w;
    const float by = H - 56.0f * sc;

    // Spinning circular loader
    const float spin_d = 32.0f * sc;
    const float spin_x = W - 64.0f * sc - spin_d;
    const float spin_y = by - 44.0f * sc;
    Gdiplus::Pen s_tr(Gdiplus::Color(70, 255, 255, 255), 3.0f * sc);
    g.DrawEllipse(&s_tr, spin_x, spin_y, spin_d, spin_d);
    Gdiplus::Pen s_arc(Gdiplus::Color(255, 76, 242, 134), 3.4f * sc);
    s_arc.SetStartCap(Gdiplus::LineCapRound);
    s_arc.SetEndCap(Gdiplus::LineCapRound);
    g.DrawArc(&s_arc, spin_x, spin_y, spin_d, spin_d, std::fmod(t * 270.0f, 360.0f), 115.0f);

    wchar_t pct_buf[16]{};
    std::swprintf(pct_buf, 16, L"%d%%", static_cast<int>(std::lround(prog * 100.0f)));
    draw_shadow_text(g, detail_w, f_stage, {bx - 120.0f * sc, spin_y + 2.0f * sc, bar_w + 120.0f * sc - spin_d - 14.0f * sc, 28.0f * sc},
                     fmt_r, Gdiplus::Color(246, 244, 248, 252), 1.5f);
    draw_shadow_text(g, pct_buf, f_pct, {bx, by - 24.0f * sc, 70.0f * sc, 20.0f * sc},
                     fmt_l, Gdiplus::Color(220, 124, 242, 162), 1.0f);

    Gdiplus::SolidBrush btr(Gdiplus::Color(68, 255, 255, 255));
    g.FillRectangle(&btr, bx, by, bar_w, bar_h);
    Gdiplus::LinearGradientBrush bfl(
        Gdiplus::PointF(bx, by), Gdiplus::PointF(bx + bar_w, by),
        Gdiplus::Color(255, 52, 224, 120), Gdiplus::Color(255, 228, 66, 78));
    g.FillRectangle(&bfl, bx, by, bar_w * prog, bar_h);
}

void paint_cinema_frame(HWND hwnd, CinemaUiState& ui) {
    if (!ui.mem_dc) return;
    Gdiplus::Graphics g(ui.mem_dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
    g.SetCompositingQuality(Gdiplus::CompositingQualityHighSpeed);

    if (ui.page == CinemaPage::ModeSelect) {
        render_mode_select(g, ui);
    } else if (ui.page == CinemaPage::LoadingWorld) {
        render_loading_slideshow(g, ui);
    } else {
        render_zombie_submenu(g, ui);
    }

    HDC hdc = GetDC(hwnd);
    if (hdc) {
        BitBlt(hdc, 0, 0, ui.width, ui.height, ui.mem_dc, 0, 0, SRCCOPY);
        ReleaseDC(hwnd, hdc);
    }
}

void update_cinema_tick(HWND hwnd, CinemaUiState& ui) {
    if (g_cinema_force_close.load(std::memory_order_acquire)) {
        DestroyWindow(hwnd);
        return;
    }

    const uint64_t now = GetTickCount64();
    double dt = static_cast<double>(now - ui.last_tick_ms) / 1000.0;
    ui.last_tick_ms = now;
    if (dt < 0.001) dt = 0.016;
    if (dt > 0.1) dt = 0.1;
    ui.elapsed_sec += dt;

    // Keep pinned on top of game window while active
    if (ui.game_hwnd && IsWindow(ui.game_hwnd)) {
        RECT gr{};
        if (GetWindowRect(ui.game_hwnd, &gr) && (gr.right - gr.left) >= 640 && (gr.bottom - gr.top) >= 360) {
            const int gw = gr.right - gr.left;
            const int gh = gr.bottom - gr.top;
            if (gw != ui.width || gh != ui.height) {
                SetWindowPos(hwnd, HWND_TOPMOST, gr.left, gr.top, gw, gh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                ui.create_backbuffer(gw, gh);
                if (ui.page != CinemaPage::ModeSelect && ui.page != CinemaPage::LoadingWorld) {
                    ui.rebuild_items();
                }
            } else {
                SetWindowPos(hwnd, HWND_TOPMOST, gr.left, gr.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
    } else {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    // Handle smooth layered window fade-out (Story chosen OR Zombie world 100% READY!)
    if (ui.fading_out) {
        const float fade_speed = (ui.page == CinemaPage::LoadingWorld) ? (1.0f / 0.72f) : (1.0f / 0.30f);
        ui.window_alpha = clampf(ui.window_alpha - static_cast<float>(dt) * fade_speed, 0.0f, 1.0f);
        const BYTE alpha_b = static_cast<BYTE>(std::lround(ui.window_alpha * 255.0f));
        SetLayeredWindowAttributes(hwnd, 0, alpha_b, LWA_ALPHA);
        if (ui.window_alpha <= 0.01f) {
            DestroyWindow(hwnd);
            return;
        }
        paint_cinema_frame(hwnd, ui);
        return;
    }

    // LoadingWorld progression & post-ready hold buffer (eliminates Lucia / unloaded-world flash 100%!)
    if (ui.page == CinemaPage::LoadingWorld) {
        ui.loading_elapsed_sec += dt;
        const float target_p = clampf(static_cast<float>(g_cinema_progress_pm.load(std::memory_order_acquire)) / 1000.0f, 0.08f, 1.0f);
        ui.displayed_load_progress = lerpf(ui.displayed_load_progress, target_p, clampf(static_cast<float>(dt) * 4.5f, 0.0f, 1.0f));

        const bool ready = g_cinema_world_ready.load(std::memory_order_acquire);
        const bool failed = g_cinema_world_failed.load(std::memory_order_acquire);
        if (ready || failed || ui.loading_elapsed_sec >= 48.0) {
            ui.displayed_load_progress = 1.0f;
            ui.ready_hold_sec += dt;
            // Hold 0.45s after World verified READY so first Key Lento frames are 100% painted underneath!
            if (failed || ui.ready_hold_sec >= 0.45) {
                ui.fading_out = true;
            }
        }
        paint_cinema_frame(hwnd, ui);
        return;
    }

    // Input handling (after initial 350ms safety grace so launch click doesn't misfire)
    const bool input_ready = (now - ui.opened_ms) >= 350u;
    XINPUT_STATE xst{};
    const bool has_pad = (XInputGetState(0, &xst) == ERROR_SUCCESS);

    if (ui.page == CinemaPage::ModeSelect) {
        int hold_dir = -1;
        if (input_ready) {
            const bool k_left = ((GetAsyncKeyState(VK_LEFT) & 0x8000) != 0) || ((GetAsyncKeyState('A') & 0x8000) != 0);
            const bool k_right = ((GetAsyncKeyState(VK_RIGHT) & 0x8000) != 0) || ((GetAsyncKeyState('D') & 0x8000) != 0);
            const bool k_confirm = ((GetAsyncKeyState(VK_RETURN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_SPACE) & 0x8000) != 0);

            bool p_left = false, p_right = false, p_confirm = false;
            if (has_pad) {
                const uint16_t b = xst.Gamepad.wButtons;
                p_left = ((b & XINPUT_GAMEPAD_DPAD_LEFT) != 0) || (xst.Gamepad.sThumbLX < -15000);
                p_right = ((b & XINPUT_GAMEPAD_DPAD_RIGHT) != 0) || (xst.Gamepad.sThumbLX > 15000);
                p_confirm = ((b & XINPUT_GAMEPAD_A) != 0);
                ui.prev_pad = b;
            } else {
                ui.prev_pad = 0;
            }

            if (k_left || p_left) {
                ui.focused_side = 0;
                hold_dir = 0;
            } else if (k_right || p_right) {
                ui.focused_side = 1;
                hold_dir = 1;
            } else if (ui.mouse_down_mode && (ui.mouse_down_side == 0 || ui.mouse_down_side == 1)) {
                ui.focused_side = ui.mouse_down_side;
                hold_dir = ui.mouse_down_side;
            } else if (k_confirm || p_confirm) {
                hold_dir = ui.focused_side;
            }
        }

        if (hold_dir >= 0) {
            if (ui.holding_side != hold_dir) {
                ui.holding_side = hold_dir;
                ui.hold_progress = 0.0f;
            }
            // Smooth 0.68s hold-to-confirm!
            ui.hold_progress = clampf(ui.hold_progress + static_cast<float>(dt) / 0.68f, 0.0f, 1.0f);
            if (ui.hold_progress >= 1.0f) {
                ui.mouse_down_mode = false;
                if (hold_dir == 0) {
                    begin_story_mode_fadeout(ui);
                } else {
                    ui.page = CinemaPage::ZombieMain;
                    ui.selected = 0;
                    ui.hold_progress = 0.0f;
                    ui.holding_side = -1;
                    ui.rebuild_items();
                }
            }
        } else {
            ui.hold_progress = clampf(ui.hold_progress - static_cast<float>(dt) * 2.8f, 0.0f, 1.0f);
            if (ui.hold_progress <= 0.001f) ui.holding_side = -1;
        }

        // Smooth dynamic split-screen ratio (expands active/holding side!)
        float target_split = (ui.focused_side == 0) ? 0.56f : 0.44f;
        if (ui.holding_side == 0) target_split = lerpf(0.56f, 0.64f, ui.hold_progress);
        else if (ui.holding_side == 1) target_split = lerpf(0.44f, 0.36f, ui.hold_progress);
        ui.split_ratio = lerpf(ui.split_ratio, target_split, clampf(static_cast<float>(dt) * 7.5f, 0.0f, 1.0f));
    } else if (input_ready && has_pad) {
        const uint16_t cur = xst.Gamepad.wButtons;
        const uint16_t pressed = static_cast<uint16_t>(cur & ~ui.prev_pad);
        ui.prev_pad = cur;
        int sy = 0;
        if (xst.Gamepad.sThumbLY > 18000) sy = 1;
        else if (xst.Gamepad.sThumbLY < -18000) sy = -1;
        if ((pressed & XINPUT_GAMEPAD_DPAD_UP) || (sy == 1 && ui.prev_stick_y != 1)) {
            submenu_move_cursor(ui, -1);
        } else if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) || (sy == -1 && ui.prev_stick_y != -1)) {
            submenu_move_cursor(ui, +1);
        } else if (pressed & XINPUT_GAMEPAD_A) {
            activate_submenu_item(ui, ui.selected);
        } else if (pressed & XINPUT_GAMEPAD_B) {
            submenu_go_back(ui);
        }
        ui.prev_stick_y = sy;
    }

    paint_cinema_frame(hwnd, ui);
}

LRESULT CALLBACK cinema_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (g_ui && g_ui->mem_dc) {
                BitBlt(hdc, 0, 0, g_ui->width, g_ui->height, g_ui->mem_dc, 0, 0, SRCCOPY);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g_ui || g_ui->fading_out || g_ui->page == CinemaPage::LoadingWorld) return 0;
            const int mx = static_cast<short>(LOWORD(lp));
            const int my = static_cast<short>(HIWORD(lp));
            if (g_ui->page == CinemaPage::ModeSelect) {
                const float split_x = static_cast<float>(g_ui->width) * g_ui->split_ratio;
                const int side = (static_cast<float>(mx) < split_x) ? 0 : 1;
                if (!g_ui->mouse_down_mode) {
                    g_ui->focused_side = side;
                } else if (side != g_ui->mouse_down_side) {
                    g_ui->mouse_down_mode = false;
                    g_ui->mouse_down_side = -1;
                }
            } else {
                POINT pt{mx, my};
                int h = -1;
                for (size_t i = 0; i < g_ui->items.size(); ++i) {
                    if (!g_ui->items[i].disabled && PtInRect(&g_ui->items[i].rect, pt)) {
                        h = static_cast<int>(i);
                        break;
                    }
                }
                g_ui->hovered = h;
                if (h >= 0) g_ui->selected = h;
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (!g_ui || g_ui->fading_out || g_ui->page == CinemaPage::LoadingWorld) return 0;
            if ((GetTickCount64() - g_ui->opened_ms) < 350u) return 0;
            const int mx = static_cast<short>(LOWORD(lp));
            const int my = static_cast<short>(HIWORD(lp));
            if (g_ui->page == CinemaPage::ModeSelect) {
                const float split_x = static_cast<float>(g_ui->width) * g_ui->split_ratio;
                const int side = (static_cast<float>(mx) < split_x) ? 0 : 1;
                g_ui->focused_side = side;
                g_ui->mouse_down_mode = true;
                g_ui->mouse_down_side = side;
                SetCapture(hwnd);
            } else {
                POINT pt{mx, my};
                for (size_t i = 0; i < g_ui->items.size(); ++i) {
                    if (!g_ui->items[i].disabled && PtInRect(&g_ui->items[i].rect, pt)) {
                        activate_submenu_item(*g_ui, static_cast<int>(i));
                        break;
                    }
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_ui && g_ui->mouse_down_mode) {
                g_ui->mouse_down_mode = false;
                g_ui->mouse_down_side = -1;
                ReleaseCapture();
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (!g_ui || g_ui->fading_out || g_ui->page == CinemaPage::LoadingWorld) return 0;
            if ((GetTickCount64() - g_ui->opened_ms) < 350u) return 0;
            if (g_ui->page != CinemaPage::ModeSelect) {
                if (wp == VK_UP || wp == 'W') {
                    submenu_move_cursor(*g_ui, -1);
                } else if (wp == VK_DOWN || wp == 'S') {
                    submenu_move_cursor(*g_ui, +1);
                } else if (wp == VK_RETURN || wp == VK_SPACE) {
                    activate_submenu_item(*g_ui, g_ui->selected);
                } else if (wp == VK_ESCAPE || wp == VK_BACK) {
                    submenu_go_back(*g_ui);
                }
            }
            return 0;
        }
        case WM_TIMER: {
            if (g_ui) update_cinema_tick(hwnd, *g_ui);
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void run_boot_cinema_thread() {
    g_cinema_running.store(true, std::memory_order_release);

    ULONG_PTR gdip_token = 0;
    Gdiplus::GdiplusStartupInput gdip_in{};
    const bool gdip_ok = (Gdiplus::GdiplusStartup(&gdip_token, &gdip_in, nullptr) == Gdiplus::Ok);

    CinemaUiState ui{};
    ui.opened_ms = GetTickCount64();
    ui.last_tick_ms = ui.opened_ms;
    ui.game_hwnd = find_game_window_cinema();

    int x = 0;
    int y = 0;
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (ui.game_hwnd) {
        RECT gr{};
        if (GetWindowRect(ui.game_hwnd, &gr) && (gr.right - gr.left) >= 640 && (gr.bottom - gr.top) >= 360) {
            x = gr.left;
            y = gr.top;
            w = gr.right - gr.left;
            h = gr.bottom - gr.top;
        }
    }

    if (gdip_ok) {
        ui.load_artworks();
    }
    ui.create_backbuffer(w, h);
    g_ui = &ui;

    const wchar_t* cls_name = L"ZombieModeCinemaBootWnd";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &cinema_wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = cls_name;
    RegisterClassExW(&wc);

    ClipCursor(nullptr);
    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        cls_name,
        L"GTA VI",
        WS_POPUP | WS_VISIBLE,
        x, y, w, h,
        nullptr, nullptr, wc.hInstance, nullptr);

    if (!hwnd) {
        g_cinema_choice.store(1, std::memory_order_release);
        ui.release_artworks();
        ui.destroy_backbuffer();
        g_ui = nullptr;
        if (gdip_ok) Gdiplus::GdiplusShutdown(gdip_token);
        g_cinema_running.store(false, std::memory_order_release);
        return;
    }

    ui.hwnd = hwnd;
    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    SetTimer(hwnd, 1, 16, nullptr); // ~60 FPS silky Ken Burns & hold-ring animation!
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    paint_cinema_frame(hwnd, ui);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (ui.game_hwnd && IsWindow(ui.game_hwnd)) {
        SetForegroundWindow(ui.game_hwnd);
    }
    UnregisterClassW(cls_name, wc.hInstance);
    ui.release_artworks();
    ui.destroy_backbuffer();
    g_ui = nullptr;
    if (gdip_ok) {
        Gdiplus::GdiplusShutdown(gdip_token);
    }
    g_cinema_running.store(false, std::memory_order_release);
}

} // namespace

void boot_cinema_launch(const std::string& profile_hint, const std::filesystem::path& saves_root) {
    if (g_cinema_running.load(std::memory_order_acquire)) return;
    {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        g_cinema_profile_hint = profile_hint.empty() ? "Profile_1" : profile_hint;
        g_cinema_saves_root = saves_root;
        g_cinema_sel = {};
        g_cinema_loading_detail = "Инициализация Зомби-DLC...";
    }
    g_cinema_choice.store(0, std::memory_order_release);
    g_cinema_force_close.store(false, std::memory_order_release);
    g_cinema_world_ready.store(false, std::memory_order_release);
    g_cinema_world_failed.store(false, std::memory_order_release);
    g_cinema_progress_pm.store(80, std::memory_order_release);
    std::thread(&run_boot_cinema_thread).detach();
}

int32_t boot_cinema_get_choice() {
    return g_cinema_choice.load(std::memory_order_acquire);
}

bool boot_cinema_is_running() {
    return g_cinema_running.load(std::memory_order_acquire);
}

BootCinemaSelection boot_cinema_take_selection() {
    std::lock_guard<std::mutex> lk(g_cinema_mu);
    return g_cinema_sel;
}

void boot_cinema_set_loading_status(float progress_01, const std::string& detail_utf8) {
    const int32_t pm = static_cast<int32_t>(std::lround(clampf(progress_01, 0.0f, 1.0f) * 1000.0f));
    g_cinema_progress_pm.store(pm, std::memory_order_release);
    if (!detail_utf8.empty()) {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        g_cinema_loading_detail = detail_utf8;
    }
}

void boot_cinema_signal_world_ready(bool failed) {
    g_cinema_progress_pm.store(1000, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        g_cinema_loading_detail = failed ? "Ошибка загрузки мира" : "Мир Key Lento готов";
    }
    if (failed) {
        g_cinema_world_failed.store(true, std::memory_order_release);
    } else {
        g_cinema_world_ready.store(true, std::memory_order_release);
    }
}

void boot_cinema_force_close() {
    g_cinema_force_close.store(true, std::memory_order_release);
}

bool boot_cinema_decode_art_rgba(const wchar_t* filename, uint32_t max_w, uint32_t max_h, DecodedRgbaImage& out) {
    if (!filename || !*filename) return false;
    std::lock_guard<std::mutex> lk(g_gdip_decode_mu);
    const auto dir = find_art_directory();
    if (dir.empty()) return false;
    const auto full_path = dir / filename;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(full_path, ec)) return false;

    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartupInput in{};
    if (Gdiplus::GdiplusStartup(&token, &in, nullptr) != Gdiplus::Ok) return false;

    bool ok = false;
    {
        auto bmp = load_cached_art_bitmap(full_path, static_cast<int>(max_w), static_cast<int>(max_h));
        if (bmp) {
            const uint32_t w = bmp->GetWidth();
            const uint32_t h = bmp->GetHeight();
            Gdiplus::BitmapData bd{};
            Gdiplus::Rect r(0, 0, static_cast<INT>(w), static_cast<INT>(h));
            if (bmp->LockBits(&r, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
                out.width = w;
                out.height = h;
                out.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                const uint8_t* src_base = static_cast<const uint8_t*>(bd.Scan0);
                for (uint32_t y = 0; y < h; ++y) {
                    const uint8_t* srow = src_base + static_cast<size_t>(y) * static_cast<size_t>(bd.Stride);
                    uint8_t* drow = out.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
                    for (uint32_t x = 0; x < w; ++x) {
                        // GDI+ ARGB little-endian is B,G,R,A -> convert to RGBA for DX12 canvas!
                        drow[x * 4u + 0u] = srow[x * 4u + 2u];
                        drow[x * 4u + 1u] = srow[x * 4u + 1u];
                        drow[x * 4u + 2u] = srow[x * 4u + 0u];
                        drow[x * 4u + 3u] = srow[x * 4u + 3u];
                    }
                }
                bmp->UnlockBits(&bd);
                ok = true;
            }
        }
    }
    Gdiplus::GdiplusShutdown(token);
    return ok;
}

} // namespace zm
