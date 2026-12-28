#include "zm_boot_cinema.hpp"
#include "zm_save_engine.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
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

using Microsoft::WRL::ComPtr;

namespace zm {

namespace {

constexpr float kPiF = 3.14159265358979323846f;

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

std::mutex g_wic_decode_mu;

float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

float smoothstep(float t) {
    t = clampf(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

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

ComPtr<ID2D1Bitmap> load_d2d_bitmap_wic(
    IWICImagingFactory* wic,
    ID2D1RenderTarget* rt,
    const std::filesystem::path& path) {
    if (!wic || !rt || path.empty()) return nullptr;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return nullptr;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(
            path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder))) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return nullptr;

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter))) return nullptr;
    if (FAILED(converter->Initialize(
            frame.Get(),
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }

    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(rt->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bmp))) {
        return nullptr;
    }
    return bmp;
}

void draw_cover_ken_burns_d2d(
    ID2D1RenderTarget* rt,
    ID2D1Bitmap* bmp,
    const D2D1_RECT_F& dst,
    float zoom,
    float pan_x,
    float pan_y,
    float alpha) {
    if (!rt || !bmp || alpha <= 0.004f) return;
    const D2D1_SIZE_F sz = bmp->GetSize();
    const float dw = dst.right - dst.left;
    const float dh = dst.bottom - dst.top;
    if (sz.width <= 1.0f || sz.height <= 1.0f || dw <= 1.0f || dh <= 1.0f) return;

    const float dst_aspect = dw / dh;
    const float src_aspect = sz.width / sz.height;
    float crop_w = sz.width;
    float crop_h = sz.height;
    if (src_aspect > dst_aspect) {
        crop_w = sz.height * dst_aspect;
    } else {
        crop_h = sz.width / dst_aspect;
    }
    const float z = clampf(zoom, 1.0f, 1.35f);
    crop_w /= z;
    crop_h /= z;

    const float max_ox = std::max(0.0f, (sz.width - crop_w) * 0.5f);
    const float max_oy = std::max(0.0f, (sz.height - crop_h) * 0.5f);
    const float sx = clampf((sz.width - crop_w) * 0.5f + pan_x * max_ox, 0.0f, std::max(0.0f, sz.width - crop_w));
    const float sy = clampf((sz.height - crop_h) * 0.5f + pan_y * max_oy, 0.0f, std::max(0.0f, sz.height - crop_h));

    const D2D1_RECT_F src = D2D1::RectF(sx, sy, sx + crop_w, sy + crop_h);
    rt->DrawBitmap(bmp, dst, clampf(alpha, 0.0f, 1.0f), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src);
}

void draw_arc_d2d(
    ID2D1Factory* factory,
    ID2D1RenderTarget* rt,
    ID2D1Brush* brush,
    ID2D1StrokeStyle* stroke_style,
    float cx,
    float cy,
    float radius,
    float start_deg,
    float sweep_deg,
    float stroke_w) {
    if (!factory || !rt || !brush || sweep_deg <= 0.5f) return;
    if (sweep_deg >= 359.5f) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush, stroke_w);
        return;
    }
    const float a0 = start_deg * (kPiF / 180.0f);
    const float a1 = (start_deg + sweep_deg) * (kPiF / 180.0f);
    const D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * radius, cy + std::sin(a0) * radius);
    const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a1) * radius, cy + std::sin(a1) * radius);

    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(factory->CreatePathGeometry(&geom))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink))) return;
    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    D2D1_ARC_SEGMENT arc{};
    arc.point = p1;
    arc.size = D2D1::SizeF(radius, radius);
    arc.rotationAngle = 0.0f;
    arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    arc.arcSize = (sweep_deg > 180.0f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
    sink->AddArc(arc);
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();

    rt->DrawGeometry(geom.Get(), brush, stroke_w, stroke_style);
}

void draw_shadow_text_d2d(
    ID2D1RenderTarget* rt,
    const std::wstring& txt,
    IDWriteTextFormat* fmt,
    const D2D1_RECT_F& rect,
    const D2D1_COLOR_F& col,
    ID2D1SolidColorBrush* brush,
    float shadow_px = 2.0f) {
    if (!rt || !fmt || !brush || txt.empty()) return;
    brush->SetColor(D2D1::ColorF(0.02f, 0.03f, 0.05f, col.a * 0.78f));
    const D2D1_RECT_F sr = D2D1::RectF(rect.left + shadow_px, rect.top + shadow_px,
                                       rect.right + shadow_px, rect.bottom + shadow_px);
    rt->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmt, sr, brush);
    brush->SetColor(col);
    rt->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmt, rect, brush);
}

enum class CinemaPage {
    ModeSelect = 0,       // Full-screen GPU GTA VI split-screen (Left=Story, Right=Zombie DLC, Hold to confirm!)
    ZombieMain = 1,       // Продолжить / Новая игра / Загрузить / Назад over animated Zombie art
    NewGameSlots = 2,     // Слот 1 / Слот 2 / Назад
    LoadSlots = 3,        // Слот 1 / Слот 2 / Назад
    ConfirmOverwrite = 4, // Заменить / Отмена
    ConfirmBackup = 5,    // Восстановить / Отмена
    LoadingWorld = 6,     // Full-screen GPU GTA artwork slideshow
    BlackSettle = 7,      // Pure cinema black settle (2.2s) -> smooth layered fade-out straight into loaded Key Lento!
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
    bool quit_requested = false;

    // Hardware Direct2D / DirectWrite / WIC resources (rendered on RTX 5070 GPU at VSync!)
    ComPtr<ID2D1Factory> d2d_factory;
    ComPtr<IDWriteFactory> dwrite_factory;
    ComPtr<IWICImagingFactory> wic_factory;
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> solid_brush;
    ComPtr<ID2D1StrokeStyle> round_stroke;
    ComPtr<ID2D1Layer> clip_layer;

    // GPU VRAM textures
    ComPtr<ID2D1Bitmap> bmp_story;
    ComPtr<ID2D1Bitmap> bmp_zombie;
    std::array<ComPtr<ID2D1Bitmap>, 4> loading_slides;
    int loading_slide_count = 0;

    // DirectWrite text formats (rebuilt when screen scale changes)
    float cached_font_sc = 0.0f;
    ComPtr<IDWriteTextFormat> tf_top_c;
    ComPtr<IDWriteTextFormat> tf_top_sub_c;
    ComPtr<IDWriteTextFormat> tf_pill_c;
    ComPtr<IDWriteTextFormat> tf_title_l;
    ComPtr<IDWriteTextFormat> tf_title_r;
    ComPtr<IDWriteTextFormat> tf_sub_l;
    ComPtr<IDWriteTextFormat> tf_sub_r;
    ComPtr<IDWriteTextFormat> tf_hint_l;
    ComPtr<IDWriteTextFormat> tf_hint_r;
    ComPtr<IDWriteTextFormat> tf_pct_c;
    ComPtr<IDWriteTextFormat> tf_menu_hdr_l;
    ComPtr<IDWriteTextFormat> tf_menu_sub_l;
    ComPtr<IDWriteTextFormat> tf_menu_it_l;
    ComPtr<IDWriteTextFormat> tf_menu_its_l;
    ComPtr<IDWriteTextFormat> tf_load_brand_l;
    ComPtr<IDWriteTextFormat> tf_load_tip_l;
    ComPtr<IDWriteTextFormat> tf_load_stage_r;
    ComPtr<IDWriteTextFormat> tf_load_pct_l;

    // High-precision timing (QueryPerformanceCounter)
    LARGE_INTEGER qpc_freq{};
    LARGE_INTEGER qpc_last{};
    uint64_t opened_ms = 0;
    double elapsed_sec = 0.0;
    double loading_elapsed_sec = 0.0;

    // Split-screen mode selector dynamics
    int focused_side = 1; // 0 = Story (Left), 1 = Zombie DLC (Right)
    int holding_side = -1;
    float hold_progress = 0.0f;
    float split_ratio = 0.50f;
    bool mouse_down_mode = false;
    int mouse_down_side = -1;

    // Loading -> BlackSettle -> Smooth layered fade-out
    float displayed_load_progress = 0.08f;
    float black_overlay_alpha = 0.0f; // 0 = art visible, 1 = pure black
    bool fading_to_black = false;
    bool story_chosen = false;
    double black_settle_sec = 0.0;    // counts up to 2.2s pure black settle!
    bool layered_reveal_active = false;
    float reveal_alpha = 1.0f;        // 1.0 -> 0.0 over 0.95s smooth ease-out!

    // Submenu state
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

    void release_device_resources() {
        bmp_story.Reset();
        bmp_zombie.Reset();
        for (auto& s : loading_slides) s.Reset();
        loading_slide_count = 0;
        clip_layer.Reset();
        solid_brush.Reset();
        rt.Reset();
    }

    void ensure_fonts(float sc) {
        if (std::fabs(sc - cached_font_sc) < 0.01f && tf_title_l) return;
        if (!dwrite_factory) return;
        cached_font_sc = sc;

        auto make_tf = [&](float px, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align) -> ComPtr<IDWriteTextFormat> {
            ComPtr<IDWriteTextFormat> tf;
            if (SUCCEEDED(dwrite_factory->CreateTextFormat(
                    L"Segoe UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    std::max(11.0f, px), L"ru-RU", &tf))) {
                tf->SetTextAlignment(align);
                tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            return tf;
        };

        tf_top_c        = make_tf(22.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_CENTER);
        tf_top_sub_c    = make_tf(13.5f * sc, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        tf_pill_c       = make_tf(12.5f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_CENTER);
        tf_title_l      = make_tf(54.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_title_r      = make_tf(54.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_TRAILING);
        tf_sub_l        = make_tf(18.0f * sc, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_sub_r        = make_tf(18.0f * sc, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_TRAILING);
        tf_hint_l       = make_tf(16.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_hint_r       = make_tf(16.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_TRAILING);
        tf_pct_c        = make_tf(19.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_CENTER);
        tf_menu_hdr_l   = make_tf(28.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_menu_sub_l   = make_tf(14.5f * sc, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_menu_it_l    = make_tf(21.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_menu_its_l   = make_tf(13.5f * sc, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_load_brand_l = make_tf(20.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_load_tip_l   = make_tf(17.0f * sc, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING);
        tf_load_stage_r = make_tf(16.5f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_TRAILING);
        tf_load_pct_l   = make_tf(15.0f * sc, DWRITE_FONT_WEIGHT_BOLD,      DWRITE_TEXT_ALIGNMENT_LEADING);
    }

    bool ensure_device_resources() {
        if (rt) return true;
        if (!d2d_factory || !hwnd) return false;

        D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp = D2D1::HwndRenderTargetProperties(
            hwnd,
            D2D1::SizeU(static_cast<UINT32>(std::max(1, width)), static_cast<UINT32>(std::max(1, height))),
            D2D1_PRESENT_OPTIONS_NONE); // Hardware VSync!

        if (FAILED(d2d_factory->CreateHwndRenderTarget(rtp, hrtp, &rt))) {
            return false;
        }
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &solid_brush);
        rt->CreateLayer(nullptr, &clip_layer);

        // Upload artworks straight into GPU VRAM via WIC
        const auto art_dir = find_art_directory();
        if (!art_dir.empty() && wic_factory) {
            bmp_story = load_d2d_bitmap_wic(wic_factory.Get(), rt.Get(), art_dir / L"mode_story.jpg");
            bmp_zombie = load_d2d_bitmap_wic(wic_factory.Get(), rt.Get(), art_dir / L"mode_zombie.jpg");
            const wchar_t* slide_names[4] = {
                L"load_slide_1.jpg",
                L"load_slide_2.jpg",
                L"load_slide_3.jpg",
                L"mode_zombie.jpg",
            };
            loading_slide_count = 0;
            for (int i = 0; i < 4; ++i) {
                auto b = load_d2d_bitmap_wic(wic_factory.Get(), rt.Get(), art_dir / slide_names[i]);
                if (b) {
                    loading_slides[static_cast<size_t>(loading_slide_count++)] = b;
                }
            }
        }
        return true;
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
        const int card_top = std::max(static_cast<int>(60.0f * sc), (height - total_h) / 2);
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

    ui.page = CinemaPage::LoadingWorld;
    ui.loading_elapsed_sec = 0.0;
    ui.displayed_load_progress = 0.08f;
    ui.black_overlay_alpha = 0.0f;
    ui.fading_to_black = false;
    ui.story_chosen = false;
    ui.black_settle_sec = 0.0;
    ui.layered_reveal_active = false;
    ui.reveal_alpha = 1.0f;
    g_cinema_choice.store(2, std::memory_order_release);
}

void begin_story_mode_transition(CinemaUiState& ui) {
    {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        g_cinema_sel.choice = 1;
    }
    g_cinema_choice.store(1, std::memory_order_release);
    ui.story_chosen = true;
    ui.fading_to_black = true;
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
    if (ui.page == CinemaPage::ModeSelect || ui.page == CinemaPage::LoadingWorld || ui.page == CinemaPage::BlackSettle) return;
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

ComPtr<ID2D1LinearGradientBrush> make_vgrad(
    ID2D1RenderTarget* rt,
    float y0,
    float y1,
    const D2D1_COLOR_F& c0,
    const D2D1_COLOR_F& c1) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    ComPtr<ID2D1GradientStopCollection> col;
    if (FAILED(rt->CreateGradientStopCollection(stops, 2, &col))) return nullptr;
    ComPtr<ID2D1LinearGradientBrush> br;
    rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, y0), D2D1::Point2F(0.0f, y1)),
        col.Get(), &br);
    return br;
}

ComPtr<ID2D1LinearGradientBrush> make_hgrad(
    ID2D1RenderTarget* rt,
    float x0,
    float x1,
    const D2D1_COLOR_F& c0,
    const D2D1_COLOR_F& c1) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    ComPtr<ID2D1GradientStopCollection> col;
    if (FAILED(rt->CreateGradientStopCollection(stops, 2, &col))) return nullptr;
    ComPtr<ID2D1LinearGradientBrush> br;
    rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, 0.0f), D2D1::Point2F(x1, 0.0f)),
        col.Get(), &br);
    return br;
}

ComPtr<ID2D1PathGeometry> make_quad_geom(
    ID2D1Factory* factory,
    D2D1_POINT_2F p0,
    D2D1_POINT_2F p1,
    D2D1_POINT_2F p2,
    D2D1_POINT_2F p3) {
    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(factory->CreatePathGeometry(&geom))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink))) return nullptr;
    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_FILLED);
    D2D1_POINT_2F pts[3] = {p1, p2, p3};
    sink->AddLines(pts, 3);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    return geom;
}

void render_mode_select_d2d(CinemaUiState& ui, float W, float H, float sc) {
    auto* rt = ui.rt.Get();
    auto* br = ui.solid_brush.Get();
    const float t = static_cast<float>(ui.elapsed_sec);
    const float slash = 54.0f * sc;
    const float split_x = W * ui.split_ratio;

    // 1. LEFT HALF — STORY MODE (GPU-clipped diagonal polygon)
    {
        auto poly = make_quad_geom(ui.d2d_factory.Get(),
                                   {0.0f, 0.0f}, {split_x + slash, 0.0f},
                                   {split_x - slash, H}, {0.0f, H});
        if (poly && ui.clip_layer) {
            rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), poly.Get()), ui.clip_layer.Get());
        }
        const bool active = (ui.focused_side == 0);
        const bool holding = (ui.holding_side == 0 && ui.hold_progress > 0.01f);
        const float zoom = 1.07f + 0.032f * std::sin(t * 0.28f) + (active ? 0.03f : 0.0f) + (holding ? ui.hold_progress * 0.05f : 0.0f);
        const float px = 0.24f * std::sin(t * 0.19f);
        const float py = 0.16f * std::cos(t * 0.16f);

        if (ui.bmp_story) {
            draw_cover_ken_burns_d2d(rt, ui.bmp_story.Get(), D2D1::RectF(0.0f, 0.0f, W * 0.68f, H), zoom, px, py, 1.0f);
        } else {
            auto fb = make_vgrad(rt, 0.0f, H, D2D1::ColorF(0.88f, 0.36f, 0.54f, 1.0f), D2D1::ColorF(0.15f, 0.09f, 0.24f, 1.0f));
            if (fb) rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H), fb.Get());
        }

        const float dim_a = holding ? 0.08f : (active ? 0.16f : 0.54f);
        br->SetColor(D2D1::ColorF(0.04f, 0.03f, 0.07f, dim_a));
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H), br);

        auto vg = make_vgrad(rt, H * 0.45f, H, D2D1::ColorF(0.05f, 0.04f, 0.09f, 0.0f), D2D1::ColorF(0.05f, 0.04f, 0.09f, 0.91f));
        if (vg) rt->FillRectangle(D2D1::RectF(0.0f, H * 0.45f, W, H), vg.Get());

        if (poly && ui.clip_layer) rt->PopLayer();
    }

    // 2. RIGHT HALF — ZOMBIE DLC (GPU-clipped diagonal polygon)
    {
        auto poly = make_quad_geom(ui.d2d_factory.Get(),
                                   {split_x + slash, 0.0f}, {W, 0.0f},
                                   {W, H}, {split_x - slash, H});
        if (poly && ui.clip_layer) {
            rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), poly.Get()), ui.clip_layer.Get());
        }
        const bool active = (ui.focused_side == 1);
        const bool holding = (ui.holding_side == 1 && ui.hold_progress > 0.01f);
        const float zoom = 1.07f + 0.032f * std::cos(t * 0.25f) + (active ? 0.03f : 0.0f) + (holding ? ui.hold_progress * 0.05f : 0.0f);
        const float px = -0.24f * std::cos(t * 0.17f);
        const float py = 0.16f * std::sin(t * 0.15f);

        if (ui.bmp_zombie) {
            draw_cover_ken_burns_d2d(rt, ui.bmp_zombie.Get(), D2D1::RectF(W * 0.32f, 0.0f, W, H), zoom, px, py, 1.0f);
        } else {
            auto fb = make_vgrad(rt, 0.0f, H, D2D1::ColorF(0.09f, 0.27f, 0.19f, 1.0f), D2D1::ColorF(0.06f, 0.05f, 0.07f, 1.0f));
            if (fb) rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H), fb.Get());
        }

        const float dim_a = holding ? 0.06f : (active ? 0.15f : 0.56f);
        br->SetColor(D2D1::ColorF(0.02f, 0.05f, 0.04f, dim_a));
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H), br);

        auto vg = make_vgrad(rt, H * 0.45f, H, D2D1::ColorF(0.03f, 0.05f, 0.04f, 0.0f), D2D1::ColorF(0.02f, 0.05f, 0.04f, 0.93f));
        if (vg) rt->FillRectangle(D2D1::RectF(0.0f, H * 0.45f, W, H), vg.Get());

        if (poly && ui.clip_layer) rt->PopLayer();
    }

    // 3. Top vignette & glowing diagonal divider slash
    {
        auto tg = make_vgrad(rt, 0.0f, H * 0.22f, D2D1::ColorF(0.02f, 0.03f, 0.05f, 0.82f), D2D1::ColorF(0.02f, 0.03f, 0.05f, 0.0f));
        if (tg) rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H * 0.22f), tg.Get());

        br->SetColor(ui.focused_side == 0
                         ? D2D1::ColorF(1.0f, 0.50f, 0.73f, 0.58f)
                         : D2D1::ColorF(0.28f, 0.96f, 0.53f, 0.62f));
        rt->DrawLine(D2D1::Point2F(split_x + slash, 0.0f), D2D1::Point2F(split_x - slash, H), br, 9.0f * sc);
        br->SetColor(D2D1::ColorF(0.97f, 0.99f, 1.0f, 0.95f));
        rt->DrawLine(D2D1::Point2F(split_x + slash, 0.0f), D2D1::Point2F(split_x - slash, H), br, 2.5f * sc);
    }

    // 4. Centered top header badge
    {
        const float bw = 470.0f * sc;
        const float bh = 62.0f * sc;
        const float bx = (W - bw) * 0.5f;
        const float by = 24.0f * sc;
        const D2D1_RECT_F r = D2D1::RectF(bx, by, bx + bw, by + bh);
        br->SetColor(D2D1::ColorF(0.04f, 0.05f, 0.08f, 0.76f));
        rt->FillRectangle(r, br);
        br->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.34f));
        rt->DrawRectangle(r, br, 1.2f * sc);
        draw_shadow_text_d2d(rt, L"GRAND THEFT AUTO VI", ui.tf_top_c.Get(),
                             D2D1::RectF(bx, by + 4.0f * sc, bx + bw, by + 34.0f * sc),
                             D2D1::ColorF(0.98f, 0.99f, 1.0f, 0.98f), br, 1.5f);
        draw_shadow_text_d2d(rt, L"ЗАЖМИТЕ ВЛЕВО ИЛИ ВПРАВО ДЛЯ ВЫБОРА РЕЖИМА", ui.tf_top_sub_c.Get(),
                             D2D1::RectF(bx, by + 33.0f * sc, bx + bw, by + 58.0f * sc),
                             D2D1::ColorF(0.78f, 0.82f, 0.89f, 0.88f), br, 1.0f);
    }

    // 5. Left & Right side typography + GPU circular hold ring + progress bar
    auto draw_side = [&](int side) {
        const bool is_left = (side == 0);
        const bool active = (ui.focused_side == side);
        const float hp = (ui.holding_side == side) ? ui.hold_progress : 0.0f;
        const float margin = 68.0f * sc;
        const float box_w = 560.0f * sc;
        const float x0 = is_left ? margin : (W - margin - box_w);
        const float base_y = H - 235.0f * sc;
        const float ta = active ? 1.0f : 0.68f;
        const D2D1_COLOR_F accent = is_left
                                        ? D2D1::ColorF(1.0f, 0.52f, 0.70f, 1.0f)
                                        : D2D1::ColorF(0.30f, 0.95f, 0.52f, 1.0f);

        // Category pill
        const float pw = 270.0f * sc;
        const float ph = 28.0f * sc;
        const float px = is_left ? x0 : (x0 + box_w - pw);
        const D2D1_RECT_F pr = D2D1::RectF(px, base_y, px + pw, base_y + ph);
        br->SetColor(is_left
                         ? D2D1::ColorF(0.37f, 0.11f, 0.23f, active ? 0.84f : 0.48f)
                         : D2D1::ColorF(0.07f, 0.29f, 0.15f, active ? 0.84f : 0.48f));
        rt->FillRectangle(pr, br);
        br->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, active ? 0.92f : 0.44f));
        rt->DrawRectangle(pr, br, 1.4f * sc);
        draw_shadow_text_d2d(rt, is_left ? L"ОРИГИНАЛЬНАЯ КАМПАНИЯ" : L"РЕЖИМ ВЫЖИВАНИЯ",
                             ui.tf_pill_c.Get(), pr, D2D1::ColorF(0.98f, 0.99f, 1.0f, ta), br, 1.0f);

        // Title & subtitle
        draw_shadow_text_d2d(rt, is_left ? L"СЮЖЕТНЫЙ РЕЖИМ" : L"ЗОМБИ-DLC",
                             is_left ? ui.tf_title_l.Get() : ui.tf_title_r.Get(),
                             D2D1::RectF(x0, base_y + 34.0f * sc, x0 + box_w, base_y + 100.0f * sc),
                             D2D1::ColorF(1.0f, 1.0f, 1.0f, ta), br, 3.0f * sc);
        draw_shadow_text_d2d(rt, is_left ? L"Классическая GTA VI • Сюжетные сейвы защищены"
                                         : L"Охваченный эпидемией Key Lento • Отдельные слоты",
                             is_left ? ui.tf_sub_l.Get() : ui.tf_sub_r.Get(),
                             D2D1::RectF(x0, base_y + 102.0f * sc, x0 + box_w, base_y + 132.0f * sc),
                             D2D1::ColorF(0.85f, 0.88f, 0.93f, active ? 0.92f : 0.56f), br, 1.5f);

        // Hold ring
        const float ring_d = 48.0f * sc;
        const float ry = base_y + 144.0f * sc;
        const float rx = is_left ? x0 : (x0 + box_w - ring_d);
        const float rcx = rx + ring_d * 0.5f;
        const float rcy = ry + ring_d * 0.5f;
        const float rad = (ring_d - 8.0f * sc) * 0.5f;

        br->SetColor(D2D1::ColorF(0.05f, 0.06f, 0.09f, 0.72f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rcx, rcy), ring_d * 0.5f, ring_d * 0.5f), br);
        br->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, active ? 0.44f : 0.22f));
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rcx, rcy), rad, rad), br, 3.2f * sc);

        if (hp > 0.005f) {
            br->SetColor(accent);
            draw_arc_d2d(ui.d2d_factory.Get(), rt, br, ui.round_stroke.Get(),
                         rcx, rcy, rad, -90.0f, 360.0f * clampf(hp, 0.0f, 1.0f), 4.5f * sc);
        }

        std::wstring ring_lbl = is_left ? L"←" : L"→";
        if (hp > 0.04f) {
            wchar_t pb[16]{};
            std::swprintf(pb, 16, L"%d", static_cast<int>(std::lround(hp * 100.0f)));
            ring_lbl = pb;
        }
        draw_shadow_text_d2d(rt, ring_lbl, ui.tf_pct_c.Get(),
                             D2D1::RectF(rx, ry, rx + ring_d, ry + ring_d),
                             D2D1::ColorF(1.0f, 1.0f, 1.0f, ta), br, 1.0f);

        // Prompt label + smooth GPU fill bar
        const float lx = is_left ? (rx + ring_d + 16.0f * sc) : x0;
        const float lw = box_w - ring_d - 16.0f * sc;
        const std::wstring prompt =
            (hp > 0.02f)
                ? (is_left ? L"УДЕРЖИВАЙТЕ... ВХОД В СЮЖЕТ" : L"УДЕРЖИВАЙТЕ... ВХОД В ЗОМБИ-DLC")
                : (is_left ? L"ЗАЖМИТЕ  [← / A / ЛКМ]  —  СЮЖЕТ" : L"ЗАЖМИТЕ  [→ / D / ЛКМ]  —  ЗОМБИ-DLC");
        draw_shadow_text_d2d(rt, prompt, is_left ? ui.tf_hint_l.Get() : ui.tf_hint_r.Get(),
                             D2D1::RectF(lx, ry + 2.0f * sc, lx + lw, ry + 28.0f * sc),
                             hp > 0.02f ? accent : D2D1::ColorF(0.94f, 0.96f, 0.99f, ta), br, 1.5f);

        const float bar_y = ry + 33.0f * sc;
        const float bar_h = 6.0f * sc;
        br->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, active ? 0.36f : 0.16f));
        rt->FillRectangle(D2D1::RectF(lx, bar_y, lx + lw, bar_y + bar_h), br);
        if (hp > 0.005f) {
            const float fw = lw * clampf(hp, 0.0f, 1.0f);
            const float fx = is_left ? lx : (lx + lw - fw);
            br->SetColor(accent);
            rt->FillRectangle(D2D1::RectF(fx, bar_y, fx + fw, bar_y + bar_h), br);
        }
    };

    draw_side(0);
    draw_side(1);
}

void render_zombie_submenu_d2d(CinemaUiState& ui, float W, float H, float sc) {
    auto* rt = ui.rt.Get();
    auto* br = ui.solid_brush.Get();
    const float t = static_cast<float>(ui.elapsed_sec);

    if (ui.bmp_zombie) {
        draw_cover_ken_burns_d2d(rt, ui.bmp_zombie.Get(), D2D1::RectF(0.0f, 0.0f, W, H),
                                 1.06f + 0.03f * std::sin(t * 0.22f),
                                 0.20f * std::cos(t * 0.14f),
                                 0.12f * std::sin(t * 0.12f), 1.0f);
    } else {
        rt->Clear(D2D1::ColorF(0.04f, 0.06f, 0.05f, 1.0f));
    }

    auto shade = make_hgrad(rt, 0.0f, W, D2D1::ColorF(0.02f, 0.04f, 0.04f, 0.36f), D2D1::ColorF(0.03f, 0.05f, 0.06f, 0.90f));
    if (shade) rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H), shade.Get());

    draw_shadow_text_d2d(rt, L"ЗОМБИ-DLC", ui.tf_title_l.Get(),
                         D2D1::RectF(76.0f * sc, H - 172.0f * sc, 680.0f * sc, H - 100.0f * sc),
                         D2D1::ColorF(0.96f, 0.99f, 0.97f, 0.98f), br, 3.0f * sc);
    draw_shadow_text_d2d(rt, L"Сюжетные сохранения полностью изолированы и защищены", ui.tf_sub_l.Get(),
                         D2D1::RectF(78.0f * sc, H - 102.0f * sc, 720.0f * sc, H - 70.0f * sc),
                         D2D1::ColorF(0.50f, 0.92f, 0.66f, 0.88f), br, 1.5f);

    const float card_w = 520.0f * sc;
    const float card_right = W - 84.0f * sc;
    const float card_left = card_right - card_w;
    float top_y = 120.0f * sc;
    float bot_y = H - 120.0f * sc;
    if (!ui.items.empty()) {
        top_y = static_cast<float>(ui.items.front().rect.top) - 118.0f * sc;
        bot_y = static_cast<float>(ui.items.back().rect.bottom) + 64.0f * sc;
    }

    const D2D1_RECT_F cr = D2D1::RectF(card_left, top_y, card_right, bot_y);
    br->SetColor(D2D1::ColorF(0.05f, 0.06f, 0.08f, 0.89f));
    rt->FillRectangle(cr, br);
    br->SetColor(D2D1::ColorF(0.28f, 0.88f, 0.50f, 0.52f));
    rt->DrawRectangle(cr, br, 1.5f * sc);
    br->SetColor(D2D1::ColorF(0.23f, 0.88f, 0.48f, 1.0f));
    rt->FillRectangle(D2D1::RectF(card_left, top_y, card_right, top_y + 4.5f * sc), br);

    draw_shadow_text_d2d(rt, ui.panel_title, ui.tf_menu_hdr_l.Get(),
                         D2D1::RectF(card_left + 36.0f * sc, top_y + 22.0f * sc, card_right - 36.0f * sc, top_y + 62.0f * sc),
                         D2D1::ColorF(0.97f, 0.98f, 0.99f, 1.0f), br, 1.5f);
    draw_shadow_text_d2d(rt, ui.panel_subtitle, ui.tf_menu_sub_l.Get(),
                         D2D1::RectF(card_left + 36.0f * sc, top_y + 62.0f * sc, card_right - 36.0f * sc, top_y + 90.0f * sc),
                         D2D1::ColorF(0.64f, 0.72f, 0.69f, 0.84f), br, 1.0f);

    const int hi = (ui.hovered >= 0) ? ui.hovered : ui.selected;
    for (size_t i = 0; i < ui.items.size(); ++i) {
        const auto& it = ui.items[i];
        const bool active = (hi == static_cast<int>(i)) && !it.disabled;
        const D2D1_RECT_F r = D2D1::RectF(
            static_cast<float>(it.rect.left), static_cast<float>(it.rect.top),
            static_cast<float>(it.rect.right), static_cast<float>(it.rect.bottom));

        br->SetColor(active
                         ? (it.accent_zombie ? D2D1::ColorF(0.09f, 0.25f, 0.16f, 0.94f) : D2D1::ColorF(0.13f, 0.17f, 0.23f, 0.90f))
                         : D2D1::ColorF(0.08f, 0.09f, 0.12f, 0.72f));
        rt->FillRectangle(r, br);
        br->SetColor(active
                         ? (it.accent_zombie ? D2D1::ColorF(0.29f, 0.94f, 0.53f, 1.0f) : D2D1::ColorF(0.88f, 0.91f, 0.96f, 0.94f))
                         : D2D1::ColorF(0.28f, 0.32f, 0.38f, 0.36f));
        rt->DrawRectangle(r, br, active ? 2.0f * sc : 1.0f * sc);

        if (active) {
            br->SetColor(it.accent_zombie ? D2D1::ColorF(0.29f, 0.94f, 0.53f, 1.0f) : D2D1::ColorF(0.94f, 0.96f, 1.0f, 1.0f));
            rt->FillRectangle(D2D1::RectF(r.left, r.top + 6.0f * sc, r.left + 4.5f * sc, r.bottom - 6.0f * sc), br);
        }

        const D2D1_COLOR_F tcol = it.disabled ? D2D1::ColorF(0.50f, 0.54f, 0.58f, 0.48f) : D2D1::ColorF(0.97f, 0.98f, 1.0f, 1.0f);
        const D2D1_COLOR_F scol = it.disabled ? D2D1::ColorF(0.42f, 0.46f, 0.50f, 0.40f) : D2D1::ColorF(0.68f, 0.76f, 0.73f, 0.88f);
        if (it.subtitle.empty()) {
            draw_shadow_text_d2d(rt, it.title, ui.tf_menu_it_l.Get(),
                                 D2D1::RectF(r.left + 20.0f * sc, r.top, r.right - 16.0f * sc, r.bottom), tcol, br, 1.0f);
        } else {
            draw_shadow_text_d2d(rt, it.title, ui.tf_menu_it_l.Get(),
                                 D2D1::RectF(r.left + 20.0f * sc, r.top + 8.0f * sc, r.right - 16.0f * sc, r.top + 38.0f * sc), tcol, br, 1.0f);
            draw_shadow_text_d2d(rt, it.subtitle, ui.tf_menu_its_l.Get(),
                                 D2D1::RectF(r.left + 20.0f * sc, r.top + 38.0f * sc, r.right - 16.0f * sc, r.bottom - 6.0f * sc), scol, br, 1.0f);
        }
    }

    if (!ui.error_banner.empty()) {
        draw_shadow_text_d2d(rt, ui.error_banner, ui.tf_menu_its_l.Get(),
                             D2D1::RectF(card_left + 36.0f * sc, bot_y - 54.0f * sc, card_right - 36.0f * sc, bot_y - 32.0f * sc),
                             D2D1::ColorF(1.0f, 0.48f, 0.48f, 1.0f), br, 1.0f);
    }
    draw_shadow_text_d2d(rt, L"Enter / ЛКМ / A — Выбор    •    Esc / B — Назад", ui.tf_menu_its_l.Get(),
                         D2D1::RectF(card_left + 36.0f * sc, bot_y - 34.0f * sc, card_right - 36.0f * sc, bot_y - 10.0f * sc),
                         D2D1::ColorF(0.65f, 0.70f, 0.74f, 0.74f), br, 1.0f);
}

void render_loading_slideshow_d2d(CinemaUiState& ui, float W, float H, float sc) {
    auto* rt = ui.rt.Get();
    auto* br = ui.solid_brush.Get();
    const float t = static_cast<float>(ui.loading_elapsed_sec);

    rt->Clear(D2D1::ColorF(0.02f, 0.03f, 0.04f, 1.0f));

    // 1. Silky GPU Ken Burns cross-fading loading artwork slides
    constexpr float kSlideDur = 5.4f;
    constexpr float kFadeDur = 1.0f;
    if (ui.loading_slide_count > 0) {
        const int idx = static_cast<int>(t / kSlideDur) % ui.loading_slide_count;
        const int next_idx = (idx + 1) % ui.loading_slide_count;
        const float local_t = std::fmod(t, kSlideDur);
        const float frac = local_t / kSlideDur;
        const float dir = (idx % 2 == 0) ? 1.0f : -1.0f;

        draw_cover_ken_burns_d2d(rt, ui.loading_slides[static_cast<size_t>(idx)].Get(),
                                 D2D1::RectF(0.0f, 0.0f, W, H),
                                 1.04f + 0.08f * frac,
                                 dir * (-0.30f + 0.60f * frac),
                                 0.10f * std::sin(frac * kPiF),
                                 1.0f);

        if (ui.loading_slide_count > 1 && local_t >= (kSlideDur - kFadeDur)) {
            const float blend = smoothstep((local_t - (kSlideDur - kFadeDur)) / kFadeDur);
            const float next_dir = (next_idx % 2 == 0) ? 1.0f : -1.0f;
            draw_cover_ken_burns_d2d(rt, ui.loading_slides[static_cast<size_t>(next_idx)].Get(),
                                     D2D1::RectF(0.0f, 0.0f, W, H),
                                     1.04f,
                                     next_dir * -0.30f,
                                     0.0f,
                                     blend);
        }
    }

    // 2. Cinematic bottom & top dark gradients
    auto bg_bot = make_vgrad(rt, H * 0.56f, H, D2D1::ColorF(0.02f, 0.03f, 0.04f, 0.0f), D2D1::ColorF(0.02f, 0.03f, 0.04f, 0.95f));
    if (bg_bot) rt->FillRectangle(D2D1::RectF(0.0f, H * 0.56f, W, H), bg_bot.Get());
    auto bg_top = make_vgrad(rt, 0.0f, H * 0.16f, D2D1::ColorF(0.02f, 0.03f, 0.04f, 0.58f), D2D1::ColorF(0.02f, 0.03f, 0.04f, 0.0f));
    if (bg_top) rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H * 0.16f), bg_top.Get());

    // 3. Bottom-left rotating survival tip
    const int tip_idx = static_cast<int>(t / kSlideDur) % 5;
    draw_shadow_text_d2d(rt, L"GTA VI  •  ЗОМБИ-DLC (KEY LENTO)", ui.tf_load_brand_l.Get(),
                         D2D1::RectF(64.0f * sc, H - 118.0f * sc, 820.0f * sc, H - 88.0f * sc),
                         D2D1::ColorF(0.30f, 0.95f, 0.54f, 0.98f), br, 1.5f);
    draw_shadow_text_d2d(rt, kLoadingTips[tip_idx], ui.tf_load_tip_l.Get(),
                         D2D1::RectF(64.0f * sc, H - 86.0f * sc, W * 0.58f, H - 38.0f * sc),
                         D2D1::ColorF(0.89f, 0.92f, 0.95f, 0.92f), br, 1.5f);

    // 4. Bottom-right silky spinning GTA VI arc + stage + glowing progress bar
    std::string detail_utf8;
    {
        std::lock_guard<std::mutex> lk(g_cinema_mu);
        detail_utf8 = g_cinema_loading_detail;
    }
    const std::wstring detail_w = utf8_to_wide_cinema(detail_utf8.empty() ? "Загрузка мира..." : detail_utf8);
    const float prog = clampf(ui.displayed_load_progress, 0.05f, 1.0f);

    const float bar_w = 370.0f * sc;
    const float bar_h = 5.5f * sc;
    const float bx = W - 64.0f * sc - bar_w;
    const float by = H - 56.0f * sc;

    const float spin_d = 32.0f * sc;
    const float scx = W - 64.0f * sc - spin_d * 0.5f;
    const float scy = by - 28.0f * sc;
    const float srad = spin_d * 0.5f - 2.0f * sc;
    br->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f));
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), srad, srad), br, 3.0f * sc);
    br->SetColor(D2D1::ColorF(0.30f, 0.95f, 0.53f, 1.0f));
    draw_arc_d2d(ui.d2d_factory.Get(), rt, br, ui.round_stroke.Get(),
                 scx, scy, srad, std::fmod(t * 280.0f, 360.0f), 115.0f, 3.4f * sc);

    wchar_t pct_buf[16]{};
    std::swprintf(pct_buf, 16, L"%d%%", static_cast<int>(std::lround(prog * 100.0f)));
    draw_shadow_text_d2d(rt, detail_w, ui.tf_load_stage_r.Get(),
                         D2D1::RectF(bx - 160.0f * sc, scy - 16.0f * sc, W - 64.0f * sc - spin_d - 14.0f * sc, scy + 16.0f * sc),
                         D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.98f), br, 1.5f);
    draw_shadow_text_d2d(rt, pct_buf, ui.tf_load_pct_l.Get(),
                         D2D1::RectF(bx, by - 26.0f * sc, bx + 72.0f * sc, by - 4.0f * sc),
                         D2D1::ColorF(0.48f, 0.95f, 0.64f, 0.90f), br, 1.0f);

    br->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.25f));
    rt->FillRectangle(D2D1::RectF(bx, by, bx + bar_w, by + bar_h), br);
    auto bfl = make_hgrad(rt, bx, bx + bar_w, D2D1::ColorF(0.20f, 0.89f, 0.47f, 1.0f), D2D1::ColorF(0.90f, 0.26f, 0.30f, 1.0f));
    if (bfl) rt->FillRectangle(D2D1::RectF(bx, by, bx + bar_w * prog, by + bar_h), bfl.Get());
}

void render_cinema_frame_d2d(CinemaUiState& ui) {
    if (!ui.ensure_device_resources()) return;
    const float W = static_cast<float>(ui.width);
    const float H = static_cast<float>(ui.height);
    const float sc = clampf(H / 1080.0f, 0.72f, 1.45f);
    ui.ensure_fonts(sc);

    auto* rt = ui.rt.Get();
    auto* br = ui.solid_brush.Get();
    rt->BeginDraw();

    if (ui.page == CinemaPage::BlackSettle) {
        // Pure cinema black while world finishes streaming 100% of textures/LODs underneath!
        rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
    } else if (ui.page == CinemaPage::ModeSelect) {
        render_mode_select_d2d(ui, W, H, sc);
    } else if (ui.page == CinemaPage::LoadingWorld) {
        render_loading_slideshow_d2d(ui, W, H, sc);
    } else {
        render_zombie_submenu_d2d(ui, W, H, sc);
    }

    // Smooth GPU fade-to-black veil (from ModeSelect/LoadingWorld -> pure black settle!)
    if (ui.black_overlay_alpha > 0.004f && ui.page != CinemaPage::BlackSettle) {
        br->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, clampf(ui.black_overlay_alpha, 0.0f, 1.0f)));
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, W, H), br);
    }

    const HRESULT hr = rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ui.release_device_resources();
    }
}

void step_cinema_frame(CinemaUiState& ui) {
    if (g_cinema_force_close.load(std::memory_order_acquire)) {
        ui.quit_requested = true;
        return;
    }

    LARGE_INTEGER now_qpc{};
    QueryPerformanceCounter(&now_qpc);
    double dt = static_cast<double>(now_qpc.QuadPart - ui.qpc_last.QuadPart) /
                static_cast<double>(std::max<LONGLONG>(1, ui.qpc_freq.QuadPart));
    ui.qpc_last = now_qpc;
    if (dt < 0.0005) dt = 0.0005;
    if (dt > 0.05) dt = 0.05;
    ui.elapsed_sec += dt;

    // Keep aligned with game window (resize GPU render target only if size actually changed)
    if (ui.game_hwnd && IsWindow(ui.game_hwnd)) {
        RECT gr{};
        if (GetWindowRect(ui.game_hwnd, &gr) && (gr.right - gr.left) >= 640 && (gr.bottom - gr.top) >= 360) {
            const int gw = gr.right - gr.left;
            const int gh = gr.bottom - gr.top;
            if (gw != ui.width || gh != ui.height) {
                ui.width = gw;
                ui.height = gh;
                SetWindowPos(ui.hwnd, HWND_TOPMOST, gr.left, gr.top, gw, gh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                if (ui.rt) ui.rt->Resize(D2D1::SizeU(static_cast<UINT32>(gw), static_cast<UINT32>(gh)));
                if (ui.page != CinemaPage::ModeSelect && ui.page != CinemaPage::LoadingWorld && ui.page != CinemaPage::BlackSettle) {
                    ui.rebuild_items();
                }
            }
        }
    }

    // 1. Layered black-to-game smooth reveal (0.95s cubic ease-out straight into loaded Key Lento!)
    if (ui.layered_reveal_active) {
        const float reveal_dur = ui.story_chosen ? 0.30f : 0.95f;
        ui.reveal_alpha = clampf(ui.reveal_alpha - static_cast<float>(dt) / reveal_dur, 0.0f, 1.0f);
        const float eased = smoothstep(ui.reveal_alpha);
        const BYTE alpha_b = static_cast<BYTE>(std::lround(eased * 255.0f));
        SetLayeredWindowAttributes(ui.hwnd, 0, alpha_b, LWA_ALPHA);
        if (ui.reveal_alpha <= 0.005f) {
            ui.quit_requested = true;
            return;
        }
        Sleep(8); // Pure DWM GPU alpha fade — zero redraw needed!
        return;
    }

    // 2. Pure Cinema Black Settle screen (2.2s after loading art fades to black so all world LODs/textures settle!)
    if (ui.page == CinemaPage::BlackSettle) {
        ui.black_settle_sec += dt;
        const double target_black_sec = ui.story_chosen ? 0.10 : 2.20;
        render_cinema_frame_d2d(ui);
        if (ui.black_settle_sec >= target_black_sec) {
            // Switch on WS_EX_LAYERED ONLY NOW while screen is 100% solid black (zero flicker, zero FPS hit!)
            const LONG_PTR ex = GetWindowLongPtrW(ui.hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(ui.hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
            SetLayeredWindowAttributes(ui.hwnd, 0, 255, LWA_ALPHA);
            ui.layered_reveal_active = true;
            ui.reveal_alpha = 1.0f;
        }
        return;
    }

    // 3. Smooth fade-to-black transition (Story chosen OR World verified READY -> enter 2.2s BlackSettle!)
    if (ui.fading_to_black) {
        const float dur = ui.story_chosen ? 0.25f : 0.55f;
        ui.black_overlay_alpha = clampf(ui.black_overlay_alpha + static_cast<float>(dt) / dur, 0.0f, 1.0f);
        render_cinema_frame_d2d(ui);
        if (ui.black_overlay_alpha >= 0.995f) {
            ui.page = CinemaPage::BlackSettle;
            ui.black_settle_sec = 0.0;
        }
        return;
    }

    // 4. LoadingWorld artwork slideshow progression
    if (ui.page == CinemaPage::LoadingWorld) {
        ui.loading_elapsed_sec += dt;
        const float target_p = clampf(static_cast<float>(g_cinema_progress_pm.load(std::memory_order_acquire)) / 1000.0f, 0.08f, 1.0f);
        // Smooth asymptotic bar glide (never teleports/jerks!)
        ui.displayed_load_progress = lerpf(ui.displayed_load_progress, target_p, clampf(static_cast<float>(dt) * 3.8f, 0.0f, 1.0f));

        const bool ready = g_cinema_world_ready.load(std::memory_order_acquire);
        const bool failed = g_cinema_world_failed.load(std::memory_order_acquire);
        if (ready || failed || ui.loading_elapsed_sec >= 48.0) {
            ui.displayed_load_progress = lerpf(ui.displayed_load_progress, 1.0f, clampf(static_cast<float>(dt) * 8.0f, 0.0f, 1.0f));
            if (ui.displayed_load_progress >= 0.985f || failed) {
                ui.displayed_load_progress = 1.0f;
                ui.fading_to_black = true;
            }
        }
        render_cinema_frame_d2d(ui);
        return;
    }

    // 5. ModeSelect & Zombie Submenu input (polled every VSync frame for ultra-responsive controls!)
    const bool input_ready = (GetTickCount64() - ui.opened_ms) >= 350u;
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
            ui.hold_progress = clampf(ui.hold_progress + static_cast<float>(dt) / 0.68f, 0.0f, 1.0f);
            if (ui.hold_progress >= 1.0f) {
                ui.mouse_down_mode = false;
                if (hold_dir == 0) {
                    begin_story_mode_transition(ui);
                } else {
                    // Automatically load the latest saved world (or start fresh Day 1 in Slot 1 if none exists) —
                    // straight into the GTA VI loading artwork slideshow with ZERO intermediate slot popup!
                    ui.hold_progress = 0.0f;
                    ui.holding_side = -1;
                    ui.refresh_slots();
                    if (ui.last_good_slot.has_value()) {
                        const int s = *ui.last_good_slot;
                        bool recover_bak = false;
                        for (const auto& sl : ui.slots) {
                            if (sl.slot == s && sl.status == SaveError::CorruptedPrimaryBackupAvailable) {
                                recover_bak = true;
                                break;
                            }
                        }
                        begin_zombie_loading_screen(ui, "continue", s, false, recover_bak);
                    } else {
                        begin_zombie_loading_screen(ui, "new_game", 1, false, false);
                    }
                }
            }
        } else {
            ui.hold_progress = clampf(ui.hold_progress - static_cast<float>(dt) * 2.8f, 0.0f, 1.0f);
            if (ui.hold_progress <= 0.001f) ui.holding_side = -1;
        }

        float target_split = (ui.focused_side == 0) ? 0.56f : 0.44f;
        if (ui.holding_side == 0) target_split = lerpf(0.56f, 0.64f, ui.hold_progress);
        else if (ui.holding_side == 1) target_split = lerpf(0.44f, 0.36f, ui.hold_progress);
        ui.split_ratio = lerpf(ui.split_ratio, target_split, clampf(static_cast<float>(dt) * 8.0f, 0.0f, 1.0f));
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

    render_cinema_frame_d2d(ui);
}

LRESULT CALLBACK cinema_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            ValidateRect(hwnd, nullptr);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g_ui || g_ui->fading_to_black || g_ui->layered_reveal_active ||
                g_ui->page == CinemaPage::LoadingWorld || g_ui->page == CinemaPage::BlackSettle) return 0;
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
            if (!g_ui || g_ui->fading_to_black || g_ui->layered_reveal_active ||
                g_ui->page == CinemaPage::LoadingWorld || g_ui->page == CinemaPage::BlackSettle) return 0;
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
            if (!g_ui || g_ui->fading_to_black || g_ui->layered_reveal_active ||
                g_ui->page == CinemaPage::LoadingWorld || g_ui->page == CinemaPage::BlackSettle) return 0;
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
        case WM_DESTROY:
            if (g_ui) g_ui->quit_requested = true;
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void run_boot_cinema_thread() {
    g_cinema_running.store(true, std::memory_order_release);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com_owned = (co_hr == S_OK || co_hr == S_FALSE);

    CinemaUiState ui{};
    QueryPerformanceFrequency(&ui.qpc_freq);
    QueryPerformanceCounter(&ui.qpc_last);
    ui.opened_ms = GetTickCount64();
    ui.game_hwnd = find_game_window_cinema();

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, ui.d2d_factory.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(ui.dwrite_factory.GetAddressOf()));
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&ui.wic_factory));
    if (ui.d2d_factory) {
        D2D1_STROKE_STYLE_PROPERTIES ssp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
        ui.d2d_factory->CreateStrokeStyle(ssp, nullptr, 0, &ui.round_stroke);
    }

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
    ui.width = w;
    ui.height = h;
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
    // NO WS_EX_LAYERED during GPU Direct2D phase -> full native hardware VSync 60-144 FPS!
    // WS_EX_LAYERED is turned on ONLY after fading to pure black for the 0.95s black->game reveal!
    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        cls_name,
        L"GTA VI",
        WS_POPUP | WS_VISIBLE,
        x, y, w, h,
        nullptr, nullptr, wc.hInstance, nullptr);

    if (!hwnd) {
        g_cinema_choice.store(1, std::memory_order_release);
        g_ui = nullptr;
        ui.release_device_resources();
        if (com_owned) CoUninitialize();
        g_cinema_running.store(false, std::memory_order_release);
        return;
    }

    ui.hwnd = hwnd;
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    ui.ensure_device_resources();
    render_cinema_frame_d2d(ui);

    // Dedicated VSync PeekMessageW loop (zero WM_TIMER jitter, locked monitor refresh rate!)
    MSG msg{};
    while (!ui.quit_requested) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                ui.quit_requested = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (ui.quit_requested) break;
        step_cinema_frame(ui);
    }

    if (IsWindow(hwnd)) {
        DestroyWindow(hwnd);
    }
    if (ui.game_hwnd && IsWindow(ui.game_hwnd)) {
        SetForegroundWindow(ui.game_hwnd);
    }
    UnregisterClassW(cls_name, wc.hInstance);
    ui.release_device_resources();
    ui.round_stroke.Reset();
    ui.wic_factory.Reset();
    ui.dwrite_factory.Reset();
    ui.d2d_factory.Reset();
    g_ui = nullptr;
    if (com_owned) {
        CoUninitialize();
    }
    g_cinema_running.store(false, std::memory_order_release);
}

std::mutex g_cinema_thread_mu;
std::thread g_cinema_thread;

} // namespace

void boot_cinema_launch(const std::string& profile_hint, const std::filesystem::path& saves_root) {
    if (g_cinema_running.load(std::memory_order_acquire)) return;
    {
        std::lock_guard<std::mutex> tlk(g_cinema_thread_mu);
        if (g_cinema_thread.joinable()) {
            if (g_cinema_thread.get_id() != std::this_thread::get_id()) {
                g_cinema_thread.join();
            } else {
                g_cinema_thread.detach();
            }
        }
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
        // REVIEW-01 P1-06 FIX: Keep thread joinable so DLL shutdown NEVER races with D2D/WIC rendering!
        g_cinema_thread = std::thread(&run_boot_cinema_thread);
    }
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
    std::lock_guard<std::mutex> tlk(g_cinema_thread_mu);
    if (g_cinema_thread.joinable() && g_cinema_thread.get_id() != std::this_thread::get_id()) {
        g_cinema_thread.join();
    }
}

bool boot_cinema_decode_art_rgba(const wchar_t* filename, uint32_t max_w, uint32_t max_h, DecodedRgbaImage& out) {
    if (!filename || !*filename) return false;
    std::lock_guard<std::mutex> lk(g_wic_decode_mu);
    const auto dir = find_art_directory();
    if (dir.empty()) return false;
    const auto full_path = dir / filename;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(full_path, ec)) return false;

    const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = (co_hr == S_OK || co_hr == S_FALSE);

    bool ok = false;
    {
        ComPtr<IWICImagingFactory> wic;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
            ComPtr<IWICBitmapDecoder> dec;
            ComPtr<IWICBitmapFrameDecode> frame;
            if (SUCCEEDED(wic->CreateDecoderFromFilename(full_path.c_str(), nullptr, GENERIC_READ,
                                                         WICDecodeMetadataCacheOnLoad, &dec)) &&
                SUCCEEDED(dec->GetFrame(0, &frame))) {
                UINT src_w = 0, src_h = 0;
                if (SUCCEEDED(frame->GetSize(&src_w, &src_h)) && src_w > 0 && src_h > 0) {
                    float scale = 1.0f;
                    if (src_w > max_w) scale = std::min(scale, static_cast<float>(max_w) / static_cast<float>(src_w));
                    if (src_h > max_h) scale = std::min(scale, static_cast<float>(max_h) / static_cast<float>(src_h));
                    const UINT dst_w = std::max<UINT>(1u, static_cast<UINT>(std::lround(src_w * scale)));
                    const UINT dst_h = std::max<UINT>(1u, static_cast<UINT>(std::lround(src_h * scale)));

                    ComPtr<IWICBitmapScaler> scaler;
                    ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
                        SUCCEEDED(scaler->Initialize(frame.Get(), dst_w, dst_h, WICBitmapInterpolationModeFant)) &&
                        SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                        SUCCEEDED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA,
                                                   WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
                        out.width = dst_w;
                        out.height = dst_h;
                        const UINT stride = dst_w * 4u;
                        out.rgba.resize(static_cast<size_t>(stride) * static_cast<size_t>(dst_h));
                        if (SUCCEEDED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out.rgba.size()), out.rgba.data()))) {
                            ok = true;
                        }
                    }
                }
            }
        }
    }
    if (com_owned) CoUninitialize();
    return ok;
}

} // namespace zm
