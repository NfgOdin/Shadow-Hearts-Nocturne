// Written by NFG.
#include "launcher_internal.hpp"
#include "launcher_prompts.hpp"
#include "../host/build_stamp.hpp"
#include "../host/button_prompts.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

#ifdef _WIN32
#include <dwmapi.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#ifdef DrawText
#undef DrawText
#endif
#endif

namespace launcher {
namespace {

UINT window_dpi(HWND hwnd) {
    if (hwnd) {
        if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
            using GetDpiFn = UINT(WINAPI *)(HWND);
            if (auto fn = reinterpret_cast<GetDpiFn>(GetProcAddress(u32, "GetDpiForWindow"))) {
                const UINT d = fn(hwnd);
                if (d >= 96u) return d;
            }
        }
    }
    const HDC dc = GetDC(hwnd);
    const int d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(hwnd, dc);
    return d >= 96 ? static_cast<UINT>(d) : 96u;
}

constexpr UINT kTimerAnimId = 1;
constexpr UINT kWmGameExited = WM_APP + 101;
constexpr DWORD kGameExitCodeRestart = 41;
constexpr DWORD kGameExitCodeExitAll = 42;


// XInput/WinMM HID gamepad polling & navigation live in launcher/launcher_gamepad.cpp.

}  // namespace

LauncherApp::LauncherApp(const std::filesystem::path &root_dir) {
    state_.paths.root_dir = root_dir;
    migrate_legacy_engine_binaries(root_dir);
    global_cfg_ = load_global_config(root_dir);
    nocturne::i18n::init(root_dir, global_cfg_.ui_language);
    active_game_ = global_cfg_.last_game;
    state_.game_id = active_game_;
    trilogy_summaries_ = load_trilogy_summaries(root_dir);
    refresh_all(state_);
    card_collection_.load(cards::Collection::default_path_for_root(root_dir));
    card_packs_.scan(root_dir);
    audio_.set_enabled(global_cfg_.chimes);
    audio_.set_volume(state_.settings.chime_volume);
    page_ = global_cfg_.auto_enter_last_game ? Page::Home : Page::Trilogy;
    init_embers();
}

LauncherApp::~LauncherApp() {
    if (update_thread_.joinable()) {
        update_thread_.join();
    }
    if (quick_upd_thread_.joinable()) {
        quick_upd_thread_.join();
    }
    if (bug_thread_.joinable()) {
        bug_thread_.join();
    }
    if (mc_thread_.joinable()) {
        mc_thread_.join();
    }
    if (catalog_thread_.joinable()) {
        catalog_thread_.join();
    }
    if (setup_thread_.joinable()) {
        setup_thread_.join();
    }
    if (credits_fetch_thread_.joinable()) {
        credits_fetch_thread_.join();
    }
    credits_avatars_stop_.store(true, std::memory_order_release);
    if (credits_avatar_thread_.joinable()) {
        credits_avatar_thread_.join();
    }
    for (int i = 0; i < 3; ++i) {
        if (jring_hit_geo_[i]) jring_hit_geo_[i]->Release();
        jring_hit_geo_[i] = nullptr;
        if (jring_perf_geo_[i]) jring_perf_geo_[i]->Release();
        jring_perf_geo_[i] = nullptr;
    }
    if (jring_trail_geo_) {
        jring_trail_geo_->Release();
        jring_trail_geo_ = nullptr;
    }
    for (auto &dw : dojo_wedge_cache_) {
        if (dw.geo) dw.geo->Release();
        dw.geo = nullptr;
    }
    if (altar_rim_geo_) {
        altar_rim_geo_->Release();
        altar_rim_geo_ = nullptr;
    }
    if (altar_top_geo_) {
        altar_top_geo_->Release();
        altar_top_geo_ = nullptr;
    }
    if (hover_tooltip_layout_) {
        hover_tooltip_layout_->Release();
        hover_tooltip_layout_ = nullptr;
    }
    release_device_resources();
    const DWRITE_TRIMMING no_trim{DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
    for (auto &kv : trim_signs_) {
        if (kv.first) kv.first->SetTrimming(&no_trim, nullptr);
        if (kv.second) kv.second->Release();
    }
    trim_signs_.clear();
    if (fmt_hero_) fmt_hero_->Release();
    if (fmt_roman_) fmt_roman_->Release();
    if (fmt_h1_) fmt_h1_->Release();
    if (fmt_h2_) fmt_h2_->Release();
    if (fmt_card_title_) fmt_card_title_->Release();
    if (fmt_card_name_) fmt_card_name_->Release();
    if (fmt_card_stat_) fmt_card_stat_->Release();
    if (fmt_body_) fmt_body_->Release();
    if (fmt_small_) fmt_small_->Release();
    if (fmt_pill_) fmt_pill_->Release();
    if (fmt_play_) fmt_play_->Release();
    if (wic_factory_) wic_factory_->Release();
    if (dwrite_factory_) dwrite_factory_->Release();
    if (d2d_factory_) d2d_factory_->Release();
}

void LauncherApp::init_embers() {
    embers_.clear();
    embers_.reserve(28);
    std::uint32_t seed = 0x5A1915u;
    const auto rnd = [&]() -> float {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>((seed >> 8) & 0xFFFFu) / 65535.0f;
    };
    for (int i = 0; i < 28; ++i) {
        embers_.push_back({
            rnd() * kWinW,
            rnd() * kWinH,
            (rnd() - 0.5f) * 14.0f,
            -(10.0f + rnd() * 24.0f),
            1.4f + rnd() * 2.6f,
            0.22f + rnd() * 0.45f,
            rnd() * 6.28f
        });
    }
}

bool LauncherApp::init_factories() {
    if (d2d_factory_ && dwrite_factory_ && wic_factory_) return true;
    if (!d2d_factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_))) return false;
    if (!dwrite_factory_ && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                       reinterpret_cast<IUnknown **>(&dwrite_factory_)))) return false;
    if (!wic_factory_) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_factory_));
    }
    const auto make_fmt = [&](const wchar_t *face, DWRITE_FONT_WEIGHT weight, float sz, IDWriteTextFormat **out) {
        if (*out) return;
        dwrite_factory_->CreateTextFormat(face, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, sz, L"en-us", out);
        if (*out) {
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            // Create ONE trimming sign per format BEFORE SetTrimming is ever called.
            // Calling CreateEllipsisTrimmingSign repeatedly on a format that already has a
            // trimming sign chains inline objects recursively and overflows the stack on Release!
            IDWriteInlineObject *sign = nullptr;
            if (SUCCEEDED(dwrite_factory_->CreateEllipsisTrimmingSign(*out, &sign)) && sign) {
                trim_signs_[*out] = sign;
            }
        }
    };
    make_fmt(L"Georgia", DWRITE_FONT_WEIGHT_BOLD, 34.0f, &fmt_hero_);
    make_fmt(L"Georgia", DWRITE_FONT_WEIGHT_BOLD, 66.0f, &fmt_roman_);
    make_fmt(L"Georgia", DWRITE_FONT_WEIGHT_BOLD, 22.0f, &fmt_h1_);
    make_fmt(L"Georgia", DWRITE_FONT_WEIGHT_BOLD, 16.5f, &fmt_h2_);
    make_fmt(L"Georgia", DWRITE_FONT_WEIGHT_BOLD, 14.5f, &fmt_card_title_);
    make_fmt(L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD, 13.5f, &fmt_card_name_);
    make_fmt(L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD, 12.5f, &fmt_card_stat_);
    make_fmt(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, &fmt_body_);
    make_fmt(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 11.5f, &fmt_small_);
    make_fmt(L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD, 10.5f, &fmt_pill_);
    make_fmt(L"Georgia", DWRITE_FONT_WEIGHT_BOLD, 20.0f, &fmt_play_);
    return true;
}

void LauncherApp::clear_bitmap_caches() {
    prompt_icons::release();
    if (solid_brush_) {
        solid_brush_->Release();
        solid_brush_ = nullptr;
    }
    for (auto &g : linear_grad_cache_) {
        if (g.brush) g.brush->Release();
    }
    linear_grad_cache_.clear();
    for (auto &g : radial_grad_cache_) {
        if (g.brush) g.brush->Release();
    }
    radial_grad_cache_.clear();
    for (auto &kv : image_cache_)
        if (kv.second) kv.second->Release();
    image_cache_.clear();
    image_cache_lru_.clear();
    image_cache_lru_pos_.clear();
    for (auto &kv : slot_thumb_cache_)
        if (kv.second) kv.second->Release();
    slot_thumb_cache_.clear();
    bitmap_cache_rt_ = nullptr;
}

namespace {
inline bool color_eq(D2D1_COLOR_F a, D2D1_COLOR_F b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

ID2D1PathGeometry *build_unit_arc_band(ID2D1Factory *factory, float r_inner, float r_outer, float a0, float a1) {
    if (!factory) return nullptr;
    ID2D1PathGeometry *geo = nullptr;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink)) && sink) {
        const D2D1_POINT_2F p0 = D2D1::Point2F(std::cos(a0) * r_outer, std::sin(a0) * r_outer);
        const D2D1_POINT_2F p1 = D2D1::Point2F(std::cos(a1) * r_outer, std::sin(a1) * r_outer);
        const D2D1_POINT_2F p2 = D2D1::Point2F(std::cos(a1) * r_inner, std::sin(a1) * r_inner);
        const D2D1_POINT_2F p3 = D2D1::Point2F(std::cos(a0) * r_inner, std::sin(a0) * r_inner);
        const D2D1_ARC_SIZE arc_sz = (std::fabs(a1 - a0) > kPi) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(p1, D2D1::SizeF(r_outer, r_outer), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, arc_sz));
        sink->AddLine(p2);
        sink->AddArc(D2D1::ArcSegment(p3, D2D1::SizeF(r_inner, r_inner), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, arc_sz));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();
        return geo;
    }
    geo->Release();
    return nullptr;
}
}  // namespace

ID2D1SolidColorBrush *LauncherApp::solid_brush(ID2D1RenderTarget *rt, D2D1_COLOR_F col) {
    if (!rt) return nullptr;
    if (bitmap_cache_rt_ != rt) {
        clear_bitmap_caches();
        bitmap_cache_rt_ = rt;
    }
    if (!solid_brush_) {
        if (FAILED(rt->CreateSolidColorBrush(col, &solid_brush_)) || !solid_brush_) return nullptr;
    } else {
        solid_brush_->SetColor(col);
    }
    return solid_brush_;
}

ID2D1LinearGradientBrush *LauncherApp::linear_grad_brush(ID2D1RenderTarget *rt, const D2D1_GRADIENT_STOP *stops, UINT32 count,
                                                          D2D1_POINT_2F p0, D2D1_POINT_2F p1) {
    if (!rt || !stops || count == 0) return nullptr;
    if (bitmap_cache_rt_ != rt) {
        clear_bitmap_caches();
        bitmap_cache_rt_ = rt;
    }
    std::uint64_t h = 14695981039346656037ull;
    const auto mix_bytes = [&](const void *ptr, std::size_t n) {
        const auto *b = static_cast<const std::uint8_t *>(ptr);
        for (std::size_t i = 0; i < n; ++i) {
            h ^= b[i];
            h *= 1099511628211ull;
        }
    };
    mix_bytes(&count, sizeof(count));
    mix_bytes(stops, static_cast<std::size_t>(count) * sizeof(D2D1_GRADIENT_STOP));

    for (auto &entry : linear_grad_cache_) {
        if (entry.hash == h && entry.stops.size() == count &&
            std::memcmp(entry.stops.data(), stops, static_cast<std::size_t>(count) * sizeof(D2D1_GRADIENT_STOP)) == 0) {
            if (entry.brush) {
                entry.brush->SetStartPoint(p0);
                entry.brush->SetEndPoint(p1);
            }
            return entry.brush;
        }
    }

    ID2D1GradientStopCollection *gsc = nullptr;
    if (FAILED(rt->CreateGradientStopCollection(stops, count, &gsc)) || !gsc) return nullptr;
    ID2D1LinearGradientBrush *br = nullptr;
    const auto props = D2D1::LinearGradientBrushProperties(p0, p1);
    if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &br)) && br) {
        if (linear_grad_cache_.size() >= 64) {
            if (linear_grad_cache_.front().brush) linear_grad_cache_.front().brush->Release();
            linear_grad_cache_.erase(linear_grad_cache_.begin());
        }
        CachedLinearGrad rec;
        rec.hash = h;
        rec.stops.assign(stops, stops + count);
        rec.brush = br;
        linear_grad_cache_.push_back(std::move(rec));
    }
    gsc->Release();
    return br;
}

ID2D1RadialGradientBrush *LauncherApp::radial_grad_brush(ID2D1RenderTarget *rt, D2D1_COLOR_F center, D2D1_COLOR_F edge,
                                                          D2D1_POINT_2F c, float rx, float ry) {
    if (!rt) return nullptr;
    if (bitmap_cache_rt_ != rt) {
        clear_bitmap_caches();
        bitmap_cache_rt_ = rt;
    }
    for (auto &entry : radial_grad_cache_) {
        if (color_eq(entry.center, center) && color_eq(entry.edge, edge)) {
            if (entry.brush) {
                entry.brush->SetCenter(c);
                entry.brush->SetRadiusX(rx);
                entry.brush->SetRadiusY(ry);
            }
            return entry.brush;
        }
    }
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, center}, {1.0f, edge}};
    ID2D1GradientStopCollection *gsc = nullptr;
    if (FAILED(rt->CreateGradientStopCollection(stops, 2, &gsc)) || !gsc) return nullptr;
    ID2D1RadialGradientBrush *br = nullptr;
    const auto props = D2D1::RadialGradientBrushProperties(c, D2D1::Point2F(0, 0), rx, ry);
    if (SUCCEEDED(rt->CreateRadialGradientBrush(props, gsc, &br)) && br) {
        if (radial_grad_cache_.size() >= 32) {
            if (radial_grad_cache_.front().brush) radial_grad_cache_.front().brush->Release();
            radial_grad_cache_.erase(radial_grad_cache_.begin());
        }
        CachedRadialGrad rec;
        rec.center = center;
        rec.edge = edge;
        rec.brush = br;
        radial_grad_cache_.push_back(std::move(rec));
    }
    gsc->Release();
    return br;
}

void LauncherApp::fill_hgrad_rounded(ID2D1RenderTarget *rt, D2D1_ROUNDED_RECT rr, D2D1_COLOR_F c0, D2D1_COLOR_F c1) {
    const D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    if (ID2D1LinearGradientBrush *br = linear_grad_brush(
            rt, stops, 2, D2D1::Point2F(rr.rect.left, rr.rect.top), D2D1::Point2F(rr.rect.right, rr.rect.bottom))) {
        rt->FillRoundedRectangle(rr, br);
    }
}

void LauncherApp::fill_radial_glow(ID2D1RenderTarget *rt, float cx, float cy, float rx, float ry, D2D1_COLOR_F center, D2D1_COLOR_F edge) {
    if (ID2D1RadialGradientBrush *br = radial_grad_brush(rt, center, edge, D2D1::Point2F(cx, cy), rx, ry)) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), br);
    }
}

void LauncherApp::ensure_jring_geometries() {
    if (!d2d_factory_ || jring_trail_geo_) return;
    struct Zone { float a0, a1, p0, p1; };
    static constexpr Zone kZones[3] = {
        {-0.85f, -0.10f, -0.22f, -0.10f},
        {1.15f, 1.85f, 1.73f, 1.85f},
        {3.25f, 3.88f, 3.76f, 3.88f},
    };
    for (int i = 0; i < 3; ++i) {
        if (!jring_hit_geo_[i]) jring_hit_geo_[i] = build_unit_arc_band(d2d_factory_, 0.58f, 0.80f, kZones[i].a0, kZones[i].a1);
        if (!jring_perf_geo_[i]) jring_perf_geo_[i] = build_unit_arc_band(d2d_factory_, 0.58f, 0.80f, kZones[i].p0, kZones[i].p1);
    }
    jring_trail_geo_ = build_unit_arc_band(d2d_factory_, 0.16f, 0.84f, -0.24f, 0.0f);
}

void LauncherApp::release_device_resources() {
    clear_bitmap_caches();
    if (hwnd_rt_) {
        hwnd_rt_->Release();
        hwnd_rt_ = nullptr;
    }
}

bool LauncherApp::ensure_hwnd_target() {
    if (hwnd_rt_) return true;
    if (!hwnd_ || !d2d_factory_) return false;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const D2D1_SIZE_U sz = D2D1::SizeU(std::max<UINT32>(1u, static_cast<UINT32>(rc.right - rc.left)),
                                       std::max<UINT32>(1u, static_cast<UINT32>(rc.bottom - rc.top)));
    auto rt_props = D2D1::RenderTargetProperties();
    rt_props.dpiX = 96.0f;
    rt_props.dpiY = 96.0f;
    const UINT dpi = window_dpi(hwnd_);
    if (dpi >= 96u) {
        rt_props.dpiX = static_cast<float>(dpi);
        rt_props.dpiY = static_cast<float>(dpi);
    }
    return SUCCEEDED(d2d_factory_->CreateHwndRenderTarget(rt_props, D2D1::HwndRenderTargetProperties(hwnd_, sz), &hwnd_rt_)) && hwnd_rt_;
}

bool LauncherApp::is_non_interactive_hit_id(const std::string &id) {
    if (id.empty()) return true;
    auto ends_with = [&](const char *suffix) -> bool {
        const std::size_t slen = std::strlen(suffix);
        return id.size() >= slen && id.compare(id.size() - slen, slen, suffix) == 0;
    };
    return ends_with("_backdrop") || ends_with("_guard") || ends_with("_body") ||
           ends_with("_bg") || ends_with("_modal") || id == "lightbox_close";
}

bool LauncherApp::any_modal_open() const {
    return !lightbox_image_.empty() || reader_open_ || launcher_settings_open_ ||
           dev_branch_modal_step_ > 0 || bug_modal_open_ || quick_upd_open_ ||
           card_rules_open_ || card_packs_modal_open_ || credits_rules_open_ ||
           credit_proof_open_ || !card_inspect_id_.empty() || lang_popup_open_ || mc_xfer_mode_ != 0 || mc_place_step_ != 0 || kdl_subs_modal_open_;
}

LauncherApp::Palette LauncherApp::palette_for_game(GameId id, int theme_override) const {
    Palette p;
    if (theme_override == 2) {  // Judgment Ring Crimson & Brass
        p.bg_top = col_rgba(18, 11, 12);
        p.bg_bot = col_rgba(38, 12, 18);
        p.sidebar_bg = col_rgba(14, 9, 10, 0.92f);
        p.card_bg = col_rgba(28, 18, 20, 0.86f);
        p.card_hover = col_rgba(44, 26, 30, 0.92f);
        p.border = col_rgba(150, 108, 58, 0.55f);
        p.border_hi = col_rgba(246, 202, 92, 0.95f);
        p.accent = col_rgba(248, 206, 98);
        p.accent_crimson = col_rgba(196, 38, 56);
    } else if (theme_override == 3) {  // 1915 Occult Grimoire
        p.bg_top = col_rgba(11, 16, 28);
        p.bg_bot = col_rgba(20, 28, 46);
        p.sidebar_bg = col_rgba(9, 13, 24, 0.92f);
        p.card_bg = col_rgba(18, 26, 42, 0.86f);
        p.card_hover = col_rgba(28, 40, 62, 0.92f);
        p.border = col_rgba(74, 148, 196, 0.48f);
        p.border_hi = col_rgba(104, 212, 248, 0.95f);
        p.accent = col_rgba(226, 198, 134);
        p.accent_crimson = col_rgba(56, 168, 214);
    } else if (theme_override == 1) {  // Soul Graveyard Eclipse
        p.bg_top = col_rgba(12, 10, 22);
        p.bg_bot = col_rgba(32, 13, 30);
        p.sidebar_bg = col_rgba(10, 9, 19, 0.92f);
        p.card_bg = col_rgba(21, 18, 34, 0.86f);
        p.card_hover = col_rgba(35, 26, 50, 0.92f);
        p.border = col_rgba(156, 122, 68, 0.50f);
        p.border_hi = col_rgba(244, 208, 118, 0.95f);
        p.accent = col_rgba(244, 208, 120);
        p.accent_crimson = col_rgba(176, 34, 62);
    } else {
        // Default per-game signature palette (Covenant keeps the exact classic Nocturne look untouched)
        switch (id) {
        case GameId::ShadowHearts1:  // 1913 Blood-Moon & Ashen-Silver Gothic Horror
            p.bg_top = col_rgba(14, 9, 12);
            p.bg_bot = col_rgba(36, 11, 17);
            p.sidebar_bg = col_rgba(11, 8, 10, 0.93f);
            p.card_bg = col_rgba(24, 15, 19, 0.88f);
            p.card_hover = col_rgba(40, 21, 28, 0.94f);
            p.border = col_rgba(148, 112, 110, 0.52f);
            p.border_hi = col_rgba(232, 196, 178, 0.95f);
            p.accent = col_rgba(232, 208, 194);
            p.accent_crimson = col_rgba(174, 28, 44);
            break;
        case GameId::FromTheNewWorld:  // 1929 Art-Deco Midnight Indigo & Antique Brass
            p.bg_top = col_rgba(9, 14, 26);
            p.bg_bot = col_rgba(16, 30, 44);
            p.sidebar_bg = col_rgba(8, 12, 22, 0.93f);
            p.card_bg = col_rgba(16, 24, 38, 0.88f);
            p.card_hover = col_rgba(24, 38, 56, 0.94f);
            p.border = col_rgba(158, 132, 74, 0.52f);
            p.border_hi = col_rgba(242, 204, 114, 0.95f);
            p.accent = col_rgba(240, 202, 116);
            p.accent_crimson = col_rgba(44, 146, 136);
            break;
        case GameId::Koudelka:  // 1898 Nemeton Monastery Candlelit Burgundy & Tarnished Gold
            p.bg_top = col_rgba(15, 9, 14);
            p.bg_bot = col_rgba(38, 13, 24);
            p.sidebar_bg = col_rgba(12, 8, 12, 0.94f);
            p.card_bg = col_rgba(26, 14, 22, 0.88f);
            p.card_hover = col_rgba(44, 22, 34, 0.94f);
            p.border = col_rgba(168, 126, 78, 0.56f);
            p.border_hi = col_rgba(246, 204, 126, 0.96f);
            p.accent = col_rgba(244, 204, 132);
            p.accent_crimson = col_rgba(154, 32, 62);
            break;
        case GameId::Covenant:
        default:  // Classic Nocturne Obsidian, Crimson & Antique Gold (untouched)
            p.bg_top = col_rgba(12, 10, 22);
            p.bg_bot = col_rgba(32, 13, 30);
            p.sidebar_bg = col_rgba(10, 9, 19, 0.92f);
            p.card_bg = col_rgba(21, 18, 34, 0.86f);
            p.card_hover = col_rgba(35, 26, 50, 0.92f);
            p.border = col_rgba(156, 122, 68, 0.50f);
            p.border_hi = col_rgba(244, 208, 118, 0.95f);
            p.accent = col_rgba(244, 208, 120);
            p.accent_crimson = col_rgba(176, 34, 62);
            break;
        }
    }
    p.text = col_rgba(244, 242, 238);
    p.text_dim = col_rgba(164, 170, 192);
    p.good = col_rgba(104, 230, 178);
    p.warn = col_rgba(248, 178, 76);
    return p;
}

LauncherApp::Palette LauncherApp::current_palette() const {
    if (page_ == Page::Trilogy) return palette_for_game(GameId::Covenant, 0);
    return palette_for_game(active_game_, state_.settings.toast_theme);
}

void LauncherApp::select_game(GameId id, bool enter_hub) {
    flush_pending_settings_save();
    const bool changed = (active_game_ != id || state_.game_id != id);
    active_game_ = id;
    state_.game_id = id;
    card_album_from_trilogy_ = false;
    if (changed) {
        clear_bitmap_caches();
        refresh_all(state_);
        audio_.set_volume(state_.settings.chime_volume);
        settings_scroll_ = 0.0f;
        tools_mods_scroll_ = 0.0f;
        config_mod_index_ = -1;
        media_scroll_ = 0.0f;
        trophy_tier_ = -1;
        trophy_status_ = 0;
        trophy_selected_ = 0;
        trophy_scroll_ = 0;
        saves_subtab_ = 0;
        tools_subtab_ = 0;
        armed_delete_slot_ = -1;
    }
    if (global_cfg_.last_game != id) {
        global_cfg_.last_game = id;
        persist_global_config();
    }
    if (enter_hub) {
        page_ = Page::Home;
        focused_id_ = "home_play";
    }
}

void LauncherApp::return_to_trilogy() {
    flush_pending_settings_save();
    trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
    page_ = Page::Trilogy;
    armed_delete_slot_ = -1;
    focused_id_ = "trilogy_card_" + std::to_string(static_cast<int>(active_game_));
}

namespace {
ID2D1Bitmap *decode_wic_bitmap_scaled(ID2D1RenderTarget *rt, IWICImagingFactory *wic,
                                      IWICBitmapDecoder *dec, int max_w, int max_h) {
    if (!rt || !wic || !dec || max_w <= 0 || max_h <= 0) return nullptr;
    ID2D1Bitmap *bmp = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapScaler *scaler = nullptr;
    IWICFormatConverter *conv = nullptr;
    if (SUCCEEDED(dec->GetFrame(0, &frame)) && frame) {
        UINT sw = 0, sh = 0;
        if (SUCCEEDED(frame->GetSize(&sw, &sh)) && sw > 0 && sh > 0) {
            // Convert pixel format to 32bppPBGRA FIRST (grayscale/indexed/CMYK manga scans fail Fant scaling before conversion!)
            if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv &&
                SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                           WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                const double sc = std::min({1.0, static_cast<double>(max_w) / sw, static_cast<double>(max_h) / sh});
                const UINT dw = std::max<UINT>(1u, static_cast<UINT>(sw * sc + 0.5));
                const UINT dh = std::max<UINT>(1u, static_cast<UINT>(sh * sc + 0.5));
                if (dw < sw || dh < sh) {
                    if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
                        SUCCEEDED(scaler->Initialize(conv, dw, dh, WICBitmapInterpolationModeFant))) {
                        rt->CreateBitmapFromWicBitmap(scaler, nullptr, &bmp);
                    } else {
                        rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
                    }
                } else {
                    rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
                }
            }
        }
    }
    if (conv) conv->Release();
    if (scaler) scaler->Release();
    if (frame) frame->Release();
    return bmp;
}
}  // namespace

ID2D1Bitmap *LauncherApp::load_bitmap_cached(ID2D1RenderTarget *rt, const std::filesystem::path &path, int max_w, int max_h) {
    if (!rt || !wic_factory_ || path.empty()) return nullptr;
    if (bitmap_cache_rt_ != rt) {
        clear_bitmap_caches();
        bitmap_cache_rt_ = rt;
    }
    const std::string key = path.string() + "#" + std::to_string(max_w) + "x" + std::to_string(max_h);
    auto it = image_cache_.find(key);
    if (it != image_cache_.end()) {
        auto pos_it = image_cache_lru_pos_.find(key);
        if (pos_it != image_cache_lru_pos_.end()) {
            image_cache_lru_.splice(image_cache_lru_.begin(), image_cache_lru_, pos_it->second);
        }
        return it->second;
    }

    ID2D1Bitmap *bmp = nullptr;
    IWICBitmapDecoder *dec = nullptr;
    if (SUCCEEDED(wic_factory_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                          WICDecodeMetadataCacheOnDemand, &dec)) && dec) {
        bmp = decode_wic_bitmap_scaled(rt, wic_factory_, dec, max_w, max_h);
    }
    if (dec) dec->Release();
    if (bmp) {
        while (image_cache_.size() >= kMaxCachedBitmaps && !image_cache_lru_.empty()) {
            const std::string oldest = image_cache_lru_.back();
            image_cache_lru_.pop_back();
            image_cache_lru_pos_.erase(oldest);
            auto ev = image_cache_.find(oldest);
            if (ev != image_cache_.end()) {
                if (ev->second) ev->second->Release();
                image_cache_.erase(ev);
            }
        }
        image_cache_[key] = bmp;
        image_cache_lru_.push_front(key);
        image_cache_lru_pos_[key] = image_cache_lru_.begin();
    }
    return bmp;
}

ID2D1Bitmap *LauncherApp::load_bitmap_from_memory_cached(ID2D1RenderTarget *rt, const std::string &cache_key,
                                                         const std::uint8_t *data, std::size_t size,
                                                         int max_w, int max_h) {
    if (!rt || !wic_factory_ || cache_key.empty()) return nullptr;
    if (bitmap_cache_rt_ != rt) {
        clear_bitmap_caches();
        bitmap_cache_rt_ = rt;
    }
    const int capped_w = std::min(max_w, nfg::card_packs::kMaxW);
    const int capped_h = std::min(max_h, nfg::card_packs::kMaxH);
    const std::string full_key = cache_key + "#" + std::to_string(capped_w) + "x" + std::to_string(capped_h);
    auto it = image_cache_.find(full_key);
    if (it != image_cache_.end()) {
        auto pos_it = image_cache_lru_pos_.find(full_key);
        if (pos_it != image_cache_lru_pos_.end()) {
            image_cache_lru_.splice(image_cache_lru_.begin(), image_cache_lru_, pos_it->second);
        }
        return it->second;
    }
    if (!data || size == 0 || size > 32ull * 1024ull * 1024ull) return nullptr;

    ID2D1Bitmap *bmp = nullptr;
    IWICStream *stream = nullptr;
    IWICBitmapDecoder *dec = nullptr;
    if (SUCCEEDED(wic_factory_->CreateStream(&stream)) && stream &&
        SUCCEEDED(stream->InitializeFromMemory(reinterpret_cast<BYTE *>(const_cast<std::uint8_t *>(data)),
                                               static_cast<DWORD>(size))) &&
        SUCCEEDED(wic_factory_->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) && dec) {
        bmp = decode_wic_bitmap_scaled(rt, wic_factory_, dec, capped_w, capped_h);
    }
    if (dec) dec->Release();
    if (stream) stream->Release();
    if (bmp) {
        while (image_cache_.size() >= kMaxCachedBitmaps && !image_cache_lru_.empty()) {
            const std::string oldest = image_cache_lru_.back();
            image_cache_lru_.pop_back();
            image_cache_lru_pos_.erase(oldest);
            auto ev = image_cache_.find(oldest);
            if (ev != image_cache_.end()) {
                if (ev->second) ev->second->Release();
                image_cache_.erase(ev);
            }
        }
        image_cache_[full_key] = bmp;
        image_cache_lru_.push_front(full_key);
        image_cache_lru_pos_[full_key] = image_cache_lru_.begin();
    }
    return bmp;
}

ID2D1Bitmap *LauncherApp::load_card_art_bitmap(ID2D1RenderTarget *rt, const cards::CardDef &def,
                                                int max_w, int max_h, std::string *out_artist) {
    const int capped_w = std::min(max_w, nfg::card_packs::kMaxW);
    const int capped_h = std::min(max_h, nfg::card_packs::kMaxH);
    const auto probe = card_packs_.resolve_card(def, /*load_bytes=*/false);
    if (out_artist) {
        *out_artist = probe.found ? probe.artist : std::string{};
    }
    if (probe.found) {
        if (probe.from_archive) {
            const std::string ckey = "cpack:" + probe.pack_id + ":" + def.id;
            const std::string full_key = ckey + "#" + std::to_string(capped_w) + "x" + std::to_string(capped_h);
            auto it = image_cache_.find(full_key);
            if (it != image_cache_.end()) {
                auto pos_it = image_cache_lru_pos_.find(full_key);
                if (pos_it != image_cache_lru_pos_.end()) {
                    image_cache_lru_.splice(image_cache_lru_.begin(), image_cache_lru_, pos_it->second);
                }
                return it->second;
            }
            const auto full = card_packs_.resolve_card(def, /*load_bytes=*/true);
            if (full.found && !full.bytes.empty()) {
                if (ID2D1Bitmap *bmp = load_bitmap_from_memory_cached(
                        rt, ckey, full.bytes.data(), full.bytes.size(), capped_w, capped_h)) {
                    return bmp;
                }
            }
        } else if (!probe.disk_path.empty()) {
            if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, probe.disk_path, capped_w, capped_h)) {
                return bmp;
            }
        }
        if (out_artist) out_artist->clear();
    }
    return load_bitmap_cached(rt, state_.paths.root_dir / def.art_rel_path, capped_w, capped_h);
}

ID2D1Bitmap *LauncherApp::load_card_back_bitmap(ID2D1RenderTarget *rt, int max_w, int max_h) {
    const int capped_w = std::min(max_w, nfg::card_packs::kMaxW);
    const int capped_h = std::min(max_h, nfg::card_packs::kMaxH);
    const auto probe = card_packs_.resolve_card_back(/*load_bytes=*/false);
    if (probe.found) {
        if (probe.from_archive) {
            const std::string ckey = "cpack_back:" + probe.pack_id;
            const std::string full_key = ckey + "#" + std::to_string(capped_w) + "x" + std::to_string(capped_h);
            auto it = image_cache_.find(full_key);
            if (it != image_cache_.end()) {
                auto pos_it = image_cache_lru_pos_.find(full_key);
                if (pos_it != image_cache_lru_pos_.end()) {
                    image_cache_lru_.splice(image_cache_lru_.begin(), image_cache_lru_, pos_it->second);
                }
                return it->second;
            }
            const auto full = card_packs_.resolve_card_back(/*load_bytes=*/true);
            if (full.found && !full.bytes.empty()) {
                if (ID2D1Bitmap *bmp = load_bitmap_from_memory_cached(
                        rt, ckey, full.bytes.data(), full.bytes.size(), capped_w, capped_h)) {
                    return bmp;
                }
            }
        } else if (!probe.disk_path.empty()) {
            if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, probe.disk_path, capped_w, capped_h)) {
                return bmp;
            }
        }
    }
    return load_bitmap_cached(rt, state_.paths.root_dir / "assets" / "cards" / "koudelka" / "card_back.png",
                              capped_w, capped_h);
}

ID2D1Bitmap *LauncherApp::load_slot_bitmap_cached(ID2D1RenderTarget *rt, const SaveSlot &slot) {
    if (!rt || !slot.has_thumb || slot.thumb_bgra.empty()) return nullptr;
    if (bitmap_cache_rt_ != rt) {
        clear_bitmap_caches();
        bitmap_cache_rt_ = rt;
    }
    auto it = slot_thumb_cache_.find(slot.slot);
    if (it != slot_thumb_cache_.end()) return it->second;

    ID2D1Bitmap *bmp = nullptr;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(slot.thumb_w), static_cast<UINT32>(slot.thumb_h)),
                     slot.thumb_bgra.data(), static_cast<UINT32>(slot.thumb_w * 4), props, &bmp);
    slot_thumb_cache_[slot.slot] = bmp;
    return bmp;
}

void LauncherApp::draw_text(ID2D1RenderTarget *rt, const std::string &utf8, IDWriteTextFormat *fmt,
                            D2D1_RECT_F rect, D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align,
                            DWRITE_PARAGRAPH_ALIGNMENT valign, bool ellipsis) {
    if (!rt || !fmt || utf8.empty()) return;
    const std::wstring w = utf8_to_wide(utf8);
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(valign);
    fmt->SetWordWrapping(ellipsis ? DWRITE_WORD_WRAPPING_NO_WRAP : DWRITE_WORD_WRAPPING_WRAP);
    IDWriteInlineObject *trim_obj = nullptr;
    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
    if (ellipsis) {
        trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        if (auto it = trim_signs_.find(fmt); it != trim_signs_.end()) trim_obj = it->second;
    }
    fmt->SetTrimming(&trim, trim_obj);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col)) {
        // Button Icons (Beta) need a text layout; everything else keeps the plain, cheaper call.
        if (prompt_icons::has_icons(w) && prompt_icons::draw(rt, dwrite_factory_, fmt, w, rect, br)) return;
        rt->DrawText(w.c_str(), static_cast<UINT32>(w.size()), fmt, rect, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void LauncherApp::push_hit(HitRegion hr) {
    if (has_clip_rect_) {
        hr.rect.left = std::max(hr.rect.left, active_clip_rect_.left);
        hr.rect.top = std::max(hr.rect.top, active_clip_rect_.top);
        hr.rect.right = std::min(hr.rect.right, active_clip_rect_.right);
        hr.rect.bottom = std::min(hr.rect.bottom, active_clip_rect_.bottom);
        if (hr.rect.left >= hr.rect.right || hr.rect.top >= hr.rect.bottom) return;
    }
    hits_.push_back(std::move(hr));
}

bool LauncherApp::any_non_titlebar_hit_in_y_band(float y0, float y1) const {
    for (const auto &h : hits_) {
        if (h.id.rfind("tb_", 0) == 0) continue;
        if (h.rect.bottom > y0 && h.rect.top < y1) return true;
    }
    return false;
}

namespace {
std::string tooltip_for_control_id(const std::string &id) {
    std::string key = id;
    const char *fallback = nullptr;
    auto m = [&](const char *k, const char *fb) {
        key = k;
        fallback = fb;
    };
    if (id == "set_scale") fallback = "Multiplies the original PS1/PS2 internal rendering resolution (e.g. 4x = ~1440p/4K crispness). Higher values sharpen 3D geometry and text at higher GPU cost.";
    else if (id == "set_aspect") fallback = "Output aspect ratio. Auto matches your monitor; 16:9 / 21:9 / 32:9 work best with True Hor+ Widescreen enabled.";
    else if (id == "set_api") fallback = "Selects the GPU backend. Auto tries Vulkan first and falls back to Direct3D 12 automatically.";
    else if (id == "set_pm") fallback = "Mailbox: low-latency tear-free VSync (recommended). Fifo: standard locked VSync. Immediate: uncapped lowest latency (may tear).";
    else if (id == "set_kdl_rend") fallback = "D3D11 HW renders Koudelka at high resolution with PGXP and filters. CPU Soft uses authentic 1x PS1 software rasterization.";
    else if (id == "set_kdl_f3d") fallback = "Texture filtering for Koudelka's 3D characters and objects. Nearest = crisp PS1 pixels; Sharp = clean HD edges without blur.";
    else if (id == "set_kdl_preset") fallback = "Color & post-processing look for Koudelka (Raw PS1, atmospheric Noir, Crisp HD, Vibrant, or Candle).";
    else if (id == "set_kdl_vsync") fallback = "Synchronizes Koudelka frames to your monitor refresh rate. Turn Off for lowest input lag or VRR/G-Sync displays.";
    else if (id == "set_kdl_pgxp") fallback = "Sub-pixel vertex snapping that eliminates classic PS1 polygon wobble and texture swimming.";
    else if (id == "set_kdl_seam_fill") fallback = "[BETA] Some of Koudelka's character models have tiny gaps between triangles. They are invisible at 1x but show as see-through spots when upscaled. This grows small opaque triangles by a fraction of a pixel to cover them. Direct3D 11 renderer only.";
    else if (id == "set_kdl_bg_upscale") fallback = "[BETA] Most of Koudelka's rooms are painted pictures made of small tiles. Above 1x each of their pixels becomes a big square. This draws them smoothly instead, while characters, menus and text stay as they are. Needs the D3D11 renderer. Also in F1, Graphics.";
    else if (id == "set_kdl_gpu_thread") fallback = "[BETA] Runs Koudelka's drawing on a second CPU core while the game itself runs on the first. The picture is exactly the same, and Turbo can run much faster. Turned off in co-op.";
    else if (id == "set_kdl_cpu_clock") fallback = "[BETA] Gives Koudelka's R3000A extra CPU cycle headroom per frame while keeping VBlank, timers, audio, and FMVs locked at 1x speed.";
    else if (id == "set_kdl_dedither") fallback = "Reconstructs smooth 24-bit color gradients instead of classic PS1 15-bit checkerboard dithering.";
    else if (id == "set_kdl_s2d") fallback = "Chooses Linear smooth or Nearest crisp scaling on Koudelka 2D menus and portraits.";
    else if (id == "set_kdl_anisotropy") fallback = "Sharpens angled 3D floor and wall textures in Koudelka.";
    else if (id == "set_kdl_fmv_up") fallback = "[BETA] Real-time GPU video enhancer for Koudelka FMVs (deblocking + edge detail sharpening). When Off, AMD FSR (if on) still upscales FMVs.";
    else if (id == "set_kdl_hdr_mode") fallback = "[BETA] Native 16-bit linear scRGB HDR output for HDR-capable Windows displays.";
    else if (id == "set_kdl_hdr_peak") fallback = "[BETA] Brightest HDR highlights. Auto follows your display's reported peak, or pick 200-1600 nits.";
    else if (id == "set_kdl_hdr_pw") fallback = "[BETA] HDR brightness of menus and the HUD. Auto follows the Windows SDR content brightness slider, or pick 80-400 nits.";
    else if (id == "set_kdl_fsr") fallback = "AMD FSR 1.0 EASU edge-adaptive spatial upscaling for crisper fullscreen D3D11 presentation.";
    else if (id == "set_kdl_cas") fallback = "AMD Contrast Adaptive Sharpening to bring out surface detail without halo artifacts.";
    else if (id == "set_kdl_fxaa") fallback = "Post-process FXAA anti-aliasing to smooth jagged polygon edges on Koudelka 3D models.";
    else if (id == "set_kdl_save_hint") fallback = "[BETA] When the circled S shows up in a Koudelka save room, a message names the button that opens the temporary save: your controller's icon, or your key.";
    else if (id == "set_kdl_examine_hint") fallback = "[BETA] While you walk around in Koudelka, a prompt shows in the lower right corner when pressing Look/Open where you stand, facing the way you face, would examine something or open a door. It names your controller's button, or your key.";
    else if (id == "set_kdl_item_desc") fallback = "[BETA] In Koudelka's item menu, the highlighted item's description shows next to the list, in the field and in battle. It is read from your disc, so it stays in English.";
    else if (id == "set_kdl_equip_swap") fallback = "[BETA] In Koudelka's Equip screen, confirm on a greyed item another character has on and it moves over. They are left with None (Bare-Handed for a weapon) and the game recalculates both. It works the menus for you, so it takes about two seconds.";
    else if (id == "set_kdl_quick_map") fallback = "[BETA] Tap R3 while walking in Koudelka to open the map; tap again to go back. It works the menu for you, so the map is up after about two seconds. L3 turns Fast Forward on and off.";
    else if (id == "set_kdl_subtitles") fallback = "[BETA] Shows subtitles in Koudelka's cutscenes and movies from your own .srt files. Put them in games/koudelka/subtitles, named after the scene, such as SC01_0.srt for a cutscene or SC01.srt for a movie. Nocturne does not come with any.";
    else if (id == "set_kdl_no_battles") fallback = "[BETA] While you walk around in Koudelka, no random battle starts. Battles the story starts, such as bosses, still happen. Achievements pause while it is on, and it is off in co-op.";
    else if (id == "set_kdl_pad_modern") fallback = "[BETA] Swaps A/Cross (Confirm) and B/Circle (Cancel) on Koudelka controllers.";
    else if (id == "set_hud_anchor") fallback = "Keeps 2D menus, battle HUD, and the Judgment Ring centered in a clean 4:3/16:9 safe zone on widescreen/ultrawide displays.";
    else if (id == "set_lod_bias") fallback = "Adjusts PS2 mipmap sharpness. Slightly negative values (-0.5) sharpen distant textures; too low can cause shimmering.";
    else if (id == "set_turbo") fallback = "Fast-forward multiplier when holding Tab / F3 / Select+R2 (or toggling L3). Max runs uncapped.";
    else if (id == "set_theme") fallback = "Changes the Launcher accent palette and in-game Trophy unlock toast style.";
    else if (id == "set_vram_budget") fallback = "Caps the GPU HD Texture Replacement pool (PS2_VRAM_BUDGET_MB). Auto uses the largest safe pool up to the 512 MiB WebGPU shader limit; lower values help 2-4 GB GPUs.";
    else if (id == "set_fsr") fallback = "AMD FidelityFX Super Resolution 1.0 edge-adaptive upscaling. Sharpens lower internal scales to fill 1440p/4K monitors.";
    else if (id == "set_cas") fallback = "AMD Contrast Adaptive Sharpening strength. Adds crisp detail without ringing artifacts.";
    else if (id == "set_aa") fallback = "Post-process anti-aliasing to smooth jagged polygon edges (Off, Fast FXAA, or Quality FXAA).";
    else if (id == "set_s2d") fallback = "Controls 2D text, HUD, and portrait scaling sharpness (HD Crisp-AA gives the cleanest edges).";
    else if (id == "set_s3d") fallback = "Applies sharp-bilinear filtering to 3D character and world textures.";
    else if (id == "set_deint") fallback = "Blends odd/even interlaced 480i PS2 fields to eliminate combing flicker.";
    else if (id == "set_crt_mask") fallback = "Optional subtle CRT phosphor grille overlay (Aperture or Shadow Mask).";
    else if (id == "set_scanlines") fallback = "[BETA] Optional subtle horizontal CRT scanline overlay (0% = Off).";
    else if (id == "set_ssao") fallback = "Screen-Space Ambient Occlusion adds soft contact shadows in corners and creases.";
    else if (id == "set_ssgi") fallback = "Screen-Space Global Illumination adds subtle bounced lighting from bright surfaces (heavier GPU cost).";
    else if (id == "set_filmic") fallback = "[BETA] Softens very bright highlights so spells keep their color.";
    else if (id == "set_bloom") fallback = "Soft glow around bright spells, lamps, and highlights.";
    else if (id == "set_vig") fallback = "Subtle dark gothic frame around the screen edges.";
    else if (id == "set_bright") fallback = "Adjusts overall screen brightness offset.";
    else if (id == "set_contrast") fallback = "Adjusts image contrast strength (100% = default).";
    else if (id == "set_gamma") fallback = "Adjusts display gamma curve (1.00 = default).";
    else if (id == "set_sat") fallback = "Adjusts overall color saturation (100% = original colors).";
    else if (id == "set_temp") fallback = "Shifts color temperature cooler (blue) or warmer (amber).";
    else if (id == "set_grain") fallback = "Adds subtle animated cinematic film grain.";
    else if (id == "set_true_ws") fallback = "Widens the 3D camera Hor+ projection cleanly on widescreen and ultrawide displays.";
    else if (id == "set_bin") fallback = "Enables GPU shared-memory tile binning for faster high-scale PS2 rendering.";
    else if (id == "set_adapt") fallback = "Steps down internal battle resolution only under heavy spell effects to hold 60 FPS.";
    else if (id == "set_hud") fallback = "Shows the F10 corner FPS, frame-time, and Turbo telemetry overlay in-game.";
    else if (id == "set_gpu_submit") fallback = "Moves GPU command submission onto a dedicated background thread.";
    else if (id == "set_title_perf") fallback = "Shows live FPS and frame-time metrics in the game window titlebar.";
    else if (id == "set_fast") fallback = "Eliminates emulated CD/DVD seek delays for near-instant area transitions and battles.";
    else if (id == "set_autosave") fallback = "Automatically saves a rolling Area Autosave whenever entering a new area.";
    else if (id == "set_turbo_ring_pause") fallback = "[BETA] Automatically suspends F3/L3 fast-forward during Judgment Rings and restores it afterward.";
    else if (id == "set_power_save") fallback = "Pauses or throttles rendering when minimized/unfocused to save power (disabled during Co-op).";
    else if (id == "set_vol_boost") fallback = "Unlocks Master Volume up to 200% with a soft-knee limiter to prevent harsh clipping.";
    else if (id == "set_audio_stretch") fallback = "Smooths tiny frame-pacing variations to prevent audio pops and crackles.";
    else if (id == "set_hw_rast") fallback = "[BETA] Experimental native hardware rasterizer path (OFF uses the primary compute GS renderer).";
    else if (id == "set_dual_blend") fallback = "Uses exact dual-source PS2 GS alpha-blend math on supporting GPUs.";
    else if (id == "set_vram_guard") fallback = "Proactively evicts unused HD textures to prevent VRAM OOM stutters.";
    else if (id == "set_hot_reload") fallback = "Watches texture_packs/ and reloads edited PNG replacement textures while playing.";
    else if (id == "set_mvol") fallback = "Master audio volume across the game and launcher.";
    else if (id == "set_bgm") fallback = "Music and voice audio volume (PS1 SPU1 / PS2 SPU2).";
    else if (id == "set_sfx") fallback = "Sound effects audio volume (PS1 SPU1 / PS2 SPU2).";
    else if (id == "set_cvol") fallback = "Launcher click chimes and in-game Trophy unlock chime volume.";
    else if (id == "set_preset_0") fallback = "Nocturne Turbo: 4x scale, FSR Quality, CAS sharpening and adaptive battle scaling. Frames are not capped by VSync.";
    else if (id == "set_preset_1") fallback = "Balanced 1080p: 3x scale, Fast FXAA and light CAS sharpening. A good default for most GPUs.";
    else if (id == "set_preset_2") fallback = "Authentic PS2: Original 4:3 aspect ratio and 1x native resolution with no post-processing.";
    else if (id == "set_preset_3") fallback = "4K Ultra: 6x scale, FSR Ultra, Quality FXAA and bloom for strong GPUs. With Beta on it adds SSAO and filmic tone mapping.";
    else if (id == "btn_clear_shader_cache") fallback = "Deletes compiled GPU shader caches across all games. Safe to use if you see graphical glitches after a GPU driver update.";
    else if (id == "upd_chan") fallback = "Stable (main) tracks playtest-verified releases. Nightly (Opt-In) receives the latest fixes, mods, and features as soon as they pass CI.";
    else if (id == "upd_check_now") fallback = "Queries GitHub for the latest commit on your selected release channel without modifying any files.";
    else if (id == "upd_install_now") fallback = "Downloads and applies the latest shared engine (~3-5s) and bundled mod updates, then restarts the Launcher. Saves & discs are preserved.";
    else if (id == "upd_open_wizard") fallback = "Closes the Launcher and opens the 6-step Setup Walkthrough to add games, re-scan discs, or reconfigure your install.";
    else if (id == "tool_bake_vu1") fallback = "Optional: Permanently bakes newly captured PS2 VU1/VU0 battle/spell microprograms into game.dll (~5-10s) to eliminate first-seen micro-stutters. Games already compile & cache them automatically while playing — only needed when (+N new) is shown.";
    else if (id == "tool_export_bundle") fallback = "Packs your Memory Card, Save States, and Trophies for this game into a single portable .nocturne-save.zip backup.";
    else if (id == "tool_backup") fallback = "Creates a timestamped backup copy of your current Memory Card in this game's backups/ folder.";
    else if (id == "tool_cache") fallback = "Clears temporary live-recompiled EE/VU1 caches (ee-live / vu1-live). Safe troubleshooting step; caches rebuild automatically as you play.";
    else if (id == "tool_rebuild") fallback = "Closes the Launcher and runs the game builder to verify unpacked discs or recompile game.dll from scratch.";
    else if (id == "tool_dc_upgrade") fallback = "Upgrades your Shadow Hearts: Covenant install using your own Japanese Director's Cut (SLPS-73214) discs while preserving saves.";
    else if (id == "mod_oneclick_all") fallback = "Extracts all textures from your unpacked disc(s) and runs the local 4x AI upscaler directly into texture_packs/.";
    else if (id == "mod_dump_all_disc") fallback = "Extracts raw textures from your unpacked disc(s) into dumps/textures/ without upscaling yet.";
    else if (id == "mod_run_upscaler") fallback = "Runs the local 4x AI upscaler on PNGs already dumped in dumps/textures/ and outputs a ready-to-use HD Texture Pack. Also checks the pictures already in the pack and redoes any that don't match their original; the old file is kept as .old.";
    else if (id == "mod_fmv_oneclick") fallback = "Extracts all cutscenes from your unpacked disc(s) and AI-upscales them into video_packs/ (.mp4).";
    else if (id == "mod_fmv_dump_all") fallback = "Extracts playable .mp4 cutscenes (with 48 kHz audio) from your unpacked disc(s) into dumps/fmv/.";
    else if (id == "mod_fmv_upscale") fallback = "AI-upscales already-dumped .mp4 cutscenes from dumps/fmv/ into video_packs/.";
    else if (id == "mod_import_zip") fallback = "Imports a .zip or .nocturne-mod archive containing a gameplay mod, HD texture pack, or HD video pack.";
    else if (id == "home_play") fallback = "Launch this title from boot (or open Setup Walkthrough if disc files are missing).";
    else if (id == "home_continue") fallback = "Launch directly into your newest save state slot.";
    else if (id == "home_mode") fallback = "Toggle whether the game launches Fullscreen or Windowed by default.";
    else if (id == "home_shots") fallback = "Browse your in-game F12 screenshots and unlocked trophy moments.";
    else if (id == "home_manual") fallback = "Open (or import) the PDF/CBZ instruction booklet for this game.";
    else if (id == "home_change_cover") fallback = "Choose custom PNG/JPG/WebP cover artwork for this game tile.";
    else if (id == "home_cover_mode") fallback = "Switch between your custom Cover Art image and the procedural Gothic Crest.";
    else if (id == "home_restore_cover") fallback = "Restore the default procedural Gothic Crest cover artwork.";
    else if (id.rfind("play_slot_", 0) == 0) m("play_slot", "Boot the game straight into this save state slot.");
    else if (id.rfind("del_slot_", 0) == 0) m("del_slot", "Delete this save state slot (click Confirm? again to erase).");
    else if (id == "dojo_spin_btn") fallback = "Start or strike the practice Judgment Ring ({0}).";
    else if (id.rfind("dojo_mode_", 0) == 0) m("dojo_mode", "Switch practice Judgment Ring speed and hit-zone difficulty.");
    else if (id == "dojo_reset_btn") fallback = "Reset current Dojo session hit-rate and streak counters.";
    else if (id == "coop_tog_public") fallback = "List this waiting room in the Public Room Browser or keep it Private (Code Only).";
    else if (id == "coop_host_btn") fallback = "Host a new Turn-Authority Co-op lobby room.";
    else if (id == "coop_join_btn") fallback = "Join an active Co-op lobby using a 6-character Room Code or IP:Port.";
    else if (id == "coop_copy_code") fallback = "Copy this lobby's 6-character Room Code to the clipboard.";
    else if (id == "coop_leave_btn") fallback = "Disconnect from the current Co-op lobby room.";
    else if (id == "coop_chat_send") fallback = "Send your chat message to connected lobby partners.";
    else if (id == "coop_pub_refresh") fallback = "Refresh public relay rooms and LAN discovery list.";
    else if (id.rfind("coop_flt_", 0) == 0) m("coop_flt", "Filter public Co-op rooms by game title.");
    else if (id.rfind("coop_pub_", 0) == 0) m("coop_pub", "Join this public Co-op lobby room.");
    else if (id.rfind("coop_lan_", 0) == 0) m("coop_lan", "Join this LAN Co-op room directly.");
    else if (id.rfind("coop_kick_", 0) == 0) m("coop_kick", "Disconnect this player from the waiting room.");
    else if (id.rfind("coop_slot_", 0) == 0) m("coop_slot", "Cycle which Co-op player owns this party character's turns.");
    else if (id == "coop_tog_auto") fallback = "Automatically hand controller authority to each party member's assigned player on battle turns.";
    else if (id == "coop_tog_relay") fallback = "Allow mid-combo Baton Pass handoffs so players chain Judgment Ring Combos together.";
    else if (id == "coop_tog_hud") fallback = "Show Turn Spotlight indicator and partner callout banners in-game.";
    else if (id == "coop_tog_mc") fallback = "Keep Co-op saves mirrored to an isolated Co-op memory card away from your solo save.";
    else if (id == "coop_launch_btn") fallback = "Launch the game together with all connected lobby partners.";
    else if (id == "coop_ready_btn") fallback = "Toggle your Ready status for the room host.";
    else if (id == "lib_back_quad") fallback = "Return to the 1898-1929 Soul Chronicle Hub.";
    else if (id == "lib_hide_unshelved") fallback = "Show only books/comics currently saved in your library/ folder.";
    else if (id == "lib_anim_tog") fallback = "Toggle leather tome cover-open and page-turn animations.";
    else if (id == "lib_import_custom") fallback = "Import any PDF or CBZ book, guide, or manga into Custom shelves.";
    else if (id == "lib_open_dir") fallback = "Open your local library/ folder in File Explorer.";
    else if (id.rfind("lib_flt_", 0) == 0) m("lib_flt", "Filter library shelves by category.");
    else if (id.rfind("lib_rep_", 0) == 0) m("lib_rep", "Replace or import the PDF/CBZ file backing this tome slot.");
    else if (id.rfind("lib_rm_", 0) == 0) m("lib_rm", "Remove this tome file from the Library (click Confirm? to delete).");
    else if (id == "rdr_prev") fallback = "Previous page (Left Arrow / Mouse Wheel Up).";
    else if (id == "rdr_next") fallback = "Next page (Right Arrow / Mouse Wheel Down).";
    else if (id == "rdr_spread") fallback = "Toggle single-page vs two-page book spread view.";
    else if (id == "rdr_dir") fallback = "Switch page reading order between Left-to-Right and Right-to-Left (Manga).";
    else if (id == "rdr_zoom") fallback = "Cycle zoom level (Fit, 125%, 150%, 200%). Drag while zoomed to pan.";
    else if (id == "rdr_anim") fallback = "Toggle 3D page-turn animations inside the reader.";
    else if (id == "rdr_ext") fallback = "Open this document in your default Windows PDF/CBZ viewer.";
    else if (id == "rdr_close") fallback = "Close the Tome Reader and return to the Library ({0}).";
    else if (id == "tool_tab_health") fallback = "Check disc hashes, game DLL status, save backups, and runtime caches.";
    else if (id == "tool_tab_updates") fallback = "Open Unified Updates & Release Channel controls in Settings.";
    else if (id == "tool_refresh") fallback = "Rescan discs, packs, mods, and cache status on disk.";
    else if (id.rfind("pkm_tab_", 0) == 0) m("pkm_tab", "Switch between Texture Packs, Video Packs, Mods, Mod Catalog, and Cheats.");
    else if (id == "cat_refresh") fallback = "Refresh the offline & online Mod / Pack catalog.";
    else if (id.rfind("cat_inst_", 0) == 0) m("cat_inst", "Install or open this Mod Catalog entry.");
    else if (id == "cheat_import_btn") fallback = "Import a .pnach (PS2) or .cht (PS1) cheat file for this game.";
    else if (id == "cheat_open_dir") fallback = "Open this game's cheats/ folder in File Explorer.";
    else if (id.rfind("cheat_tog_", 0) == 0) m("cheat_tog", "Toggle this cheat entry (pauses achievements while active).");
    else if (id == "mod_cfg_back") fallback = "Return to the installed Mods list.";
    else if (id == "mod_cfg_reset") fallback = "Reset all configurable options for this mod back to defaults.";
    else if (id.rfind("mcfg_", 0) == 0) m("mcfg", "Adjust this mod configuration option (live updates keys/config).");
    else if (id.rfind("pk_tog_", 0) == 0) m("pk_tog", "Enable or disable this pack/mod in the load order.");
    else if (id.rfind("pk_cfg_", 0) == 0) m("pk_cfg", "Configure mod-specific options.");
    else if (id.rfind("pk_exp_", 0) == 0) m("pk_exp", "Open this pack/mod folder in File Explorer.");
    else if (id.rfind("pk_up_", 0) == 0) m("pk_up", "Move this pack/mod higher in priority order.");
    else if (id.rfind("pk_dn_", 0) == 0) m("pk_dn", "Move this pack/mod lower in priority order.");
    else if (id.rfind("pk_cp_", 0) == 0) m("pk_cp", "Copy this mod/pack folder name to clipboard.");
    else if (id.rfind("pk_del_", 0) == 0) m("pk_del", "Delete this mod/pack folder (click twice to confirm).");
    else if (id == "mod_convert_pcsx2_dds") fallback = "Convert an existing PCSX2 .dds/.png HD texture folder into Nocturne's hash format.";
    else if (id.rfind("mod_fmv_scale_", 0) == 0) m("mod_fmv_scale", "Select AI video upscaling resolution multiplier (2x / 3x / 4x).");
    else if (id == "mod_dir_texpacks") fallback = "Open texture_packs/ in File Explorer.";
    else if (id == "mod_dir_vidpacks") fallback = "Open video_packs/ in File Explorer.";
    else if (id == "mod_dir_mods") fallback = "Open mods/ (or dumps/) in File Explorer.";
    else if (id == "mod_new_scaffold") fallback = "Create a starter Lua/file-override mod template inside mods/.";
    else if (id == "cred_rules_close") fallback = "Close the Credits Rules & Badges modal ({0}).";
    else if (id == "cred_rules_req") fallback = "Open the GitHub Issue Form to request Credits recognition or link Reddit/GitHub handles.";
    else if (id == "cred_rules_reddit") fallback = "Open r/ShadowHeartsNocturne on Reddit.";
    else if (id == "cred_rules_gh") fallback = "Open Shadow Hearts: Nocturne GitHub Issues & PRs.";
    else if (id == "lang_open_folder") fallback = "Open assets/lang/ to inspect or contribute community translation JSON files.";
    else if (id == "album_back") fallback = "Return to the Soul Chronicle Hub.";
    else if (id.rfind("card_mode_", 0) == 0) m("card_mode", "Switch Soul Tarot between Collector Binder, Deck Builder, and Judgment Ring Duel.");
    else if (id == "card_music_toggle") fallback = "Play or pause background Soul Tarot tabletop music.";
    else if (id == "card_music_next") fallback = "Skip to the next Soul Tarot tabletop track.";
    else if (id.rfind("card_gfilt_", 0) == 0) m("card_gfilt", "Filter Soul Tarot cards by Shadow Hearts / Koudelka title.");
    else if (id.rfind("card_cfilt_", 0) == 0) m("card_cfilt", "Filter Soul Tarot cards by Arcana / Element category.");
    else if (id.rfind("card_rfilt_", 0) == 0) m("card_rfilt", "Filter Soul Tarot cards by rarity tier.");
    else if (id.rfind("card_ofilt_", 0) == 0) m("card_ofilt", "Filter cards by Owned, Missing, or All.");
    else if (id == "binder_prev") fallback = "Previous collector binder spread.";
    else if (id == "binder_next") fallback = "Next collector binder spread.";
    else if (id.rfind("deck_add_", 0) == 0) m("deck_add", "Add a copy of this card to your active Duel deck.");
    else if (id.rfind("deck_rem_", 0) == 0) m("deck_rem", "Remove this card from your active Duel deck.");
    else if (id == "deck_autofill") fallback = "Automatically fill remaining Duel deck slots with your strongest cards.";
    else if (id == "deck_clear") fallback = "Clear all cards from the current Duel deck.";
    else if (id == "deck_play_now") fallback = "Start a Judgment Ring Card Duel using your current deck.";
    else if (id == "duel_opp_prev" || id == "duel_opp_next") m("duel_opp_nav", "Switch opponent deck and AI persona.");
    else if (id.rfind("duel_diff_", 0) == 0) m("duel_diff", "Select AI difficulty level for the Judgment Ring Card Duel.");
    else if (id == "duel_deck_mode") fallback = "Switch between your unlocked Collector Deck and the Trial Starter Deck.";
    else if (id == "duel_live_ring") fallback = "Toggle live Judgment Ring attack timing challenges during combat.";
    else if (id == "duel_rules_btn") fallback = "View Soul Tarot Card Duel rules, node lanes, and Judgment Ring bonuses.";
    else if (id == "duel_restart") fallback = "Restart the current Card Duel match.";
    else if (id == "duel_ring_strike") fallback = "Strike the Card Duel Judgment Ring! ({0})";
    else if (id == "mulligan_confirm") fallback = "Keep selected starting cards and begin Turn 1.";
    else if (id == "duel_channel_btn") fallback = "Channel Soul Energy to draw an extra card or empower your hand.";
    else if (id == "duel_sweep_btn") fallback = "Advance combat / sweep surviving lane attackers.";
    else if (id == "duel_rematch_btn" || id == "duel_banner_rematch") m("duel_rematch", "Play another Card Duel match against this opponent.");
    else if (id == "duel_banner_return_game") fallback = "Return to the running game with your Duel reward result.";
    else if (id == "duel_banner_next") fallback = "Challenge the next Soul Tarot opponent.";
    else if (id == "duel_banner_binder") fallback = "Open your Soul Tarot Collector Binder to inspect new cards.";
    else if (id == "card_insp_flip_btn") fallback = "Flip card between front artwork and lore/effect details.";
    else if (id == "card_insp_close") fallback = "Close Card Inspector ({0}).";
    else if (id.rfind("card_fin_", 0) == 0) m("card_fin", "Preview unlocked finish variants (Standard, Silver, Foil, Prismatic).");
    else if (id == "card_insp_add_deck") fallback = "Add or remove this card in your active Duel deck.";
    else if (id == "card_packs_btn") fallback = "Manage installed .nctp / .zip card art packs, artist credits, and the 1-Click .nctp Pack Builder.";
    else if (id == "cpack_open_dir") fallback = "Open assets/cards/packs/ in File Explorer.";
    else if (id == "cpack_reload") fallback = "Rescan assets/cards/packs/ for new .nctp, .zip, or folder packs.";
    else if (id == "cpack_browse") fallback = "Choose a folder of custom card PNG/JPG/WebP images to validate and bundle into a .nctp pack.";
    else if (id == "cpack_build") fallback = "Package matched 5:8 card images and your Artist Credit into a portable .nctp pack.";
    else if (id.rfind("cpack_up_", 0) == 0) m("cpack_up", "Move this card art pack higher in load priority.");
    else if (id.rfind("cpack_down_", 0) == 0) m("cpack_down", "Move this card art pack lower in load priority.");
    else if (id.rfind("cpack_toggle_", 0) == 0) m("cpack_toggle", "Enable or disable this card art pack.");
    else if (id == "cpack_close") fallback = "Close the Card Art Packs modal ({0}).";
    if (!fallback) return {};
    const std::string text = nocturne::i18n::tr("launcher.tooltip." + key, fallback);
    if (text.find("{0}") == std::string::npos) return text;
    // The key or button it names, as Button Icons has it (tooltips show the letters on the buttons, not icons).
    namespace pr = nocturne::prompts;
    const bool strike = key == "dojo_spin_btn" || key == "duel_ring_strike";
    return nocturne::i18n::tr_fmt("launcher.tooltip." + key, fallback, {pr::act(strike ? pr::Act::Strike : pr::Act::Back)});
}
}  // namespace

float LauncherApp::text_width(const std::string &text, IDWriteTextFormat *fmt) const {
    const std::wstring w = utf8_to_wide(text);
    IDWriteTextLayout *layout = nullptr;
    if (!dwrite_factory_ || !fmt ||
        FAILED(dwrite_factory_->CreateTextLayout(w.c_str(), static_cast<UINT32>(w.size()), fmt, 4096.0f, 256.0f, &layout)) || !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    layout->Release();
    return m.widthIncludingTrailingWhitespace;
}

float LauncherApp::text_height(const std::string &text, IDWriteTextFormat *fmt, float width) const {
    const std::wstring w = utf8_to_wide(text);
    IDWriteTextLayout *layout = nullptr;
    if (!dwrite_factory_ || !fmt ||
        FAILED(dwrite_factory_->CreateTextLayout(w.c_str(), static_cast<UINT32>(w.size()), fmt, width, 4096.0f, &layout)) || !layout) {
        return 0.0f;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    layout->Release();
    return m.height;
}

void LauncherApp::draw_button(ID2D1RenderTarget *rt, const std::string &id, D2D1_RECT_F rect, const std::string &label,
                              D2D1_COLOR_F bg, D2D1_COLOR_F border, D2D1_COLOR_F text_col, bool primary,
                              std::function<void()> on_click) {
    const bool hov = (hovered_id_ == id);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, 8.0f, 8.0f);
    const D2D1_COLOR_F c0 = hov ? lerp_col(bg, col_rgba(255, 240, 200, bg.a), primary ? 0.18f : 0.12f) : bg;
    const D2D1_COLOR_F c1 = lerp_col(c0, col_rgba(8, 6, 14, c0.a), 0.25f);
    fill_hgrad_rounded(rt, rr, c0, c1);
    if (ID2D1SolidColorBrush *bbr = solid_brush(rt, hov ? lerp_col(border, col_rgba(255, 246, 210), 0.45f) : border)) {
        rt->DrawRoundedRectangle(rr, bbr, primary ? (hov ? 2.2f : 1.6f) : (hov ? 1.5f : 1.0f));
    }
    // The hero font is for the tall Play style buttons; at normal row height it cuts its own label off.
    // A longer translation ("SPIEL INSTALLIEREN") steps down to the next size instead of ending in dots.
    const bool hero = primary && (rect.bottom - rect.top) >= 50.0f;
    IDWriteTextFormat *fmt = hero ? fmt_play_ : fmt_body_;
    const float room = rect.right - rect.left - 20.0f;
    if (hero && text_width(label, fmt) > room) fmt = text_width(label, fmt_h2_) > room ? fmt_body_ : fmt_h2_;
    draw_text(rt, label, fmt, rect, text_col,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    push_hit({id, rect, std::move(on_click), nullptr, false});
    const std::string tip = tooltip_for_control_id(id);
    if (!tip.empty()) register_tooltip(rect, tip);
}

void LauncherApp::draw_toggle_row(ID2D1RenderTarget *rt, const std::string &id, float x, float y, float w,
                                  const std::string &label, const std::string &sub, bool value, const Palette &pal,
                                  std::function<void(bool)> on_change) {
    const float h = 44.0f;
    const D2D1_RECT_F row{x, y, x + w, y + h};
    const bool hov = (hovered_id_ == id);
    if (hov) {
        if (ID2D1SolidColorBrush *br = solid_brush(rt, with_a(pal.accent, 0.08f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8.0f, 8.0f), br);
        }
    }
    draw_text(rt, label, fmt_body_, D2D1::RectF(x + 10.0f, y + 4.0f, x + w - 70.0f, y + 24.0f), pal.text);
    draw_text(rt, sub, fmt_small_, D2D1::RectF(x + 10.0f, y + 22.0f, x + w - 70.0f, y + 40.0f), pal.text_dim);

    const float sw = 44.0f, sh = 22.0f;
    const D2D1_RECT_F track{x + w - sw - 10.0f, y + (h - sh) * 0.5f, x + w - 10.0f, y + (h + sh) * 0.5f};
    const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(track, sh * 0.5f, sh * 0.5f);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, value ? with_a(pal.accent, 0.85f) : col_rgba(40, 44, 64, 0.9f))) {
        rt->FillRoundedRectangle(trr, br);
    }
    if (ID2D1SolidColorBrush *br = solid_brush(rt, value ? pal.border_hi : pal.border)) {
        rt->DrawRoundedRectangle(trr, br, 1.0f);
    }
    const float knob_x = value ? (track.right - sh * 0.5f) : (track.left + sh * 0.5f);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, value ? col_rgba(18, 14, 10) : col_rgba(204, 210, 226))) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knob_x, (track.top + track.bottom) * 0.5f), 7.5f, 7.5f), br);
    }
    push_hit({id, row, [on_change, value]() { on_change(!value); }, nullptr, false});
    const std::string tip = tooltip_for_control_id(id);
    if (!tip.empty()) {
        register_tooltip(row, tip);
    } else if (!sub.empty()) {
        register_tooltip(row, label + "\n" + sub);
    }
}

void LauncherApp::draw_slider_row(ID2D1RenderTarget *rt, const std::string &id, float x, float y, float w,
                                  const std::string &label, const std::string &val_text, float norm, const Palette &pal,
                                  std::function<void(float)> on_change) {
    const float h = 44.0f;
    draw_text(rt, label, fmt_body_, D2D1::RectF(x + 10.0f, y + 4.0f, x + w - 90.0f, y + 22.0f), pal.text);
    draw_text(rt, val_text, fmt_body_, D2D1::RectF(x + w - 90.0f, y + 4.0f, x + w - 10.0f, y + 22.0f), pal.accent,
              DWRITE_TEXT_ALIGNMENT_TRAILING);

    const D2D1_RECT_F track{x + 10.0f, y + 28.0f, x + w - 10.0f, y + 35.0f};
    const float clamped = std::clamp(norm, 0.0f, 1.0f);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, col_rgba(26, 28, 44, 0.95f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(track, 3.5f, 3.5f), br);
    }
    const float fill_x = track.left + (track.right - track.left) * clamped;
    if (fill_x > track.left + 2.0f) {
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(track.left, track.top, fill_x, track.bottom), 3.5f, 3.5f),
                           pal.accent_crimson, pal.accent);
    }
    const bool active = (hovered_id_ == id || dragging_id_ == id);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, active ? col_rgba(255, 246, 210) : pal.accent)) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fill_x, (track.top + track.bottom) * 0.5f), active ? 7.5f : 6.0f, active ? 7.5f : 6.0f), br);
    }
    const D2D1_RECT_F hit{track.left - 4.0f, y + 22.0f, track.right + 4.0f, y + 40.0f};
    push_hit({id, hit, nullptr, std::move(on_change), true, clamped});
    const std::string tip = tooltip_for_control_id(id);
    if (!tip.empty()) register_tooltip(D2D1::RectF(x, y, x + w, y + h), tip);
}

void LauncherApp::draw_segmented_row(ID2D1RenderTarget *rt, const std::string &id_prefix, float x, float y, float w,
                                     const std::string &label, const std::vector<std::string> &opts, int active_idx,
                                     const Palette &pal, std::function<void(int)> on_change) {
    draw_text(rt, label, fmt_body_, D2D1::RectF(x + 10.0f, y + 2.0f, x + w - 10.0f, y + 20.0f), pal.text);
    const std::string tip = tooltip_for_control_id(id_prefix);
    if (!tip.empty()) register_tooltip(D2D1::RectF(x, y, x + w, y + 50.0f), tip);
    const int n = static_cast<int>(opts.size());
    if (n <= 0) return;
    const float gap = 6.0f;
    const float pw = (w - 20.0f - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
    const float py0 = y + 24.0f, py1 = y + 48.0f;
    for (int i = 0; i < n; ++i) {
        const float px0 = x + 10.0f + static_cast<float>(i) * (pw + gap);
        const D2D1_RECT_F pr{px0, py0, px0 + pw, py1};
        const std::string pid = id_prefix + "_" + std::to_string(i);
        const bool sel = (i == active_idx);
        const bool hov = (hovered_id_ == pid);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(pr, 6.0f, 6.0f);
        if (sel) {
            fill_hgrad_rounded(rt, rr, with_a(pal.accent_crimson, 0.85f), with_a(pal.accent, 0.72f));
        } else if (ID2D1SolidColorBrush *br = solid_brush(rt, hov ? pal.card_hover : col_rgba(22, 24, 38, 0.9f))) {
            rt->FillRoundedRectangle(rr, br);
        }
        if (ID2D1SolidColorBrush *bbr = solid_brush(rt, sel ? pal.border_hi : pal.border)) {
            rt->DrawRoundedRectangle(rr, bbr, sel ? 1.4f : 1.0f);
        }
        draw_text(rt, opts[static_cast<std::size_t>(i)], fmt_small_, pr, sel ? col_rgba(255, 252, 244) : pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        push_hit({pid, pr, [on_change, i]() { on_change(i); }, nullptr, false});
    }
}

void LauncherApp::draw_spinner(ID2D1RenderTarget *rt, float cx, float cy, float radius, const Palette &pal, float thickness) {
    // Subtle gothic Judgement Ring track
    if (ID2D1SolidColorBrush *trk = solid_brush(rt, with_a(pal.border, 0.30f))) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), trk, std::max(1.0f, thickness * 0.55f));
    }
    // Smooth 12-segment tapered glowing comet arc rotating clockwise
    constexpr int kSegs = 12;
    constexpr float kTwoPi = 6.2831853f;
    const float head = std::fmod(time_sec_ * 4.4f, kTwoPi);
    const float arc_span = 4.2f;  // ~240 deg
    for (int i = 0; i < kSegs; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(kSegs);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(kSegs);
        const float a0 = head - (1.0f - t0) * arc_span;
        const float a1 = head - (1.0f - t1) * arc_span;
        const D2D1_COLOR_F seg_col = with_a(lerp_col(pal.accent_crimson, pal.accent, t1), 0.14f + 0.86f * t1 * t1);
        if (ID2D1SolidColorBrush *sb = solid_brush(rt, seg_col)) {
            rt->DrawLine(D2D1::Point2F(cx + std::cos(a0) * radius, cy + std::sin(a0) * radius),
                         D2D1::Point2F(cx + std::cos(a1) * radius, cy + std::sin(a1) * radius),
                         sb, thickness * (0.65f + 0.45f * t1));
        }
    }
    // Bright orbiting tip jewel
    if (ID2D1SolidColorBrush *tip = solid_brush(rt, col_rgba(255, 246, 210, 0.95f))) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + std::cos(head) * radius, cy + std::sin(head) * radius),
                                      thickness * 0.68f, thickness * 0.68f), tip);
    }
}

void LauncherApp::draw_activity_bar(ID2D1RenderTarget *rt, D2D1_RECT_F rect, float progress, bool active, bool ok, const Palette &pal) {
    const float w = std::max(1.0f, rect.right - rect.left);
    const float h = std::max(4.0f, rect.bottom - rect.top);
    const float rad = h * 0.5f;

    // Dark recessed track + subtle border
    if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(20, 18, 34, 0.96f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(rect, rad, rad), bg);
    }
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.border, 0.45f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, rad, rad), bd, 1.0f);
    }

    rt->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (progress < 0.0f) {
        // Indeterminate sweeping comet pill (for network checks, folder scans, catalog fetches)
        const float pill_w = std::max(44.0f, w * 0.28f);
        const float phase = std::fmod(time_sec_ * 0.72f, 1.0f);
        const float px = rect.left - pill_w + phase * (w + pill_w);
        const D2D1_RECT_F pill{px, rect.top, px + pill_w, rect.bottom};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(pill, rad, rad),
                           with_a(pal.accent_crimson, 0.85f), pal.accent);
        // Leading bright glint
        if (ID2D1SolidColorBrush *glint = solid_brush(rt, col_rgba(255, 248, 220, 0.42f))) {
            const D2D1_RECT_F tip{pill.right - pill_w * 0.28f, rect.top + 1.0f, pill.right - 2.0f, rect.bottom - 1.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(tip, rad, rad), glint);
        }
    } else {
        const float clamped = std::clamp(progress, 0.0f, 1.0f);
        const float fw = std::max(h, w * clamped);
        const D2D1_RECT_F fill_r{rect.left, rect.top, rect.left + fw, rect.bottom};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(fill_r, rad, rad),
                           ok ? pal.good : pal.accent_crimson, pal.accent);
        if (active) {
            // Sweeping shimmer highlight gliding across the filled bar so it visibly pulses while working
            const float shim_w = std::max(36.0f, fw * 0.32f);
            const float phase = std::fmod(time_sec_ * 0.95f, 1.0f);
            const float sx = rect.left - shim_w + phase * (fw + shim_w);
            const D2D1_RECT_F shim{std::max(rect.left, sx), rect.top, std::min(fill_r.right, sx + shim_w), rect.bottom};
            if (shim.right > shim.left + 2.0f) {
                if (ID2D1SolidColorBrush *sb = solid_brush(rt, col_rgba(255, 248, 215, 0.34f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(shim, rad, rad), sb);
                }
            }
            // Also sweep a subtle ghost pulse along the remaining track so long steps feel alive
            const float track_w = std::max(0.0f, rect.right - fill_r.right);
            if (track_w > 24.0f) {
                const float g_w = std::min(72.0f, track_w * 0.4f);
                const float g_phase = std::fmod(time_sec_ * 0.55f, 1.0f);
                const float gx = fill_r.right - g_w + g_phase * (track_w + g_w);
                const D2D1_RECT_F ghost{std::max(fill_r.right, gx), rect.top + 2.0f, std::min(rect.right, gx + g_w), rect.bottom - 2.0f};
                if (ghost.right > ghost.left + 2.0f) {
                    if (ID2D1SolidColorBrush *gb = solid_brush(rt, with_a(pal.accent, 0.22f))) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(ghost, rad, rad), gb);
                    }
                }
            }
        }
    }
    rt->PopAxisAlignedClip();
}

void LauncherApp::draw_medallion_d2d(ID2D1RenderTarget *rt, float cx, float cy, float r, int tier_index,
                                     D2D1_COLOR_F gl, D2D1_COLOR_F gr, D2D1_COLOR_F bdr, D2D1_COLOR_F acc,
                                     bool unlocked, bool masked) {
    if (unlocked) fill_radial_glow(rt, cx, cy, r * 1.25f, r * 1.25f, with_a(acc, 0.30f), with_a(acc, 0.0f));
    const D2D1_COLOR_F core = unlocked ? lerp_col(gl, gr, 0.4f) : col_rgba(18, 20, 32, 0.95f);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, core)) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br);
    }
    const D2D1_COLOR_F ring_c = unlocked ? bdr : with_a(bdr, 0.38f);
    const D2D1_COLOR_F emb_c = unlocked ? acc : col_rgba(130, 138, 158, 0.65f);
    if (ID2D1SolidColorBrush *br = solid_brush(rt, ring_c)) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - 1.5f, r - 1.5f), br, std::max(1.5f, r * 0.08f));
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.80f, r * 0.80f), br, 1.0f);
    }
    ID2D1SolidColorBrush *br = solid_brush(rt, emb_c);
    if (!br) return;

    const float e = r * 0.48f;
    const float lw = std::max(1.4f, r * 0.085f);
    if (masked) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - e * 0.2f), e * 0.36f, e * 0.36f), br, lw);
        rt->DrawLine(D2D1::Point2F(cx, cy + e * 0.16f), D2D1::Point2F(cx, cy + e * 0.48f), br, lw);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + e * 0.72f), lw * 0.7f, lw * 0.7f), br);
    } else {
        switch (std::clamp(tier_index, 0, 6)) {
        case 0:  // Mark diamond
            rt->DrawLine(D2D1::Point2F(cx, cy - e), D2D1::Point2F(cx + e * 0.9f, cy), br, lw);
            rt->DrawLine(D2D1::Point2F(cx + e * 0.9f, cy), D2D1::Point2F(cx, cy + e), br, lw);
            rt->DrawLine(D2D1::Point2F(cx, cy + e), D2D1::Point2F(cx - e * 0.9f, cy), br, lw);
            rt->DrawLine(D2D1::Point2F(cx - e * 0.9f, cy), D2D1::Point2F(cx, cy - e), br, lw);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.25f, e * 0.25f), br);
            break;
        case 1:  // Sigil ring & cross
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.80f, e * 0.80f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx - e, cy), D2D1::Point2F(cx + e, cy), br, lw * 0.85f);
            rt->DrawLine(D2D1::Point2F(cx, cy - e), D2D1::Point2F(cx, cy + e), br, lw * 0.85f);
            break;
        case 2:  // Crest shield
            rt->DrawLine(D2D1::Point2F(cx - e * 0.8f, cy - e * 0.6f), D2D1::Point2F(cx + e * 0.8f, cy - e * 0.6f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx - e * 0.8f, cy - e * 0.6f), D2D1::Point2F(cx - e * 0.65f, cy + e * 0.2f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx + e * 0.8f, cy - e * 0.6f), D2D1::Point2F(cx + e * 0.65f, cy + e * 0.2f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx - e * 0.65f, cy + e * 0.2f), D2D1::Point2F(cx, cy + e), br, lw);
            rt->DrawLine(D2D1::Point2F(cx + e * 0.65f, cy + e * 0.2f), D2D1::Point2F(cx, cy + e), br, lw);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.25f, e * 0.25f), br);
            break;
        case 3:  // Sovereign crown
            rt->DrawLine(D2D1::Point2F(cx - e * 0.85f, cy + e * 0.55f), D2D1::Point2F(cx + e * 0.85f, cy + e * 0.55f), br, lw * 1.2f);
            rt->DrawLine(D2D1::Point2F(cx - e * 0.8f, cy + e * 0.45f), D2D1::Point2F(cx - e * 0.9f, cy - e * 0.45f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx - e * 0.9f, cy - e * 0.45f), D2D1::Point2F(cx - e * 0.35f, cy + e * 0.05f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx - e * 0.35f, cy + e * 0.05f), D2D1::Point2F(cx, cy - e * 0.75f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx, cy - e * 0.75f), D2D1::Point2F(cx + e * 0.35f, cy + e * 0.05f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx + e * 0.35f, cy + e * 0.05f), D2D1::Point2F(cx + e * 0.9f, cy - e * 0.45f), br, lw);
            rt->DrawLine(D2D1::Point2F(cx + e * 0.9f, cy - e * 0.45f), D2D1::Point2F(cx + e * 0.8f, cy + e * 0.45f), br, lw);
            break;
        case 4:  // Covenant 8-ray star
            for (int k = 0; k < 8; ++k) {
                const float ang = static_cast<float>(k) * (kPi * 0.25f);
                const float len = (k % 2 == 0) ? e * 1.05f : e * 0.72f;
                rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::cos(ang) * len, cy + std::sin(ang) * len), br, lw);
            }
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.32f, e * 0.32f), br);
            break;
        case 5:  // Folly starburst
            for (int k = 0; k < 6; ++k) {
                const float ang = static_cast<float>(k) * (kPi / 3.0f) + kPi / 6.0f;
                const float px = cx + std::cos(ang) * e * 0.9f, py = cy + std::sin(ang) * e * 0.9f;
                rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(px, py), br, lw * 0.85f);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), lw * 0.8f, lw * 0.8f), br);
            }
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.28f, e * 0.28f), br);
            break;
        case 6:  // Curiosity eye
        default:
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.95f, e * 0.55f), br, lw);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.38f, e * 0.38f), br, lw);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), e * 0.16f, e * 0.30f), br);
            break;
        }
    }
}

void LauncherApp::render_judgment_ring(ID2D1RenderTarget *rt, float cx, float cy, float radius, float alpha, const Palette &pal) {
    if (!d2d_factory_ || alpha <= 0.01f) return;
    fill_radial_glow(rt, cx, cy, radius * 1.35f, radius * 1.35f, with_a(pal.accent_crimson, 0.22f * alpha), with_a(pal.accent_crimson, 0.0f));
    fill_radial_glow(rt, cx, cy, radius * 0.72f, radius * 0.72f, with_a(pal.accent, 0.14f * alpha), with_a(pal.accent, 0.0f));

    if (ID2D1SolidColorBrush *brass = solid_brush(rt, with_a(pal.accent, 0.42f * alpha))) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brass, 2.2f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius * 0.82f, radius * 0.82f), brass, 1.4f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius * 0.56f, radius * 0.56f), brass, 1.2f);
        // 36 precision bezel graduations
        const float slow_rot = time_sec_ * 0.08f;
        for (int i = 0; i < 36; ++i) {
            const float ang = slow_rot + static_cast<float>(i) * (2.0f * kPi / 36.0f);
            const float r0 = (i % 3 == 0) ? radius * 0.84f : radius * 0.90f;
            const float r1 = radius * 0.99f;
            rt->DrawLine(D2D1::Point2F(cx + std::cos(ang) * r0, cy + std::sin(ang) * r0),
                         D2D1::Point2F(cx + std::cos(ang) * r1, cy + std::sin(ang) * r1),
                         brass, (i % 9 == 0) ? 2.2f : 1.0f);
        }
        // Counter-rotating inner occult compass cross
        const float rev_rot = -time_sec_ * 0.14f;
        for (int k = 0; k < 8; ++k) {
            const float ang = rev_rot + static_cast<float>(k) * (kPi * 0.25f);
            const float r0 = radius * 0.18f;
            const float r1 = (k % 2 == 0) ? radius * 0.55f : radius * 0.40f;
            rt->DrawLine(D2D1::Point2F(cx + std::cos(ang) * r0, cy + std::sin(ang) * r0),
                         D2D1::Point2F(cx + std::cos(ang) * r1, cy + std::sin(ang) * r1),
                         brass, (k % 2 == 0) ? 1.4f : 0.9f);
        }
    }

    // Glowing Crimson Hit Zones + Radiant Golden Perfect Strike Zones (cached unit geometries + transform)
    ensure_jring_geometries();
    const float zone_off_deg = (time_sec_ * 0.06f) * (180.0f / kPi);
    D2D1::Matrix3x2F prev_xf;
    rt->GetTransform(&prev_xf);
    {
        const D2D1::Matrix3x2F zxf = D2D1::Matrix3x2F::Scale(radius, radius) *
                                     D2D1::Matrix3x2F::Rotation(zone_off_deg) *
                                     D2D1::Matrix3x2F::Translation(cx, cy);
        rt->SetTransform(zxf * prev_xf);
        if (ID2D1SolidColorBrush *hbr = solid_brush(rt, with_a(pal.accent_crimson, 0.42f * alpha))) {
            for (int i = 0; i < 3; ++i) {
                if (jring_hit_geo_[i]) rt->FillGeometry(jring_hit_geo_[i], hbr);
            }
        }
        if (ID2D1SolidColorBrush *pbr = solid_brush(rt, with_a(pal.accent, 0.72f * alpha))) {
            for (int i = 0; i < 3; ++i) {
                if (jring_perf_geo_[i]) rt->FillGeometry(jring_perf_geo_[i], pbr);
            }
        }
    }

    // Sweeping luminous Judgment Ring needle!
    const float needle = time_sec_ * 0.65f - 0.6f;
    if (jring_trail_geo_) {
        const D2D1::Matrix3x2F nxf = D2D1::Matrix3x2F::Scale(radius, radius) *
                                     D2D1::Matrix3x2F::Rotation(needle * (180.0f / kPi)) *
                                     D2D1::Matrix3x2F::Translation(cx, cy);
        rt->SetTransform(nxf * prev_xf);
        if (ID2D1SolidColorBrush *tbr = solid_brush(rt, with_a(pal.accent, 0.16f * alpha))) {
            rt->FillGeometry(jring_trail_geo_, tbr);
        }
    }
    rt->SetTransform(prev_xf);

    if (ID2D1SolidColorBrush *nbr = solid_brush(rt, with_a(col_rgba(255, 250, 232), 0.88f * alpha))) {
        rt->DrawLine(D2D1::Point2F(cx - std::cos(needle) * radius * 0.12f, cy - std::sin(needle) * radius * 0.12f),
                     D2D1::Point2F(cx + std::cos(needle) * radius * 0.94f, cy + std::sin(needle) * radius * 0.94f), nbr, 2.4f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius * 0.065f, radius * 0.065f), nbr);
    }
}

void LauncherApp::render_background(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    // Deep nocturnal vertical gradient
    fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), 0, 0), pal.bg_top, pal.bg_bot);

    // Hybrid Home Hero: optional soft latest screenshot backdrop behind obsidian vignette
    if (page_ == Page::Home && state_.settings.launcher_hero_screenshot && !state_.hero_screenshot.empty()) {
        if (ID2D1Bitmap *hero = load_bitmap_cached(rt, state_.hero_screenshot, 1280, 720)) {
            const D2D1_SIZE_F bs = hero->GetSize();
            const float area_w = w - kSidebarW, area_h = h - kTitlebarH;
            const float sc = std::max(area_w / std::max(1.0f, bs.width), area_h / std::max(1.0f, bs.height));
            const float dw = bs.width * sc, dh = bs.height * sc;
            const float dx = kSidebarW + (area_w - dw) * 0.5f;
            const float dy = kTitlebarH + (area_h - dh) * 0.5f;
            rt->DrawBitmap(hero, D2D1::RectF(dx, dy, dx + dw, dy + dh), 0.22f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            // Smooth dark gradient fade from left so hero text stays razor-sharp
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(kSidebarW, kTitlebarH, w, h), 0, 0),
                               with_a(pal.bg_top, 0.92f), with_a(pal.bg_bot, 0.52f));
        }
    }

    // Animated Judgment Ring centerpiece (centered watermark on Trilogy, prominent on Home, subtle watermark on subpages)
    float ring_cx = w - 150.0f;
    float ring_cy = h - 130.0f;
    float ring_r = 190.0f;
    float ring_alpha = 0.20f;
    if (page_ == Page::Trilogy) {
        ring_cx = w * 0.5f;
        ring_cy = kTitlebarH + (h - kTitlebarH) * 0.48f;
        ring_r = 280.0f;
        ring_alpha = 0.24f;
    } else if (page_ == Page::Home) {
        ring_cx = kSidebarW + (w - kSidebarW) * 0.72f;
        ring_cy = kTitlebarH + (h - kTitlebarH) * 0.42f;
        ring_r = 215.0f;
        ring_alpha = 0.95f;
    }
    render_judgment_ring(rt, ring_cx, ring_cy, ring_r, ring_alpha, pal);

    // Subtle drifting soul embers (reuses cached solid_brush_)
    if (ID2D1SolidColorBrush *ebr = solid_brush(rt, pal.accent)) {
        const float em_mul = (page_ == Page::Home || page_ == Page::Trilogy) ? 0.9f : 0.45f;
        for (const Ember &em : embers_) {
            const float pulse = 0.65f + 0.35f * std::sin(time_sec_ * 2.1f + em.phase);
            const D2D1_COLOR_F ec = lerp_col(pal.accent, pal.accent_crimson, 0.35f + 0.35f * std::sin(em.phase));
            ebr->SetColor(with_a(ec, em.alpha * pulse * em_mul));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(em.x, em.y), em.radius, em.radius), ebr);
        }
    }
}


// Titlebar & Home Hub rendering live in launcher/launcher_home.cpp.

void LauncherApp::start_update_check() {
    {
        std::lock_guard<std::mutex> lk(update_mu_);
        if (update_info_.checking) return;
        update_info_.checking = true;
        update_info_.channel = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
        update_info_.error.clear();
    }
    if (update_thread_.joinable()) {
        update_thread_.join();
    }
    const std::filesystem::path root_dir = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::filesystem::path script = state_.paths.update_script;
    const std::string channel = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
    HWND target_hwnd = hwnd_;

    update_thread_ = std::thread([this, root_dir, script, channel, target_hwnd]() {
        UpdateCheckResult res;
        res.checked = true;
        res.checking = false;
        res.channel = channel;

        std::error_code ec;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            res.ok = false;
            res.error = nocturne::i18n::tr("launcher.updates.err_script", "The updater is missing. Run Install Shadow Hearts Nocturne.cmd in this folder again (your saves and games stay), or check source_repo in launcher.ini.");
        } else {
            const std::filesystem::path portable_py = root_dir / "tools" / "portable" / "python" / "python.exe";
            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python.exe";
            const std::wstring wch = utf8_to_wide(channel);
            std::wstring cmd = L"\"" + py_exe + L"\" \"" + script.wstring() + L"\" --check --json --channel " + wch;
            // A release zip has no .git and nothing in install_config.json says what it is, so the updater would call
            // every zip install out of date. The commit this launcher was built from tells it (hex only, never "unknown").
            const std::string built = nocturne::build_stamp::current_commit();
            if (built.size() == 7 && built.find_first_not_of("0123456789abcdef") == std::string::npos) {
                cmd += L" --local-commit " + utf8_to_wide(built);
            }

            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof sa;
            sa.bInheritHandle = TRUE;
            HANDLE h_read = nullptr, h_write = nullptr;
            if (CreatePipe(&h_read, &h_write, &sa, 0)) {
                SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);
                STARTUPINFOW si{};
                si.cb = sizeof si;
                si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
                si.hStdOutput = h_write;
                si.hStdError = h_write;
                si.wShowWindow = SW_HIDE;
                PROCESS_INFORMATION pi{};
                std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
                cmd_buf.push_back(L'\0');
                if (CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                   nullptr, root_dir.wstring().c_str(), &si, &pi)) {
                    CloseHandle(h_write);
                    h_write = nullptr;
                    std::string output;
                    char buf[1024];
                    DWORD got = 0;
                    while (ReadFile(h_read, buf, sizeof buf, &got, nullptr) && got > 0) {
                        output.append(buf, got);
                    }
                    WaitForSingleObject(pi.hProcess, 15000);
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                    res = parse_update_check_json(output);
                } else {
                    res.ok = false;
                    res.error = nocturne::i18n::tr("launcher.updates.err_generic", "Could not check GitHub updates.");
                }
                if (h_write) CloseHandle(h_write);
                CloseHandle(h_read);
            } else {
                res.ok = false;
                res.error = nocturne::i18n::tr("launcher.updates.err_generic", "Could not check GitHub updates.");
            }
        }
        {
            std::lock_guard<std::mutex> lk(update_mu_);
            update_info_ = std::move(res);
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            PostMessageW(target_hwnd, WM_PAINT, 0, 0);
            InvalidateRect(target_hwnd, nullptr, FALSE);
            PostMessageW(target_hwnd, kWmAutoUpdate, 0, 0);
        }
    });
}

void LauncherApp::render_focus_ring(ID2D1RenderTarget *rt, const Palette &pal) {
    if (!gamepad_nav_active_ || focused_id_.empty() || !lightbox_image_.empty()) return;
    for (const auto &h : hits_) {
        if (h.id != focused_id_) continue;
        const float pulse = 0.72f + 0.28f * std::sin(time_sec_ * 4.5f);
        const D2D1_RECT_F outer{h.rect.left - 3.5f, h.rect.top - 3.5f, h.rect.right + 3.5f, h.rect.bottom + 3.5f};
        const D2D1_RECT_F inner{h.rect.left - 1.5f, h.rect.top - 1.5f, h.rect.right + 1.5f, h.rect.bottom + 1.5f};
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.accent_crimson, 0.36f * pulse))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(outer, 10.0f, 10.0f), b, 3.2f);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(col_rgba(248, 218, 142), 0.92f * pulse))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(inner, 8.5f, 8.5f), b, 2.0f);
        }
        return;
    }
}

void LauncherApp::render_status_toast(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (status_toast_.empty() || time_sec_ > status_toast_until_) return;
    // Sized from the text itself: translations run longer, and a long one wraps to more lines instead of being cut.
    constexpr float kPad = 21.0f;
    const float want = text_width(status_toast_, fmt_body_);
    const float room = std::min(560.0f, w - 48.0f) - kPad * 2.0f;
    const float lines = want <= room ? 1.0f : std::min(4.0f, std::ceil(want / (room * 0.88f)));
    const float tw = std::max(240.0f, std::min(room, want + 2.0f) + kPad * 2.0f);
    const float th = 36.0f + (lines - 1.0f) * 18.0f;
    const D2D1_RECT_F r{w - tw - 24.0f, h - 18.0f - th, w - 24.0f, h - 18.0f};
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 10, 10);
    fill_hgrad_rounded(rt, rr, col_rgba(24, 18, 36, 0.96f), col_rgba(52, 22, 38, 0.96f));
    if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(rr, b, 1.4f);
    }
    const D2D1_RECT_F inner = lines > 1.0f ? D2D1::RectF(r.left + kPad, r.top, r.right - kPad, r.bottom) : r;
    draw_text(rt, status_toast_, fmt_body_, inner, pal.text, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
              lines <= 1.0f);
}

void LauncherApp::register_tooltip(D2D1_RECT_F rect, const std::string &text) {
    if (text.empty()) return;
    if (mouse_pt_.x < rect.left || mouse_pt_.x > rect.right ||
        mouse_pt_.y < rect.top || mouse_pt_.y > rect.bottom) {
        return;
    }
    if (has_clip_rect_) {
        if (mouse_pt_.x < active_clip_rect_.left || mouse_pt_.x > active_clip_rect_.right ||
            mouse_pt_.y < active_clip_rect_.top || mouse_pt_.y > active_clip_rect_.bottom) {
            return;
        }
    }
    hover_tooltip_text_ = nocturne::prompts::plain(text);  // the tooltip box draws plain text only
}

void LauncherApp::render_hover_tooltip(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!lightbox_image_.empty()) return;
    if (hover_credit_active_) {
        render_credit_hover_card(rt, w, h, pal);
        return;
    }
    if (hover_tooltip_text_.empty() || !dwrite_factory_ || !fmt_small_) return;

    constexpr float kMaxTextW = 360.0f;
    constexpr float kPadX = 12.0f;
    constexpr float kPadY = 8.0f;
    if (!hover_tooltip_layout_ || hover_tooltip_layout_text_ != hover_tooltip_text_) {
        if (hover_tooltip_layout_) {
            hover_tooltip_layout_->Release();
            hover_tooltip_layout_ = nullptr;
        }
        hover_tooltip_layout_text_.clear();
        const std::wstring ws = utf8_to_wide(hover_tooltip_text_);
        if (ws.empty()) return;
        if (FAILED(dwrite_factory_->CreateTextLayout(ws.c_str(), static_cast<UINT32>(ws.size()),
                                                     fmt_small_, kMaxTextW, 240.0f, &hover_tooltip_layout_)) ||
            !hover_tooltip_layout_) {
            return;
        }
        hover_tooltip_layout_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        hover_tooltip_layout_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        hover_tooltip_layout_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        hover_tooltip_layout_->GetMetrics(&hover_tooltip_metrics_);
        hover_tooltip_layout_text_ = hover_tooltip_text_;
    }
    const DWRITE_TEXT_METRICS &tm = hover_tooltip_metrics_;
    const float box_w = std::min(kMaxTextW, std::max(120.0f, tm.widthIncludingTrailingWhitespace)) + kPadX * 2.0f;
    const float box_h = std::min(240.0f, std::max(22.0f, tm.height)) + kPadY * 2.0f;

    float tx = mouse_pt_.x + 16.0f;
    float ty = mouse_pt_.y + 20.0f;
    if (tx + box_w > w - 12.0f) tx = std::max(12.0f, mouse_pt_.x - box_w - 12.0f);
    if (ty + box_h > h - 12.0f) ty = std::max(kTitlebarH + 8.0f, mouse_pt_.y - box_h - 12.0f);

    const D2D1_RECT_F shadow{tx + 2.0f, ty + 3.0f, tx + box_w + 2.0f, ty + box_h + 3.0f};
    const D2D1_RECT_F box{tx, ty, tx + box_w, ty + box_h};
    if (ID2D1SolidColorBrush *sb = solid_brush(rt, col_rgba(2, 2, 6, 0.72f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(shadow, 8.0f, 8.0f), sb);
    }
    if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(14, 15, 24, 0.96f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, 8.0f, 8.0f), bg);
    }
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.border_hi, 0.88f))) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 8.0f, 8.0f), bd, 1.2f);
    }
    if (ID2D1SolidColorBrush *tb = solid_brush(rt, pal.text)) {
        rt->DrawTextLayout(D2D1::Point2F(tx + kPadX, ty + kPadY), hover_tooltip_layout_, tb, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void LauncherApp::render_lang_popup(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!lang_popup_open_) return;

    const auto langs = nocturne::i18n::available_languages();
    const std::string active = nocturne::i18n::active_code();
    const float pw = 236.0f;
    const float row_h = 34.0f;
    const float ph = static_cast<float>(langs.size()) * row_h + 48.0f;
    float px = lang_flag_rect_.right - pw;
    if (px < 12.0f) px = 12.0f;
    if (px + pw > w - 12.0f) px = w - pw - 12.0f;
    const float py = kTitlebarH + 4.0f;
    const D2D1_RECT_F box{px, py, px + pw, std::min(h - 14.0f, py + ph)};

    // Clicking outside closes the language dropdown
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    hits_.push_back({"lang_pop_backdrop", D2D1::RectF(0, 0, w, h), [this]() {
        lang_popup_open_ = false;
    }, nullptr, false});

    if (ID2D1SolidColorBrush *sh = solid_brush(rt, col_rgba(2, 2, 6, 0.72f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(box.left + 3, box.top + 4, box.right + 3, box.bottom + 4), 10, 10), sh);
    }
    if (ID2D1SolidColorBrush *bg = solid_brush(rt, col_rgba(15, 14, 24, 0.98f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, 10, 10), bg);
    }
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 10, 10), bd, 1.3f);
    }
    hits_.push_back({"lang_pop_guard", box, []() {}, nullptr, false});

    float ry = box.top + 8.0f;
    for (std::size_t i = 0; i < langs.size(); ++i) {
        const auto &L = langs[i];
        const bool is_cur = (L.code == active);
        const std::string lid = "lang_item_" + std::to_string(i);
        const bool hov = (hovered_id_ == lid || (gamepad_nav_active_ && focused_id_ == lid));
        const D2D1_RECT_F rr{box.left + 8.0f, ry, box.right - 8.0f, ry + row_h - 2.0f};
        if (is_cur || hov) {
            if (ID2D1SolidColorBrush *rb = solid_brush(rt, is_cur ? with_a(pal.accent_crimson, 0.55f) : pal.card_hover)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 6, 6), rb);
            }
        }
        const D2D1_RECT_F fl{rr.left + 8.0f, rr.top + 7.0f, rr.left + 32.0f, rr.bottom - 7.0f};
        draw_flag_icon(rt, solid_brush(rt, pal.text), fl, L.code);
        draw_text(rt, L.native_name + (is_cur ? "  ✓" : ""), fmt_body_,
                  D2D1::RectF(fl.right + 10.0f, rr.top, rr.right - 8.0f, rr.bottom),
                  is_cur ? col_rgba(255, 250, 236) : pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const std::string code = L.code;
        const std::string nname = L.native_name;
        hits_.push_back({lid, rr, [this, code, nname]() {
            audio_.play(SoundCue::Click);
            global_cfg_.ui_language = code;
            nocturne::i18n::set_language(code);
            evaluate_health(state_);  // the rows of System Health are written in the language of the moment
            persist_global_config();
            lang_popup_open_ = false;
            show_toast(nocturne::i18n::tr_fmt("launcher.lang_changed_toast", "Language: {0}", {nname}));
        }, nullptr, false});
        register_tooltip(rr, nname);
        ry += row_h;
    }

    // Open assets/lang/ folder footer button
    const D2D1_RECT_F fdir{box.left + 8.0f, ry + 4.0f, box.right - 8.0f, box.bottom - 8.0f};
    draw_button(rt, "lang_open_folder", fdir,
                nocturne::i18n::tr("launcher.lang_open_folder", "Open Language Folder"),
                pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    lang_popup_open_ = false;
                    const auto ldir = nocturne::i18n::lang_dir();
                    std::error_code ec;
                    std::filesystem::create_directories(ldir, ec);
                    ShellExecuteW(nullptr, L"open", ldir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                });
}

void LauncherApp::render_lightbox(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (lightbox_image_.empty()) return;
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    if (ID2D1SolidColorBrush *b = solid_brush(rt, col_rgba(4, 4, 10, 0.88f))) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), b);
    }
    const D2D1_RECT_F box{64, 58, w - 64, h - 58};
    if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, lightbox_image_, 1120, 660)) {
        const D2D1_SIZE_F bs = bmp->GetSize();
        const float bw = box.right - box.left, bh = box.bottom - box.top - 42.0f;
        const float sc = std::min(bw / std::max(1.0f, bs.width), bh / std::max(1.0f, bs.height));
        const float dw = bs.width * sc, dh = bs.height * sc;
        const float dx = (box.left + box.right - dw) * 0.5f;
        const float dy = box.top + (bh - dh) * 0.5f;
        rt->DrawBitmap(bmp, D2D1::RectF(dx, dy, dx + dw, dy + dh), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, pal.border_hi)) {
            rt->DrawRectangle(D2D1::RectF(dx, dy, dx + dw, dy + dh), b, 1.8f);
        }
    }
    draw_text(rt, lightbox_title_ + "   " + nocturne::i18n::tr_fmt("launcher.lightbox.close_hint", "(Click anywhere or press {0} to close)",
                                                                    {nocturne::prompts::act(nocturne::prompts::Act::Back)}),
              fmt_body_,
              D2D1::RectF(box.left, box.bottom - 34, box.right, box.bottom), pal.accent,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    hits_.push_back({"lightbox_close", D2D1::RectF(0, 0, w, h), [this]() { lightbox_image_.clear(); }, nullptr, false});
}

void LauncherApp::render_frame(ID2D1RenderTarget *rt, float w, float h) {
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;
    const Palette pal = current_palette();
    // Button Icons follow the selected game's setting and the Beta switch, like the in-game menus.
    nocturne::prompts::configure(state_.settings.button_icons, global_cfg_.experimental_beta);
    rt->BeginDraw();
    rt->Clear(pal.bg_top);
    rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, h), D2D1_ANTIALIAS_MODE_ALIASED);
    const bool opaque_overlay = reader_open_ || !lightbox_image_.empty();
    if (!opaque_overlay) {
        render_background(rt, w, h, pal);
        render_titlebar(rt, w, pal);

        if (page_ != Page::CardAlbum && !audio_.current_music_path().empty()) {
            audio_.stop_music();
        }
        if (page_ == Page::Trilogy) {
            render_trilogy(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
        } else if (page_ == Page::Library && card_album_from_trilogy_) {
            render_library(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
        } else if (page_ == Page::CardAlbum && card_album_from_trilogy_) {
            render_card_album(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
        } else if (page_ == Page::Links && card_album_from_trilogy_) {
            render_links(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
        } else if (page_ == Page::SetupWizard) {
            render_setup_wizard(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
        } else {
            render_sidebar(rt, h, pal);
            const D2D1_RECT_F content{kSidebarW, kTitlebarH, w, h};
            if (updates_page_active_) {
                render_updates_view(rt, content, pal);
            } else {
                switch (page_) {
                case Page::Home: render_home(rt, content, pal); break;
                case Page::Settings: render_settings(rt, content, pal); break;
                case Page::Trophies:
                case Page::RingDojo:
                case Page::Library:
                    render_archives(rt, content, pal);
                    break;
                case Page::CardAlbum:
                    render_card_album(rt, content, pal);
                    break;
                case Page::SavesMedia: render_saves_media(rt, content, pal); break;
                case Page::Tools: render_tools(rt, content, pal); break;
                case Page::Coop: render_coop_lobby(rt, content, pal); break;
                case Page::Links: render_links(rt, content, pal); break;
                default: break;
                }
            }
        }

        render_launcher_settings_modal(rt, w, h, pal);
        render_dev_branch_modal(rt, w, h, pal);
        render_quick_update_modal(rt, w, h, pal);
        render_bug_report_modal(rt, w, h, pal);
        render_credits_rules_modal(rt, w, h, pal);
        render_credit_proof_modal(rt, w, h, pal);
        render_lang_popup(rt, w, h, pal);
        render_card_inspector(rt, w, h, pal);
        render_card_rules_modal(rt, w, h, pal);
        render_card_packs_modal(rt, w, h, pal);
        render_memcard_transfer_modal(rt, w, h, pal);
        render_memcard_place_modal(rt, w, h, pal);
        render_kdl_subtitles_modal(rt, w, h, pal);
    }
    render_lightbox(rt, w, h, pal);
    render_reader_overlay(rt, w, h, pal);
    render_focus_ring(rt, pal);
    render_status_toast(rt, w, h, pal);
    render_hover_tooltip(rt, w, h, pal);

    // Subtle outer gilded hairline border
    if (ID2D1SolidColorBrush *b = solid_brush(rt, with_a(pal.border, 0.72f))) {
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), b, 1.0f);
    }
    rt->PopAxisAlignedClip();
    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        release_device_resources();
    }
}

namespace {
// Shown in place of a setting's usual confirmation when keys.ini could not be written.
std::string settings_save_failed_text() {
    return nocturne::i18n::tr("launcher.settings.save_failed",
        "Could not save this setting to keys.ini. Check that the game folder is not read-only and the disk is not full.");
}
}  // namespace

void LauncherApp::persist_settings(const std::string &toast_msg) {
    state_.settings.experimental_beta = global_cfg_.experimental_beta;
    if (!dragging_id_.empty()) {
        settings_save_dirty_ = true;
    } else {
        settings_save_dirty_ = false;
        if (!save_settings(state_.paths.keys_ini, state_.settings, &state_.settings_baseline)) {
            show_save_failed(settings_save_failed_text());
            return;
        }
        state_.settings_baseline = state_.settings;
    }
    if (!toast_msg.empty()) show_toast(toast_msg);
}

void LauncherApp::flush_pending_settings_save() {
    if (!settings_save_dirty_) return;
    settings_save_dirty_ = false;
    state_.settings.experimental_beta = global_cfg_.experimental_beta;
    if (save_settings(state_.paths.keys_ini, state_.settings, &state_.settings_baseline)) {
        state_.settings_baseline = state_.settings;
    } else {
        show_save_failed(settings_save_failed_text());
    }
}

void LauncherApp::persist_global_config() {
    if (!save_global_config(state_.paths.root_dir, global_cfg_)) {
        show_save_failed(nocturne::i18n::tr("launcher.settings.global_save_failed",
            "Could not save this setting to launcher.ini. Check that the install folder is not read-only and the disk is not full."));
    }
}

void LauncherApp::show_toast(const std::string &msg) {
    if (!save_failed_toast_.empty() && status_toast_ == save_failed_toast_ && time_sec_ < status_toast_until_ &&
        msg != save_failed_toast_) {
        return;  // the failure stays readable; the confirmation would say the opposite
    }
    save_failed_toast_.clear();
    status_toast_ = msg;
    status_toast_until_ = time_sec_ + (text_width(msg, fmt_body_) > 518.0f ? 6.0f : 3.4f);  // wrapped text takes longer to read
}

void LauncherApp::show_save_failed(const std::string &msg) {
    save_failed_toast_.clear();
    show_toast(msg);
    save_failed_toast_ = msg;
}

void LauncherApp::open_in_explorer(const std::filesystem::path &path) {
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    ShellExecuteW(hwnd_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void LauncherApp::start_anim_timer() {
    if (hwnd_ && !anim_running_ && !game_running_) {
        SetTimer(hwnd_, kTimerAnimId, 16, nullptr);
        anim_running_ = true;
    }
}

void LauncherApp::stop_anim_timer() {
    if (hwnd_ && anim_running_) {
        KillTimer(hwnd_, kTimerAnimId);
        anim_running_ = false;
    }
}

void LauncherApp::launch_game(int load_slot) {
    launch_game_with_args(load_slot, "", false);
}

void LauncherApp::launch_game_with_args(int load_slot, const std::string &extra_args, bool is_coop) {
    if (game_running_ || !state_.ready_to_play) return;
    game_launched_coop_ = is_coop;
    audio_.play(SoundCue::LaunchPlay);
    flush_pending_settings_save();
    persist_settings();

    const GameProfile &prof = game_profile(active_game_);
    // Ensure root_dir (which holds shared SDL2.dll, dxcompiler.dll, dxil.dll, libc++.dll, etc.)
    // is at the front of PATH so per-game subfolder EXEs (games/<slug>/SH2C.exe) load cleanly with zero DLL copies.
    {
        const std::wstring root_w = state_.paths.root_dir.wstring();
        const DWORD len = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        std::wstring cur_path(len > 0 ? len : 1, L'\0');
        if (len > 0) {
            const DWORD got = GetEnvironmentVariableW(L"PATH", cur_path.data(), len);
            cur_path.resize(got);
        } else {
            cur_path.clear();
        }
        if (cur_path.find(root_w) == std::wstring::npos) {
            const std::wstring updated = cur_path.empty() ? root_w : (root_w + L";" + cur_path);
            SetEnvironmentVariableW(L"PATH", updated.c_str());
        }
    }
    SetEnvironmentVariableW(L"PS2_WINDOW_TITLE", utf8_to_wide(prof.full_title).c_str());
    SetEnvironmentVariableW(L"NOCTURNE_LANG", utf8_to_wide(global_cfg_.ui_language.empty() ? "en" : global_cfg_.ui_language).c_str());
    SetEnvironmentVariableW(L"PS2_SCREENSHOTS_DIR", state_.paths.screenshots_dir.wstring().c_str());
    SetEnvironmentVariableW(L"PS2_SCREENSHOT_PREFIX", utf8_to_wide(prof.screenshot_prefix).c_str());
    SetEnvironmentVariableW(L"PS2_ACTIVE_MODS",
        global_cfg_.experimental_beta ? utf8_to_wide(state_.settings.active_mods).c_str() : L"");
    SetEnvironmentVariableW(L"PS2_GPU_HW",
        (global_cfg_.experimental_beta && state_.settings.hw_rasterizer) ? L"1" : L"0");
    SetEnvironmentVariableW(L"NFG_HWGS",
        (global_cfg_.experimental_beta && state_.settings.nfg_hwgs) ? L"1" : L"0");
    SetEnvironmentVariableW(L"NFG_HWGS_TAKEOVER",
        (global_cfg_.experimental_beta && state_.settings.nfg_hwgs) ? L"1" : L"0");
    SetEnvironmentVariableW(L"NFG_HWGS_MSAA",
        !(global_cfg_.experimental_beta && state_.settings.nfg_hwgs) ? L"1"
        : (state_.settings.nfg_hwgs_msaa == 4) ? L"4" : (state_.settings.nfg_hwgs_msaa == 2) ? L"2" : L"1");
    SetEnvironmentVariableW(L"PS2_GPU_HW_DUAL",
        (global_cfg_.experimental_beta && state_.settings.dual_source_blend) ? L"1" : L"0");
    SetEnvironmentVariableW(L"PS2_VRAM_GUARD",
        (global_cfg_.experimental_beta && state_.settings.vram_guard) ? L"1" : L"0");
    SetEnvironmentVariableW(L"PS2_TEX_HOT_RELOAD",
        (global_cfg_.experimental_beta && state_.settings.tex_hot_reload) ? L"1" : L"0");
    SetEnvironmentVariableW(L"PS2_GPU_SUBMIT_THREAD", state_.settings.gpu_submit_thread ? L"1" : L"0");
    if (state_.settings.vram_budget > 0) {
        SetEnvironmentVariableW(L"PS2_VRAM_BUDGET_MB", std::to_wstring(state_.settings.vram_budget).c_str());
    } else {
        SetEnvironmentVariableW(L"PS2_VRAM_BUDGET_MB", nullptr);
    }
    SetEnvironmentVariableW(L"NOCTURNE_LAUNCHER_MANAGED",
        state_.settings.launcher_hide_on_play ? L"1" : L"0");
    std::wstring cmd = build_launch_command(state_.paths, state_.settings.launcher_fullscreen, load_slot, extra_args);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        state_.paths.root_dir.c_str(), &si, &pi)) {
        coop_pending_relay_launch_ = false;
        show_toast(nocturne::i18n::tr_fmt("launcher.toast.launch_failed", "Could not start {0}", {prof.exe_name}));
        return;
    }
    CloseHandle(pi.hThread);

    // If hosting a Relay Co-op room, wait briefly (~200-500ms) for the newly launched game
    // process to register its live Relay room code and send LaunchTogether to all partners
    // before hiding/closing the launcher window or stopping its animation timer.
    if (coop_pending_relay_launch_) {
        const std::uint64_t deadline = coop::steady_now_ms() + 20000;
        while (coop_pending_relay_launch_ && coop::steady_now_ms() < deadline) {
            poll_coop_lobby();
            if (!coop_pending_relay_launch_) break;
            if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) break;
            Sleep(15);
        }
        if (coop_pending_relay_launch_) {
            std::error_code ec;
            std::filesystem::remove(coop_pending_code_file_, ec);
            coop_net_.close();
            coop_in_lobby_ = false;
            coop_hosting_ = false;
            coop_pending_relay_launch_ = false;
        }
    }

    if (!state_.settings.launcher_hide_on_play) {
        CloseHandle(pi.hProcess);
        close_for_handoff();
        return;
    }

    game_running_ = true;
    game_launch_time_sec_ = static_cast<double>(GetTickCount64()) / 1000.0;
    stop_anim_timer();
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
    HWND target_hwnd = hwnd_;
    HANDLE hproc = pi.hProcess;
    std::thread([target_hwnd, hproc]() {
        WaitForSingleObject(hproc, INFINITE);
        DWORD exit_code = 0;
        GetExitCodeProcess(hproc, &exit_code);
        CloseHandle(hproc);
        if (target_hwnd) PostMessageW(target_hwnd, kWmGameExited, static_cast<WPARAM>(exit_code), 0);
    }).detach();
}


void LauncherApp::set_page(Page p) { page_ = p; }
void LauncherApp::set_trophy_tier(int tier_filter) {
    trophy_tier_ = std::clamp(tier_filter, -1, static_cast<int>(achievements::Tier::Count) - 1);
}
void LauncherApp::set_saves_subtab(int subtab) { saves_subtab_ = std::clamp(subtab, 0, 1); }
void LauncherApp::set_tools_subtab(int subtab) {
    if (subtab == 2) {
        tools_subtab_ = 0;
        updates_page_active_ = true;
        page_ = Page::Settings;
        return;
    }
    tools_subtab_ = std::clamp(subtab, 0, 1);
}

bool LauncherApp::render_to_png(const std::filesystem::path &out_png, int width, int height) {
    if (!init_factories() || !wic_factory_) return false;
    IWICBitmap *wic_bmp = nullptr;
    ID2D1RenderTarget *rt = nullptr;
    bool ok = false;

    if (SUCCEEDED(wic_factory_->CreateBitmap(static_cast<UINT>(width), static_cast<UINT>(height),
                                             GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wic_bmp)) && wic_bmp) {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (SUCCEEDED(d2d_factory_->CreateWicBitmapRenderTarget(wic_bmp, props, &rt)) && rt) {
            time_sec_ = 1.8f;
            render_frame(rt, static_cast<float>(width), static_cast<float>(height));

            IWICStream *stream = nullptr;
            IWICBitmapEncoder *enc = nullptr;
            IWICBitmapFrameEncode *frame = nullptr;
            if (SUCCEEDED(wic_factory_->CreateStream(&stream)) && stream &&
                SUCCEEDED(stream->InitializeFromFilename(out_png.c_str(), GENERIC_WRITE)) &&
                SUCCEEDED(wic_factory_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && enc &&
                SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
                SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && frame &&
                SUCCEEDED(frame->Initialize(nullptr)) &&
                SUCCEEDED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)))) {
                WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
                frame->SetPixelFormat(&pf);
                if (SUCCEEDED(frame->WriteSource(wic_bmp, nullptr)) &&
                    SUCCEEDED(frame->Commit()) &&
                    SUCCEEDED(enc->Commit())) {
                    ok = true;
                }
            }
            if (frame) frame->Release();
            if (enc) enc->Release();
            if (stream) stream->Release();
            clear_bitmap_caches();
            rt->Release();
        }
        wic_bmp->Release();
    }
    return ok;
}

bool LauncherApp::render_stress_frames(int home_frames, int trophy_frames, int width, int height) {
    if (!init_factories() || !wic_factory_) return false;
    IWICBitmap *wic_bmp = nullptr;
    ID2D1RenderTarget *rt = nullptr;
    bool ok = false;
    if (SUCCEEDED(wic_factory_->CreateBitmap(static_cast<UINT>(width), static_cast<UINT>(height),
                                             GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wic_bmp)) && wic_bmp) {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (SUCCEEDED(d2d_factory_->CreateWicBitmapRenderTarget(wic_bmp, props, &rt)) && rt) {
            page_ = Page::Home;
            for (int i = 0; i < home_frames; ++i) {
                time_sec_ += 0.016f;
                render_frame(rt, static_cast<float>(width), static_cast<float>(height));
            }
            page_ = Page::Trophies;
            for (int i = 0; i < trophy_frames; ++i) {
                trophy_tier_ = (i % static_cast<int>(achievements::kGalleryTierTabs.size())) - 1;
                trophy_status_ = (i / 8) % 3;
                time_sec_ += 0.016f;
                render_frame(rt, static_cast<float>(width), static_cast<float>(height));
            }
            clear_bitmap_caches();
            rt->Release();
            ok = true;
        }
        wic_bmp->Release();
    }
    return ok;
}

LRESULT CALLBACK LauncherApp::wnd_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LauncherApp *self = reinterpret_cast<LauncherApp *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        self = static_cast<LauncherApp *>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    }
    return self ? self->wnd_proc(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT LauncherApp::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const auto to_logical = [&](int px, int py) -> D2D1_POINT_2F {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float cw = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
        const float ch = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
        const float sc = std::max(0.1f, std::min(cw / kWinW, ch / kWinH));
        const float ox = (cw - kWinW * sc) * 0.5f;
        const float oy = (ch - kWinH * sc) * 0.5f;
        return D2D1::Point2F((static_cast<float>(px) - ox) / sc, (static_cast<float>(py) - oy) / sc);
    };

    switch (msg) {
    case WM_NCCALCSIZE:
        // Keep borderless Gothic chrome even with WS_THICKFRAME | WS_MAXIMIZEBOX enabled
        if (wp == TRUE) return 0;
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_GETMINMAXINFO: {
        if (auto *mmi = reinterpret_cast<MINMAXINFO *>(lp)) {
            mmi->ptMinTrackSize.x = 760;
            mmi->ptMinTrackSize.y = 460;
            if (HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) {
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(mon, &mi)) {
                    mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                    mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                    mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                    mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
                }
            }
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        if (!in_render_ && ensure_hwnd_target()) {
            in_render_ = true;
            const D2D1_SIZE_F sz = hwnd_rt_->GetSize();
            const float sc = std::max(0.1f, std::min(sz.width / kWinW, sz.height / kWinH));
            const float ox = (sz.width - kWinW * sc) * 0.5f;
            const float oy = (sz.height - kWinH * sc) * 0.5f;
            hwnd_rt_->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));
            render_frame(hwnd_rt_, kWinW, kWinH);
            if (hwnd_rt_) hwnd_rt_->SetTransform(D2D1::Matrix3x2F::Identity());
            in_render_ = false;
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            stop_anim_timer();
        } else {
            if (hwnd_rt_) {
                hwnd_rt_->Resize(D2D1::SizeU(std::max<UINT32>(1u, LOWORD(lp)), std::max<UINT32>(1u, HIWORD(lp))));
            }
            const bool now_max = (wp == SIZE_MAXIMIZED);
            const DWORD corner_pref = now_max ? 1u /* DWMWCP_DONOTROUND */ : 2u /* DWMWCP_ROUND */;
            DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_pref, sizeof(corner_pref));
            if (IsWindowVisible(hwnd) && (wp == SIZE_MAXIMIZED || wp == SIZE_RESTORED) &&
                global_cfg_.launcher_maximized != now_max) {
                global_cfg_.launcher_maximized = now_max;
                persist_global_config();
            }
            start_anim_timer();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case 0x02E0: {  // WM_DPICHANGED
        const float dpi = static_cast<float>(LOWORD(wp) >= 96 ? LOWORD(wp) : 96);
        if (hwnd_rt_) hwnd_rt_->SetDpi(dpi, dpi);
        if (const auto *suggested = reinterpret_cast<const RECT *>(lp)) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerAnimId) {
            if (IsIconic(hwnd)) return 0;
            const bool foreground = (GetForegroundWindow() == hwnd);
            const bool busy_anim = (page_ == Page::SetupWizard && (setup_building_ || setup_scanning_)) ||
                                   updates_page_active_ || quick_upd_open_ || bug_modal_open_ || mc_busy_ ||
                                   page_ == Page::RingDojo || page_ == Page::Coop;
            if (!foreground && !busy_anim) {
                poll_coop_lobby();
                return 0;  // Pause 60 Hz background repaints & gamepad polling when unfocused
            }
            if (foreground) poll_gamepad();
            poll_coop_lobby();
            const bool high_rate_page =
                busy_anim ||
                page_ == Page::Home ||
                page_ == Page::Trilogy ||
                (page_ == Page::CardAlbum && ((card_view_mode_ == 2 && card_duel_started_) || card_binder_flip_t_ > 0.0f)) ||
                !card_inspect_id_.empty() ||
                credits_fetching_.load(std::memory_order_relaxed) ||
                (!status_toast_.empty() && time_sec_ <= status_toast_until_);
            if (!high_rate_page && ((++anim_tick_counter_ & 1u) != 0)) {
                return 0;  // Drop static text/list pages to ~30 Hz idle cadence
            }
            const float anim_dt = high_rate_page ? 0.016f : 0.032f;
            time_sec_ += anim_dt;
            for (Ember &em : embers_) {
                em.x += em.vx * anim_dt;
                em.y += em.vy * anim_dt;
                if (em.y < -10.0f) { em.y = kWinH + 10.0f; em.x = std::fmod(em.x + 173.0f, kWinW); }
                if (em.x < -10.0f) em.x = kWinW + 10.0f;
                if (em.x > kWinW + 10.0f) em.x = -10.0f;
            }
            if (page_ == Page::RingDojo) {
                const std::uint64_t now_ms = GetTickCount64();
                const float dt = (dojo_last_tick_ms_ > 0 && now_ms >= dojo_last_tick_ms_)
                                     ? std::clamp(static_cast<float>(now_ms - dojo_last_tick_ms_) / 1000.0f, 0.001f, 0.05f)
                                     : 0.016f;
                dojo_last_tick_ms_ = now_ms;
                ring_dojo_.update(dt);
            } else if (page_ == Page::CardAlbum) {
                if (card_binder_flip_t_ > 0.0f) {
                    card_binder_flip_t_ = std::max(0.0f, card_binder_flip_t_ - anim_dt * 4.5f);
                }
                if (card_view_mode_ == 2 && card_duel_started_) {
                    constexpr float dt = 0.016f;
                    card_duel_.tick(dt);
                    duel_shake_ = std::max(0.0f, duel_shake_ - dt * 2.4f);
                    for (int ni = 0; ni < 5; ++ni) {
                        for (int pi = 0; pi < 2; ++pi) {
                            duel_slam_t_[ni][pi] = std::max(0.0f, duel_slam_t_[ni][pi] - dt * 3.8f);
                        }
                    }
                    const float tgt_a = -kPi * 0.5f + static_cast<float>(std::min(card_duel_.sweep_cursor, 4)) * (2.0f * kPi / 5.0f);
                    duel_sweep_visual_angle_ += (tgt_a - duel_sweep_visual_angle_) * 0.22f;
                    for (auto &sp : duel_sparks_) { sp.x += sp.vx * dt; sp.y += sp.vy * dt; sp.vy += 120.0f * dt; sp.life += dt; }
                    duel_sparks_.erase(std::remove_if(duel_sparks_.begin(), duel_sparks_.end(),
                                       [](const DuelSpark &s) { return s.life >= s.max_life; }), duel_sparks_.end());
                    for (auto &w : duel_waves_) { w.life += dt; }
                    duel_waves_.erase(std::remove_if(duel_waves_.begin(), duel_waves_.end(),
                                      [](const DuelShockwave &w) { return w.life >= w.max_life; }), duel_waves_.end());
                    for (auto &fl : duel_floats_) { fl.life += dt; }
                    duel_floats_.erase(std::remove_if(duel_floats_.begin(), duel_floats_.end(),
                                       [](const DuelFloatText &f) { return f.life >= f.max_life; }), duel_floats_.end());
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CHAR: {
        if (ra_handle_char(static_cast<wchar_t>(wp))) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (page_ == Page::SavesMedia && mc_name_edit_ != 0 && handle_memcard_name_char(static_cast<wchar_t>(wp))) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (card_packs_modal_open_ && card_packs_edit_field_ != 0) {
            std::string *target = nullptr;
            std::size_t max_len = 48;
            if (card_packs_edit_field_ == 1) { target = &cpack_name_; max_len = 48; }
            else if (card_packs_edit_field_ == 2) { target = &cpack_artist_; max_len = 36; }
            else if (card_packs_edit_field_ == 3) { target = &cpack_version_; max_len = 16; }
            if (target) {
                const wchar_t ch = static_cast<wchar_t>(wp);
                if (ch == L'\b') {
                    if (!target->empty()) target->pop_back();
                } else if (ch == L'\r' || ch == 27) {
                    card_packs_edit_field_ = 0;
                } else if (ch >= 32 && ch < 127 && target->size() < max_len) {
                    target->push_back(static_cast<char>(ch));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        if (page_ == Page::Coop && coop_edit_field_ != 0) {
            std::string *target = nullptr;
            std::size_t max_len = 48;
            if (coop_edit_field_ == 1) { target = &coop_join_input_; max_len = 40; }
            else if (coop_edit_field_ == 2) { target = &global_cfg_.coop_player_name; max_len = 24; }
            else if (coop_edit_field_ == 3) { target = &global_cfg_.coop_relay_url; max_len = 64; }
            else if (coop_edit_field_ == 4) { target = &global_cfg_.coop_campaign; max_len = 32; }
            else if (coop_edit_field_ == 5) { target = &coop_room_note_; max_len = 40; }
            else if (coop_edit_field_ == 6) { target = &coop_chat_input_; max_len = 140; }
            if (target) {
                const wchar_t ch = static_cast<wchar_t>(wp);
                if (ch == L'\b') {
                    if (!target->empty()) target->pop_back();
                } else if (ch == L'\r') {
                    if (coop_edit_field_ == 6) {
                        send_coop_lobby_chat();
                    } else {
                        if (coop_edit_field_ == 5 && coop_in_lobby_ && coop_hosting_ && coop_settings_.is_public) {
                            coop_net_.set_room_public(true, coop_room_note_);
                        }
                        coop_edit_field_ = 0;
                        persist_global_config();
                    }
                } else if (ch == 27) {
                    coop_edit_field_ = 0;
                    persist_global_config();
                } else if (ch >= 32 && ch < 127 && target->size() < max_len) {
                    target->push_back(static_cast<char>(ch));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        if (!IsZoomed(hwnd)) {
            constexpr int kBorder = 6;
            const bool on_l = pt.x < kBorder;
            const bool on_r = pt.x >= rc.right - kBorder;
            const bool on_t = pt.y < kBorder;
            const bool on_b = pt.y >= rc.bottom - kBorder;
            if (on_t && on_l) return HTTOPLEFT;
            if (on_t && on_r) return HTTOPRIGHT;
            if (on_b && on_l) return HTBOTTOMLEFT;
            if (on_b && on_r) return HTBOTTOMRIGHT;
            if (on_l) return HTLEFT;
            if (on_r) return HTRIGHT;
            if (on_t) return HTTOP;
            if (on_b) return HTBOTTOM;
        }
        const D2D1_POINT_2F d = to_logical(pt.x, pt.y);
        if (d.y < kTitlebarH && lightbox_image_.empty() && !reader_open_) {
            bool over_btn = false;
            for (const auto &h : hits_)
                if (pt_in(h.rect, d.x, d.y)) { over_btn = true; break; }
            if (!over_btn) return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        const D2D1_POINT_2F d = to_logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        mouse_pt_ = d;
        if (reader_open_ && reader_panning_) {
            reader_pan_x_ += (d.x - reader_pan_last_.x);
            reader_pan_y_ += (d.y - reader_pan_last_.y);
            reader_pan_last_ = d;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (!dragging_id_.empty()) {
            std::function<void(float)> drag_fn;
            const std::string drag_id = dragging_id_;
            const D2D1_RECT_F drag_rect = dragging_rect_;
            for (const auto &h : hits_) {
                if (h.id == drag_id && h.on_drag) {
                    drag_fn = h.on_drag;
                    break;
                }
            }
            if (drag_fn) {
                const float norm = (drag_rect.right > drag_rect.left)
                    ? (d.x - drag_rect.left) / (drag_rect.right - drag_rect.left) : 0.0f;
                const float vnorm = (drag_rect.bottom > drag_rect.top)
                    ? (d.y - drag_rect.top) / (drag_rect.bottom - drag_rect.top) : 0.0f;
                drag_fn((drag_id == "tr_scroll" || drag_id == "settings_sb") ? std::clamp(vnorm, 0.0f, 1.0f) : std::clamp(norm, 0.0f, 1.0f));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        std::string now_hov;
        for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
            if (pt_in(it->rect, d.x, d.y)) { now_hov = it->id; break; }
        }
        if (now_hov != hovered_id_) {
            hovered_id_ = now_hov;
            if (!hovered_id_.empty() && !is_non_interactive_hit_id(hovered_id_)) {
                gamepad_nav_active_ = false;
                audio_.play(SoundCue::Hover);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (nocturne::prompts::used_keyboard()) InvalidateRect(hwnd, nullptr, FALSE);
        const D2D1_POINT_2F d = to_logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        HitRegion matched;
        bool found = false;
        for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
            if (!pt_in(it->rect, d.x, d.y)) continue;
            matched = *it;
            found = true;
            break;
        }
        if (found) {
            if (matched.is_slider && matched.on_drag) {
                dragging_id_ = matched.id;
                dragging_rect_ = matched.rect;
                SetCapture(hwnd);
                const float norm = (matched.id == "tr_scroll" || matched.id == "settings_sb")
                    ? (d.y - matched.rect.top) / std::max(1.0f, matched.rect.bottom - matched.rect.top)
                    : (d.x - matched.rect.left) / std::max(1.0f, matched.rect.right - matched.rect.left);
                matched.on_drag(std::clamp(norm, 0.0f, 1.0f));
                audio_.play(SoundCue::Click);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (matched.on_click) {
                const std::uint64_t seq_before = audio_.play_seq();
                matched.on_click();
                if (audio_.play_seq() == seq_before &&
                    !is_non_interactive_hit_id(matched.id) &&
                    matched.id != "home_play" && matched.id != "home_continue" &&
                    matched.id.rfind("play_slot_", 0) != 0 &&
                    matched.id.rfind("nav_", 0) != 0 &&
                    matched.id.rfind("trilogy_card_", 0) != 0) {
                    audio_.play(SoundCue::Click);
                }
                if (page_ == Page::CardAlbum && card_view_mode_ == 2 && matched.id.rfind("duel_hand_", 0) == 0 &&
                    card_duel_selected_hand_ >= 0) {
                    card_duel_dragging_ = true;
                    SetCapture(hwnd);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        if (!found && reader_open_ && reader_zoom_idx_ > 0 && d.y > 50.0f) {
            reader_panning_ = true;
            reader_pan_last_ = d;
            SetCapture(hwnd);
            return 0;
        }
        return 0;
    }
    case WM_RBUTTONDOWN: {
        if (nocturne::prompts::used_keyboard()) InvalidateRect(hwnd, nullptr, FALSE);
        if (any_modal_open()) {
            return 0;
        }
        const D2D1_POINT_2F rpt = to_logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (page_ == Page::Links && links_subtab_ == 1) {
            for (const auto &ch : credit_tile_hits_) {
                if (pt_in(ch.rect, rpt.x, rpt.y)) {
                    credit_proof_person_ = ch.person;
                    credit_proof_scroll_ = 0.0f;
                    credit_proof_open_ = true;
                    hover_credit_active_ = false;
                    audio_.play(SoundCue::Click);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
        }
        if (pt_in(lang_flag_rect_, rpt.x, rpt.y)) {
            nocturne::i18n::reload();
            launcher_settings_open_ = false;
            lang_popup_open_ = !lang_popup_open_;
            audio_.play(SoundCue::Click);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (page_ == Page::CardAlbum && card_view_mode_ == 2 && (card_duel_selected_hand_ >= 0 || card_duel_dragging_)) {
            card_duel_selected_hand_ = -1;
            if (card_duel_dragging_) {
                card_duel_dragging_ = false;
                ReleaseCapture();
            }
            audio_.play(SoundCue::Click);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (card_duel_dragging_) {
            const D2D1_POINT_2F up = to_logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            card_duel_dragging_ = false;
            ReleaseCapture();
            if (card_duel_selected_hand_ >= 0 && card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
                for (int ni = 0; ni < card_game::kNodeCount; ++ni) {
                    if (pt_in(duel_node_rects_[ni], up.x, up.y)) {
                        if (card_duel_.play_card(0, card_duel_selected_hand_, ni)) {
                            card_duel_selected_hand_ = -1;
                        }
                        break;
                    }
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (reader_panning_) {
            reader_panning_ = false;
            ReleaseCapture();
            return 0;
        }
        if (!dragging_id_.empty()) {
            dragging_id_.clear();
            ReleaseCapture();
            flush_pending_settings_save();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        if (nocturne::prompts::used_keyboard()) InvalidateRect(hwnd, nullptr, FALSE);
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (reader_open_) {
            reader_turn_page(delta > 0 ? -1 : 1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (credit_proof_open_) {
            if (credit_proof_max_scroll_ > 1.0f) {
                credit_proof_scroll_ = std::clamp(credit_proof_scroll_ - (delta > 0 ? 54.0f : -54.0f), 0.0f, credit_proof_max_scroll_);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (mc_xfer_mode_ != 0) {
            if (mc_xfer_max_scroll_ > 1.0f) {
                mc_xfer_scroll_ = std::clamp(mc_xfer_scroll_ - (delta > 0 ? 48.0f : -48.0f), 0.0f, mc_xfer_max_scroll_);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (card_packs_modal_open_) {
            if (card_packs_max_scroll_ > 1.0f) {
                card_packs_scroll_ = std::clamp(card_packs_scroll_ - (delta > 0 ? 48.0f : -48.0f), 0.0f, card_packs_max_scroll_);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        // Allow scrolling any hovered slider directly with the mouse wheel (main Settings tab and Launcher Settings modal).
        if (lightbox_image_.empty() && !lang_popup_open_ && !bug_modal_open_ && !quick_upd_open_ &&
            dev_branch_modal_step_ <= 0 && !card_rules_open_ && !card_packs_modal_open_ && !credits_rules_open_ &&
            !credit_proof_open_ && !reader_open_ && card_inspect_id_.empty() && !kdl_subs_modal_open_) {
            for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
                if (!it->is_slider || !it->on_drag || it->id == "tr_scroll" || it->id == "settings_sb") continue;
                if (!pt_in(it->rect, mouse_pt_.x, mouse_pt_.y)) continue;
                const float scale_step = (active_game_ == GameId::Koudelka) ? (1.0f / 7.0f) : (1.0f / 11.0f);
                const float step = (it->id == "set_scale") ? scale_step
                                 : (it->id == "set_mvol" && state_.settings.volume_boost) ? 0.025f
                                 : 0.05f;
                const float next_v = std::clamp(it->slider_val + (delta > 0 ? step : -step), 0.0f, 1.0f);
                auto fn = it->on_drag;
                fn(next_v);
                audio_.play(SoundCue::Hover);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        if (any_modal_open()) {
            return 0;
        }
        if (page_ == Page::Trilogy) {
            if (media_max_scroll_ > 1.0f) {
                media_scroll_ = std::clamp(media_scroll_ - (delta > 0 ? 54.0f : -54.0f), 0.0f, media_max_scroll_);
            } else {
                const int next_idx = std::clamp(animus_selected_idx_ + (delta > 0 ? -1 : 1), 0, 3);
                if (next_idx != animus_selected_idx_) {
                    static constexpr GameId kOrder[4] = {GameId::Koudelka, GameId::ShadowHearts1, GameId::Covenant, GameId::FromTheNewWorld};
                    animus_selected_idx_ = next_idx;
                    active_game_ = kOrder[next_idx];
                    audio_.play(SoundCue::Hover);
                }
            }
        } else if (page_ == Page::Settings) {
            if (pt_in(settings_view_rect_, mouse_pt_.x, mouse_pt_.y) ||
                pt_in(settings_sb_rect_, mouse_pt_.x, mouse_pt_.y)) {
                settings_scroll_ = std::clamp(settings_scroll_ - (delta > 0 ? 48.0f : -48.0f), 0.0f, settings_max_scroll_);
            }
        } else if (page_ == Page::Trophies) {
            if (archives_subtab_ == 1) {
                media_scroll_ = std::clamp(media_scroll_ - (delta > 0 ? 64.0f : -64.0f), 0.0f, media_max_scroll_);
            } else {
                trophy_scroll_ = std::max(0, trophy_scroll_ + (delta > 0 ? -1 : 1));
            }
        } else if (page_ == Page::SavesMedia) {
            media_scroll_ = std::clamp(media_scroll_ - (delta > 0 ? 64.0f : -64.0f), 0.0f, media_max_scroll_);
        } else if (page_ == Page::Tools && tools_subtab_ == 1) {
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_ - (delta > 0 ? 60.0f : -60.0f), 0.0f, tools_mods_max_scroll_);
        } else if (page_ == Page::Library) {
            library_scroll_ = std::clamp(library_scroll_ - (delta > 0 ? 64.0f : -64.0f), 0.0f, library_max_scroll_);
        } else if (page_ == Page::Links && links_subtab_ == 1) {
            credits_scroll_ = std::clamp(credits_scroll_ - (delta > 0 ? 60.0f : -60.0f), 0.0f, credits_max_scroll_);
        } else if (page_ == Page::Links) {
            links_scroll_ = std::clamp(links_scroll_ - (delta > 0 ? 54.0f : -54.0f), 0.0f, links_max_scroll_);
        } else if (page_ == Page::CardAlbum && card_inspect_id_.empty()) {
            if (card_view_mode_ == 0) {
                card_binder_spread_ = std::clamp(card_binder_spread_ + (delta > 0 ? -1 : 1), 0, card_binder_max_spread_);
            } else if (card_view_mode_ == 1) {
                card_deck_scroll_ = std::clamp(card_deck_scroll_ - (delta > 0 ? 54.0f : -54.0f), 0.0f, card_deck_max_scroll_);
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (nocturne::prompts::used_keyboard()) InvalidateRect(hwnd, nullptr, FALSE);
        if (page_ == Page::Trophies && ra_edit_field_ != 0) {
            return 0;  // the RetroAchievements login boxes take the keys (WM_CHAR)
        }
        if (page_ == Page::SavesMedia && mc_name_edit_ != 0) {
            if (wp == VK_ESCAPE) {
                mc_name_edit_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;  // the card name box takes the keys (WM_CHAR)
        }
        if (card_packs_modal_open_ && card_packs_edit_field_ != 0) {
            if (wp == VK_ESCAPE) {
                card_packs_edit_field_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;  // Let WM_CHAR handle text input cleanly
        }
        if (page_ == Page::CardAlbum && card_inspect_id_.empty() && !card_rules_open_ && !card_packs_modal_open_) {
            if (card_view_mode_ == 0 && (wp == VK_LEFT || wp == VK_PRIOR)) {
                card_binder_spread_ = std::max(0, card_binder_spread_ - 1);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (card_view_mode_ == 0 && (wp == VK_RIGHT || wp == VK_NEXT)) {
                card_binder_spread_ = std::min(card_binder_max_spread_, card_binder_spread_ + 1);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (card_view_mode_ == 2 && wp == VK_SPACE && card_duel_started_) {
                if (card_duel_.phase == card_game::DuelPhase::Mulligan) {
                    card_duel_.confirm_mulligan();
                    audio_.play(SoundCue::PageTurn);
                } else if (card_duel_.phase == card_game::DuelPhase::LiveRing) {
                    card_duel_.trigger_live_ring_press();
                } else if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
                    card_duel_selected_hand_ = -1;
                    card_duel_.end_player_deploy();
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        if (reader_open_) {
            const int dir_left  = reader_rtl_ ? +1 : -1;
            const int dir_right = reader_rtl_ ? -1 : +1;
            if (wp == VK_ESCAPE) {
                close_library_reader();
            } else if (wp == VK_LEFT || wp == 'A') {
                reader_turn_page(dir_left);
            } else if (wp == VK_RIGHT || wp == 'D' || wp == VK_SPACE) {
                reader_turn_page(dir_right);
            } else if (wp == VK_PRIOR) {
                reader_turn_page(-1);
            } else if (wp == VK_NEXT) {
                reader_turn_page(+1);
            } else if (wp == VK_HOME) {
                reader_turn_page(-999999);
            } else if (wp == VK_END) {
                reader_turn_page(+999999);
            } else if (wp == VK_OEM_PLUS || wp == VK_ADD) {
                reader_zoom_idx_ = std::min(3, reader_zoom_idx_ + 1);
                reader_pan_x_ = reader_pan_y_ = 0.0f;
            } else if (wp == VK_OEM_MINUS || wp == VK_SUBTRACT) {
                reader_zoom_idx_ = std::max(0, reader_zoom_idx_ - 1);
                if (reader_zoom_idx_ == 0) reader_pan_x_ = reader_pan_y_ = 0.0f;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (page_ == Page::Coop && coop_edit_field_ != 0) {
            if (wp == VK_ESCAPE) {
                coop_edit_field_ = 0;
                persist_global_config();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;  // Let WM_CHAR handle typing (Enter, Space, letters, Backspace) without triggering navigation
        }
        if (page_ == Page::RingDojo && (wp == VK_SPACE || wp == VK_RETURN)) {
            trigger_ring_dojo_press();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (dev_branch_modal_step_ > 0) {
                dev_branch_modal_step_ = 0;
                dev_branch_pending_.clear();
            } else {
                gamepad_back();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_UP) {
            gamepad_navigate(0, -1);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_DOWN) {
            gamepad_navigate(0, +1);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_LEFT) {
            gamepad_navigate(-1, 0);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_RIGHT) {
            gamepad_navigate(+1, 0);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_RETURN || wp == VK_SPACE) {
            gamepad_activate();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == VK_TAB) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            gamepad_switch_page(shift ? -1 : +1);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case kWmAutoUpdate:
        on_auto_update_message(wp);
        return 0;
    case kWmGameExited: {
        game_running_ = false;
        if (game_launch_time_sec_ > 0.0) {
            const double now_sec = static_cast<double>(GetTickCount64()) / 1000.0;
            if (now_sec > game_launch_time_sec_) {
                record_playtime_session(state_.paths, now_sec - game_launch_time_sec_, game_launched_coop_);
            }
            game_launched_coop_ = false;
            game_launch_time_sec_ = 0.0;
        }
        clear_bitmap_caches();
        refresh_all(state_);
        if (state_.settings.experimental_beta != global_cfg_.experimental_beta) {
            global_cfg_.experimental_beta = state_.settings.experimental_beta;
            persist_global_config();
        }
        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
        audio_.set_enabled(global_cfg_.chimes);
        audio_.set_volume(state_.settings.chime_volume);
        const DWORD exit_code = static_cast<DWORD>(wp);
        if (exit_code == kGameExitCodeExitAll) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (exit_code == kGameExitCodeRestart) {
            launch_game(-1);
            return 0;
        }
        ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        if (!state_.trophies.empty()) {
            show_toast(nocturne::i18n::tr_fmt("launcher.ra.welcome_back", "Welcome back!  {0} / {1} achievements unlocked",
                                              {std::to_string(state_.trophies_unlocked), std::to_string(state_.trophies.size())}));
        } else {
            show_toast(nocturne::i18n::tr_fmt("launcher.toast.welcome_back", "Welcome back to {0}", {game_profile(active_game_).full_title}));
        }
        start_anim_timer();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_ACTIVATE:
        // Back from a mod tool window (Mods list, or Koudelka's extras import on either maintenance panel).
        if (LOWORD(wp) != WA_INACTIVE &&
            ((page_ == Page::Tools && tools_subtab_ == 1) ||
             (active_game_ == GameId::Koudelka && (page_ == Page::Tools || page_ == Page::Settings)))) {
            load_mods(state_);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_DESTROY:
        flush_pending_settings_save();
        apply_auto_update_on_close();
        stop_anim_timer();
        release_device_resources();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int LauncherApp::run(HINSTANCE hinst, int show_cmd) {
    if (!init_factories()) return 1;

    // Auto-open the native Setup Walkthrough on first interactive launch when 0 games are installed yet
    if (page_ == Page::Trilogy && !npc_duel_mode_) {
        bool any_installed = false;
        for (const auto &s : trilogy_summaries_) {
            if (s.ready_to_play) { any_installed = true; break; }
        }
        if (!any_installed) {
            open_setup_wizard(-1);
        }
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc_static;
    wc.hInstance = hinst;
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(1));
    wc.hIconSm = LoadIconW(hinst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    wc.lpszClassName = L"ShadowHeartsNocturneLauncherWnd";
    RegisterClassExW(&wc);

    // Create window, then size & center accurately for the active monitor's DPI and work area
    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, wc.lpszClassName, L"Shadow Hearts: Nocturne",
        WS_POPUP | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME | WS_SYSMENU | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, static_cast<int>(kWinW), static_cast<int>(kWinH),
        nullptr, nullptr, hinst, this);
    if (!hwnd) return 1;

    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY)) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
    }
    const float dpi_scale = static_cast<float>(window_dpi(hwnd)) / 96.0f;
    const float work_w = static_cast<float>(std::max<LONG>(640, work.right - work.left));
    const float work_h = static_cast<float>(std::max<LONG>(480, work.bottom - work.top));
    const float fit_scale = std::min({dpi_scale, (work_w * 0.94f) / kWinW, (work_h * 0.94f) / kWinH});
    const int win_w = static_cast<int>(kWinW * fit_scale + 0.5f);
    const int win_h = static_cast<int>(kWinH * fit_scale + 0.5f);
    const int pos_x = work.left + std::max(0, static_cast<int>(work_w - static_cast<float>(win_w)) / 2);
    const int pos_y = work.top + std::max(0, static_cast<int>(work_h - static_cast<float>(win_h)) / 2);
    SetWindowPos(hwnd, nullptr, pos_x, pos_y, win_w, win_h, SWP_NOZORDER | SWP_NOACTIVATE);

    // Enable Windows 11 native rounded corners + subtle shadow
    const DWORD corner_pref = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_pref, sizeof(corner_pref));
    const MARGINS shadow{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);

    // Never allow an inherited SW_HIDE (e.g., from a hidden updater helper) to start the GUI invisible.
    int eff_show = (show_cmd == SW_HIDE) ? SW_SHOWNORMAL : show_cmd;
    if (global_cfg_.launcher_maximized && (eff_show == SW_SHOWNORMAL || eff_show == SW_SHOWDEFAULT)) {
        eff_show = SW_SHOWMAXIMIZED;
    }
    ShowWindow(hwnd, eff_show);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);
    (void)nocturne::build_stamp::embedded_marker();
    {
        const auto hud_info = nocturne::build_stamp::compute_hud_build_info(state_.paths.root_dir);
        build_header_badge_ = hud_info.compact_tag;
        build_audit_mismatch_ = hud_info.mismatch;
    }
    start_anim_timer();
    show_auto_update_result();
    start_update_check();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

}  // namespace launcher
