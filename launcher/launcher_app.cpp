#include "launcher_app.hpp"
#include "../host/i18n.hpp"

#include <algorithm>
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
constexpr float kWinW = 1220.0f;
constexpr float kWinH = 740.0f;
constexpr float kTitlebarH = 44.0f;
constexpr float kSidebarW = 216.0f;
constexpr float kPi = 3.14159265358979323846f;

#ifdef _WIN32
// Dynamic XInput + WinMM DualShock 4 / DualSense / DirectInput poller (zero extra link dependencies)
struct XInputGamepadRaw {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};
struct XInputStateRaw {
    DWORD dwPacketNumber;
    XInputGamepadRaw Gamepad;
};
using XInputGetStateFn = DWORD(WINAPI *)(DWORD, XInputStateRaw *);

XInputGetStateFn resolve_xinput_get_state() {
    static bool tried = false;
    static XInputGetStateFn fn = nullptr;
    if (!tried) {
        tried = true;
        for (const wchar_t *dll : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
            if (HMODULE mod = LoadLibraryW(dll)) {
                fn = reinterpret_cast<XInputGetStateFn>(GetProcAddress(mod, "XInputGetState"));
                if (fn) break;
            }
        }
    }
    return fn;
}

enum GpBit : std::uint32_t {
    GP_UP    = 1u << 0,
    GP_DOWN  = 1u << 1,
    GP_LEFT  = 1u << 2,
    GP_RIGHT = 1u << 3,
    GP_A     = 1u << 4,  // Cross on PlayStation
    GP_B     = 1u << 5,  // Circle on PlayStation
    GP_Y     = 1u << 6,  // Triangle on PlayStation
    GP_LB    = 1u << 7,  // L1
    GP_RB    = 1u << 8,  // R1
    GP_START = 1u << 9,  // Options
    GP_X     = 1u << 10, // Square on PlayStation
};

struct GamepadSample {
    bool connected = false;
    bool is_sony = false;
    std::uint32_t mask = 0;
};

GamepadSample sample_system_gamepad() {
    GamepadSample out;
    // 1. Prefer XInput (Xbox, XInput adapters, Steam Input, DS4Windows)
    if (XInputGetStateFn get_state = resolve_xinput_get_state()) {
        for (DWORD idx = 0; idx < 4; ++idx) {
            XInputStateRaw st{};
            if (get_state(idx, &st) == ERROR_SUCCESS) {
                out.connected = true;
                out.is_sony = false;
                const WORD b = st.Gamepad.wButtons;
                if ((b & 0x0001u) || st.Gamepad.sThumbLY > 16000) out.mask |= GP_UP;
                if ((b & 0x0002u) || st.Gamepad.sThumbLY < -16000) out.mask |= GP_DOWN;
                if ((b & 0x0004u) || st.Gamepad.sThumbLX < -16000) out.mask |= GP_LEFT;
                if ((b & 0x0008u) || st.Gamepad.sThumbLX > 16000) out.mask |= GP_RIGHT;
                if (b & 0x1000u) out.mask |= GP_A;
                if (b & 0x2000u) out.mask |= GP_B;
                if (b & 0x4000u) out.mask |= GP_X;
                if (b & 0x8000u) out.mask |= GP_Y;
                if (b & 0x0100u) out.mask |= GP_LB;
                if (b & 0x0200u) out.mask |= GP_RB;
                if (b & 0x0010u) out.mask |= GP_START;
                return out;
            }
        }
    }
    // 2. Native WinMM HID fallback across all 16 slots (PS5 DualSense, DS4, Switch Pro, DirectInput gamepads)
    for (UINT id = 0; id < 16; ++id) {
        JOYINFOEX ji{};
        ji.dwSize = sizeof(ji);
        ji.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(id, &ji) == JOYERR_NOERROR) {
            out.connected = true;
            JOYCAPSW caps{};
            if (joyGetDevCapsW(id, &caps, sizeof(caps)) == JOYERR_NOERROR) {
                out.is_sony = (caps.wMid == 0x054Cu);  // Sony Interactive Entertainment (DS4 / DualSense)
            }
            // POV hat (hundredths of a degree; 65535 = centered)
            if (ji.dwPOV != 65535u && ji.dwPOV <= 36000u) {
                if (ji.dwPOV <= 4500u || ji.dwPOV >= 31500u) out.mask |= GP_UP;
                if (ji.dwPOV >= 4500u && ji.dwPOV <= 13500u) out.mask |= GP_RIGHT;
                if (ji.dwPOV >= 13500u && ji.dwPOV <= 22500u) out.mask |= GP_DOWN;
                if (ji.dwPOV >= 22500u && ji.dwPOV <= 31500u) out.mask |= GP_LEFT;
            }
            // Left stick (0..65535, center ~32768)
            if (ji.dwYpos < 18000u) out.mask |= GP_UP;
            if (ji.dwYpos > 47500u) out.mask |= GP_DOWN;
            if (ji.dwXpos < 18000u) out.mask |= GP_LEFT;
            if (ji.dwXpos > 47500u) out.mask |= GP_RIGHT;

            const DWORD btn = ji.dwButtons;
            if (out.is_sony) {
                // DS4/DualSense Windows HID: bit0=Square, bit1=Cross, bit2=Circle, bit3=Triangle, bit4=L1, bit5=R1, bit9=Options
                if (btn & (1u << 0)) out.mask |= GP_X;
                if (btn & (1u << 1)) out.mask |= GP_A;
                if (btn & (1u << 2)) out.mask |= GP_B;
                if (btn & (1u << 3)) out.mask |= GP_Y;
                if (btn & (1u << 4)) out.mask |= GP_LB;
                if (btn & (1u << 5)) out.mask |= GP_RB;
                if (btn & (1u << 9)) out.mask |= GP_START;
            } else {
                // Standard DirectInput pad: bit0=A, bit1=B, bit2=X, bit3=Y, bit4=LB, bit5=RB, bit7=Start
                if (btn & (1u << 0)) out.mask |= GP_A;
                if (btn & (1u << 1)) out.mask |= GP_B;
                if (btn & (1u << 2)) out.mask |= GP_X;
                if (btn & (1u << 3)) out.mask |= GP_Y;
                if (btn & (1u << 4)) out.mask |= GP_LB;
                if (btn & (1u << 5)) out.mask |= GP_RB;
                if (btn & (1u << 7)) out.mask |= GP_START;
            }
            return out;
        }
    }
    return out;
}
#endif

std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

D2D1_COLOR_F col_rgba(int r, int g, int b, float a = 1.0f) {
    return D2D1::ColorF(static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                        static_cast<float>(b) / 255.0f, std::clamp(a, 0.0f, 1.0f));
}

D2D1_COLOR_F from_u32(std::uint32_t c, float alpha_mul = 1.0f) {
    return D2D1::ColorF(static_cast<float>(c & 255u) / 255.0f,
                        static_cast<float>((c >> 8) & 255u) / 255.0f,
                        static_cast<float>((c >> 16) & 255u) / 255.0f,
                        std::clamp((static_cast<float>((c >> 24) & 255u) / 255.0f) * alpha_mul, 0.0f, 1.0f));
}

D2D1_COLOR_F with_a(D2D1_COLOR_F c, float a) {
    c.a = std::clamp(a, 0.0f, 1.0f);
    return c;
}

D2D1_COLOR_F lerp_col(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                        a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}

bool pt_in(D2D1_RECT_F r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

void draw_arc_band(ID2D1Factory *factory, ID2D1RenderTarget *rt, float cx, float cy,
                   float r_inner, float r_outer, float a0, float a1, D2D1_COLOR_F col) {
    ID2D1PathGeometry *geo = nullptr;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return;
    ID2D1GeometrySink *sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink)) && sink) {
        const D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * r_outer, cy + std::sin(a0) * r_outer);
        const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a1) * r_outer, cy + std::sin(a1) * r_outer);
        const D2D1_POINT_2F p2 = D2D1::Point2F(cx + std::cos(a1) * r_inner, cy + std::sin(a1) * r_inner);
        const D2D1_POINT_2F p3 = D2D1::Point2F(cx + std::cos(a0) * r_inner, cy + std::sin(a0) * r_inner);
        const D2D1_ARC_SIZE arc_sz = (std::fabs(a1 - a0) > kPi) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(p1, D2D1::SizeF(r_outer, r_outer), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, arc_sz));
        sink->AddLine(p2);
        sink->AddArc(D2D1::ArcSegment(p3, D2D1::SizeF(r_inner, r_inner), 0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, arc_sz));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();

        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col, &br)) && br) {
            rt->FillGeometry(geo, br);
            br->Release();
        }
    }
    geo->Release();
}

void fill_hgrad_rounded(ID2D1RenderTarget *rt, D2D1_ROUNDED_RECT rr, D2D1_COLOR_F c0, D2D1_COLOR_F c1) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, c0}, {1.0f, c1}};
    ID2D1GradientStopCollection *gsc = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc)) && gsc) {
        ID2D1LinearGradientBrush *br = nullptr;
        const auto props = D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(rr.rect.left, rr.rect.top), D2D1::Point2F(rr.rect.right, rr.rect.bottom));
        if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &br)) && br) {
            rt->FillRoundedRectangle(rr, br);
            br->Release();
        }
        gsc->Release();
    }
}

void fill_radial_glow(ID2D1RenderTarget *rt, float cx, float cy, float rx, float ry, D2D1_COLOR_F center, D2D1_COLOR_F edge) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, center}, {1.0f, edge}};
    ID2D1GradientStopCollection *gsc = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc)) && gsc) {
        ID2D1RadialGradientBrush *br = nullptr;
        const auto props = D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rx, ry);
        if (SUCCEEDED(rt->CreateRadialGradientBrush(props, gsc, &br)) && br) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), br);
            br->Release();
        }
        gsc->Release();
    }
}

}  // namespace

LauncherApp::LauncherApp(const std::filesystem::path &root_dir) {
    state_.paths.root_dir = root_dir;
    global_cfg_ = load_global_config(root_dir);
    nocturne::i18n::init(root_dir, global_cfg_.ui_language);
    active_game_ = global_cfg_.last_game;
    state_.game_id = active_game_;
    trilogy_summaries_ = load_trilogy_summaries(root_dir);
    refresh_all(state_);
    card_collection_.load(cards::Collection::default_path_for_root(root_dir));
    audio_.set_enabled(global_cfg_.chimes);
    audio_.set_volume(state_.settings.chime_volume);
    page_ = global_cfg_.auto_enter_last_game ? Page::Home : Page::Trilogy;
    init_embers();

    // RetroAchievements (Softcore) client initialization + silent token auto-login if configured
    ra_username_input_ = global_cfg_.ra_username;
    if (ra_client_.init({}, root_dir / "cache" / "ra_badges")) {
        const std::string tok = ra::unprotect_token(global_cfg_.ra_token_protected);
        if (!global_cfg_.ra_username.empty() && !tok.empty()) {
            ra_token_persisted_ = true;
            ra_client_.login_with_token(global_cfg_.ra_username, tok);
        }
    }
}

LauncherApp::~LauncherApp() {
    ra_client_.shutdown();
    if (update_thread_.joinable()) {
        update_thread_.join();
    }
    if (catalog_thread_.joinable()) {
        catalog_thread_.join();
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
    if (solid_brush_) {
        solid_brush_->Release();
        solid_brush_ = nullptr;
    }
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
    const bool changed = (active_game_ != id || state_.game_id != id);
    active_game_ = id;
    state_.game_id = id;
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
        ra_scroll_ = 0;
        ra_edit_field_ = 0;
        ra_loaded_hash_.clear();
        ra_badges_prefetched_ = false;
        saves_subtab_ = 0;
        tools_subtab_ = 0;
        armed_delete_slot_ = -1;
        sync_ra_for_active_game(true);
    }
    if (global_cfg_.last_game != id) {
        global_cfg_.last_game = id;
        save_global_config(state_.paths.root_dir, global_cfg_);
    }
    if (enter_hub) {
        page_ = Page::Home;
        focused_id_ = "home_play";
    }
}

void LauncherApp::return_to_trilogy() {
    trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
    page_ = Page::Trilogy;
    armed_delete_slot_ = -1;
    focused_id_ = "trilogy_card_" + std::to_string(static_cast<int>(active_game_));
}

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
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapScaler *scaler = nullptr;
    IWICFormatConverter *conv = nullptr;
    if (SUCCEEDED(wic_factory_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                          WICDecodeMetadataCacheOnDemand, &dec)) && dec) {
        if (SUCCEEDED(dec->GetFrame(0, &frame)) && frame) {
            UINT sw = 0, sh = 0;
            if (SUCCEEDED(frame->GetSize(&sw, &sh)) && sw > 0 && sh > 0) {
                // Convert pixel format to 32bppPBGRA FIRST (grayscale/indexed/CMYK manga scans fail Fant scaling before conversion!)
                if (SUCCEEDED(wic_factory_->CreateFormatConverter(&conv)) && conv &&
                    SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                               WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                    const double sc = std::min({1.0, static_cast<double>(max_w) / sw, static_cast<double>(max_h) / sh});
                    const UINT dw = std::max<UINT>(1u, static_cast<UINT>(sw * sc + 0.5));
                    const UINT dh = std::max<UINT>(1u, static_cast<UINT>(sh * sc + 0.5));
                    if (dw < sw || dh < sh) {
                        if (SUCCEEDED(wic_factory_->CreateBitmapScaler(&scaler)) && scaler &&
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
    }
    if (conv) conv->Release();
    if (scaler) scaler->Release();
    if (frame) frame->Release();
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

void LauncherApp::draw_button(ID2D1RenderTarget *rt, const std::string &id, D2D1_RECT_F rect, const std::string &label,
                              D2D1_COLOR_F bg, D2D1_COLOR_F border, D2D1_COLOR_F text_col, bool primary,
                              std::function<void()> on_click) {
    const bool hov = (hovered_id_ == id);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, 8.0f, 8.0f);
    const D2D1_COLOR_F c0 = hov ? lerp_col(bg, col_rgba(255, 240, 200, bg.a), primary ? 0.18f : 0.12f) : bg;
    const D2D1_COLOR_F c1 = lerp_col(c0, col_rgba(8, 6, 14, c0.a), 0.25f);
    fill_hgrad_rounded(rt, rr, c0, c1);
    ID2D1SolidColorBrush *bbr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? lerp_col(border, col_rgba(255, 246, 210), 0.45f) : border, &bbr)) && bbr) {
        rt->DrawRoundedRectangle(rr, bbr, primary ? (hov ? 2.2f : 1.6f) : (hov ? 1.5f : 1.0f));
        bbr->Release();
    }
    draw_text(rt, label, primary ? fmt_play_ : fmt_body_, rect, text_col,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    push_hit({id, rect, std::move(on_click), nullptr, false});
}

void LauncherApp::draw_toggle_row(ID2D1RenderTarget *rt, const std::string &id, float x, float y, float w,
                                  const std::string &label, const std::string &sub, bool value, const Palette &pal,
                                  std::function<void(bool)> on_change) {
    const float h = 44.0f;
    const D2D1_RECT_F row{x, y, x + w, y + h};
    const bool hov = (hovered_id_ == id);
    ID2D1SolidColorBrush *br = nullptr;
    if (hov && SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.08f), &br)) && br) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8.0f, 8.0f), br);
        br->Release();
    }
    draw_text(rt, label, fmt_body_, D2D1::RectF(x + 10.0f, y + 4.0f, x + w - 70.0f, y + 24.0f), pal.text);
    draw_text(rt, sub, fmt_small_, D2D1::RectF(x + 10.0f, y + 22.0f, x + w - 70.0f, y + 40.0f), pal.text_dim);

    const float sw = 44.0f, sh = 22.0f;
    const D2D1_RECT_F track{x + w - sw - 10.0f, y + (h - sh) * 0.5f, x + w - 10.0f, y + (h + sh) * 0.5f};
    const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(track, sh * 0.5f, sh * 0.5f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(value ? with_a(pal.accent, 0.85f) : col_rgba(40, 44, 64, 0.9f), &br)) && br) {
        rt->FillRoundedRectangle(trr, br);
        br->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(value ? pal.border_hi : pal.border, &br)) && br) {
        rt->DrawRoundedRectangle(trr, br, 1.0f);
        br->Release();
    }
    const float knob_x = value ? (track.right - sh * 0.5f) : (track.left + sh * 0.5f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(value ? col_rgba(18, 14, 10) : col_rgba(204, 210, 226), &br)) && br) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knob_x, (track.top + track.bottom) * 0.5f), 7.5f, 7.5f), br);
        br->Release();
    }
    push_hit({id, row, [on_change, value]() { on_change(!value); }, nullptr, false});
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
    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(26, 28, 44, 0.95f), &br)) && br) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(track, 3.5f, 3.5f), br);
        br->Release();
    }
    const float fill_x = track.left + (track.right - track.left) * clamped;
    if (fill_x > track.left + 2.0f) {
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(track.left, track.top, fill_x, track.bottom), 3.5f, 3.5f),
                           pal.accent_crimson, pal.accent);
    }
    const bool active = (hovered_id_ == id || dragging_id_ == id);
    if (SUCCEEDED(rt->CreateSolidColorBrush(active ? col_rgba(255, 246, 210) : pal.accent, &br)) && br) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fill_x, (track.top + track.bottom) * 0.5f), active ? 7.5f : 6.0f, active ? 7.5f : 6.0f), br);
        br->Release();
    }
    const D2D1_RECT_F hit{track.left - 4.0f, y + 18.0f, track.right + 4.0f, y + h};
    push_hit({id, hit, nullptr, std::move(on_change), true, clamped});
}

void LauncherApp::draw_segmented_row(ID2D1RenderTarget *rt, const std::string &id_prefix, float x, float y, float w,
                                     const std::string &label, const std::vector<std::string> &opts, int active_idx,
                                     const Palette &pal, std::function<void(int)> on_change) {
    draw_text(rt, label, fmt_body_, D2D1::RectF(x + 10.0f, y + 2.0f, x + w - 10.0f, y + 20.0f), pal.text);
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
        } else {
            ID2D1SolidColorBrush *br = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.card_hover : col_rgba(22, 24, 38, 0.9f), &br)) && br) {
                rt->FillRoundedRectangle(rr, br);
                br->Release();
            }
        }
        ID2D1SolidColorBrush *bbr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(sel ? pal.border_hi : pal.border, &bbr)) && bbr) {
            rt->DrawRoundedRectangle(rr, bbr, sel ? 1.4f : 1.0f);
            bbr->Release();
        }
        draw_text(rt, opts[static_cast<std::size_t>(i)], fmt_small_, pr, sel ? col_rgba(255, 252, 244) : pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        push_hit({pid, pr, [on_change, i]() { on_change(i); }, nullptr, false});
    }
}

void LauncherApp::draw_medallion_d2d(ID2D1RenderTarget *rt, float cx, float cy, float r, int tier_index,
                                     D2D1_COLOR_F gl, D2D1_COLOR_F gr, D2D1_COLOR_F bdr, D2D1_COLOR_F acc,
                                     bool unlocked, bool masked) {
    if (unlocked) fill_radial_glow(rt, cx, cy, r * 1.25f, r * 1.25f, with_a(acc, 0.30f), with_a(acc, 0.0f));
    ID2D1SolidColorBrush *br = nullptr;
    const D2D1_COLOR_F core = unlocked ? lerp_col(gl, gr, 0.4f) : col_rgba(18, 20, 32, 0.95f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(core, &br)) && br) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), br);
        br->Release();
    }
    const D2D1_COLOR_F ring_c = unlocked ? bdr : with_a(bdr, 0.38f);
    const D2D1_COLOR_F emb_c = unlocked ? acc : col_rgba(130, 138, 158, 0.65f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(ring_c, &br)) && br) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - 1.5f, r - 1.5f), br, std::max(1.5f, r * 0.08f));
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.80f, r * 0.80f), br, 1.0f);
        br->Release();
    }
    if (!SUCCEEDED(rt->CreateSolidColorBrush(emb_c, &br)) || !br) return;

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
    br->Release();
}

void LauncherApp::render_judgment_ring(ID2D1RenderTarget *rt, float cx, float cy, float radius, float alpha, const Palette &pal) {
    if (!d2d_factory_ || alpha <= 0.01f) return;
    fill_radial_glow(rt, cx, cy, radius * 1.35f, radius * 1.35f, with_a(pal.accent_crimson, 0.22f * alpha), with_a(pal.accent_crimson, 0.0f));
    fill_radial_glow(rt, cx, cy, radius * 0.72f, radius * 0.72f, with_a(pal.accent, 0.14f * alpha), with_a(pal.accent, 0.0f));

    ID2D1SolidColorBrush *brass = nullptr;
    rt->CreateSolidColorBrush(with_a(pal.accent, 0.42f * alpha), &brass);
    if (brass) {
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
        brass->Release();
    }

    // Glowing Crimson Hit Zones + Radiant Golden Perfect Strike Zones
    const float zone_off = time_sec_ * 0.06f;
    const float r_in = radius * 0.58f, r_out = radius * 0.80f;
    struct Zone { float a0, a1, p0, p1; };
    const Zone zones[3] = {
        {-0.85f, -0.10f, -0.22f, -0.10f},
        {1.15f, 1.85f, 1.73f, 1.85f},
        {3.25f, 3.88f, 3.76f, 3.88f},
    };
    for (const Zone &z : zones) {
        draw_arc_band(d2d_factory_, rt, cx, cy, r_in, r_out, z.a0 + zone_off, z.a1 + zone_off, with_a(pal.accent_crimson, 0.42f * alpha));
        draw_arc_band(d2d_factory_, rt, cx, cy, r_in, r_out, z.p0 + zone_off, z.p1 + zone_off, with_a(pal.accent, 0.72f * alpha));
    }

    // Sweeping luminous Judgment Ring needle!
    const float needle = time_sec_ * 0.65f - 0.6f;
    draw_arc_band(d2d_factory_, rt, cx, cy, radius * 0.16f, radius * 0.84f, needle - 0.24f, needle, with_a(pal.accent, 0.16f * alpha));
    ID2D1SolidColorBrush *nbr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(col_rgba(255, 250, 232), 0.88f * alpha), &nbr)) && nbr) {
        rt->DrawLine(D2D1::Point2F(cx - std::cos(needle) * radius * 0.12f, cy - std::sin(needle) * radius * 0.12f),
                     D2D1::Point2F(cx + std::cos(needle) * radius * 0.94f, cy + std::sin(needle) * radius * 0.94f), nbr, 2.4f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius * 0.065f, radius * 0.065f), nbr);
        nbr->Release();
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

    // Subtle drifting soul embers
    ID2D1SolidColorBrush *ebr = nullptr;
    for (const Ember &em : embers_) {
        const float pulse = 0.65f + 0.35f * std::sin(time_sec_ * 2.1f + em.phase);
        const D2D1_COLOR_F ec = lerp_col(pal.accent, pal.accent_crimson, 0.35f + 0.35f * std::sin(em.phase));
        const float em_mul = (page_ == Page::Home || page_ == Page::Trilogy) ? 0.9f : 0.45f;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(ec, em.alpha * pulse * em_mul), &ebr)) && ebr) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(em.x, em.y), em.radius, em.radius), ebr);
            ebr->Release();
        }
    }
}

void LauncherApp::render_titlebar(ID2D1RenderTarget *rt, float w, const Palette &pal) {
    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 8, 18, 0.88f), &br)) && br) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, kTitlebarH), br);
        br->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &br)) && br) {
        rt->DrawLine(D2D1::Point2F(0, kTitlebarH), D2D1::Point2F(w, kTitlebarH), br, 1.0f);
        br->Release();
    }

    // Mini Judgment Ring emblem + brand title on left
    draw_medallion_d2d(rt, 24.0f, kTitlebarH * 0.5f, 11.0f, 4, pal.bg_top, pal.accent_crimson, pal.accent, pal.accent, true, false);
    draw_text(rt, "SHADOW HEARTS: NOCTURNE", fmt_card_title_, D2D1::RectF(44.0f, 0.0f, 302.0f, kTitlebarH),
              pal.accent, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const std::string tb_sub = (page_ == Page::Trilogy)
        ? std::string("•  Quadrilogy Collection  •  Native PC Ports")
        : (std::string("•  ") + game_profile(active_game_).full_title + "  •  " + game_profile(active_game_).serials);
    draw_text(rt, tb_sub, fmt_small_, D2D1::RectF(308.0f, 1.0f, 700.0f, kTitlebarH),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Top-right quick controls: [Theme (in hub)] [Chimes On/Off] [—] [×]
    float rx = w - 12.0f;
    const auto win_btn = [&](const std::string &id, float bw, const std::string &lbl, bool danger, std::function<void()> fn) {
        rx -= bw;
        const D2D1_RECT_F r{rx, 8.0f, rx + bw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == id);
        const D2D1_COLOR_F bg = hov ? (danger ? col_rgba(186, 36, 54, 0.92f) : pal.card_hover) : col_rgba(24, 22, 38, 0.65f);
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.border_hi : with_a(pal.border, 0.45f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b, 1.0f);
            b->Release();
        }
        draw_text(rt, lbl, fmt_small_, r, hov ? col_rgba(255, 252, 245) : pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({id, r, std::move(fn), nullptr, false});
        rx -= 8.0f;
    };

    win_btn("tb_close", 34.0f, "X", true, [this]() {
        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    });
    // Maximize / Restore button with crisp vector square / dual-pane icon
    {
        rx -= 34.0f;
        const D2D1_RECT_F r{rx, 8.0f, rx + 34.0f, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_max");
        const bool is_max = (hwnd_ && IsZoomed(hwnd_));
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.card_hover : col_rgba(24, 22, 38, 0.65f), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.border_hi : with_a(pal.border, 0.45f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), b, 1.0f);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? col_rgba(255, 252, 245) : pal.text_dim, &b)) && b) {
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            if (!is_max) {
                rt->DrawRectangle(D2D1::RectF(cx - 5.0f, cy - 4.5f, cx + 5.0f, cy + 4.5f), b, 1.35f);
            } else {
                // Overlapping restore squares
                rt->DrawRectangle(D2D1::RectF(cx - 5.5f, cy - 2.5f, cx + 2.5f, cy + 5.0f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx - 2.5f, cy - 5.0f), D2D1::Point2F(cx + 5.5f, cy - 5.0f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx + 5.5f, cy - 5.0f), D2D1::Point2F(cx + 5.5f, cy + 2.5f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx - 2.5f, cy - 5.0f), D2D1::Point2F(cx - 2.5f, cy - 2.5f), b, 1.25f);
                rt->DrawLine(D2D1::Point2F(cx + 2.5f, cy + 2.5f), D2D1::Point2F(cx + 5.5f, cy + 2.5f), b, 1.25f);
            }
            b->Release();
        }
        hits_.push_back({"tb_max", r, [this]() {
            if (hwnd_) ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
        }, nullptr, false});
        rx -= 8.0f;
    }
    win_btn("tb_min", 34.0f, "-", false, [this]() {
        if (hwnd_) ShowWindow(hwnd_, SW_MINIMIZE);
    });
    win_btn("tb_chime", 104.0f,
            global_cfg_.chimes ? nocturne::i18n::tr("launcher.chimes_on", "Chimes: ON")
                               : nocturne::i18n::tr("launcher.chimes_off", "Chimes: OFF"),
            false, [this]() {
        global_cfg_.chimes = !global_cfg_.chimes;
        state_.settings.launcher_chimes = global_cfg_.chimes;
        audio_.set_enabled(global_cfg_.chimes);
        save_global_config(state_.paths.root_dir, global_cfg_);
        if (page_ != Page::Trilogy) persist_settings();
        show_toast(global_cfg_.chimes
            ? nocturne::i18n::tr("launcher.chimes_enabled_toast", "Launcher chimes enabled")
            : nocturne::i18n::tr("launcher.chimes_muted_toast", "Launcher chimes muted"));
    });
    // UI Language switcher (left-click cycles discovered assets/lang/*.json; adjacent folder button opens assets/lang/)
    {
        win_btn("tb_lang_dir", 32.0f, "...", false, []() {
            const auto ldir = nocturne::i18n::lang_dir();
            std::error_code ec;
            std::filesystem::create_directories(ldir, ec);
            ShellExecuteW(nullptr, L"open", ldir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
        const std::string lang_lbl = nocturne::i18n::tr_fmt(
            "launcher.lang_prefix", "Lang: {0}", {nocturne::i18n::active_native_name()});
        win_btn("tb_lang", 128.0f, lang_lbl, false, [this]() {
            nocturne::i18n::reload();
            const auto langs = nocturne::i18n::available_languages();
            if (!langs.empty()) {
                const std::string cur = nocturne::i18n::active_code();
                std::size_t idx = 0;
                for (std::size_t i = 0; i < langs.size(); ++i) {
                    if (langs[i].code == cur) { idx = (i + 1) % langs.size(); break; }
                }
                global_cfg_.ui_language = langs[idx].code;
                nocturne::i18n::set_language(global_cfg_.ui_language);
                save_global_config(state_.paths.root_dir, global_cfg_);
                show_toast(nocturne::i18n::tr_fmt("launcher.lang_changed_toast", "Language: {0}",
                                                  {nocturne::i18n::active_native_name()}));
            }
        });
    }
    if (page_ != Page::Trilogy) {
        const std::string theme_lbl = nocturne::i18n::tr_fmt(
            "launcher.theme_prefix", "Theme: {0}", {achievements::catalog_toast_theme_name(state_.settings.toast_theme)});
        win_btn("tb_theme", 168.0f, theme_lbl, false, [this]() {
            state_.settings.toast_theme = (state_.settings.toast_theme + 1) % static_cast<int>(achievements::ToastTheme::Count);
            persist_settings(nocturne::i18n::tr_fmt(
                "launcher.theme_prefix", "Theme: {0}", {achievements::catalog_toast_theme_name(state_.settings.toast_theme)}));
        });
    }

    // Subtle startup "Update Available" pill when a newer GitHub commit exists on the active channel
    UpdateCheckResult uinfo;
    {
        std::lock_guard<std::mutex> lk(update_mu_);
        uinfo = update_info_;
    }
    if (uinfo.checked && uinfo.ok && uinfo.update_available && !uinfo.remote_short.empty()) {
        const std::string ulbl = "Update • " + uinfo.remote_short;
        const float uw = 122.0f;
        rx -= uw;
        const D2D1_RECT_F ur{rx, 8.0f, rx + uw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_update");
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? with_a(pal.accent_crimson, 0.92f) : with_a(pal.accent_crimson, 0.58f), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(ur, 6.0f, 6.0f), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? col_rgba(255, 224, 150) : pal.accent, &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(ur, 6.0f, 6.0f), b, 1.1f);
            b->Release();
        }
        draw_text(rt, ulbl, fmt_small_, ur, col_rgba(255, 245, 225),
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({"tb_update", ur, [this]() {
            if (page_ == Page::Trilogy) {
                select_game(active_game_, false);
            }
            page_ = Page::Tools;
            tools_subtab_ = 2;
            audio_.play(SoundCue::TabSwitch);
        }, nullptr, false});
    }
}

void LauncherApp::render_trilogy(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float w = area.right - area.left;

    // Centered Gothic Header
    const float hdr_y = area.top + 18.0f;
    const D2D1_RECT_F badge{(w - 292.0f) * 0.5f, hdr_y, (w + 292.0f) * 0.5f, hdr_y + 22.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(badge, 11, 11), with_a(pal.accent_crimson, 0.45f), with_a(pal.accent, 0.24f));
    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border_hi, 0.85f), &br)) && br) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(badge, 11, 11), br, 1.0f);
        br->Release();
    }
    draw_text(rt, nocturne::i18n::tr("launcher.trilogy_badge", "SHADOW HEARTS  •  NATIVE PC QUADRILOGY"), fmt_pill_, badge, col_rgba(255, 244, 214),
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    draw_text(rt, nocturne::i18n::tr("launcher.trilogy_title", "CHOOSE YOUR CHRONICLE"), fmt_h1_,
              D2D1::RectF(40.0f, hdr_y + 28.0f, w - 40.0f, hdr_y + 60.0f),
              pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_text(rt, nocturne::i18n::tr("launcher.subtitle", "Select a chapter to enter its dedicated command hub, settings, saves, and trophy gallery"),
              fmt_small_, D2D1::RectF(40.0f, hdr_y + 58.0f, w - 40.0f, hdr_y + 78.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // 4-Panel Vertical Gothic Quadrilogy (Chronological: Koudelka -> SH1 -> SH2 -> SH3)
    const float pad_x = 28.0f;
    const float gap = 16.0f;
    const float card_top = hdr_y + 84.0f;
    const float footer_reserve = 92.0f;
    const float card_bot = area.bottom - footer_reserve;
    const float card_w = (w - pad_x * 2.0f - gap * 3.0f) / 4.0f;
    const float card_h = std::max(340.0f, card_bot - card_top);

    static constexpr GameId kQuadOrder[4] = {
        GameId::Koudelka,
        GameId::ShadowHearts1,
        GameId::Covenant,
        GameId::FromTheNewWorld,
    };

    for (int i = 0; i < 4; ++i) {
        const GameId gid = kQuadOrder[i];
        const GameProfile &prof = game_profile(gid);
        const TrilogyCardSummary &sum = trilogy_summaries_[static_cast<std::size_t>(gid)];
        const Palette gp = palette_for_game(gid, 0);

        const std::string cid = "trilogy_card_" + std::to_string(static_cast<int>(gid));
        const bool hov = (hovered_id_ == cid || (gamepad_nav_active_ && focused_id_ == cid));
        const float lift = hov ? -4.0f : 0.0f;

        const float cx0 = pad_x + static_cast<float>(i) * (card_w + gap);
        const D2D1_RECT_F cr{cx0, card_top + lift, cx0 + card_w, card_top + card_h + lift};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 14.0f, 14.0f);

        // Ambient glow behind highlighted card
        if (hov || sum.ready_to_play) {
            fill_radial_glow(rt, (cr.left + cr.right) * 0.5f, (cr.top + cr.bottom) * 0.5f,
                             card_w * 0.62f, card_h * 0.56f,
                             with_a(gp.accent_crimson, hov ? 0.30f : 0.14f),
                             with_a(gp.accent_crimson, 0.0f));
        }

        // Card base gradient
        fill_hgrad_rounded(rt, crr,
                           hov ? lerp_col(gp.bg_top, gp.card_hover, 0.55f) : with_a(gp.bg_top, 0.94f),
                           hov ? lerp_col(gp.bg_bot, gp.card_hover, 0.35f) : with_a(gp.bg_bot, 0.94f));

        // Top artwork showcase region (upper 53% of the portrait card)
        const float art_h = card_h * 0.53f;
        const D2D1_RECT_F art_r{cr.left + 8.0f, cr.top + 8.0f, cr.right - 8.0f, cr.top + art_h};
        const D2D1_ROUNDED_RECT art_rr = D2D1::RoundedRect(art_r, 10.0f, 10.0f);

        // Layered artwork: drop-in cover.png/.jpg -> latest screenshot -> pure procedural Gothic crest
        const std::filesystem::path art_path = !sum.cover_image.empty() ? sum.cover_image : sum.hero_screenshot;
        const bool is_cover = !sum.cover_image.empty();
        ID2D1Bitmap *art_bmp = !art_path.empty() ? load_bitmap_cached(rt, art_path, 512, 512) : nullptr;

        rt->PushAxisAlignedClip(art_r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        fill_hgrad_rounded(rt, art_rr, gp.bg_top, lerp_col(gp.bg_bot, gp.accent_crimson, 0.22f));
        if (art_bmp) {
            const D2D1_SIZE_F bs = art_bmp->GetSize();
            const float aw = art_r.right - art_r.left, ah = art_r.bottom - art_r.top;
            const float sc = std::max(aw / std::max(1.0f, bs.width), ah / std::max(1.0f, bs.height));
            const float dw = bs.width * sc, dh = bs.height * sc;
            const float dx = art_r.left + (aw - dw) * 0.5f;
            const float dy = art_r.top + (ah - dh) * 0.5f;
            rt->DrawBitmap(art_bmp, D2D1::RectF(dx, dy, dx + dw, dy + dh),
                           is_cover ? (hov ? 0.92f : 0.82f) : (hov ? 0.44f : 0.32f),
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            fill_hgrad_rounded(rt, art_rr, with_a(gp.bg_top, is_cover ? 0.14f : 0.45f), with_a(gp.bg_bot, is_cover ? 0.72f : 0.88f));
        }

        // Procedural Gothic Judgment Ring crest + atmospheric Roman Numeral watermark
        const float mid_x = (art_r.left + art_r.right) * 0.5f;
        const float mid_y = (art_r.top + art_r.bottom) * 0.50f;
        if (!is_cover) {
            fill_radial_glow(rt, mid_x, mid_y, 118.0f, 118.0f,
                             with_a(gp.accent_crimson, hov ? 0.34f : 0.22f), with_a(gp.accent_crimson, 0.0f));
            // Outer delicate Judgment Ring ornament
            if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(gp.border_hi, hov ? 0.55f : 0.32f), &br)) && br) {
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(mid_x, mid_y), 86.0f, 86.0f), br, 1.4f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(mid_x, mid_y), 66.0f, 66.0f), br, 0.9f);
                br->Release();
            }
            const float spin = time_sec_ * (0.16f + static_cast<float>(i) * 0.04f);
            draw_arc_band(d2d_factory_, rt, mid_x, mid_y, 67.0f, 85.0f, spin, spin + 0.52f, with_a(gp.accent_crimson, hov ? 0.52f : 0.32f));
            draw_arc_band(d2d_factory_, rt, mid_x, mid_y, 67.0f, 85.0f, spin + 2.4f, spin + 2.75f, with_a(gp.accent, hov ? 0.48f : 0.28f));

            // Translucent gilded Roman numeral (I / II / III)
            draw_text(rt, prof.roman, fmt_roman_,
                      D2D1::RectF(art_r.left, mid_y - 44.0f, art_r.right, mid_y + 44.0f),
                      with_a(gp.accent, hov ? 0.92f : 0.72f),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            // Subtle Roman numeral corner medallion when custom cover art is present
            const D2D1_RECT_F rbadge{art_r.left + 10.0f, art_r.top + 10.0f, art_r.left + 48.0f, art_r.top + 34.0f};
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 8, 18, 0.82f), &br)) && br) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rbadge, 7, 7), br);
                br->Release();
            }
            draw_text(rt, prof.roman, fmt_card_title_, rbadge, gp.accent,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // Top-right status pill inside artwork frame
        std::string status_lbl = nocturne::i18n::tr("launcher.card.coming_soon", "COMING SOON");
        D2D1_COLOR_F st_bg = col_rgba(18, 16, 28, 0.88f);
        D2D1_COLOR_F st_bdr = with_a(gp.border_hi, 0.75f);
        D2D1_COLOR_F st_txt = gp.accent;
        if (sum.ready_to_play) {
            status_lbl = nocturne::i18n::tr("launcher.card.ready", "READY TO PLAY");
            st_bg = col_rgba(14, 52, 40, 0.92f);
            st_bdr = pal.good;
            st_txt = pal.good;
        } else if (sum.exe_present) {
            status_lbl = nocturne::i18n::tr("launcher.card.setup_disc", "SETUP DISC");
            st_bg = col_rgba(64, 38, 14, 0.92f);
            st_bdr = pal.warn;
            st_txt = pal.warn;
        }
        const float spw = 136.0f;
        const D2D1_RECT_F sp{art_r.right - spw - 10.0f, art_r.top + 10.0f, art_r.right - 10.0f, art_r.top + 32.0f};
        if (SUCCEEDED(rt->CreateSolidColorBrush(st_bg, &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sp, 11, 11), br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(st_bdr, &br)) && br) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sp, 11, 11), br, 1.1f);
            br->Release();
        }
        draw_text(rt, status_lbl, fmt_pill_, sp, st_txt,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Subtle inner filigree frame on art showcase
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(gp.border, 0.42f), &br)) && br) {
            rt->DrawRoundedRectangle(art_rr, br, 1.0f);
            br->Release();
        }
        rt->PopAxisAlignedClip();

        // Lower Metadata & Chronicle Section
        float my = art_r.bottom + 14.0f;
        const float mx = cr.left + 18.0f;
        const float mw = card_w - 36.0f;

        draw_text(rt, prof.era_subtitle, fmt_pill_,
                  D2D1::RectF(mx, my, mx + mw, my + 16.0f), gp.accent);
        my += 18.0f;

        draw_text(rt, prof.full_title, fmt_h2_,
                  D2D1::RectF(mx, my, mx + mw, my + 28.0f), pal.text);
        my += 26.0f;

        const std::string plat_lbl = (prof.id == GameId::Koudelka) ? "PS1  •  " : "PS2  •  ";
        const std::string disc_lbl = (prof.disc_count >= 2)
            ? ("  •  " + nocturne::i18n::tr_fmt("launcher.card.n_discs", "{0} Discs", {std::to_string(prof.disc_count)}))
            : ("  •  " + nocturne::i18n::tr("launcher.card.one_disc", "1 Disc"));
        const std::string sub_meta = (prof.id == GameId::Covenant && sum.dc_upgraded)
            ? (sum.dc_edition == "undub" ? ("PS2  •  Director's Cut (UnDub)" + disc_lbl)
                                         : ("PS2  •  Director's Cut" + disc_lbl))
            : (plat_lbl + prof.serials + disc_lbl);
        draw_text(rt, sub_meta, fmt_small_, D2D1::RectF(mx, my, mx + mw, my + 18.0f),
                  (prof.id == GameId::Covenant && sum.dc_upgraded) ? gp.accent : pal.text_dim);
        my += 24.0f;

        // Gilded hairline divider
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(gp.border, 0.45f), &br)) && br) {
            rt->DrawLine(D2D1::Point2F(mx, my), D2D1::Point2F(mx + mw, my), br, 1.0f);
            br->Release();
        }
        my += 12.0f;

        // Live chronicle stats
        if (sum.trophies_total > 0) {
            const int pct = (sum.trophies_unlocked * 100) / sum.trophies_total;
            std::string tline = nocturne::i18n::tr_fmt(
                "launcher.card.trophies", "Trophies: {0} / {1} ({2}%)",
                {std::to_string(sum.trophies_unlocked), std::to_string(sum.trophies_total), std::to_string(pct)});
            if (sum.playtime_seconds > 0.0) {
                tline += "  •  " + format_playtime(static_cast<float>(sum.playtime_seconds));
            }
            draw_text(rt, tline, fmt_body_, D2D1::RectF(mx, my, mx + mw, my + 20.0f), pal.text);
            my += 22.0f;
            std::string line2 = nocturne::i18n::tr_fmt("launcher.card.save_slots", "{0} Save Slots", {std::to_string(sum.occupied_slots)});
            if (sum.has_autosave) line2 += nocturne::i18n::tr("launcher.card.plus_autosave", " + Autosave");
            if (!sum.latest_area.empty()) line2 += "  •  " + sum.latest_area;
            else if (sum.disc1_ok) line2 += std::string("  •  ") + (sum.disc2_ok
                ? nocturne::i18n::tr("launcher.card.discs_12_ready", "Discs 1 & 2 Ready")
                : nocturne::i18n::tr("launcher.card.disc1_ready", "Disc 1 Ready"));
            draw_text(rt, line2, fmt_small_, D2D1::RectF(mx, my, mx + mw, my + 18.0f), pal.text_dim);
        } else if (sum.ready_to_play) {
            draw_text(rt, nocturne::i18n::tr("launcher.card.native_ready", "Native PC Port Ready to Play"),
                      fmt_body_, D2D1::RectF(mx, my, mx + mw, my + 20.0f), pal.text);
            my += 22.0f;
            std::string line2 = nocturne::i18n::tr_fmt("launcher.card.save_slots", "{0} Save Slots", {std::to_string(sum.occupied_slots)});
            if (sum.has_autosave) line2 += nocturne::i18n::tr("launcher.card.plus_autosave", " + Autosave");
            line2 += std::string("  •  ") + nocturne::i18n::tr("launcher.card.ssd_ready", "Unpacked SSD Disc Ready");
            draw_text(rt, line2, fmt_small_, D2D1::RectF(mx, my, mx + mw, my + 18.0f), pal.text_dim);
        } else {
            draw_text(rt, gid == GameId::ShadowHearts1
                          ? nocturne::i18n::tr("launcher.card.next_dev", "Next PC Port In Active Development")
                          : nocturne::i18n::tr("launcher.card.planned", "Planned Future Native PC Port"),
                      fmt_body_, D2D1::RectF(mx, my, mx + mw, my + 20.0f), pal.text);
            my += 22.0f;
            const std::string disc_note = sum.disc1_ok
                ? nocturne::i18n::tr("launcher.card.disc_staged", "PS2 Disc staged & detected — ready for porting")
                : nocturne::i18n::tr_fmt("launcher.card.hub_open", "Hub open for pre-config & disc staging (games/{0}/)", {prof.slug});
            draw_text(rt, disc_note, fmt_small_, D2D1::RectF(mx, my, mx + mw, my + 18.0f),
                      sum.disc1_ok ? pal.good : pal.text_dim);
        }

        // Bottom CTA pill inside the card
        const D2D1_RECT_F cta{mx, cr.bottom - 52.0f, mx + mw, cr.bottom - 16.0f};
        const D2D1_ROUNDED_RECT cta_rr = D2D1::RoundedRect(cta, 9.0f, 9.0f);
        if (sum.ready_to_play) {
            fill_hgrad_rounded(rt, cta_rr,
                               hov ? lerp_col(gp.accent_crimson, gp.accent, 0.20f) : with_a(gp.accent_crimson, 0.82f),
                               hov ? with_a(gp.accent, 0.65f) : with_a(gp.accent_crimson, 0.45f));
        } else {
            fill_hgrad_rounded(rt, cta_rr,
                               hov ? gp.card_hover : col_rgba(18, 16, 28, 0.85f),
                               hov ? with_a(gp.accent_crimson, 0.35f) : col_rgba(14, 12, 22, 0.90f));
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? gp.border_hi : with_a(gp.border, 0.65f), &br)) && br) {
            rt->DrawRoundedRectangle(cta_rr, br, hov ? 1.5f : 1.0f);
            br->Release();
        }
        std::string cta_name = "COVENANT";
        if (gid == GameId::Koudelka) cta_name = "KOUDELKA";
        else if (gid == GameId::ShadowHearts1) cta_name = "SHADOW HEARTS";
        else if (gid == GameId::FromTheNewWorld) cta_name = "NEW WORLD";
        const std::string cta_lbl = sum.ready_to_play
            ? nocturne::i18n::tr_fmt("launcher.card.enter", "ENTER {0}  ->", {cta_name})
            : nocturne::i18n::tr("launcher.card.open_hub", "OPEN HUB   ->");
        draw_text(rt, cta_lbl, fmt_card_title_, cta,
                  (sum.ready_to_play || hov) ? col_rgba(255, 250, 236) : gp.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Card outer gilded border
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? gp.border_hi : with_a(gp.border, 0.60f), &br)) && br) {
            rt->DrawRoundedRectangle(crr, br, hov ? 2.2f : 1.1f);
            br->Release();
        }

        hits_.push_back({cid, cr, [this, gid]() {
            audio_.play(SoundCue::TabSwitch);
            select_game(gid, true);
        }, nullptr, false});
    }

    // Centered 1890s Library Banner directly beneath the 4 Quadrilogy cards
    {
        int imported_books = 0;
        for (const auto &it : state_.library) {
            if (it.kind != LibraryKind::Manual && !it.file_path.empty()) ++imported_books;
        }
        card_collection_.reload_if_changed();
        const float total_bw = std::min(960.0f, w - pad_x * 2.0f);
        const float gap_b = 14.0f;
        const float half_bw = (total_bw - gap_b) * 0.5f;
        const float bx = (w - total_bw) * 0.5f;
        const float by = card_bot + 12.0f;

        // Left banner: LIBRARY
        const D2D1_RECT_F ar{bx, by, bx + half_bw, by + 44.0f};
        const D2D1_ROUNDED_RECT arr = D2D1::RoundedRect(ar, 10.0f, 10.0f);
        const bool ahov = (hovered_id_ == "quad_archives" || (gamepad_nav_active_ && focused_id_ == "quad_archives"));
        fill_hgrad_rounded(rt, arr,
                           ahov ? col_rgba(68, 28, 26, 0.96f) : col_rgba(42, 20, 20, 0.92f),
                           ahov ? col_rgba(38, 20, 24, 0.96f) : col_rgba(24, 14, 18, 0.92f));
        if (SUCCEEDED(rt->CreateSolidColorBrush(ahov ? pal.border_hi : with_a(pal.accent, 0.72f), &br)) && br) {
            rt->DrawRoundedRectangle(arr, br, ahov ? 1.8f : 1.1f);
            const float ex = ar.left + 24.0f, ey = (ar.top + ar.bottom) * 0.5f;
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ex - 12, ey - 8, ex, ey + 8), 2, 2), br, 1.3f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ex, ey - 8, ex + 12, ey + 8), 2, 2), br, 1.3f);
            rt->DrawLine(D2D1::Point2F(ex - 8, ey - 3), D2D1::Point2F(ex - 3, ey - 3), br, 1.0f);
            rt->DrawLine(D2D1::Point2F(ex + 3, ey - 3), D2D1::Point2F(ex + 8, ey - 3), br, 1.0f);
            br->Release();
        }
        const std::string arch_sub = imported_books > 0
            ? nocturne::i18n::tr_fmt("launcher.library_sub_count", "{0} tome(s) shelved  •  Guides & Lore", {std::to_string(imported_books)})
            : nocturne::i18n::tr("launcher.library_sub_empty", "Manga  •  Strategy Guides  •  Lore");
        draw_text(rt, nocturne::i18n::tr("launcher.library_banner", "LIBRARY"), fmt_card_title_,
                  D2D1::RectF(ar.left + 46.0f, ar.top + 4.0f, ar.right - 110.0f, ar.top + 22.0f), pal.accent);
        draw_text(rt, arch_sub, fmt_small_,
                  D2D1::RectF(ar.left + 46.0f, ar.top + 22.0f, ar.right - 110.0f, ar.bottom - 4.0f), pal.text_dim);
        draw_text(rt, nocturne::i18n::tr("launcher.open_arrow", "OPEN ->"), fmt_card_title_,
                  D2D1::RectF(ar.right - 106.0f, ar.top, ar.right - 14.0f, ar.bottom),
                  ahov ? col_rgba(255, 248, 224) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({"quad_archives", ar, [this]() {
            audio_.play(SoundCue::TabSwitch);
            load_library(state_);
            page_ = Page::Library;
            library_scroll_ = 0.0f;
        }, nullptr, false});

        // Right banner: CARD ALBUM
        const D2D1_RECT_F cr{bx + half_bw + gap_b, by, bx + total_bw, by + 44.0f};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 10.0f, 10.0f);
        const bool chov = (hovered_id_ == "quad_cards" || (gamepad_nav_active_ && focused_id_ == "quad_cards"));
        fill_hgrad_rounded(rt, crr,
                           chov ? col_rgba(52, 24, 62, 0.96f) : col_rgba(32, 16, 42, 0.92f),
                           chov ? col_rgba(34, 18, 44, 0.96f) : col_rgba(20, 12, 28, 0.92f));
        if (SUCCEEDED(rt->CreateSolidColorBrush(chov ? pal.border_hi : with_a(pal.accent, 0.78f), &br)) && br) {
            rt->DrawRoundedRectangle(crr, br, chov ? 1.8f : 1.1f);
            // Tiny gilded fanned Tarot cards emblem on the left
            const float cx = cr.left + 24.0f, cy = (cr.top + cr.bottom) * 0.5f;
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 10, cy - 10, cx + 4, cy + 10), 2, 2), br, 1.1f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 4, cy - 8, cx + 10, cy + 11), 2, 2), br, 1.35f);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 3, cy + 1.5f), 2.5f, 4.0f), br, 1.0f);
            br->Release();
        }
        const std::string card_sub = nocturne::i18n::tr_fmt(
            "launcher.cards_banner_sub", "{0}/{1} Cards  •  {2} Essence  •  Foils & Animated",
            {std::to_string(card_collection_.unique_cards_owned()),
             std::to_string(cards::catalog().size()),
             std::to_string(card_collection_.essence)});
        draw_text(rt, nocturne::i18n::tr("launcher.cards_banner", "CARD ALBUM"), fmt_card_title_,
                  D2D1::RectF(cr.left + 46.0f, cr.top + 4.0f, cr.right - 110.0f, cr.top + 22.0f), pal.accent);
        draw_text(rt, card_sub, fmt_small_,
                  D2D1::RectF(cr.left + 46.0f, cr.top + 22.0f, cr.right - 110.0f, cr.bottom - 4.0f), pal.text_dim);
        draw_text(rt, nocturne::i18n::tr("launcher.album_arrow", "ALBUM ->"), fmt_card_title_,
                  D2D1::RectF(cr.right - 106.0f, cr.top, cr.right - 14.0f, cr.bottom),
                  chov ? col_rgba(255, 248, 224) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({"quad_cards", cr, [this]() {
            audio_.play(SoundCue::TabSwitch);
            card_collection_.reload_if_changed();
            card_album_from_trilogy_ = true;
            card_album_scroll_ = 0.0f;
            card_inspect_id_.clear();
            page_ = Page::CardAlbum;
        }, nullptr, false});
    }

    // Subtle bottom navigation & controller footer
    const std::string foot = (gamepad_connected_ || gamepad_nav_active_)
        ? (gamepad_is_sony_
               ? "D-Pad / Stick: Choose Chronicle   •   ×: Enter Game Hub   •   Shadow Hearts: Nocturne Quadrilogy Hub"
               : "D-Pad / Stick: Choose Chronicle   •   A: Enter Game Hub   •   Shadow Hearts: Nocturne Quadrilogy Hub")
        : "Click a Chronicle or use ← / → and Enter   •   Drop optional cover.png into games/<game>/ for custom box art";
    draw_text(rt, foot, fmt_small_,
              D2D1::RectF(pad_x, area.bottom - 26.0f, w - pad_x, area.bottom - 6.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void LauncherApp::render_sidebar(ID2D1RenderTarget *rt, float h, const Palette &pal) {
    const GameProfile &prof = game_profile(active_game_);
    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.sidebar_bg, &br)) && br) {
        rt->FillRectangle(D2D1::RectF(0, kTitlebarH, kSidebarW, h), br);
        br->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.45f), &br)) && br) {
        rt->DrawLine(D2D1::Point2F(kSidebarW, kTitlebarH), D2D1::Point2F(kSidebarW, h), br, 1.0f);
        br->Release();
    }

    // Top "<- Trilogy" return button
    {
        const D2D1_RECT_F tr{14.0f, kTitlebarH + 14.0f, kSidebarW - 14.0f, kTitlebarH + 48.0f};
        const bool hov = (hovered_id_ == "nav_trilogy" || (gamepad_nav_active_ && focused_id_ == "nav_trilogy"));
        const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 8.0f, 8.0f);
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.card_hover : col_rgba(20, 18, 32, 0.78f), &br)) && br) {
            rt->FillRoundedRectangle(trr, br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.border_hi : with_a(pal.border, 0.65f), &br)) && br) {
            rt->DrawRoundedRectangle(trr, br, hov ? 1.4f : 1.0f);
            br->Release();
        }
        draw_text(rt, std::string("<-  ") + nocturne::i18n::tr("launcher.nav.trilogy", "All Chapters"), fmt_body_, tr, hov ? col_rgba(255, 250, 236) : pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({"nav_trilogy", tr, [this]() {
            audio_.play(SoundCue::TabSwitch);
            return_to_trilogy();
        }, nullptr, false});
    }

    const std::string trophy_sub = prof.has_achievement_catalog
        ? nocturne::i18n::tr_fmt("launcher.nav.trophies_sub", "{0} Achievements", {std::to_string(state_.trophies.size())})
        : std::string("Chronicle Pending");
    const std::string album_sub =
        std::to_string(card_collection_.unique_cards_owned()) + "/" +
        std::to_string(cards::catalog().size()) + " " + nocturne::i18n::tr("launcher.nav.cards", "Cards") + " • " +
        std::to_string(card_collection_.essence) + " Ess.";
    struct NavItem { Page p; std::string label; std::string sub; };
    const NavItem nav[8] = {
        {Page::Home, nocturne::i18n::tr("launcher.nav.home", "Home"), nocturne::i18n::tr("launcher.nav.home_sub", "Play & Command Hub")},
        {Page::Settings, nocturne::i18n::tr("launcher.nav.settings", "Settings"), nocturne::i18n::tr("launcher.nav.settings_sub", "Graphics, Lighting, Audio")},
        {Page::Trophies, nocturne::i18n::tr("launcher.nav.trophies", "Achievements"), trophy_sub},
        {Page::CardAlbum, nocturne::i18n::tr("launcher.nav.cards", "Cards"), album_sub},
        {Page::SavesMedia, nocturne::i18n::tr("launcher.nav.saves", "Saves"), nocturne::i18n::tr("launcher.nav.saves_sub", "Slots, Backups & Autosave")},
        {Page::Tools, nocturne::i18n::tr("launcher.nav.tools", "Tools"), nocturne::i18n::tr("launcher.nav.tools_sub", "Discs, Mods, Backups")},
        {Page::Coop, nocturne::i18n::tr("launcher.nav.coop", "Co-op Lobby"), nocturne::i18n::tr("launcher.nav.coop_sub", "2-4P Online & LAN")},
        {Page::RingDojo, nocturne::i18n::tr("launcher.nav.dojo", "Ring Dojo"), nocturne::i18n::tr("launcher.nav.dojo_sub", "0 ms Practice & Timing")},
    };

    float y = kTitlebarH + 54.0f;
    for (int i = 0; i < 8; ++i) {
        const bool active = (page_ == nav[i].p);
        const std::string id = "nav_" + std::to_string(i);
        const bool hov = (hovered_id_ == id);
        const D2D1_RECT_F r{14.0f, y, kSidebarW - 14.0f, y + 36.0f};
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 8.0f, 8.0f);
        if (active) {
            fill_hgrad_rounded(rt, rr, with_a(pal.accent_crimson, 0.45f), with_a(pal.accent, 0.20f));
            if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &br)) && br) {
                rt->DrawRoundedRectangle(rr, br, 1.3f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left + 2, r.top + 5, r.left + 6, r.bottom - 5), 2, 2), br);
                br->Release();
            }
        } else if (hov) {
            if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_hover, &br)) && br) {
                rt->FillRoundedRectangle(rr, br);
                br->Release();
            }
        }
        draw_text(rt, nav[i].label, fmt_card_title_, D2D1::RectF(r.left + 16.0f, r.top + 2.0f, r.right - 10.0f, r.top + 19.0f),
                  active ? pal.accent : pal.text);
        draw_text(rt, nav[i].sub, fmt_small_, D2D1::RectF(r.left + 16.0f, r.top + 18.0f, r.right - 10.0f, r.bottom - 2.0f),
                  active ? col_rgba(232, 224, 212) : pal.text_dim);
        const Page target = nav[i].p;
        hits_.push_back({id, r, [this, target]() {
            if (page_ != target) {
                audio_.play(SoundCue::TabSwitch);
                page_ = target;
                armed_delete_slot_ = -1;
                coop_edit_field_ = 0;
                if (target == Page::CardAlbum) {
                    card_collection_.reload_if_changed();
                    card_album_from_trilogy_ = false;
                    card_album_scroll_ = 0.0f;
                    card_inspect_id_.clear();
                }
                if (target == Page::Coop && !coop_net_.is_open()) {
                    coop_net_.open(0, true);
                }
                if (target == Page::RingDojo) {
                    ring_dojo_.set_best_streak(global_cfg_.dojo_best_streak, global_cfg_.dojo_best_perfect);
                    dojo_last_tick_ms_ = GetTickCount64();
                }
            }
        }, nullptr, false});
        y += 39.5f;
    }

    // Compact Controller Legend pill above the Progress card when a gamepad is connected or active
    if (gamepad_connected_ || gamepad_nav_active_) {
        const D2D1_RECT_F gp{14.0f, h - 186.0f, kSidebarW - 14.0f, h - 144.0f};
        const D2D1_ROUNDED_RECT grr = D2D1::RoundedRect(gp, 8.0f, 8.0f);
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent_crimson, 0.24f), &br)) && br) {
            rt->FillRoundedRectangle(grr, br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border_hi, 0.70f), &br)) && br) {
            rt->DrawRoundedRectangle(grr, br, 1.0f);
            br->Release();
        }
        draw_text(rt, gamepad_is_sony_ ? "CONTROLLER (PS)" : "CONTROLLER READY", fmt_pill_,
                  D2D1::RectF(gp.left + 10, gp.top + 5, gp.right - 10, gp.top + 19), pal.accent);
        draw_text(rt, gamepad_is_sony_ ? "L1/R1 Tabs • × OK • ○ Back" : "LB/RB Tabs • A OK • B Back",
                  fmt_small_, D2D1::RectF(gp.left + 8, gp.top + 20, gp.right - 8, gp.bottom - 4), pal.text_dim);
    }

    // Bottom sidebar compact Trophy & Port Status card
    const D2D1_RECT_F card{14.0f, h - 134.0f, kSidebarW - 14.0f, h - 16.0f};
    const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(card, 10.0f, 10.0f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &br)) && br) {
        rt->FillRoundedRectangle(crr, br);
        br->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &br)) && br) {
        rt->DrawRoundedRectangle(crr, br, 1.0f);
        br->Release();
    }
    const int tot = static_cast<int>(state_.trophies.size());
    const int pct = tot > 0 ? (state_.trophies_unlocked * 100 / tot) : 0;
    draw_text(rt, prof.progress_heading, fmt_pill_, D2D1::RectF(card.left + 12, card.top + 10, card.right - 12, card.top + 26), pal.accent);
    if (tot > 0) {
        draw_text(rt, std::to_string(state_.trophies_unlocked) + " / " + std::to_string(tot) + " Trophies (" + std::to_string(pct) + "%)",
                  fmt_body_, D2D1::RectF(card.left + 12, card.top + 28, card.right - 12, card.top + 48), pal.text);
    } else {
        draw_text(rt, "Chronicle In Progress",
                  fmt_body_, D2D1::RectF(card.left + 12, card.top + 28, card.right - 12, card.top + 48), pal.text_dim);
    }
    const D2D1_RECT_F pb{card.left + 12, card.top + 54, card.right - 12, card.top + 62};
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(24, 24, 40), &br)) && br) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(pb, 4, 4), br);
        br->Release();
    }
    if (tot > 0 && state_.trophies_unlocked > 0) {
        const float fw = std::max(8.0f, (pb.right - pb.left) * static_cast<float>(state_.trophies_unlocked) / static_cast<float>(tot));
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(pb.left, pb.top, pb.left + fw, pb.bottom), 4, 4), pal.accent_crimson, pal.accent);
    }
    const std::string status_line = state_.ready_to_play
        ? (std::string("Ready: ") + prof.short_name)
        : (state_.exe_present ? "Setup disc (see Tools)" : "Coming Soon — Port Pending");
    draw_text(rt, status_line,
              fmt_small_, D2D1::RectF(card.left + 12, card.top + 74, card.right - 12, card.top + 94),
              state_.ready_to_play ? pal.good : (state_.exe_present ? pal.warn : pal.accent));
    const std::string side_sub = format_playtime(static_cast<float>(state_.playtime.effective_total_seconds)) + "  •  " +
                                 std::to_string(state_.occupied_slots) + " Slots  •  " +
                                 std::to_string(state_.screenshots.size()) + " Shots";
    draw_text(rt, side_sub,
              fmt_small_, D2D1::RectF(card.left + 12, card.top + 92, card.right - 12, card.bottom - 8), pal.text_dim);
}

void LauncherApp::render_home(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const GameProfile &prof = game_profile(active_game_);
    const float x = area.left + 32.0f;
    const float w = area.right - area.left - 64.0f;
    float y = area.top + 36.0f;

    // Eyebrow badge
    const D2D1_RECT_F badge{x, y, x + 276.0f, y + 24.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(badge, 12, 12), with_a(pal.accent_crimson, 0.55f), with_a(pal.accent, 0.30f));
    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &br)) && br) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(badge, 12, 12), br, 1.0f);
        br->Release();
    }
    draw_text(rt, state_.exe_present
                  ? nocturne::i18n::tr("launcher.home.badge_ready", "NATIVE WINDOWS PC RECOMPILATION")
                  : nocturne::i18n::tr("launcher.home.badge_upcoming", "UPCOMING NATIVE PC PORT"),
              fmt_pill_, badge, col_rgba(255, 244, 212),
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    y += 38.0f;

    // Hero Title & Subtitle
    draw_text(rt, prof.title_top, fmt_hero_, D2D1::RectF(x, y, x + 680.0f, y + 42.0f), pal.text);
    y += 40.0f;
    draw_text(rt, prof.title_main, fmt_hero_, D2D1::RectF(x, y, x + 680.0f, y + 44.0f), pal.accent);
    y += 52.0f;
    draw_text(rt, prof.tagline,
              fmt_body_, D2D1::RectF(x, y, x + 680.0f, y + 26.0f), pal.text_dim);
    y += 38.0f;

    // Status Pills Row
    const auto pill = [&](float px, const std::string &txt, D2D1_COLOR_F accent_c) -> float {
        const float pw = std::max(96.0f, static_cast<float>(txt.size()) * 7.2f + 22.0f);
        const D2D1_RECT_F pr{px, y, px + pw, y + 26.0f};
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(16, 16, 28, 0.85f), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 13, 13), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(accent_c, 0.7f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pr, 13, 13), b, 1.0f);
            b->Release();
        }
        draw_text(rt, txt, fmt_small_, pr, accent_c, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return px + pw + 10.0f;
    };

    float px = x;
    const std::string d1_ok_lbl = (prof.disc_count == 4) ? nocturne::i18n::tr("launcher.home.discs4_ok", "4 Discs Verified")
                                : (prof.disc_count == 2) ? nocturne::i18n::tr("launcher.home.disc1_ok", "Disc 1 Verified")
                                : nocturne::i18n::tr("launcher.home.disc_ok", "Disc Verified");
    const std::string d1_miss_lbl = (prof.disc_count == 4) ? nocturne::i18n::tr("launcher.home.discs4_miss", "4 Discs Missing")
                                  : (prof.disc_count == 2) ? nocturne::i18n::tr("launcher.home.disc1_miss", "Disc 1 Missing")
                                  : nocturne::i18n::tr("launcher.home.disc_miss", "Disc Missing");
    px = pill(px, !state_.paths.disc1_path.empty() ? d1_ok_lbl
                  : (state_.exe_present ? d1_miss_lbl : nocturne::i18n::tr("launcher.home.disc_not_staged", "Disc Not Staged")),
              !state_.paths.disc1_path.empty() ? pal.good : (state_.exe_present ? pal.warn : pal.text_dim));
    if (prof.disc_count == 2) {
        px = pill(px, !state_.paths.disc2_path.empty()
                      ? nocturne::i18n::tr("launcher.home.disc2_ok", "Disc 2 Verified")
                      : nocturne::i18n::tr("launcher.home.disc2_opt", "Disc 2 Optional"),
                  !state_.paths.disc2_path.empty() ? pal.good : pal.text_dim);
    }
    if (active_game_ == GameId::Covenant && state_.dc_upgraded) {
        px = pill(px, state_.dc_edition == "undub" ? "Director's Cut  •  UnDub" : "Director's Cut", pal.accent);
    }
    const std::string api_lbl = (active_game_ == GameId::Koudelka)
        ? "Direct3D 11 + PGXP"
        : (state_.settings.gpu_api == "auto" ? "Auto (VK/DX12)" : (state_.settings.gpu_api == "vulkan" ? "Vulkan" : "Direct3D 12"));
    px = pill(px, api_lbl + "  •  " + std::to_string(state_.settings.scale) + "x  •  60 FPS", pal.accent);
    px = pill(px, nocturne::i18n::tr_fmt("launcher.home.playtime", "Playtime: {0}",
              {format_playtime(static_cast<float>(state_.playtime.effective_total_seconds))}), pal.good);
    y += 48.0f;

    // Primary PLAY / COMING SOON Button + Optional Continue Slot / Autosave + Launch Mode Toggle + Quick Screenshots
    const bool has_continue = state_.ready_to_play &&
                              ((state_.latest_slot >= 0 && state_.latest_slot < 10 &&
                                state_.slots[static_cast<std::size_t>(state_.latest_slot)].exists) ||
                               (state_.latest_slot == 10 && state_.autosave_slot.exists));
    const float play_w = has_continue ? 248.0f : 288.0f;
    const D2D1_RECT_F play_r{x, y, x + play_w, y + 58.0f};
    if (state_.ready_to_play) {
        fill_radial_glow(rt, (play_r.left + play_r.right) * 0.5f, (play_r.top + play_r.bottom) * 0.5f,
                         175.0f, 52.0f, with_a(pal.accent_crimson, 0.42f), with_a(pal.accent_crimson, 0.0f));
    }
    std::string play_short = "COVENANT";
    if (active_game_ == GameId::Koudelka) play_short = "KOUDELKA";
    else if (active_game_ == GameId::ShadowHearts1) play_short = "SHADOW HEARTS";
    else if (active_game_ == GameId::FromTheNewWorld) play_short = "NEW WORLD";
    const std::string play_lbl = game_running_
        ? nocturne::i18n::tr("launcher.home.running", "RUNNING...")
        : (state_.ready_to_play ? nocturne::i18n::tr_fmt("launcher.btn.play", "PLAY {0}", {play_short})
                                : (state_.exe_present ? nocturne::i18n::tr("launcher.home.setup_disc", "SETUP DISC")
                                                      : nocturne::i18n::tr("launcher.home.coming_soon", "COMING SOON")));
    const D2D1_COLOR_F play_bg = state_.ready_to_play
        ? pal.accent_crimson
        : (state_.exe_present ? col_rgba(52, 46, 56) : lerp_col(pal.card_hover, pal.accent_crimson, 0.22f));
    const D2D1_COLOR_F play_txt = state_.ready_to_play ? col_rgba(255, 250, 236) : pal.accent;
    draw_button(rt, "home_play", play_r, play_lbl, play_bg,
                pal.border_hi, play_txt, true, [this]() {
                    if (state_.ready_to_play) {
                        launch_game(-1);
                    } else if (!state_.exe_present) {
                        audio_.play(SoundCue::Click);
                        show_toast(game_profile(active_game_).coming_soon_msg);
                    } else {
                        audio_.play(SoundCue::TabSwitch);
                        page_ = Page::Tools;
                    }
                });

    float next_x = play_r.right + 12.0f;
    if (has_continue) {
        const int cslot = state_.latest_slot;
        const std::string cont_lbl = (cslot == 10)
            ? nocturne::i18n::tr("launcher.home.continue_auto", "CONTINUE AUTOSAVE")
            : nocturne::i18n::tr_fmt("launcher.home.continue_slot", "CONTINUE SLOT {0}", {std::to_string(cslot)});
        const D2D1_RECT_F cont_r{next_x, y + 4.0f, next_x + 216.0f, y + 54.0f};
        draw_button(rt, "home_continue", cont_r,
                    cont_lbl,
                    with_a(pal.accent_crimson, 0.62f), pal.border_hi, col_rgba(255, 246, 224), false,
                    [this, cslot]() { launch_game(cslot); });
        next_x = cont_r.right + 12.0f;
    }

    const D2D1_RECT_F mode_r{next_x, y + 6.0f, next_x + 168.0f, y + 52.0f};
    draw_button(rt, "home_mode", mode_r,
                state_.settings.launcher_fullscreen
                    ? nocturne::i18n::tr("launcher.home.mode_fullscreen", "Mode: Fullscreen")
                    : nocturne::i18n::tr("launcher.home.mode_windowed", "Mode: Windowed"),
                pal.card_bg, pal.border, pal.text, false, [this]() {
                    state_.settings.launcher_fullscreen = !state_.settings.launcher_fullscreen;
                    persist_settings(state_.settings.launcher_fullscreen
                        ? nocturne::i18n::tr("launcher.home.mode_fullscreen", "Mode: Fullscreen")
                        : nocturne::i18n::tr("launcher.home.mode_windowed", "Mode: Windowed"));
                });

    const D2D1_RECT_F dir_r{mode_r.right + 12.0f, y + 6.0f, mode_r.right + 142.0f, y + 52.0f};
    draw_button(rt, "home_shots", dir_r, nocturne::i18n::tr("launcher.home.screenshots", "Screenshots"), pal.card_bg, pal.border, pal.text_dim, false, [this]() {
        audio_.play(SoundCue::TabSwitch);
        page_ = Page::SavesMedia;
        saves_subtab_ = 1;
    });

    const LibraryItem *manual = find_game_manual(state_, active_game_);
    const bool has_manual = (manual != nullptr && !manual->file_path.empty());
    const D2D1_RECT_F man_r{dir_r.right + 12.0f, y + 6.0f, dir_r.right + 168.0f, y + 52.0f};
    if (man_r.right <= area.right - 20.0f) {
        draw_button(rt, "home_manual", man_r,
                    has_manual ? nocturne::i18n::tr("launcher.home.manual", "Game Manual")
                               : nocturne::i18n::tr("launcher.home.add_manual", "+ Add Manual"),
                    has_manual ? with_a(pal.accent, 0.22f) : pal.card_bg,
                    has_manual ? pal.accent : pal.border,
                    has_manual ? pal.text : pal.text_dim, false, [this, has_manual]() {
                        const std::string mid = manual_item_id_for_game(active_game_);
                        if (has_manual) {
                            open_library_reader(mid);
                        } else {
                            const auto picked = pick_book_file_dialog(L"Import Game Instruction Booklet (PDF or CBZ)");
                            if (!picked.empty()) {
                                std::string msg;
                                if (import_library_file(state_, mid, picked, &msg)) {
                                    show_toast(msg);
                                    open_library_reader(mid);
                                } else {
                                    show_toast(msg);
                                }
                            }
                        }
                    });
    }

    // Permanent Cover Art Customization Bar (always visible so players can swap covers or switch to Gothic Crest anytime)
    {
        const float cards_y_guard = area.bottom - 188.0f;
        const float cy_row = std::min(y + 66.0f, cards_y_guard - 42.0f);
        const D2D1_RECT_F cov_r{x, cy_row, x + 168.0f, cy_row + 32.0f};
        draw_button(rt, "home_change_cover", cov_r,
                    nocturne::i18n::tr("launcher.home.change_cover", "Change Cover Art"),
                    pal.card_bg, pal.border, pal.accent, false, [this]() {
                        wchar_t file_buf[MAX_PATH] = {};
                        OPENFILENAMEW ofn{};
                        ofn.lStructSize = sizeof(ofn);
                        ofn.hwndOwner = hwnd_;
                        ofn.lpstrFilter = L"Images (*.png;*.jpg;*.jpeg;*.webp)\0*.png;*.jpg;*.jpeg;*.webp\0All Files\0*.*\0";
                        ofn.lpstrFile = file_buf;
                        ofn.nMaxFile = MAX_PATH;
                        ofn.lpstrTitle = L"Select Custom Cover Art";
                        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
                        if (GetOpenFileNameW(&ofn) && file_buf[0] != L'\0') {
                            std::string msg;
                            if (install_custom_cover(state_.paths, std::filesystem::path(file_buf), &msg)) {
                                state_.settings.cover_mode = "auto";
                                persist_settings();
                                clear_bitmap_caches();
                                refresh_all(state_);
                                trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                            }
                            show_toast(msg);
                        }
                    });

        const bool is_crest = (state_.settings.cover_mode == "crest");
        const D2D1_RECT_F mode_cov_r{cov_r.right + 10.0f, cy_row, cov_r.right + 178.0f, cy_row + 32.0f};
        draw_button(rt, "home_cover_mode", mode_cov_r,
                    is_crest ? nocturne::i18n::tr("launcher.home.cover_crest", "Cover: Gothic Crest")
                             : nocturne::i18n::tr("launcher.home.cover_art", "Cover: Image Art"),
                    is_crest ? with_a(pal.accent_crimson, 0.45f) : pal.card_bg,
                    is_crest ? pal.border_hi : pal.border, pal.text, false, [this]() {
                        state_.settings.cover_mode = (state_.settings.cover_mode == "crest") ? "auto" : "crest";
                        persist_settings();
                        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                        show_toast(state_.settings.cover_mode == "crest"
                            ? nocturne::i18n::tr("launcher.home.cover_crest", "Cover: Gothic Crest")
                            : nocturne::i18n::tr("launcher.home.cover_art", "Cover: Image Art"));
                    });

        const D2D1_RECT_F rst_cov_r{mode_cov_r.right + 10.0f, cy_row, mode_cov_r.right + 176.0f, cy_row + 32.0f};
        draw_button(rt, "home_restore_cover", rst_cov_r,
                    nocturne::i18n::tr("launcher.home.restore_cover", "Restore Default Cover"),
                    pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                        std::string msg;
                        restore_default_cover(state_.paths, &msg);
                        state_.settings.cover_mode = "crest";
                        persist_settings();
                        clear_bitmap_caches();
                        refresh_all(state_);
                        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
                        show_toast(msg);
                    });
    }

    // Bottom 3 Glass Command Cards
    const float cards_y = area.bottom - 188.0f;
    const float cards_h = 158.0f;
    const float gap = 16.0f;
    const float cw = (w - gap * 2.0f) / 3.0f;

    const auto draw_card_frame = [&](const std::string &id, float cx0, const std::string &eyebrow,
                                     const std::string &headline, const std::string &line1, const std::string &line2,
                                     std::function<void()> on_click) {
        const D2D1_RECT_F cr{cx0, cards_y, cx0 + cw, cards_y + cards_h};
        const bool hov = (hovered_id_ == id);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cr, 11.0f, 11.0f);
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.card_hover : pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(rr, b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.border_hi : pal.border, &b)) && b) {
            rt->DrawRoundedRectangle(rr, b, hov ? 1.5f : 1.0f);
            b->Release();
        }
        draw_text(rt, eyebrow, fmt_pill_, D2D1::RectF(cr.left + 16, cr.top + 14, cr.right - 16, cr.top + 30), pal.accent);
        draw_text(rt, headline, fmt_h2_, D2D1::RectF(cr.left + 16, cr.top + 36, cr.right - 16, cr.top + 64), pal.text);
        draw_text(rt, line1, fmt_body_, D2D1::RectF(cr.left + 16, cr.top + 72, cr.right - 16, cr.top + 96), pal.text_dim);
        draw_text(rt, line2, fmt_small_, D2D1::RectF(cr.left + 16, cr.top + 98, cr.right - 16, cr.top + 122), pal.text_dim);
        draw_text(rt, nocturne::i18n::tr("launcher.home.card_open", "Open ->"), fmt_small_, D2D1::RectF(cr.left + 16, cr.bottom - 28, cr.right - 16, cr.bottom - 10),
                  hov ? pal.accent : pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
        hits_.push_back({id, cr, std::move(on_click), nullptr, false});
    };

    const int tot = static_cast<int>(state_.trophies.size());
    if (tot > 0) {
        draw_card_frame("home_card_trophies", x, nocturne::i18n::tr("launcher.home.card_trophies_eye", "TROPHY GALLERY"),
                        nocturne::i18n::tr_fmt("launcher.home.card_trophies_head", "{0} / {1} Unlocked",
                                               {std::to_string(state_.trophies_unlocked), std::to_string(tot)}),
                        nocturne::i18n::tr_fmt("launcher.home.card_trophies_l1", "Best Ring Streak: {0}  •  Perfects: {1}",
                                               {std::to_string(state_.best_ring_streak), std::to_string(state_.best_perfect_streak)}),
                        nocturne::i18n::tr_fmt("launcher.home.card_trophies_l2", "Mark {0}/{1}  •  Curiosities {2}/{3}",
                                               {std::to_string(state_.tier_unlocked[0]), std::to_string(state_.tier_total[0]),
                                                std::to_string(state_.tier_unlocked[6]), std::to_string(state_.tier_total[6])}),
                        [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::Trophies; });
    } else {
        draw_card_frame("home_card_trophies", x, nocturne::i18n::tr("launcher.home.card_trophies_eye", "TROPHY GALLERY"),
                        nocturne::i18n::tr("launcher.home.card_trophies_wip", "Chronicle In Progress"),
                        nocturne::i18n::tr("launcher.home.card_trophies_wip_sub", "Achievements awaken with the native PC port"),
                        std::string(prof.era_subtitle) + "  •  " + prof.serials,
                        [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::Trophies; });
    }

    std::string save_head = nocturne::i18n::tr("launcher.home.card_saves_empty", "No Save States Yet");
    std::string save_l1 = nocturne::i18n::tr("launcher.home.card_saves_hint", "Press F5 in-game to save Slots 0-9");
    std::string save_l2 = nocturne::i18n::tr_fmt("launcher.home.card_saves_mc", "Memory card: {0} ready",
                                                 {state_.paths.memcard_path.filename().string()});
    if (state_.latest_slot >= 0) {
        const auto &sl = (state_.latest_slot == 10) ? state_.autosave_slot : state_.slots[static_cast<std::size_t>(state_.latest_slot)];
        save_head = (state_.latest_slot == 10
                         ? nocturne::i18n::tr("launcher.home.autosave", "Autosave")
                         : nocturne::i18n::tr_fmt("launcher.home.slot_n", "Slot {0}", {std::to_string(sl.slot)})) +
                    (sl.area.empty() ? "" : (" — " + sl.area));
        save_l1 = nocturne::i18n::tr_fmt("launcher.home.disc_n", "Disc {0}", {std::to_string(sl.disc)}) +
                  (sl.max_level > 0 ? ("  •  " + nocturne::i18n::tr_fmt("launcher.home.lv_n", "Lv {0}", {std::to_string(sl.max_level)})) : "") +
                  "  •  " + format_playtime(sl.playtime_sec);
        save_l2 = sl.timestamp + "  (" + format_bytes(sl.bytes) + ")";
    }
    draw_card_frame("home_card_saves", x + cw + gap, nocturne::i18n::tr("launcher.home.card_saves_eye", "SAVES & MOMENTS"), save_head, save_l1, save_l2,
                    [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::SavesMedia; });

    static const char *const kAspectLbl[7] = {"4:3 Classic", "16:9 Wide", "Stretch", "Auto Window", "16:10 Wide", "21:9 Ultrawide", "32:9 Superwide"};
    const int asp_idx = std::clamp(state_.settings.aspect, 0, 6);
    const std::string asp_lbl = nocturne::i18n::tr("launcher.aspect." + std::to_string(asp_idx), kAspectLbl[asp_idx]);
    const std::string light_summary = (state_.settings.ssao || state_.settings.bloom || state_.settings.ssgi || state_.settings.filmic)
        ? ("SSAO " + std::to_string(state_.settings.ssao) + "% • Bloom " + std::to_string(state_.settings.bloom) + "%")
        : nocturne::i18n::tr("launcher.home.lighting_stock", "Authentic PS2 Lighting (Post-FX Off)");
    draw_card_frame("home_card_gfx", x + (cw + gap) * 2.0f, nocturne::i18n::tr("launcher.home.card_gfx_eye", "VISUAL PROFILE"),
                    nocturne::i18n::tr_fmt("launcher.home.card_gfx_head", "{0}x Internal  •  {1}",
                                           {std::to_string(state_.settings.scale), asp_lbl}),
                    api_lbl + " • " + state_.settings.present_mode + " • 60 FPS",
                    light_summary,
                    [this]() { audio_.play(SoundCue::TabSwitch); page_ = Page::Settings; });
}

void LauncherApp::render_settings(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const float header_h = 56.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.settings.title", "Pre-Launch Settings"), fmt_h1_, D2D1::RectF(x, area.top + 14, x + 420, area.top + 44), pal.accent);
    draw_text(rt, nocturne::i18n::tr_fmt("launcher.settings.subtitle",
              "Changes sync immediately with games/{0}/keys.ini (comments & keybinds preserved).",
              {game_profile(active_game_).slug}),
              fmt_small_, D2D1::RectF(x, area.top + 42, x + 640, area.top + 60), pal.text_dim);

    draw_button(rt, "set_edit_ini", D2D1::RectF(area.right - pad - 282.0f, area.top + 18.0f, area.right - pad - 160.0f, area.top + 50.0f),
                nocturne::i18n::tr("launcher.settings.edit_ini", "Edit keys.ini"), pal.card_bg, pal.border, pal.accent, false, [this]() {
                    persist_settings();
                    ShellExecuteW(hwnd_, L"open", state_.paths.keys_ini.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                });

    draw_button(rt, "set_reset", D2D1::RectF(area.right - pad - 150.0f, area.top + 18.0f, area.right - pad, area.top + 50.0f),
                nocturne::i18n::tr("launcher.settings.reset", "Reset Defaults"), pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    state_.settings = Settings{};
                    audio_.set_enabled(state_.settings.launcher_chimes);
                    audio_.set_volume(state_.settings.chime_volume);
                    persist_settings(nocturne::i18n::tr("launcher.settings.reset_toast", "Settings reset to defaults"));
                });

    const D2D1_RECT_F view{x, area.top + header_h + 14.0f, x + w - 14.0f, area.bottom - 18.0f};
    const float view_h = view.bottom - view.top;
    const float content_h = 1704.0f;
    settings_max_scroll_ = std::max(0.0f, content_h - view_h);
    settings_scroll_ = std::clamp(settings_scroll_, 0.0f, settings_max_scroll_);

    rt->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = view;

    const float col_gap = 18.0f;
    const float full_w = view.right - view.left;
    const float cw = (full_w - col_gap) * 0.5f;
    const float lx = view.left;
    const float rx = view.left + cw + col_gap;
    const float preset_y = view.top - settings_scroll_;
    const float base_y = preset_y + 92.0f;

    const auto panel = [&](float px, float py, float pw, float ph, const std::string &title) {
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(px, py, px + pw, py + ph), 11, 11);
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(rr, b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(rr, b, 1.0f);
            b->Release();
        }
        draw_text(rt, title, fmt_pill_, D2D1::RectF(px + 14, py + 12, px + pw - 14, py + 28), pal.accent);
    };

    // Top 1-Click Performance Presets Bar (78px)
    panel(lx, preset_y, full_w, 78.0f, "1-CLICK PERFORMANCE PRESETS");
    {
        static const char *const kPresetLabels[4] = {"Nocturne Turbo", "Balanced 1080p", "Authentic PS2", "4K Ultra"};
        const float pgap = 10.0f;
        const float bw = (full_w - 28.0f - pgap * 3.0f) / 4.0f;
        const auto apply_preset = [this](int idx) {
            auto &s = state_.settings;
            s.gpu_api = "vulkan";
            s.fps_cap = "60";
            s.fps_speed_sync = true;
            s.gpu_binning = true;
            s.deinterlace = true;
            s.audio_stretch = true;
            s.scanlines = 0;
            s.ssgi = 0;
            s.color_temp = 0;
            s.film_grain = 0;
            s.crt_mask = 0;
            s.brightness = 0;
            s.contrast = 100;
            s.gamma = 100;
            if (idx == 0) {
                s.present_mode = "Immediate"; s.scale = 4; s.aspect = 1; s.true_widescreen = true;
                s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = false;
                s.fsr_upscale = 1; s.cas_sharpen = 35; s.aa_mode = 1; s.lod_bias = -5;
                s.ssao = 20; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 110;
                s.adaptive_scale = true; s.perf_hud = true;
                persist_settings("Applied preset: Nocturne Turbo (Vulkan 4x + FSR Quality + CAS)");
            } else if (idx == 1) {
                s.present_mode = "Mailbox"; s.scale = 3; s.aspect = 1; s.true_widescreen = true;
                s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = false;
                s.fsr_upscale = 0; s.cas_sharpen = 25; s.aa_mode = 1; s.lod_bias = -5;
                s.ssao = 0; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 100;
                s.adaptive_scale = true; s.perf_hud = false;
                persist_settings("Applied preset: Balanced 1080p (Vulkan 3x + FXAA Fast)");
            } else if (idx == 2) {
                s.present_mode = "Mailbox"; s.scale = 1; s.aspect = 0; s.true_widescreen = false;
                s.look = "soft"; s.sharp_2d = "soft"; s.sharp_3d = false;
                s.fsr_upscale = 0; s.cas_sharpen = 0; s.aa_mode = 0; s.lod_bias = 0;
                s.ssao = 0; s.bloom = 0; s.filmic = false; s.vignette = 0; s.saturation = 100;
                s.adaptive_scale = false; s.perf_hud = false;
                persist_settings("Applied preset: Authentic PS2 (4:3 1x)");
            } else {
                s.present_mode = "Mailbox"; s.scale = 6; s.aspect = 1; s.true_widescreen = true;
                s.look = "sharp_edges"; s.sharp_2d = "sharpest"; s.sharp_3d = true;
                s.fsr_upscale = 2; s.cas_sharpen = 40; s.aa_mode = 2; s.lod_bias = -8;
                s.ssao = 30; s.bloom = 20; s.filmic = true; s.vignette = 15; s.saturation = 105;
                s.adaptive_scale = true; s.perf_hud = false;
                persist_settings("Applied preset: 4K Ultra (Vulkan 6x + FSR Ultra + FXAA Quality)");
            }
        };
        for (int i = 0; i < 4; ++i) {
            const float bx = lx + 14.0f + static_cast<float>(i) * (bw + pgap);
            const D2D1_RECT_F br{bx, preset_y + 34.0f, bx + bw, preset_y + 66.0f};
            const bool is_turbo = (i == 0);
            draw_button(rt, "set_preset_" + std::to_string(i), br, kPresetLabels[i],
                        is_turbo ? with_a(pal.accent_crimson, 0.65f) : pal.card_hover,
                        is_turbo ? pal.border_hi : pal.border,
                        is_turbo ? col_rgba(255, 248, 232) : pal.text, false,
                        [apply_preset, i]() { apply_preset(i); });
        }
    }

    // Left Top: Display & Graphics (704px)
    const float lt_h = 704.0f;
    panel(lx, base_y, cw, lt_h, "DISPLAY & GRAPHICS");
    float cy = base_y + 34.0f;
    const int max_scale = (active_game_ == GameId::Koudelka) ? 8 : 12;
    const float scale_span = static_cast<float>(max_scale - 1);
    const float scale_t = std::clamp(static_cast<float>(state_.settings.scale - 1) / scale_span, 0.0f, 1.0f);
    draw_slider_row(rt, "set_scale", lx + 6, cy, cw - 12, "Internal Resolution Scale",
                    std::to_string(state_.settings.scale) + "x", scale_t, pal,
                    [this, max_scale, scale_span](float t) {
                        const int v = std::clamp(static_cast<int>(t * scale_span + 0.5f) + 1, 1, max_scale);
                        if (v != state_.settings.scale) { state_.settings.scale = v; persist_settings(); }
                    });
    cy += 50.0f;
    {
        static constexpr int kAspectOrder[7] = {3, 0, 4, 1, 5, 6, 2};  // Auto, 4:3, 16:10, 16:9, 21:9, 32:9, Stretch
        int ai = 3;
        for (int i = 0; i < 7; ++i)
            if (kAspectOrder[i] == state_.settings.aspect) ai = i;
        draw_segmented_row(rt, "set_aspect", lx + 6, cy, cw - 12, "Aspect Ratio",
                           {"Auto", "4:3", "16:10", "16:9", "21:9", "32:9", "Fill"}, ai, pal, [this](int idx) {
                               const int prev = state_.settings.aspect;
                               const int next = kAspectOrder[std::clamp(idx, 0, 6)];
                               state_.settings.aspect = next;
                               if (active_game_ != GameId::Koudelka && prev == 0 && next != 0 && next != 2 &&
                                   !state_.settings.true_widescreen) {
                                   state_.settings.true_widescreen = true;
                                   persist_settings("Aspect ratio updated (True Hor+ Camera: ON)");
                               } else {
                                   persist_settings("Aspect ratio updated");
                               }
                           });
    }
    cy += 54.0f;
    draw_toggle_row(rt, "set_true_ws", lx + 6, cy, cw - 12, "True Hor+ Widescreen / Ultrawide Camera", "Widens 3D camera FOV & frustum cleanly for 16:10, 16:9, 21:9, 32:9 & Auto",
                    state_.settings.true_widescreen, pal, [this](bool v) {
                        state_.settings.true_widescreen = v;
                        persist_settings(v ? "True Hor+ Camera: ON" : "True Hor+ Camera: OFF");
                    });
    cy += 48.0f;
    int api_i = (state_.settings.gpu_api == "vulkan") ? 1 : (state_.settings.gpu_api == "dx12" ? 2 : 0);
    draw_segmented_row(rt, "set_api", lx + 6, cy, cw - 12, "Graphics API (Auto falls back Vulkan -> DX12)", {"Auto", "Vulkan", "Direct3D 12"},
                       api_i, pal, [this](int idx) {
                           state_.settings.gpu_api = (idx == 1) ? "vulkan" : (idx == 2 ? "dx12" : "auto");
                           persist_settings("Graphics API updated");
                       });
    cy += 56.0f;
    int pm_i = state_.settings.present_mode == "Fifo" ? 1 : (state_.settings.present_mode == "Immediate" ? 2 : 0);
    draw_segmented_row(rt, "set_pm", lx + 6, cy, cw - 12, "VSync / Present Mode", {"Mailbox", "Fifo", "Immediate"}, pm_i, pal, [this](int idx) {
        static const char *const kPM[3] = {"Mailbox", "Fifo", "Immediate"};
        state_.settings.present_mode = kPM[idx];
        persist_settings("Present mode updated");
    });
    cy += 56.0f;
    draw_toggle_row(rt, "set_bin", lx + 6, cy, cw - 12, "GPU Tile Binning", "2.5x faster 4x+ rendering in GPU shared memory",
                    state_.settings.gpu_binning, pal, [this](bool v) {
                        state_.settings.gpu_binning = v;
                        persist_settings("GPU Tile Binning updated");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_adapt", lx + 6, cy, cw - 12, "Adaptive Battle Scale", "Live GPU 4x -> 3x step-down only under heavy battle load",
                    state_.settings.adaptive_scale, pal, [this](bool v) {
                        state_.settings.adaptive_scale = v;
                        persist_settings(v ? "Adaptive Battle Scale: ON" : "Adaptive Battle Scale: OFF");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_hud", lx + 6, cy, cw - 12, "Fullscreen Corner FPS HUD (F10)", "Compact FPS, frame-time, scale & Turbo pill in top-left corner",
                    state_.settings.perf_hud, pal, [this](bool v) {
                        state_.settings.perf_hud = v;
                        persist_settings(v ? "Corner FPS HUD: ON" : "Corner FPS HUD: OFF");
                    });
    cy += 46.0f;
    if (active_game_ == GameId::Koudelka) {
        draw_segmented_row(rt, "set_kdl_rend", lx + 6, cy, cw - 12, "Koudelka Renderer",
                           {"D3D11 HW", "CPU Soft"}, state_.settings.renderer == 0 ? 1 : 0, pal,
                           [this](int idx) {
                               state_.settings.renderer = (idx == 1) ? 0 : 1;
                               persist_settings(idx == 1 ? "Koudelka Renderer: CPU Software" : "Koudelka Renderer: D3D11 Hardware");
                           });
        cy += 54.0f;
        draw_toggle_row(rt, "set_kdl_pgxp", lx + 6, cy, cw - 12, "PGXP Geometry Precision",
                        "Sub-pixel floating-point vertex snapping eliminates PS1 polygon wobble",
                        state_.settings.pgxp, pal, [this](bool v) {
                            state_.settings.pgxp = v;
                            persist_settings(v ? "PGXP Precision: ON" : "PGXP Precision: OFF");
                        });
        cy += 46.0f;
        draw_segmented_row(rt, "set_kdl_f3d", lx + 6, cy, cw - 12, "3D Texture Filter",
                           {"Nearest", "Bilinear", "Sharp"}, std::clamp(state_.settings.filter_3d, 0, 2), pal,
                           [this](int idx) {
                               state_.settings.filter_3d = std::clamp(idx, 0, 2);
                               persist_settings("Koudelka 3D Filter updated");
                           });
        cy += 54.0f;
        draw_segmented_row(rt, "set_kdl_preset", lx + 6, cy, cw - 12, "Koudelka Visual Preset",
                           {"Raw PS1", "Noir", "Crisp", "Vibrant"}, std::clamp(state_.settings.visual_preset, 0, 3), pal,
                           [this](int idx) {
                               state_.settings.visual_preset = idx;
                               persist_settings("Koudelka Visual Preset updated");
                           });
        cy += 54.0f;
        draw_toggle_row(rt, "set_kdl_dedither", lx + 6, cy, cw - 12, "24-Bit Smooth De-Dither",
                        "Removes PS1 15-bit checkerboard dithering for smooth HD gradients",
                        state_.settings.dedither, pal, [this](bool v) {
                            state_.settings.dedither = v;
                            persist_settings(v ? "24-Bit De-Dither: ON" : "24-Bit De-Dither: OFF");
                        });
    } else {
        draw_segmented_row(rt, "set_hud_anchor", lx + 6, cy, cw - 12, "2D HUD & Judgment Ring Pillar-Anchor",
                           {"Off", "Ultrawide", "All Wide"}, std::clamp(state_.settings.hud_anchor, 0, 2), pal,
                           [this](int idx) {
                               state_.settings.hud_anchor = idx;
                               persist_settings("2D HUD & Judgment Ring Pillar-Anchor updated");
                           });
        cy += 54.0f;
        char lod_buf[24];
        std::snprintf(lod_buf, sizeof(lod_buf), "%+.1f", static_cast<double>(state_.settings.lod_bias) * 0.1);
        draw_slider_row(rt, "set_lod_bias", lx + 6, cy, cw - 12, "GS Mipmap LOD Bias",
                        lod_buf, static_cast<float>(state_.settings.lod_bias + 20) / 40.0f, pal,
                        [this](float t) {
                            state_.settings.lod_bias = std::clamp(-20 + static_cast<int>(t * 40.0f + 0.5f), -20, 20);
                            persist_settings();
                        });
        cy += 48.0f;
        draw_toggle_row(rt, "set_gpu_submit", lx + 6, cy, cw - 12, "Async GPU Submit Thread",
                        "Decouples EE emulation from GPU frame presentation",
                        state_.settings.gpu_submit_thread, pal, [this](bool v) {
                            state_.settings.gpu_submit_thread = v;
                            persist_settings(v ? "Async GPU Submit: ON" : "Async GPU Submit: OFF");
                        });
        cy += 46.0f;
        draw_toggle_row(rt, "set_title_perf", lx + 6, cy, cw - 12, "Titlebar Performance Telemetry",
                        "Show live FPS & GPU timing metrics in the window titlebar",
                        state_.settings.title_perf, pal, [this](bool v) {
                            state_.settings.title_perf = v;
                            persist_settings(v ? "Titlebar Telemetry: ON" : "Titlebar Telemetry: OFF");
                        });
    }

    // Left Middle: Launcher, Turbo & Disc Controls (516px)
    const float lb_y = base_y + lt_h + 16.0f;
    panel(lx, lb_y, cw, 516.0f, "LAUNCHER, TURBO & DISC BEHAVIOR");
    cy = lb_y + 34.0f;
    draw_toggle_row(rt, "set_hide", lx + 6, cy, cw - 12, "Hide Launcher While Playing", "0% CPU/GPU during gameplay, auto-restores on exit",
                    state_.settings.launcher_hide_on_play, pal, [this](bool v) {
                        state_.settings.launcher_hide_on_play = v;
                        persist_settings(v ? "Launcher will hide & auto-restore" : "Launcher will close on Play");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_auto_enter", lx + 6, cy, cw - 12, "Auto-Enter Last Game on Startup", "OFF (default) always greets you with the Quadrilogy Hub",
                    global_cfg_.auto_enter_last_game, pal, [this](bool v) {
                        global_cfg_.auto_enter_last_game = v;
                        save_global_config(state_.paths.root_dir, global_cfg_);
                        show_toast(v ? "Startup: Auto-enter last selected game" : "Startup: Always show Quadrilogy Hub");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_fast", lx + 6, cy, cw - 12, "Fast SSD Disc Loading", "~16x faster area loads (OFF for authentic PS2 DVD speed)",
                    state_.settings.fast_disc, pal, [this](bool v) {
                        state_.settings.fast_disc = v;
                        persist_settings("Fast disc loading updated");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_autosave", lx + 6, cy, cw - 12, "Area-Transition Autosave", "Rolling safety save on new area entry (never overwrites Slots 0-9)",
                    state_.settings.autosave, pal, [this](bool v) {
                        state_.settings.autosave = v;
                        persist_settings(v ? "Area-Transition Autosave: ON" : "Area-Transition Autosave: OFF");
                    });
    cy += 46.0f;
    {
        static constexpr int kSp[5] = {15, 2, 3, 4, 0};
        int ti = 2;
        for (int i = 0; i < 5; ++i)
            if (kSp[i] == state_.settings.turbo_speed) ti = i;
        draw_segmented_row(rt, "set_turbo", lx + 6, cy, cw - 12, "Turbo Speed (Hold Tab / F3 / Select+R2)", {"1.5x", "2x", "3x", "4x", "Max"}, ti, pal, [this](int idx) {
            state_.settings.turbo_speed = kSp[std::clamp(idx, 0, 4)];
            persist_settings("Turbo speed updated");
        });
    }
    cy += 56.0f;
    draw_toggle_row(rt, "set_turbo_ring_pause", lx + 6, cy, cw - 12, "Auto-Pause Turbo on Judgment Ring",
                    "Suspend F3/L3 fast-forward during Judgment Rings and restore afterward",
                    state_.settings.turbo_ring_pause, pal, [this](bool v) {
                        state_.settings.turbo_ring_pause = v;
                        persist_settings(v ? "Auto-Pause Turbo on Ring: ON" : "Auto-Pause Turbo on Ring: OFF");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_herobg", lx + 6, cy, cw - 12, "Screenshot Hero Backdrop", "Crossfade latest captured screenshot softly on Home",
                    state_.settings.launcher_hero_screenshot, pal, [this](bool v) {
                        state_.settings.launcher_hero_screenshot = v;
                        persist_settings("Hero backdrop preference saved");
                    });
    cy += 46.0f;
    draw_segmented_row(rt, "set_theme", lx + 6, cy, cw - 12, "Nocturne Palette & Toast Theme",
                       {"Tier", "Eclipse", "Crimson", "Grimoire"}, state_.settings.toast_theme, pal, [this](int idx) {
                           state_.settings.toast_theme = idx;
                           persist_settings(std::string("Palette: ") + achievements::catalog_toast_theme_name(idx));
                       });
    cy += 54.0f;
    draw_toggle_row(rt, "set_power_save", lx + 6, cy, cw - 12, "Idle / Minimized Power-Save",
                    "Pause when minimized, 15 FPS when unfocused (auto-off in Co-op)",
                    state_.settings.power_save, pal, [this](bool v) {
                        state_.settings.power_save = v;
                        persist_settings(v ? "Idle Power-Save: ON" : "Idle Power-Save: OFF");
                    });

    // Left Bottom: Advanced Engine & GPU Expert Controls (354px)
    const float le_y = lb_y + 516.0f + 16.0f;
    panel(lx, le_y, cw, 354.0f, "ADVANCED ENGINE & GPU EXPERT CONTROLS");
    cy = le_y + 34.0f;
    draw_toggle_row(rt, "set_hw_rast", lx + 6, cy, cw - 12, "Hardware Rasterizer (PS2_GPU_HW)",
                    "GPU-accelerated triangle rasterizer (OFF falls back to compute)",
                    state_.settings.hw_rasterizer, pal, [this](bool v) {
                        state_.settings.hw_rasterizer = v;
                        persist_settings(v ? "Hardware Rasterizer: ON" : "Hardware Rasterizer: OFF");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_dual_blend", lx + 6, cy, cw - 12, "Dual-Source Alpha Blending",
                    "Exact PS2 GS alpha-blend math on supporting Vulkan/D3D12 GPUs",
                    state_.settings.dual_source_blend, pal, [this](bool v) {
                        state_.settings.dual_source_blend = v;
                        persist_settings(v ? "Dual-Source Blending: ON" : "Dual-Source Blending: OFF");
                    });
    cy += 46.0f;
    {
        static constexpr int kVramMB[5] = {0, 512, 1024, 2048, 4096};
        int vi = 0;
        for (int i = 0; i < 5; ++i)
            if (kVramMB[i] == state_.settings.vram_budget) vi = i;
        draw_segmented_row(rt, "set_vram_budget", lx + 6, cy, cw - 12, "VRAM Texture Cache Budget",
                           {"Auto", "512M", "1G", "2G", "4G"}, vi, pal, [this](int idx) {
                               state_.settings.vram_budget = kVramMB[std::clamp(idx, 0, 4)];
                               persist_settings("VRAM Texture Cache Budget updated");
                           });
    }
    cy += 56.0f;
    draw_toggle_row(rt, "set_vram_guard", lx + 6, cy, cw - 12, "VRAM Budget Guard",
                    "Evicts stale HD textures proactively to prevent OOM stutters",
                    state_.settings.vram_guard, pal, [this](bool v) {
                        state_.settings.vram_guard = v;
                        persist_settings(v ? "VRAM Budget Guard: ON" : "VRAM Budget Guard: OFF");
                    });
    cy += 46.0f;
    draw_toggle_row(rt, "set_hot_reload", lx + 6, cy, cw - 12, "Live Texture Pack Hot-Reload",
                    "Automatically reloads edited PNG replacement textures while playing",
                    state_.settings.tex_hot_reload, pal, [this](bool v) {
                        state_.settings.tex_hot_reload = v;
                        persist_settings(v ? "Texture Hot-Reload: ON" : "Texture Hot-Reload: OFF");
                    });
    cy += 50.0f;
    draw_button(rt, "btn_clear_shader_cache", D2D1::RectF(lx + 12, cy, lx + cw - 12, cy + 34.0f),
                "CLEAR SHADER CACHE (ALL GAMES)", pal.card_bg, pal.border, pal.text, false, [this]() {
        std::size_t removed = 0;
        std::error_code ec;
        const std::filesystem::path games_root = state_.paths.root_dir / "games";
        if (std::filesystem::is_directory(games_root, ec)) {
            for (const auto &entry : std::filesystem::directory_iterator(games_root, ec)) {
                if (!entry.is_directory(ec)) continue;
                const std::filesystem::path sc = entry.path() / "shader_cache";
                if (std::filesystem::is_directory(sc, ec)) {
                    for (const auto &f : std::filesystem::recursive_directory_iterator(sc, ec)) {
                        if (f.is_regular_file(ec)) ++removed;
                    }
                    std::filesystem::remove_all(sc, ec);
                }
            }
        }
        show_toast(removed > 0 ? ("Cleared " + std::to_string(removed) + " cached shader file(s)") : "Shader cache is already empty");
    });

    // Right Top: Next-Gen Upscaling & Anti-Aliasing (256px)
    const float rt_h = 256.0f;
    panel(rx, base_y, cw, rt_h, "NEXT-GEN UPSCALING & ANTI-ALIASING");
    cy = base_y + 34.0f;
    draw_segmented_row(rt, "set_fsr", rx + 6, cy, cw - 12, "AMD FSR 1.0 Spatial Upscaling (EASU)",
                       {"Off", "Quality", "Ultra"}, std::clamp(state_.settings.fsr_upscale, 0, 2), pal, [this](int idx) {
                           state_.settings.fsr_upscale = idx;
                           persist_settings("AMD FSR 1.0 updated");
                       });
    cy += 56.0f;
    draw_slider_row(rt, "set_cas", rx + 6, cy, cw - 12, "AMD CAS Adaptive Sharpening",
                    std::to_string(state_.settings.cas_sharpen) + "%", static_cast<float>(state_.settings.cas_sharpen) / 100.0f, pal,
                    [this](float t) { state_.settings.cas_sharpen = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_segmented_row(rt, "set_aa", rx + 6, cy, cw - 12, "FXAA Edge Anti-Aliasing",
                       {"Off", "Fast", "Quality"}, std::clamp(state_.settings.aa_mode, 0, 2), pal, [this](int idx) {
                           state_.settings.aa_mode = idx;
                           persist_settings("FXAA Anti-Aliasing updated");
                       });
    cy += 56.0f;
    draw_toggle_row(rt, "set_s3d", rx + 6, cy, cw - 12, "Sharp-Bilinear 3D Textures", "Crisper texels on 3D characters & environments (zero blur)",
                    state_.settings.sharp_3d, pal, [this](bool v) { state_.settings.sharp_3d = v; persist_settings("Sharp-Bilinear 3D updated"); });

    // Right Middle: Depth-Aware Lighting & Image (740px)
    const float rm_y = base_y + rt_h + 16.0f;
    const float rm_h = 740.0f;
    panel(rx, rm_y, cw, rm_h, "DEPTH-AWARE LIGHTING & IMAGE");
    cy = rm_y + 34.0f;
    draw_slider_row(rt, "set_ssao", rx + 6, cy, cw - 12, "SSAO Ambient Occlusion",
                    std::to_string(state_.settings.ssao) + "%", static_cast<float>(state_.settings.ssao) / 100.0f, pal,
                    [this](float t) { state_.settings.ssao = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_bloom", rx + 6, cy, cw - 12, "HDR Bloom Glow",
                    std::to_string(state_.settings.bloom) + "%", static_cast<float>(state_.settings.bloom) / 100.0f, pal,
                    [this](float t) { state_.settings.bloom = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_ssgi", rx + 6, cy, cw - 12, "SSGI Light Bounce",
                    std::to_string(state_.settings.ssgi) + "%", static_cast<float>(state_.settings.ssgi) / 100.0f, pal,
                    [this](float t) { state_.settings.ssgi = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_vig", rx + 6, cy, cw - 12, "Gothic Vignette",
                    std::to_string(state_.settings.vignette) + "%", static_cast<float>(state_.settings.vignette) / 100.0f, pal,
                    [this](float t) { state_.settings.vignette = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    char brt_buf[16];
    std::snprintf(brt_buf, sizeof(brt_buf), "%+d", state_.settings.brightness);
    draw_slider_row(rt, "set_bright", rx + 6, cy, cw - 12, "Brightness",
                    brt_buf, static_cast<float>(state_.settings.brightness + 50) / 100.0f, pal,
                    [this](float t) { state_.settings.brightness = std::clamp(-50 + static_cast<int>(t * 20.0f + 0.5f) * 5, -50, 50); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_contrast", rx + 6, cy, cw - 12, "Contrast",
                    std::to_string(state_.settings.contrast) + "%", static_cast<float>(state_.settings.contrast - 50) / 100.0f, pal,
                    [this](float t) { state_.settings.contrast = std::clamp(50 + static_cast<int>(t * 20.0f + 0.5f) * 5, 50, 150); persist_settings(); });
    cy += 48.0f;
    char gam_buf[16];
    std::snprintf(gam_buf, sizeof(gam_buf), "%.2f", static_cast<double>(state_.settings.gamma) * 0.01);
    draw_slider_row(rt, "set_gamma", rx + 6, cy, cw - 12, "Gamma",
                    gam_buf, static_cast<float>(state_.settings.gamma - 50) / 150.0f, pal,
                    [this](float t) {
                        state_.settings.gamma = std::clamp(50 + static_cast<int>(t * 30.0f + 0.5f) * 5, 50, 200);
                        persist_settings();
                    });
    cy += 48.0f;
    draw_slider_row(rt, "set_sat", rx + 6, cy, cw - 12, "Color Saturation",
                    std::to_string(state_.settings.saturation) + "%", static_cast<float>(state_.settings.saturation) / 200.0f, pal,
                    [this](float t) { state_.settings.saturation = std::clamp(static_cast<int>(t * 40.0f + 0.5f) * 5, 0, 200); persist_settings(); });
    cy += 48.0f;
    char tmp_buf[24];
    std::snprintf(tmp_buf, sizeof(tmp_buf), "%+d", state_.settings.color_temp);
    draw_slider_row(rt, "set_temp", rx + 6, cy, cw - 12, "Gothic Color Temperature",
                    tmp_buf, static_cast<float>(state_.settings.color_temp + 50) / 100.0f, pal,
                    [this](float t) { state_.settings.color_temp = std::clamp(-50 + static_cast<int>(t * 20.0f + 0.5f) * 5, -50, 50); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_grain", rx + 6, cy, cw - 12, "Animated Film Grain",
                    std::to_string(state_.settings.film_grain) + "%", static_cast<float>(state_.settings.film_grain) / 100.0f, pal,
                    [this](float t) { state_.settings.film_grain = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_segmented_row(rt, "set_crt_mask", rx + 6, cy, cw - 12, "CRT Phosphor Mask",
                       {"Off", "Aperture", "Shadow"}, std::clamp(state_.settings.crt_mask, 0, 2), pal, [this](int idx) {
                           state_.settings.crt_mask = idx;
                           persist_settings("CRT Phosphor Mask updated");
                       });
    cy += 56.0f;
    draw_toggle_row(rt, "set_filmic", rx + 6, cy, cw - 12, "Filmic Tone Mapping", "Rich cinematic contrast curve in blit.wgsl",
                    state_.settings.filmic, pal, [this](bool v) { state_.settings.filmic = v; persist_settings("Filmic tone map updated"); });
    cy += 46.0f;
    int s2d_i = state_.settings.sharp_2d == "soft" ? 0
              : (state_.settings.sharp_2d == "sharp" ? 1
              : (state_.settings.sharp_2d == "hd_crisp" ? 3 : 2));
    draw_segmented_row(rt, "set_s2d", rx + 6, cy, cw - 12, "2D Text & UI Filtering", {"Soft", "Sharp", "Sharpest", "HD Crisp-AA"}, s2d_i, pal, [this](int idx) {
        static const char *const kS2D[4] = {"soft", "sharp", "sharpest", "hd_crisp"};
        state_.settings.sharp_2d = kS2D[idx];
        persist_settings("2D filtering updated");
    });
    cy += 56.0f;
    draw_toggle_row(rt, "set_deint", rx + 6, cy, cw - 12, "Interlaced Field Blend", "Smooths 480i interlaced flicker across odd/even fields",
                    state_.settings.deinterlace, pal, [this](bool v) { state_.settings.deinterlace = v; persist_settings("Deinterlace updated"); });

    // Right Bottom: Audio & Chimes (230px)
    const float rb_y = rm_y + rm_h + 16.0f;
    panel(rx, rb_y, cw, 230.0f, "AUDIO & HARMONIC CHIMES");
    cy = rb_y + 34.0f;
    draw_slider_row(rt, "set_mvol", rx + 6, cy, cw - 12, "Master Volume",
                    std::to_string(state_.settings.master_volume) + "%", static_cast<float>(state_.settings.master_volume) / 100.0f, pal,
                    [this](float t) { state_.settings.master_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_bgm", rx + 6, cy, cw - 12, "Music & Voices (SPU2 Core 0)",
                    std::to_string(state_.settings.bgm_volume) + "%", static_cast<float>(state_.settings.bgm_volume) / 100.0f, pal,
                    [this](float t) { state_.settings.bgm_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_sfx", rx + 6, cy, cw - 12, "Sound Effects (SPU2 Core 1)",
                    std::to_string(state_.settings.sfx_volume) + "%", static_cast<float>(state_.settings.sfx_volume) / 100.0f, pal,
                    [this](float t) { state_.settings.sfx_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100); persist_settings(); });
    cy += 48.0f;
    draw_slider_row(rt, "set_cvol", rx + 6, cy, cw - 12, "Achievement & Launcher Chimes",
                    std::to_string(state_.settings.chime_volume) + "%", static_cast<float>(state_.settings.chime_volume) / 100.0f, pal,
                    [this](float t) {
                        state_.settings.chime_volume = std::clamp(static_cast<int>(t * 20.0f + 0.5f) * 5, 0, 100);
                        audio_.set_volume(state_.settings.chime_volume);
                        persist_settings();
                    });

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // Subtle scrollbar on the right of Settings when scrollable
    if (settings_max_scroll_ > 1.0f) {
        const D2D1_RECT_F sb{x + w - 8.0f, view.top, x + w, view.bottom};
        ID2D1SolidColorBrush *sbr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 24, 38, 0.85f), &sbr)) && sbr) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 4, 4), sbr);
            sbr->Release();
        }
        const float th = std::max(36.0f, view_h * (view_h / content_h));
        const float ty = view.top + (view_h - th) * (settings_scroll_ / settings_max_scroll_);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 3, 3),
                           pal.accent_crimson, pal.accent);
    }
}

void LauncherApp::sync_ra_for_active_game(bool force) {
    const ra::Snapshot snap = ra_client_.snapshot();
    if (!snap.logged_in) return;

    std::string hash;
    if (active_game_ == GameId::Koudelka) {
        ra::compute_ps1_disc_hash(state_.paths.game_dir, hash);
    } else {
        ra::compute_ps2_disc_hash(state_.paths.game_dir / "disc1_files", hash);
    }

    if (hash.empty()) {
        if (force || !ra_loaded_hash_.empty()) {
            ra_loaded_hash_.clear();
            ra_badges_prefetched_ = false;
            ra_client_.unload_game();
        }
        return;
    }

    if (force || hash != ra_loaded_hash_) {
        ra_loaded_hash_ = hash;
        ra_badges_prefetched_ = false;
        ra_client_.load_game_by_hash(hash);
    }
}

void LauncherApp::poll_ra_state() {
    ra_client_.idle();
    const ra::Snapshot snap = ra_client_.snapshot();
    if (snap.logged_in && !ra_token_persisted_ && !snap.token.empty()) {
        const std::string enc = ra::protect_token(snap.token);
        if (!enc.empty()) {
            global_cfg_.ra_username = snap.username;
            global_cfg_.ra_token_protected = enc;
            save_global_config(state_.paths.root_dir, global_cfg_);
            ra_token_persisted_ = true;
            ra_password_input_.clear();
            show_toast("Signed in to RetroAchievements as " + snap.display_name + " (Softcore)");
            sync_ra_for_active_game(true);
        }
    } else if (snap.logged_in && ra_loaded_hash_.empty() && !snap.game_loading && !snap.game_loaded) {
        sync_ra_for_active_game(false);
    }
    if (snap.game_loaded && !ra_badges_prefetched_ && !snap.achievements.empty()) {
        ra_badges_prefetched_ = true;
        ra_client_.prefetch_badges(128);
    }
}

void LauncherApp::render_ra_trophies(ID2D1RenderTarget *rt, D2D1_RECT_F area, float y, const Palette &pal) {
    const float pad = 22.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const ra::Snapshot snap = ra_client_.snapshot();
    const D2D1_COLOR_F ra_blue = col_rgba(88, 166, 255);
    const D2D1_COLOR_F ra_gold = col_rgba(250, 204, 72);

    // 1. Account / Sign-in Card
    if (!snap.logged_in) {
        const float card_h = 248.0f;
        const float card_w = std::min(680.0f, w);
        const float cx = x + (w - card_w) * 0.5f;
        const D2D1_RECT_F cr{cx, y + 12.0f, cx + card_w, y + 12.0f + card_h};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 12.0f, 12.0f);
        fill_hgrad_rounded(rt, crr, col_rgba(16, 24, 44, 240), col_rgba(22, 34, 62, 240));
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(ra_blue, 0.72f), &b)) && b) {
            rt->DrawRoundedRectangle(crr, b, 1.4f);
            b->Release();
        }

        draw_text(rt, "RETROACHIEVEMENTS (SOFTCORE)", fmt_pill_,
                  D2D1::RectF(cr.left + 22, cr.top + 16, cr.right - 22, cr.top + 34), ra_gold);
        draw_text(rt, "Sign in once to sync achievements across Koudelka, Shadow Hearts, Covenant & From the New World.",
                  fmt_small_, D2D1::RectF(cr.left + 22, cr.top + 36, cr.right - 22, cr.top + 56), pal.text_dim);

        const auto draw_input = [&](const std::string &id, int field_idx, const std::string &label,
                                    const std::string &value, bool mask, float fy) {
            draw_text(rt, label, fmt_small_, D2D1::RectF(cr.left + 22, fy, cr.left + 130, fy + 32), pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const D2D1_RECT_F ir{cr.left + 132, fy, cr.right - 24, fy + 32};
            const bool editing = (ra_edit_field_ == field_idx);
            const bool hov = (hovered_id_ == id);
            ID2D1SolidColorBrush *ib = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(editing ? col_rgba(26, 40, 74, 250) : (hov ? pal.card_hover : col_rgba(12, 16, 28, 240)), &ib)) && ib) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(ir, 6, 6), ib);
                ib->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(editing ? ra_gold : (hov ? ra_blue : pal.border), &ib)) && ib) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(ir, 6, 6), ib, editing ? 1.6f : 1.0f);
                ib->Release();
            }
            std::string shown = mask ? std::string(value.size(), '*') : value;
            if (editing) shown += "|";
            else if (shown.empty()) shown = (field_idx == 1) ? "Click to enter RetroAchievements username" : "Click to enter password (never saved)";
            draw_text(rt, shown, fmt_body_, D2D1::RectF(ir.left + 10, ir.top, ir.right - 10, ir.bottom),
                      value.empty() && !editing ? pal.text_dim : col_rgba(244, 248, 255),
                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hits_.push_back({id, ir, [this, field_idx]() {
                ra_edit_field_ = field_idx;
            }, nullptr, false});
        };

        draw_input("ra_in_user", 1, "Username", ra_username_input_, false, cr.top + 68.0f);
        draw_input("ra_in_pass", 2, "Password", ra_password_input_, true, cr.top + 110.0f);

        const std::string btn_lbl = snap.logging_in ? "Signing in..." : "Sign In to RetroAchievements";
        draw_button(rt, "ra_btn_login", D2D1::RectF(cr.left + 132, cr.top + 154, cr.left + 382, cr.top + 190),
                    btn_lbl, with_a(ra_blue, 0.35f), ra_blue, col_rgba(255, 252, 244), false, [this]() {
                        if (ra_username_input_.empty() || ra_password_input_.empty()) {
                            show_toast("Enter both RetroAchievements username and password.");
                            return;
                        }
                        ra_edit_field_ = 0;
                        ra_token_persisted_ = false;
                        ra_client_.login_with_password(ra_username_input_, ra_password_input_);
                        ra_password_input_.clear();
                    });

        const std::string note = !snap.login_error.empty()
            ? ("Error: " + snap.login_error)
            : (!snap.status_message.empty()
                ? snap.status_message
                : "Password is used once to obtain a revocable token encrypted with Windows DPAPI.");
        draw_text(rt, note, fmt_small_, D2D1::RectF(cr.left + 22, cr.top + 202, cr.right - 22, cr.bottom - 10),
                  !snap.login_error.empty() ? col_rgba(255, 130, 130) : pal.text_dim);
        return;
    }

    // 2. Signed-In Account & Game Summary Bar
    const D2D1_RECT_F bar{x, y, x + w, y + 62.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(bar, 10, 10), col_rgba(16, 26, 52, 238), col_rgba(22, 36, 68, 238));
    {
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(ra_blue, 0.7f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(bar, 10, 10), b, 1.2f);
            b->Release();
        }
    }

    const std::string user_hdr = "Signed in as " + snap.display_name + "  •  " +
                                 std::to_string(snap.score_softcore) + " Softcore pts  •  Softcore Mode";
    draw_text(rt, user_hdr, fmt_body_, D2D1::RectF(bar.left + 16, bar.top + 8, bar.right - 230, bar.top + 30), ra_gold);

    std::string sub_line;
    if (snap.game_loaded) {
        const int pct = snap.num_total > 0 ? static_cast<int>((snap.num_unlocked * 100u) / snap.num_total) : 0;
        sub_line = snap.game_title + "  •  " + std::to_string(snap.num_unlocked) + " / " +
                   std::to_string(snap.num_total) + " Unlocked (" + std::to_string(pct) + "%)  •  " +
                   std::to_string(snap.points_unlocked) + "/" + std::to_string(snap.points_total) + " pts";
        if (!snap.rich_presence.empty()) sub_line += "  •  " + snap.rich_presence;
    } else if (snap.game_loading) {
        sub_line = "Loading RetroAchievements set for " + std::string(game_profile(active_game_).full_title) + "...";
    } else if (snap.game_unrecognized) {
        sub_line = "Unrecognized disc hash (" + ra_loaded_hash_ + ") — patched/non-standard ELF; RA inactive.";
    } else if (ra_loaded_hash_.empty()) {
        sub_line = "Disc not staged yet for " + std::string(game_profile(active_game_).full_title) + " — install game to match RA hash.";
    } else {
        sub_line = snap.status_message.empty() ? "Ready" : snap.status_message;
    }
    draw_text(rt, sub_line, fmt_small_, D2D1::RectF(bar.left + 16, bar.top + 34, bar.right - 230, bar.top + 54), pal.text_dim);

    draw_button(rt, "ra_btn_refresh", D2D1::RectF(bar.right - 208, bar.top + 14, bar.right - 116, bar.top + 46),
                "Refresh", pal.card_hover, ra_blue, col_rgba(235, 244, 255), false, [this]() {
                    sync_ra_for_active_game(true);
                });
    draw_button(rt, "ra_btn_logout", D2D1::RectF(bar.right - 108, bar.top + 14, bar.right - 14, bar.top + 46),
                "Sign Out", col_rgba(74, 24, 34, 230), col_rgba(220, 102, 112), col_rgba(255, 220, 224), false, [this]() {
                    ra_client_.logout();
                    global_cfg_.ra_username.clear();
                    global_cfg_.ra_token_protected.clear();
                    save_global_config(state_.paths.root_dir, global_cfg_);
                    ra_username_input_.clear();
                    ra_password_input_.clear();
                    ra_loaded_hash_.clear();
                    ra_token_persisted_ = false;
                    ra_badges_prefetched_ = false;
                    show_toast("Signed out of RetroAchievements.");
                });

    y += 72.0f;

    // 3. Status Filter Strip (All / Unlocked / Locked)
    static const char *const kRaSt[3] = {"All", "Unlocked", "Locked"};
    float fx = x;
    for (int st = 0; st < 3; ++st) {
        const float pw = (st == 0) ? 58.0f : 82.0f;
        const D2D1_RECT_F fr{fx, y, fx + pw, y + 26.0f};
        const bool active = (ra_status_filter_ == st);
        const std::string fid = "ra_st_" + std::to_string(st);
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(active ? with_a(ra_blue, 0.35f) : (hovered_id_ == fid ? pal.card_hover : pal.card_bg), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(fr, 12, 12), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(active ? ra_blue : pal.border, &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(fr, 12, 12), b, active ? 1.4f : 1.0f);
            b->Release();
        }
        draw_text(rt, kRaSt[st], fmt_small_, fr, active ? col_rgba(255, 252, 244) : pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({fid, fr, [this, st]() {
            ra_status_filter_ = st;
            ra_scroll_ = 0;
        }, nullptr, false});
        fx += pw + 8.0f;
    }
    y += 34.0f;

    // 4. Filtered RA Achievement List with Cached PNG Badges
    std::vector<const ra::AchievementItem *> items;
    items.reserve(snap.achievements.size());
    for (const auto &a : snap.achievements) {
        if (ra_status_filter_ == 1 && !a.unlocked) continue;
        if (ra_status_filter_ == 2 && a.unlocked) continue;
        items.push_back(&a);
    }

    if (items.empty()) {
        const D2D1_RECT_F er{x, y + 12.0f, x + w, y + 116.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(er, 10, 10), pal.card_bg, lerp_col(pal.card_bg, pal.bg_bot, 0.4f));
        const std::string msg = snap.game_loading
            ? "Fetching RetroAchievements list..."
            : (snap.game_loaded ? "No achievements match this filter."
                                : "No RetroAchievements set loaded for this game. Built-in Nocturne Trophies remain active.");
        draw_text(rt, msg, fmt_body_, er, pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    const float row_h = 66.0f;
    const float row_gap = 6.0f;
    const float list_h = std::max(120.0f, area.bottom - y - 14.0f);
    const int visible = std::max(1, static_cast<int>(list_h / (row_h + row_gap)));
    const int max_scroll = std::max(0, static_cast<int>(items.size()) - visible);
    ra_scroll_ = std::clamp(ra_scroll_, 0, max_scroll);

    for (int i = 0; i < visible && (ra_scroll_ + i) < static_cast<int>(items.size()); ++i) {
        const ra::AchievementItem &a = *items[static_cast<std::size_t>(ra_scroll_ + i)];
        const float ry = y + static_cast<float>(i) * (row_h + row_gap);
        const D2D1_RECT_F rr{x, ry, x + w, ry + row_h};
        const D2D1_ROUNDED_RECT rrr = D2D1::RoundedRect(rr, 8, 8);
        fill_hgrad_rounded(rt, rrr,
                           a.unlocked ? col_rgba(20, 32, 58, 232) : pal.card_bg,
                           a.unlocked ? col_rgba(26, 40, 66, 232) : lerp_col(pal.card_bg, pal.bg_bot, 0.35f));
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(a.unlocked ? with_a(ra_gold, 0.72f) : pal.border, &b)) && b) {
            rt->DrawRoundedRectangle(rrr, b, a.unlocked ? 1.3f : 0.9f);
            b->Release();
        }

        // Cached 48x48 badge PNG
        const D2D1_RECT_F br{rr.left + 10.0f, rr.top + 9.0f, rr.left + 58.0f, rr.top + 57.0f};
        const std::filesystem::path bpath = ra_client_.badge_cache_path(a.badge_name, !a.unlocked);
        if (ID2D1Bitmap *bmp = (!bpath.empty() ? load_bitmap_cached(rt, bpath, 64, 64) : nullptr)) {
            rt->DrawBitmap(bmp, br, a.unlocked ? 1.0f : 0.65f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(12, 18, 34, 240), &b)) && b) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(br, 6, 6), b);
                b->Release();
            }
            draw_text(rt, "RA", fmt_pill_, br, a.unlocked ? ra_gold : pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        // Title + Description
        const float tx = rr.left + 70.0f;
        draw_text(rt, a.title, fmt_body_, D2D1::RectF(tx, rr.top + 10.0f, rr.right - 140.0f, rr.top + 32.0f),
                  a.unlocked ? col_rgba(255, 250, 238) : pal.text);
        draw_text(rt, a.description, fmt_small_, D2D1::RectF(tx, rr.top + 34.0f, rr.right - 140.0f, rr.bottom - 8.0f),
                  pal.text_dim);

        // Right-side points + unlocked/type pill
        const std::string pts_lbl = std::to_string(a.points) + " pts";
        draw_text(rt, pts_lbl, fmt_body_, D2D1::RectF(rr.right - 130.0f, rr.top + 10.0f, rr.right - 14.0f, rr.top + 32.0f),
                  ra_gold, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        std::string status_lbl = a.unlocked ? "UNLOCKED" : (a.type == 1 ? "MISSABLE" : (a.type == 2 ? "PROGRESSION" : (a.type == 3 ? "WIN" : "LOCKED")));
        draw_text(rt, status_lbl, fmt_small_, D2D1::RectF(rr.right - 130.0f, rr.top + 34.0f, rr.right - 14.0f, rr.bottom - 8.0f),
                  a.unlocked ? pal.good : (a.type == 1 ? pal.warn : pal.text_dim),
                  DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
}

void LauncherApp::render_trophies(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 22.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    float y = area.top + 14.0f;

    // Header + Source Toggle (Nocturne / RetroAchievements) + Achievement Mode
    const int tot = static_cast<int>(state_.trophies.size());
    {
        float hdr_x = x;
        draw_text(rt, "Trophy Gallery", fmt_h1_, D2D1::RectF(hdr_x, y, hdr_x + 210, y + 30), pal.accent);
        hdr_x += 190.0f;

        const auto src_pill = [&](const std::string &id, float pw, const std::string &lbl, bool active, D2D1_COLOR_F ac, std::function<void()> fn) {
            const D2D1_RECT_F r{hdr_x, y + 2, hdr_x + pw, y + 28};
            const bool hov = (hovered_id_ == id);
            ID2D1SolidColorBrush *b = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(active ? with_a(ac, 0.35f) : (hov ? pal.card_hover : pal.card_bg), &b)) && b) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b);
                b->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(active ? ac : pal.border, &b)) && b) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b, active ? 1.5f : 1.0f);
                b->Release();
            }
            draw_text(rt, lbl, fmt_small_, r, active ? col_rgba(255, 252, 244) : pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            hits_.push_back({id, r, std::move(fn), nullptr, false});
            hdr_x += pw + 8.0f;
        };

        src_pill("tr_src_nocturne", 96.0f, "Nocturne", trophy_source_ == 0, pal.accent, [this]() {
            audio_.play(SoundCue::TabSwitch);
            trophy_source_ = 0;
            ra_edit_field_ = 0;
        });
        src_pill("tr_src_ra", 148.0f, "RetroAchievements", trophy_source_ == 1, col_rgba(88, 166, 255), [this]() {
            audio_.play(SoundCue::TabSwitch);
            trophy_source_ = 1;
            sync_ra_for_active_game(false);
        });

        // Global Achievement Mode selector (Both [default] / Nocturne Only / RetroAchievements Only)
        const std::string mode_txt = std::string("Mode: ") + ra::mode_label(global_cfg_.achievement_mode);
        src_pill("tr_ach_mode", 186.0f, mode_txt, false, col_rgba(250, 204, 72), [this]() {
            const int next = (static_cast<int>(global_cfg_.achievement_mode) + 1) % static_cast<int>(ra::AchievementMode::Count);
            global_cfg_.achievement_mode = static_cast<ra::AchievementMode>(next);
            save_global_config(state_.paths.root_dir, global_cfg_);
            show_toast(std::string("Achievement Mode: ") + ra::mode_label(global_cfg_.achievement_mode));
            audio_.play(SoundCue::Click);
        });
    }

    if (trophy_source_ == 1) {
        render_ra_trophies(rt, area, y + 38.0f, pal);
        return;
    }

    if (tot == 0) {
        const GameProfile &prof = game_profile(active_game_);
        y += 56.0f;

        const float card_w = std::min(680.0f, w);
        const float card_h = 330.0f;
        const float cx0 = x + (w - card_w) * 0.5f;
        const float cy0 = y + std::max(0.0f, (area.bottom - y - card_h) * 0.35f);
        const D2D1_RECT_F cr{cx0, cy0, cx0 + card_w, cy0 + card_h};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 14.0f, 14.0f);
        fill_hgrad_rounded(rt, crr, pal.card_bg, lerp_col(pal.card_bg, pal.bg_bot, 0.45f));
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border_hi, 0.72f), &b)) && b) {
            rt->DrawRoundedRectangle(crr, b, 1.4f);
            b->Release();
        }
        const float mcx = (cr.left + cr.right) * 0.5f;
        const float mcy = cr.top + 78.0f;
        fill_radial_glow(rt, mcx, mcy, 96.0f, 96.0f, with_a(pal.accent_crimson, 0.30f), with_a(pal.accent_crimson, 0.0f));
        draw_medallion_d2d(rt, mcx, mcy, 42.0f, 4, pal.bg_top, pal.accent_crimson, pal.border_hi, pal.accent, false, false);

        draw_text(rt, "CHRONICLE IN PROGRESS", fmt_pill_,
                  D2D1::RectF(cr.left + 24, mcy + 54, cr.right - 24, mcy + 72), pal.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        draw_text(rt, std::string(prof.full_title) + " Achievements", fmt_h1_,
                  D2D1::RectF(cr.left + 24, mcy + 76, cr.right - 24, mcy + 110), pal.text,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        draw_text(rt, std::string("The custom achievement chronicle for ") + prof.full_title +
                      " (" + prof.era_subtitle + ") will awaken alongside its native PC port. "
                      "You can already pre-configure graphics, audio, and disc staging in this hub.",
                  fmt_body_, D2D1::RectF(cr.left + 44, mcy + 118, cr.right - 44, mcy + 178), pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

        const float bw = 200.0f;
        draw_button(rt, "tr_back_home", D2D1::RectF(mcx - bw - 8.0f, cr.bottom - 56.0f, mcx - 8.0f, cr.bottom - 18.0f),
                    nocturne::i18n::tr("launcher.trophies.back_home", "Back to Home"), pal.card_hover, pal.border, pal.text, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        page_ = Page::Home;
                    });
        draw_button(rt, "tr_back_trilogy", D2D1::RectF(mcx + 8.0f, cr.bottom - 56.0f, mcx + bw + 8.0f, cr.bottom - 18.0f),
                    nocturne::i18n::tr("launcher.trophies.back_trilogy", "<- Return to Quadrilogy"), with_a(pal.accent_crimson, 0.55f), pal.border_hi, col_rgba(255, 248, 230), false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        return_to_trilogy();
                    });
        return;
    }

    const int pct = tot > 0 ? (state_.trophies_unlocked * 100 / tot) : 0;
    y += 36.0f;
    draw_text(rt, std::to_string(state_.trophies_unlocked) + " / " + std::to_string(tot) + " Unlocked  (" + std::to_string(pct) + "%)",
              fmt_body_, D2D1::RectF(x, y + 4, x + 320, y + 26), pal.text_dim);

    float rx = x + w;
    const auto top_pill = [&](const std::string &id, float pw, const std::string &lbl, bool active, D2D1_COLOR_F active_c, std::function<void()> fn) {
        rx -= pw;
        const D2D1_RECT_F r{rx, y + 2, rx + pw, y + 28};
        const bool hov = (hovered_id_ == id);
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(active ? with_a(active_c, 0.35f) : (hov ? pal.card_hover : pal.card_bg), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(active ? active_c : pal.border, &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 13, 13), b, active ? 1.4f : 1.0f);
            b->Release();
        }
        draw_text(rt, lbl, fmt_small_, r, active ? col_rgba(255, 252, 244) : pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        hits_.push_back({id, r, std::move(fn), nullptr, false});
        rx -= 8.0f;
    };

    top_pill("tr_sec", 122.0f, reveal_secrets_ ? "Secrets: Shown" : "Reveal Secrets", reveal_secrets_, col_rgba(110, 231, 200), [this]() {
        reveal_secrets_ = !reveal_secrets_;
    });
    static const char *const kStLbl[3] = {"All", "Unlocked", "Locked"};
    for (int st = 2; st >= 0; --st) {
        top_pill("tr_st_" + std::to_string(st), st == 0 ? 52.0f : 78.0f, kStLbl[st], trophy_status_ == st, pal.accent, [this, st]() {
            trophy_status_ = st;
            trophy_selected_ = 0;
            trophy_scroll_ = 0;
        });
    }
    y += 40.0f;

    // 8-Tab Tier Strip (All -> Mark -> Sigil -> Crest -> Sovereign -> Follies -> Curiosities -> Covenant)
    const float tgap = 6.0f;
    const float tw = (w - tgap * 7.0f) / 8.0f;
    for (int t = 0; t < 8; ++t) {
        const auto &tab_spec = achievements::kGalleryTierTabs[static_cast<std::size_t>(t)];
        const float tx = x + static_cast<float>(t) * (tw + tgap);
        const D2D1_RECT_F tr{tx, y, tx + tw, y + 32.0f};
        const bool active = (trophy_tier_ == tab_spec.tier_filter);
        const std::string tid = "tr_tier_" + std::to_string(t);
        std::uint32_t gl_u, gr_u, bdr_u, acc_u;
        if (tab_spec.tier_filter < 0) {
            gl_u = achievements::catalog_rgba(56, 40, 24);
            gr_u = achievements::catalog_rgba(136, 94, 40);
            bdr_u = achievements::catalog_rgba(244, 208, 120);
            acc_u = achievements::catalog_rgba(255, 230, 150);
        } else {
            achievements::catalog_theme_colors(static_cast<achievements::Tier>(tab_spec.tier_filter), state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
        }
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(tr, 7, 7);
        if (active) {
            fill_hgrad_rounded(rt, rr, from_u32(gl_u), from_u32(gr_u));
        } else {
            ID2D1SolidColorBrush *b = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(hovered_id_ == tid ? pal.card_hover : pal.card_bg, &b)) && b) {
                rt->FillRoundedRectangle(rr, b);
                b->Release();
            }
        }
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(active ? from_u32(bdr_u) : with_a(pal.border, 0.5f), &b)) && b) {
            rt->DrawRoundedRectangle(rr, b, active ? 1.5f : 1.0f);
            b->Release();
        }
        const int cu = (tab_spec.tier_filter < 0) ? state_.trophies_unlocked : state_.tier_unlocked[tab_spec.tier_filter];
        const int ct = (tab_spec.tier_filter < 0) ? tot : state_.tier_total[tab_spec.tier_filter];
        draw_text(rt, std::string(tab_spec.label) + " (" + std::to_string(cu) + "/" + std::to_string(ct) + ")",
                  fmt_pill_, tr, active ? col_rgba(255, 252, 242) : lerp_col(from_u32(acc_u), pal.text_dim, 0.6f),
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const int target_filter = tab_spec.tier_filter;
        hits_.push_back({tid, tr, [this, target_filter]() {
            trophy_tier_ = target_filter;
            trophy_selected_ = 0;
            trophy_scroll_ = 0;
        }, nullptr, false});
    }
    y += 42.0f;

    // Build filtered list
    std::vector<std::size_t> filtered;
    for (std::size_t i = 0; i < state_.trophies.size(); ++i) {
        const auto &e = state_.trophies[i];
        if (trophy_tier_ >= 0 && static_cast<int>(e.tier) != trophy_tier_) continue;
        if (trophy_status_ == 1 && !e.unlocked) continue;
        if (trophy_status_ == 2 && e.unlocked) continue;
        filtered.push_back(i);
    }
    const int n = static_cast<int>(filtered.size());
    const int vis = 7;
    trophy_selected_ = n > 0 ? std::clamp(trophy_selected_, 0, n - 1) : 0;
    trophy_scroll_ = n > vis ? std::clamp(trophy_scroll_, 0, n - vis) : 0;

    // Two-column Trophy Deck + Right Showcase Inspector
    const float body_h = area.bottom - y - 16.0f;
    const float col_gap = 16.0f;
    const float left_w = (w - col_gap) * 0.58f;
    const float right_x = x + left_w + col_gap;
    const float right_w = w - left_w - col_gap;
    const float sb_w = 8.0f;
    const float card_w = left_w - sb_w - 8.0f;
    const float card_gap = 8.0f;
    const float card_h = (body_h - card_gap * static_cast<float>(vis - 1)) / static_cast<float>(vis);

    if (n == 0) {
        draw_text(rt, "No trophies match the current filter.", fmt_h2_, D2D1::RectF(x + 16, y + 24, x + card_w, y + 60), pal.text_dim);
    } else {
        for (int r = 0; r < std::min(n, vis); ++r) {
            const int idx = trophy_scroll_ + r;
            const auto &e = state_.trophies[filtered[static_cast<std::size_t>(idx)]];
            const bool sel = (idx == trophy_selected_);
            const bool masked = e.secret && !e.unlocked && !reveal_secrets_;
            const float cy = y + static_cast<float>(r) * (card_h + card_gap);
            const D2D1_RECT_F cr{x, cy, x + card_w, cy + card_h};
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cr, 9, 9);
            const std::string cid = "tr_card_" + std::to_string(r);

            std::uint32_t gl_u, gr_u, bdr_u, acc_u;
            achievements::catalog_theme_colors(e.tier, state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
            const D2D1_COLOR_F gl = from_u32(gl_u), gr = from_u32(gr_u), bdr = from_u32(bdr_u), acc = from_u32(acc_u);

            if (sel) {
                fill_hgrad_rounded(rt, rr, lerp_col(gl, pal.card_hover, 0.25f), lerp_col(gr, pal.card_hover, 0.25f));
            } else if (e.unlocked) {
                fill_hgrad_rounded(rt, rr, with_a(gl, 0.72f), with_a(gr, 0.58f));
            } else {
                ID2D1SolidColorBrush *b = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(hovered_id_ == cid ? pal.card_hover : pal.card_bg, &b)) && b) {
                    rt->FillRoundedRectangle(rr, b);
                    b->Release();
                }
            }
            ID2D1SolidColorBrush *b = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(sel ? pal.border_hi : (e.unlocked ? with_a(bdr, 0.75f) : with_a(pal.border, 0.45f)), &b)) && b) {
                rt->DrawRoundedRectangle(rr, b, sel ? 1.8f : 1.0f);
                b->Release();
            }

            // Medallion
            const float mr = std::min(22.0f, card_h * 0.36f);
            draw_medallion_d2d(rt, cr.left + 14.0f + mr, (cr.top + cr.bottom) * 0.5f, mr,
                               static_cast<int>(e.tier), gl, gr, bdr, acc, e.unlocked, masked);

            // Title & Description
            const float tx = cr.left + 26.0f + mr * 2.0f;
            float right_limit = cr.right - 12.0f;
            if (e.unlocked) {
                const std::string dt = e.unlocked_at.size() >= 10 ? e.unlocked_at.substr(0, 10) : "UNLOCKED";
                const D2D1_RECT_F dr{right_limit - 82.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(20, 74, 56, 0.9f), &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(dr, 9, 9), b);
                    b->Release();
                }
                draw_text(rt, dt, fmt_pill_, dr, pal.good, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 88.0f;
            } else if (e.missable && !masked) {
                const D2D1_RECT_F mr_rect{right_limit - 74.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(92, 46, 16, 0.92f), &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(mr_rect, 9, 9), b);
                    b->Release();
                }
                draw_text(rt, "MISSABLE", fmt_pill_, mr_rect, pal.warn, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 80.0f;
            } else if (masked) {
                const D2D1_RECT_F sr{right_limit - 62.0f, cr.top + 8.0f, right_limit, cr.top + 26.0f};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(18, 56, 54, 0.9f), &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 9, 9), b);
                    b->Release();
                }
                draw_text(rt, "SECRET", fmt_pill_, sr, col_rgba(162, 245, 222), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                right_limit -= 68.0f;
            }

            draw_text(rt, masked ? "Secret Achievement" : e.title, fmt_card_title_,
                      D2D1::RectF(tx, cr.top + 8.0f, right_limit, cr.top + 28.0f),
                      sel ? col_rgba(255, 252, 240) : (e.unlocked ? acc : pal.text));
            draw_text(rt, masked ? "Hidden Curiosity — click Reveal Secrets to view hint." : e.description, fmt_small_,
                      D2D1::RectF(tx, cr.top + 30.0f, cr.right - 14.0f, cr.bottom - 8.0f),
                      sel ? col_rgba(232, 232, 242) : pal.text_dim);

            hits_.push_back({cid, cr, [this, idx]() { trophy_selected_ = idx; }, nullptr, false});
        }
    }

    // Scrollbar
    const D2D1_RECT_F sb{x + card_w + 8.0f, y, x + card_w + 8.0f + sb_w, y + body_h};
    ID2D1SolidColorBrush *sbr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 24, 38, 0.88f), &sbr)) && sbr) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 4, 4), sbr);
        sbr->Release();
    }
    if (n > vis) {
        const float th = std::max(28.0f, body_h * static_cast<float>(vis) / static_cast<float>(n));
        const float ty = y + (body_h - th) * static_cast<float>(trophy_scroll_) / static_cast<float>(n - vis);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 3, 3), pal.accent_crimson, pal.accent);
        hits_.push_back({"tr_scroll", D2D1::RectF(sb.left - 4, sb.top, sb.right + 4, sb.bottom), nullptr, [this, n](float t) {
            trophy_scroll_ = std::clamp(static_cast<int>(t * static_cast<float>(n - 7) + 0.5f), 0, std::max(0, n - 7));
        }, true});
    }

    // Right Showcase Inspector Panel
    const D2D1_RECT_F insp{right_x, y, right_x + right_w, y + body_h};
    const D2D1_ROUNDED_RECT irr = D2D1::RoundedRect(insp, 11, 11);
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &sbr)) && sbr) {
        rt->FillRoundedRectangle(irr, sbr);
        sbr->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.65f), &sbr)) && sbr) {
        rt->DrawRoundedRectangle(irr, sbr, 1.2f);
        sbr->Release();
    }

    if (n > 0) {
        const auto &e = state_.trophies[filtered[static_cast<std::size_t>(trophy_selected_)]];
        const bool masked = e.secret && !e.unlocked && !reveal_secrets_;
        std::uint32_t gl_u, gr_u, bdr_u, acc_u;
        achievements::catalog_theme_colors(e.tier, state_.settings.toast_theme, gl_u, gr_u, bdr_u, acc_u);
        const D2D1_COLOR_F gl = from_u32(gl_u), gr = from_u32(gr_u), bdr = from_u32(bdr_u), acc = from_u32(acc_u);

        const float mcx = (insp.left + insp.right) * 0.5f;
        const float mcy = insp.top + 64.0f;
        draw_medallion_d2d(rt, mcx, mcy, 38.0f, static_cast<int>(e.tier), gl, gr, bdr, acc, e.unlocked, masked);

        draw_text(rt, masked ? "Secret Achievement" : e.title, fmt_h2_,
                  D2D1::RectF(insp.left + 16, mcy + 48, insp.right - 16, mcy + 76),
                  e.unlocked ? acc : pal.text, DWRITE_TEXT_ALIGNMENT_CENTER);

        const std::string sub_meta = std::string(achievements::catalog_tier_name(e.tier)) + "  •  " +
                                     (e.unlocked ? ("Unlocked " + e.unlocked_at) : (e.missable && !masked ? "Locked (Missable)" : "Locked"));
        draw_text(rt, sub_meta, fmt_small_, D2D1::RectF(insp.left + 16, mcy + 78, insp.right - 16, mcy + 98),
                  e.unlocked ? pal.good : (e.missable && !masked ? pal.warn : pal.text_dim), DWRITE_TEXT_ALIGNMENT_CENTER);

        draw_text(rt, masked ? "Explore 1915 Europe & Japan or click Reveal Secrets to unveil its unlock condition." : e.description,
                  fmt_body_, D2D1::RectF(insp.left + 20, mcy + 108, insp.right - 20, mcy + 178), pal.text,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

        // Captured Screenshot OR Tier Mastery Breakdown
        const float bot_y = mcy + 190.0f;
        ID2D1Bitmap *shot = (e.unlocked && !e.screenshot_path.empty())
            ? load_bitmap_cached(rt, e.screenshot_path, 360, 220) : nullptr;
        if (shot) {
            draw_text(rt, "CAPTURED MOMENT", fmt_pill_, D2D1::RectF(insp.left + 20, bot_y, insp.right - 20, bot_y + 18), pal.accent);
            const D2D1_RECT_F fr{insp.left + 20, bot_y + 22, insp.right - 20, insp.bottom - 18};
            rt->DrawBitmap(shot, fr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            if (SUCCEEDED(rt->CreateSolidColorBrush(bdr, &sbr)) && sbr) {
                rt->DrawRectangle(fr, sbr, 1.4f);
                sbr->Release();
            }
        } else {
            draw_text(rt, "TIER MASTERY BREAKDOWN", fmt_pill_, D2D1::RectF(insp.left + 20, bot_y, insp.right - 20, bot_y + 18), pal.accent);
            static constexpr int kOrd[6] = {0, 1, 2, 3, 5, 6};
            static const char *const kNam[6] = {"Mark", "Sigil", "Crest", "Sovereign", "Follies", "Curiosities"};
            float my = bot_y + 26.0f;
            for (int k = 0; k < 6; ++k) {
                const int ti = kOrd[k];
                std::uint32_t mgl, mgr, mbdr, macc;
                achievements::catalog_theme_colors(static_cast<achievements::Tier>(ti), state_.settings.toast_theme, mgl, mgr, mbdr, macc);
                draw_text(rt, kNam[k], fmt_small_, D2D1::RectF(insp.left + 20, my, insp.left + 96, my + 18), from_u32(macc));
                const D2D1_RECT_F mb{insp.left + 98, my + 5, insp.right - 66, my + 13};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(20, 22, 36), &sbr)) && sbr) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(mb, 4, 4), sbr);
                    sbr->Release();
                }
                const float rat = state_.tier_total[ti] > 0 ? static_cast<float>(state_.tier_unlocked[ti]) / static_cast<float>(state_.tier_total[ti]) : 0.0f;
                if (rat > 0.001f) {
                    const float fw = std::max(6.0f, (mb.right - mb.left) * rat);
                    fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(mb.left, mb.top, mb.left + fw, mb.bottom), 4, 4),
                                       from_u32(mbdr), from_u32(macc));
                }
                draw_text(rt, std::to_string(state_.tier_unlocked[ti]) + "/" + std::to_string(state_.tier_total[ti]),
                          fmt_small_, D2D1::RectF(insp.right - 62, my, insp.right - 20, my + 18), pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
                my += 26.0f;
            }
        }
    }
}

void LauncherApp::render_saves_media(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 24.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    const float y0 = area.top + 14.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.saves.title", "Saves & Media"), fmt_h1_, D2D1::RectF(x, y0, x + 224, y0 + 30), pal.accent);

    // Sub-tabs: [Save States (0-9)]  [Screenshots Gallery]
    draw_button(rt, "sm_tab_0", D2D1::RectF(x + 232, y0, x + 404, y0 + 32),
                nocturne::i18n::tr_fmt("launcher.saves.tab_states", "Save States ({0}/10)", {std::to_string(state_.occupied_slots)}),
                saves_subtab_ == 0 ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                saves_subtab_ == 0 ? pal.border_hi : pal.border, pal.text, false, [this]() {
                    saves_subtab_ = 0; media_scroll_ = 0.0f; armed_delete_slot_ = -1;
                });
    draw_button(rt, "sm_tab_1", D2D1::RectF(x + 414, y0, x + 586, y0 + 32),
                nocturne::i18n::tr_fmt("launcher.saves.tab_shots", "Screenshots ({0})", {std::to_string(state_.screenshots.size())}),
                saves_subtab_ == 1 ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                saves_subtab_ == 1 ? pal.border_hi : pal.border, pal.text, false, [this]() {
                    saves_subtab_ = 1; media_scroll_ = 0.0f; armed_delete_slot_ = -1;
                });
    draw_button(rt, "sm_export_bundle", D2D1::RectF(x + w - 316, y0, x + w - 158, y0 + 32),
                nocturne::i18n::tr("launcher.saves.export_zip", "Export .zip Bundle"), with_a(pal.accent_crimson, 0.45f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    export_save_bundle(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    draw_button(rt, "sm_open", D2D1::RectF(x + w - 150, y0, x + w, y0 + 32),
                nocturne::i18n::tr("launcher.saves.open_folder", "Open Folder"), pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    open_in_explorer(saves_subtab_ == 0 ? state_.paths.states_dir : state_.paths.screenshots_dir);
                });

    const D2D1_RECT_F view{x, y0 + 46.0f, x + w, area.bottom - 18.0f};
    const float view_h = view.bottom - view.top;
    rt->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = view;

    if (saves_subtab_ == 0) {
        const float gap = 12.0f;
        const float cw = (w - gap) * 0.5f;
        const float ch = 112.0f;
        const bool show_auto = state_.autosave_slot.exists;
        const float auto_h = show_auto ? 104.0f : 0.0f;
        const float auto_off = show_auto ? (auto_h + gap) : 0.0f;
        const float total_h = auto_off + 5.0f * (ch + gap);
        media_max_scroll_ = std::max(0.0f, total_h - view_h);
        media_scroll_ = std::clamp(media_scroll_, 0.0f, media_max_scroll_);

        if (show_auto) {
            const auto &as = state_.autosave_slot;
            const D2D1_RECT_F acr{view.left, view.top - media_scroll_, view.left + w, view.top - media_scroll_ + auto_h};
            const D2D1_ROUNDED_RECT arr = D2D1::RoundedRect(acr, 10, 10);
            fill_hgrad_rounded(rt, arr, with_a(pal.accent_crimson, 0.22f), pal.card_bg);
            ID2D1SolidColorBrush *ab = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &ab)) && ab) {
                rt->DrawRoundedRectangle(arr, ab, 1.3f);
                ab->Release();
            }
            const D2D1_RECT_F atr{acr.left + 12, acr.top + 10, acr.left + 140, acr.bottom - 10};
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 10, 18), &ab)) && ab) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(atr, 6, 6), ab);
                ab->Release();
            }
            if (ID2D1Bitmap *tb = load_slot_bitmap_cached(rt, as)) {
                rt->DrawBitmap(tb, atr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                draw_text(rt, "Autosave", fmt_small_, atr, pal.accent,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            const float atx = atr.right + 16.0f;
            draw_text(rt, "AREA AUTOSAVE" + (as.area.empty() ? std::string() : ("  —  " + as.area)),
                      fmt_card_title_, D2D1::RectF(atx, acr.top + 12, acr.right - 230, acr.top + 32), pal.accent);
            const std::string astats = "Disc " + std::to_string(as.disc) +
                                       (as.max_level > 0 ? ("  •  Lv " + std::to_string(as.max_level)) : "") +
                                       "  •  " + format_playtime(as.playtime_sec) + "  •  Rolling safety checkpoint";
            draw_text(rt, astats, fmt_body_, D2D1::RectF(atx, acr.top + 36, acr.right - 230, acr.top + 56), pal.text);
            draw_text(rt, as.timestamp + "  •  " + format_bytes(as.bytes), fmt_small_,
                      D2D1::RectF(atx, acr.top + 60, acr.right - 230, acr.top + 80), pal.text_dim);
            draw_button(rt, "play_slot_10", D2D1::RectF(acr.right - 216, acr.top + 32, acr.right - 122, acr.top + 68),
                        "Play Auto", state_.ready_to_play ? pal.accent_crimson : col_rgba(44, 40, 50),
                        pal.border_hi, col_rgba(255, 248, 232), false, [this]() {
                            if (state_.ready_to_play) launch_game(10);
                            else show_toast("Game executable missing — run Builder in Tools");
                        });
            const bool a_armed = (armed_delete_slot_ == 10);
            draw_button(rt, "del_slot_10", D2D1::RectF(acr.right - 114, acr.top + 32, acr.right - 12, acr.top + 68),
                        a_armed ? "Confirm Del" : "Delete",
                        a_armed ? col_rgba(168, 28, 46, 0.9f) : col_rgba(36, 24, 34, 0.85f),
                        a_armed ? pal.warn : pal.border, pal.text, false, [this]() {
                            if (armed_delete_slot_ != 10) {
                                armed_delete_slot_ = 10;
                                show_toast("Click 'Confirm Del' again to delete Area Autosave");
                                return;
                            }
                            armed_delete_slot_ = -1;
                            if (delete_save_slot(state_.paths, 10)) {
                                clear_bitmap_caches();
                                load_save_slots(state_);
                                show_toast("Deleted Area Autosave");
                            }
                        });
        }

        for (int s = 0; s < 10; ++s) {
            const auto &sl = state_.slots[static_cast<std::size_t>(s)];
            const int col = s % 2, row = s / 2;
            const float cx = view.left + static_cast<float>(col) * (cw + gap);
            const float cy = view.top + auto_off - media_scroll_ + static_cast<float>(row) * (ch + gap);
            const D2D1_RECT_F cr{cx, cy, cx + cw, cy + ch};
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cr, 10, 10);

            ID2D1SolidColorBrush *b = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
                rt->FillRoundedRectangle(rr, b);
                b->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(sl.exists ? pal.border : with_a(pal.border, 0.35f), &b)) && b) {
                rt->DrawRoundedRectangle(rr, b, 1.0f);
                b->Release();
            }

            // Thumbnail box (128x90)
            const D2D1_RECT_F tr{cr.left + 12, cr.top + 11, cr.left + 140, cr.bottom - 11};
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 10, 18), &b)) && b) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 6, 6), b);
                b->Release();
            }
            if (ID2D1Bitmap *tb = load_slot_bitmap_cached(rt, sl)) {
                rt->DrawBitmap(tb, tr, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                draw_text(rt, sl.exists ? "No Preview" : "Empty", fmt_small_, tr, pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }

            const float tx = tr.right + 14.0f;
            draw_text(rt, "Slot " + std::to_string(s) + (sl.exists && !sl.area.empty() ? ("  —  " + sl.area) : ""),
                      fmt_card_title_, D2D1::RectF(tx, cr.top + 12, cr.right - 14, cr.top + 32),
                      sl.exists ? pal.accent : pal.text_dim);
            if (sl.exists) {
                const std::string stats = "Disc " + std::to_string(sl.disc) +
                                          (sl.max_level > 0 ? ("  •  Lv " + std::to_string(sl.max_level)) : "") +
                                          "  •  " + format_playtime(sl.playtime_sec);
                draw_text(rt, stats, fmt_body_, D2D1::RectF(tx, cr.top + 36, cr.right - 14, cr.top + 56), pal.text);
                draw_text(rt, sl.timestamp + "  •  " + format_bytes(sl.bytes), fmt_small_,
                          D2D1::RectF(tx, cr.top + 58, cr.right - 14, cr.top + 76), pal.text_dim);

                draw_button(rt, "play_slot_" + std::to_string(s), D2D1::RectF(cr.right - 200, cr.bottom - 34, cr.right - 122, cr.bottom - 10),
                            "Play",
                            state_.ready_to_play ? with_a(pal.accent_crimson, 0.80f) : col_rgba(44, 40, 50),
                            pal.border_hi, col_rgba(255, 248, 232), false, [this, s]() {
                                if (state_.ready_to_play) launch_game(s);
                                else show_toast("Game executable missing — run Builder in Tools");
                            });

                const bool armed = (armed_delete_slot_ == s);
                draw_button(rt, "del_slot_" + std::to_string(s), D2D1::RectF(cr.right - 114, cr.bottom - 34, cr.right - 12, cr.bottom - 10),
                            armed ? "Confirm Del" : "Delete",
                            armed ? col_rgba(168, 28, 46, 0.9f) : col_rgba(36, 24, 34, 0.85f),
                            armed ? pal.warn : pal.border, pal.text, false, [this, s]() {
                                if (armed_delete_slot_ != s) {
                                    armed_delete_slot_ = s;
                                    show_toast("Click 'Confirm Del' again to delete Slot " + std::to_string(s));
                                    return;
                                }
                                armed_delete_slot_ = -1;
                                if (delete_save_slot(state_.paths, s)) {
                                    clear_bitmap_caches();
                                    load_save_slots(state_);
                                    show_toast("Deleted Save Slot " + std::to_string(s));
                                }
                            });
            } else {
                draw_text(rt, "Press F5 in-game to save into this slot.", fmt_small_,
                          D2D1::RectF(tx, cr.top + 42, cr.right - 14, cr.top + 66), pal.text_dim);
            }
        }
    } else {
        if (state_.screenshots.empty()) {
            draw_text(rt, "No screenshots captured yet. Press F12 in-game or unlock an achievement!",
                      fmt_h2_, D2D1::RectF(view.left + 12, view.top + 30, view.right - 12, view.top + 70), pal.text_dim);
            media_max_scroll_ = 0.0f;
        } else {
            const int cols = 3;
            const float gap = 14.0f;
            const float cw = (w - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
            const float ch = 196.0f;
            const int rows = (static_cast<int>(state_.screenshots.size()) + cols - 1) / cols;
            media_max_scroll_ = std::max(0.0f, static_cast<float>(rows) * (ch + gap) - view_h);
            media_scroll_ = std::clamp(media_scroll_, 0.0f, media_max_scroll_);

            for (std::size_t i = 0; i < state_.screenshots.size(); ++i) {
                const int r = static_cast<int>(i) / cols, c = static_cast<int>(i) % cols;
                const float cx = view.left + static_cast<float>(c) * (cw + gap);
                const float cy = view.top - media_scroll_ + static_cast<float>(r) * (ch + gap);
                if (cy + ch < view.top - 20.0f || cy > view.bottom + 20.0f) continue;

                const auto &sh = state_.screenshots[i];
                const D2D1_RECT_F cr{cx, cy, cx + cw, cy + ch};
                const std::string sid = "shot_" + std::to_string(i);
                const bool hov = (hovered_id_ == sid);
                ID2D1SolidColorBrush *b = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.card_hover : pal.card_bg, &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(cr, 9, 9), b);
                    b->Release();
                }
                const D2D1_RECT_F ir{cr.left + 8, cr.top + 8, cr.right - 8, cr.bottom - 44};
                if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, sh.path, 340, 200)) {
                    rt->DrawBitmap(bmp, ir, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
                if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.border_hi : pal.border, &b)) && b) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(cr, 9, 9), b, hov ? 1.6f : 1.0f);
                    b->Release();
                }
                draw_text(rt, sh.display_name, fmt_small_, D2D1::RectF(cr.left + 10, cr.bottom - 38, cr.right - 10, cr.bottom - 20),
                          sh.is_achievement ? pal.accent : pal.text);
                draw_text(rt, sh.date_text, fmt_pill_, D2D1::RectF(cr.left + 10, cr.bottom - 20, cr.right - 10, cr.bottom - 4), pal.text_dim);
                push_hit({sid, cr, [this, sh]() {
                    lightbox_image_ = sh.path;
                    lightbox_title_ = sh.display_name + "  (" + sh.date_text + ")";
                }, nullptr, false});
            }
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}

void LauncherApp::start_update_check() {
    {
        std::lock_guard<std::mutex> lk(update_mu_);
        if (update_info_.checking) return;
        update_info_.checking = true;
        update_info_.channel = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
        update_info_.error.clear();
    }
    if (update_thread_.joinable()) {
        update_thread_.join();
    }
    const std::filesystem::path root_dir = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::filesystem::path script = state_.paths.update_script;
    const std::string channel = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
    HWND target_hwnd = hwnd_;

    update_thread_ = std::thread([this, root_dir, script, channel, target_hwnd]() {
        UpdateCheckResult res;
        res.checked = true;
        res.checking = false;
        res.channel = channel;

        std::error_code ec;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            res.ok = false;
            res.error = "Updater script (scripts/nocturne_update.py) not found in this folder.";
        } else {
            const std::filesystem::path portable_py = root_dir / "tools" / "portable" / "python" / "python.exe";
            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python.exe";
            const std::wstring wch = (channel == "nightly") ? L"nightly" : L"main";
            std::wstring cmd = L"\"" + py_exe + L"\" \"" + script.wstring() + L"\" --check --json --channel " + wch;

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
                    res.error = "Could not launch Python to check GitHub updates.";
                }
                if (h_write) CloseHandle(h_write);
                CloseHandle(h_read);
            } else {
                res.ok = false;
                res.error = "Could not create pipe for update checker.";
            }
        }
        {
            std::lock_guard<std::mutex> lk(update_mu_);
            update_info_ = std::move(res);
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            PostMessageW(target_hwnd, WM_PAINT, 0, 0);
            InvalidateRect(target_hwnd, nullptr, FALSE);
        }
    });
}

static std::string run_python_capture_stdout(const std::filesystem::path &root_dir, const std::wstring &cmd, DWORD timeout_ms = 20000) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr, h_write = nullptr;
    std::string output;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) return output;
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
        char buf[1024];
        DWORD got = 0;
        while (ReadFile(h_read, buf, sizeof buf, &got, nullptr) && got > 0) {
            output.append(buf, got);
        }
        WaitForSingleObject(pi.hProcess, timeout_ms);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    if (h_write) CloseHandle(h_write);
    CloseHandle(h_read);
    return output;
}

void LauncherApp::start_mod_catalog_fetch() {
    {
        std::lock_guard<std::mutex> lk(catalog_mu_);
        if (catalog_info_.loading || !catalog_installing_id_.empty()) return;
        catalog_info_.loading = true;
        catalog_info_.error.clear();
        catalog_game_slug_ = game_profile(active_game_).slug;
    }
    if (catalog_thread_.joinable()) catalog_thread_.join();

    const std::filesystem::path root_dir = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::filesystem::path install_dir = state_.paths.root_dir;
    const std::filesystem::path script = state_.paths.mods_script;
    const std::string slug = game_profile(active_game_).slug;
    const std::string channel = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
    HWND target_hwnd = hwnd_;

    catalog_thread_ = std::thread([this, root_dir, install_dir, script, slug, channel, target_hwnd]() {
        ModCatalogResult res;
        res.loaded = true;
        res.loading = false;
        std::error_code ec;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            res.ok = false;
            res.error = "Mod catalog helper (scripts/nocturne_mods.py) not found.";
        } else {
            const std::filesystem::path portable_py = root_dir / "tools" / "portable" / "python" / "python.exe";
            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python.exe";
            std::wstring cmd = L"\"" + py_exe + L"\" \"" + script.wstring() +
                               L"\" --list --game " + utf8_to_wide(slug) +
                               L" --channel " + utf8_to_wide(channel) +
                               L" --install-dir \"" + install_dir.wstring() + L"\"";
            const std::string out = run_python_capture_stdout(root_dir, cmd, 15000);
            res = parse_mod_catalog_json(out);
        }
        {
            std::lock_guard<std::mutex> lk(catalog_mu_);
            catalog_info_ = std::move(res);
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            PostMessageW(target_hwnd, WM_PAINT, 0, 0);
            InvalidateRect(target_hwnd, nullptr, FALSE);
        }
    });
}

void LauncherApp::start_mod_catalog_install(const std::string &mod_id) {
    {
        std::lock_guard<std::mutex> lk(catalog_mu_);
        if (catalog_info_.loading || !catalog_installing_id_.empty()) return;
        catalog_installing_id_ = mod_id;
    }
    if (catalog_thread_.joinable()) catalog_thread_.join();

    const std::filesystem::path root_dir = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
    const std::filesystem::path install_dir = state_.paths.root_dir;
    const std::filesystem::path script = state_.paths.mods_script;
    const std::string slug = game_profile(active_game_).slug;
    const std::string channel = (global_cfg_.update_channel == "nightly") ? "nightly" : "main";
    HWND target_hwnd = hwnd_;

    catalog_thread_ = std::thread([this, root_dir, install_dir, script, slug, channel, mod_id, target_hwnd]() {
        std::error_code ec;
        std::string toast_msg;
        ModCatalogResult updated_list;
        bool has_list = false;
        if (script.empty() || !std::filesystem::is_regular_file(script, ec)) {
            toast_msg = "Mod catalog helper (scripts/nocturne_mods.py) not found.";
        } else {
            const std::filesystem::path portable_py = root_dir / "tools" / "portable" / "python" / "python.exe";
            const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python.exe";
            std::wstring cmd = L"\"" + py_exe + L"\" \"" + script.wstring() +
                               L"\" --install " + utf8_to_wide(mod_id) +
                               L" --game " + utf8_to_wide(slug) +
                               L" --channel " + utf8_to_wide(channel) +
                               L" --install-dir \"" + install_dir.wstring() + L"\"";
            const std::string out = run_python_capture_stdout(root_dir, cmd, 25000);
            const bool ok = (mod_engine::Engine::json_num_field(out, "ok", 0.0) >= 0.5);
            if (ok) {
                const std::string nm = mod_engine::Engine::json_field(out, "name");
                const std::string ver = mod_engine::Engine::json_field(out, "version");
                toast_msg = "Installed " + (nm.empty() ? mod_id : nm) + (ver.empty() ? "" : (" v" + ver));
                // Refresh catalog list right away so button flips to Installed
                std::wstring lcmd = L"\"" + py_exe + L"\" \"" + script.wstring() +
                                    L"\" --list --game " + utf8_to_wide(slug) +
                                    L" --channel " + utf8_to_wide(channel) +
                                    L" --install-dir \"" + install_dir.wstring() + L"\"";
                updated_list = parse_mod_catalog_json(run_python_capture_stdout(root_dir, lcmd, 15000));
                has_list = true;
            } else {
                const std::string err = mod_engine::Engine::json_field(out, "error");
                toast_msg = err.empty() ? ("Failed to install " + mod_id) : err;
            }
        }
        {
            std::lock_guard<std::mutex> lk(catalog_mu_);
            catalog_installing_id_.clear();
            catalog_pending_toast_ = std::move(toast_msg);
            if (has_list) {
                catalog_info_ = std::move(updated_list);
                catalog_needs_refresh_ = true;
            }
        }
        if (target_hwnd && IsWindow(target_hwnd)) {
            PostMessageW(target_hwnd, WM_PAINT, 0, 0);
            InvalidateRect(target_hwnd, nullptr, FALSE);
        }
    });
}

void LauncherApp::render_tools(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x = area.left + pad;
    const float w = area.right - area.left - pad * 2.0f;
    float y = area.top + 14.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.tools.title", "Tools, Health & Updates"), fmt_h1_, D2D1::RectF(x, y, x + std::max(280.0f, w - 504.0f), y + 32), pal.accent);
    draw_text(rt, nocturne::i18n::tr("launcher.tools.subtitle", "Check GitHub updates (Stable or Nightly), manage HD packs, verify discs, or back up saves."),
              fmt_small_, D2D1::RectF(x, y + 32, x + w, y + 50), pal.text_dim);

    // Subtab switcher (System Health | HD Packs & Mods | Updates) + Refresh button
    draw_button(rt, "tool_tab_health", D2D1::RectF(x + w - 498, y + 2, x + w - 376, y + 32),
                nocturne::i18n::tr("launcher.tools.tab_health", "System Health"), tools_subtab_ == 0 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                tools_subtab_ == 0 ? pal.border_hi : pal.border, pal.text, false, [this]() { tools_subtab_ = 0; });
    draw_button(rt, "tool_tab_mods", D2D1::RectF(x + w - 368, y + 2, x + w - 236, y + 32),
                nocturne::i18n::tr("launcher.tools.tab_mods", "HD Packs & Mods"), tools_subtab_ == 1 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                tools_subtab_ == 1 ? pal.border_hi : pal.border, pal.text, false, [this]() { tools_subtab_ = 1; });
    draw_button(rt, "tool_tab_updates", D2D1::RectF(x + w - 228, y + 2, x + w - 108, y + 32),
                nocturne::i18n::tr("launcher.tools.tab_updates", "Updates"), tools_subtab_ == 2 ? with_a(pal.accent_crimson, 0.60f) : pal.card_bg,
                tools_subtab_ == 2 ? pal.border_hi : pal.border, pal.text, false, [this]() {
                    tools_subtab_ = 2;
                    bool need_check = false;
                    {
                        std::lock_guard<std::mutex> lk(update_mu_);
                        need_check = !update_info_.checked && !update_info_.checking;
                    }
                    if (need_check) start_update_check();
                });
    draw_button(rt, "tool_refresh", D2D1::RectF(x + w - 100, y + 2, x + w, y + 32),
                nocturne::i18n::tr("launcher.tools.refresh", "Refresh"), pal.card_bg, pal.border, pal.text, false, [this]() {
                    clear_bitmap_caches();
                    refresh_all(state_);
                    if (tools_subtab_ == 2) start_update_check();
                    show_toast(nocturne::i18n::tr("launcher.tools.refreshed_toast", "Status refreshed"));
                });
    y += 62.0f;

    const float gap = 18.0f;
    const float left_w = (w - gap) * 0.56f;
    const float right_x = x + left_w + gap;
    const float right_w = w - left_w - gap;
    const float panel_h = area.bottom - y - 20.0f;

    if (tools_subtab_ == 2) {
        UpdateCheckResult uinfo;
        {
            std::lock_guard<std::mutex> lk(update_mu_);
            uinfo = update_info_;
        }
        const bool is_nightly = (global_cfg_.update_channel == "nightly");

        // Left: Release Channel & Build Status Card
        const D2D1_RECT_F uc{x, y, x + left_w, y + panel_h};
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(uc, 11, 11), b, 1.0f);
            b->Release();
        }
        draw_text(rt, "RELEASE CHANNEL & GITHUB BUILD STATUS", fmt_pill_,
                  D2D1::RectF(uc.left + 16, uc.top + 14, uc.right - 16, uc.top + 30), pal.accent);

        float uy = uc.top + 42.0f;
        draw_segmented_row(rt, "upd_chan", uc.left + 12, uy, left_w - 24, "Update Channel",
                           {"Stable (main)", "Nightly (Opt-In)"}, is_nightly ? 1 : 0, pal, [this](int idx) {
                               const std::string next = (idx == 1) ? "nightly" : "main";
                               if (global_cfg_.update_channel != next) {
                                   global_cfg_.update_channel = next;
                                   save_global_config(state_.paths.root_dir, global_cfg_);
                                   // Mirror choice into install_config.json via nocturne_update.py --set-channel
                                   std::error_code ec;
                                   const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                                   if (std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
                                       const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
                                       const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
                                       const std::wstring params = L"\"" + state_.paths.update_script.wstring() + L"\" --set-channel " +
                                                                   (next == "nightly" ? L"nightly" : L"main");
                                       ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(),
                                                     sr.c_str(), SW_HIDE);
                                   }
                                   show_toast(next == "nightly"
                                                  ? "Opted into Nightly builds — checking GitHub..."
                                                  : "Switched to Stable (main) — checking GitHub...");
                                   start_update_check();
                               }
                           });
        uy += 62.0f;
        draw_text(rt, is_nightly
                          ? "Nightly receives the latest Koudelka, SH1/SH3, and Launcher updates as soon as they pass tests."
                          : "Stable tracks verified main-branch releases. Opt into Nightly anytime for early fixes.",
                  fmt_small_, D2D1::RectF(uc.left + 18, uy, uc.right - 18, uy + 24), pal.text_dim);
        uy += 36.0f;

        // Status readout box
        const D2D1_RECT_F sbox{uc.left + 16, uy, uc.right - 16, uy + 152.0f};
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.card_hover, 0.72f), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sbox, 9, 9), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(uinfo.update_available ? pal.border_hi : pal.border, 0.7f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sbox, 9, 9), b, 1.0f);
            b->Release();
        }

        std::string status_text = "Click 'Check for Updates' to compare against GitHub.";
        D2D1_COLOR_F status_col = pal.text_dim;
        if (uinfo.checking) {
            status_text = "Checking GitHub (" + uinfo.channel + ")...";
            status_col = pal.accent;
        } else if (uinfo.checked && !uinfo.ok) {
            status_text = uinfo.error.empty() ? "Could not check GitHub updates." : uinfo.error;
            status_col = pal.warn;
        } else if (uinfo.checked && uinfo.ok && uinfo.update_available) {
            status_text = "UPDATE AVAILABLE on " + uinfo.channel + " (" + uinfo.remote_short + ")";
            status_col = pal.accent;
        } else if (uinfo.checked && uinfo.ok) {
            status_text = "UP TO DATE on " + uinfo.channel + " (" + uinfo.local_short + ")";
            status_col = pal.good;
        }
        draw_text(rt, status_text, fmt_card_title_,
                  D2D1::RectF(sbox.left + 14, sbox.top + 12, sbox.right - 14, sbox.top + 36), status_col);

        const std::string loc_str = uinfo.local_short.empty()
                                        ? "Installed Build: (click Check for Updates)"
                                        : ("Installed Build:  " + uinfo.local_short +
                                           (uinfo.local_date.empty() ? "" : ("  (" + uinfo.local_date + ")")));
        const std::string rem_str = uinfo.remote_short.empty()
                                        ? "Latest on GitHub:  —"
                                        : ("Latest on GitHub:  " + uinfo.remote_short +
                                           (uinfo.remote_date.empty() ? "" : ("  (" + uinfo.remote_date + ")")));
        draw_text(rt, loc_str, fmt_body_, D2D1::RectF(sbox.left + 14, sbox.top + 48, sbox.right - 14, sbox.top + 70), pal.text);
        draw_text(rt, rem_str, fmt_body_, D2D1::RectF(sbox.left + 14, sbox.top + 74, sbox.right - 14, sbox.top + 96), pal.text);
        if (!uinfo.remote_subject.empty()) {
            draw_text(rt, "Latest change: " + uinfo.remote_subject, fmt_small_,
                      D2D1::RectF(sbox.left + 14, sbox.top + 106, sbox.right - 14, sbox.top + 136), pal.text_dim);
        }
        if (!state_.paths.scripts_root.empty() && state_.paths.scripts_root != state_.paths.root_dir) {
            draw_text(rt, "Standalone Install: " + state_.paths.root_dir.string(), fmt_small_,
                      D2D1::RectF(uc.left + 18, sbox.bottom + 14, uc.right - 18, sbox.bottom + 34), pal.text_dim);
            draw_text(rt, "Source / Tools Repo: " + state_.paths.scripts_root.string(), fmt_small_,
                      D2D1::RectF(uc.left + 18, sbox.bottom + 34, uc.right - 18, sbox.bottom + 54), pal.text_dim);
        }

        // Right: Update & Setup Actions Card
        const D2D1_RECT_F ac{right_x, y, right_x + right_w, y + panel_h};
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b, 1.0f);
            b->Release();
        }
        draw_text(rt, "UPDATE & INSTALLER ACTIONS", fmt_pill_,
                  D2D1::RectF(ac.left + 16, ac.top + 14, ac.right - 16, ac.top + 30), pal.accent);

        float ay = ac.top + 42.0f;
        const float bw = right_w - 32.0f;
        draw_button(rt, "upd_check_now", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 42),
                    uinfo.checking ? "Checking GitHub..." : "Check for Updates Now",
                    pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                        start_update_check();
                        show_toast("Checking GitHub (" + global_cfg_.update_channel + ")...");
                    });
        ay += 54.0f;

        const bool hi_upd = uinfo.checked && uinfo.ok && uinfo.update_available;
        const std::string upd_lbl = hi_upd
            ? ("Quick Update (" + uinfo.remote_short + ") — Restarts Launcher")
            : ("Check & Apply Engine Update (" + global_cfg_.update_channel + ")");
        draw_button(rt, "upd_install_now", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 44),
                    upd_lbl,
                    hi_upd ? with_a(pal.accent_crimson, 0.80f) : with_a(pal.accent_crimson, 0.40f),
                    hi_upd ? pal.accent : pal.border_hi, pal.text, hi_upd, [this]() {
                        std::error_code ec;
                        const std::wstring wch = (global_cfg_.update_channel == "nightly") ? L"nightly" : L"main";
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        if (std::filesystem::is_regular_file(state_.paths.update_script, ec)) {
                            wchar_t self_exe[MAX_PATH * 4] = {};
                            GetModuleFileNameW(nullptr, self_exe, static_cast<DWORD>(std::size(self_exe)));
                            const std::filesystem::path py = sr / "tools" / "portable" / "python" / "python.exe";
                            const std::wstring py_exe = std::filesystem::is_regular_file(py, ec) ? py.wstring() : L"python.exe";
                            std::wstring params = L"\"" + state_.paths.update_script.wstring() +
                                                  L"\" --self-update --relaunch --channel " + wch +
                                                  L" --wait-pid " + std::to_wstring(GetCurrentProcessId());
                            if (self_exe[0] != L'\0') {
                                params += L" --launcher-exe \"" + std::wstring(self_exe) + L"\"";
                            }
                            ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_HIDE);
                            if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                            return;
                        }
                        if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                            show_toast("Updater script not found in this folder.");
                            return;
                        }
                        const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" +
                                                    state_.paths.build_cmd.wstring() + L"\" update --non-interactive --relaunch --channel " + wch + L"\"";
                        ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    });
        ay += 58.0f;

        draw_button(rt, "upd_open_wizard", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + 40),
                    "Run 6-Step Setup Walkthrough (Closes Launcher)",
                    pal.card_hover, pal.border, pal.text, false, [this]() {
                        std::error_code ec;
                        if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                            show_toast("Shadow Hearts Nocturne Setup.cmd not found in this folder.");
                            return;
                        }
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" +
                                                    state_.paths.build_cmd.wstring() + L"\" wizard\"";
                        ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    });
        ay += 54.0f;
        draw_text(rt, "Updates only rebuild the games you already installed. Memory cards, save states, keys.ini, mods, and unpacked discs are never deleted.",
                  fmt_small_, D2D1::RectF(ac.left + 16, ay, ac.right - 16, ay + 48), pal.text_dim);
        return;
    }

    if (tools_subtab_ == 1) {
        // Left: 3-Mode Content Manager: Texture Packs (texture_packs/) | Video Packs (video_packs/) | Gameplay Mods (mods/)
        const D2D1_RECT_F pc{x, y, x + left_w, y + panel_h};
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pc, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pc, 11, 11), b, 1.0f);
            b->Release();
        }

        // Top 4-way subtab selector inside left card
        const float ptw = (left_w - 42.0f) / 4.0f;
        const std::string t0_lbl = "Textures (" + std::to_string(state_.texture_packs.size()) + ")";
        const std::string t1_lbl = "Videos (" + std::to_string(state_.video_packs.size()) + ")";
        const std::string t2_lbl = "Mods (" + std::to_string(state_.mods.size()) + ")";
        const std::string t3_lbl = "Catalog";
        draw_button(rt, "pkm_tab_0", D2D1::RectF(pc.left + 12, pc.top + 10, pc.left + 12 + ptw, pc.top + 38),
                    t0_lbl, packs_view_mode_ == 0 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 0 ? pal.border_hi : pal.border, pal.text, false,
                    [this]() { packs_view_mode_ = 0; config_mod_index_ = -1; tools_mods_scroll_ = 0.0f; });
        draw_button(rt, "pkm_tab_1", D2D1::RectF(pc.left + 18 + ptw, pc.top + 10, pc.left + 18 + ptw * 2.0f, pc.top + 38),
                    t1_lbl, packs_view_mode_ == 1 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 1 ? pal.border_hi : pal.border, pal.text, false,
                    [this]() { packs_view_mode_ = 1; config_mod_index_ = -1; tools_mods_scroll_ = 0.0f; });
        draw_button(rt, "pkm_tab_2", D2D1::RectF(pc.left + 24 + ptw * 2.0f, pc.top + 10, pc.left + 24 + ptw * 3.0f, pc.top + 38),
                    t2_lbl, packs_view_mode_ == 2 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 2 ? pal.border_hi : pal.border, pal.text, false,
                    [this]() { packs_view_mode_ = 2; config_mod_index_ = -1; tools_mods_scroll_ = 0.0f; });
        draw_button(rt, "pkm_tab_3", D2D1::RectF(pc.left + 30 + ptw * 3.0f, pc.top + 10, pc.right - 12, pc.top + 38),
                    t3_lbl, packs_view_mode_ == 3 ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                    packs_view_mode_ == 3 ? pal.border_hi : pal.border, pal.accent, false,
                    [this]() {
                        packs_view_mode_ = 3;
                        config_mod_index_ = -1;
                        tools_mods_scroll_ = 0.0f;
                        start_mod_catalog_fetch();
                    });

        // Drain any completed catalog install toast & refresh installed mods
        {
            std::string pending_t;
            bool need_ref = false;
            {
                std::lock_guard<std::mutex> lk(catalog_mu_);
                if (!catalog_pending_toast_.empty()) {
                    pending_t = std::move(catalog_pending_toast_);
                    catalog_pending_toast_.clear();
                }
                if (catalog_needs_refresh_) {
                    need_ref = true;
                    catalog_needs_refresh_ = false;
                }
            }
            if (need_ref) refresh_all(state_);
            if (!pending_t.empty()) show_toast(pending_t);
        }

        if (config_mod_index_ >= static_cast<int>(state_.mods.size())) config_mod_index_ = -1;

        const std::size_t active_list_count = (packs_view_mode_ == 0) ? state_.texture_packs.size()
                                            : (packs_view_mode_ == 1) ? state_.video_packs.size()
                                            : state_.mods.size();

        if (packs_view_mode_ == 3) {
            // Built-in GitHub Mod Catalog Browser
            ModCatalogResult cat_snap;
            std::string inst_id;
            std::string cat_slug;
            {
                std::lock_guard<std::mutex> lk(catalog_mu_);
                cat_snap = catalog_info_;
                inst_id = catalog_installing_id_;
                cat_slug = catalog_game_slug_;
            }
            if (!cat_snap.loading && inst_id.empty() && cat_slug != game_profile(active_game_).slug) {
                start_mod_catalog_fetch();
            }
            const std::string src_lbl = cat_snap.loading ? "Fetching catalog from GitHub..."
                                      : (!cat_snap.ok && !cat_snap.error.empty()) ? cat_snap.error
                                      : ("Source: " + (cat_snap.source.empty() ? std::string("local") : cat_snap.source) +
                                         "  |  " + std::to_string(cat_snap.mods.size()) + " mod(s) for " + game_profile(active_game_).short_name);
            draw_text(rt, src_lbl, fmt_small_, D2D1::RectF(pc.left + 14, pc.top + 48, pc.right - 106, pc.top + 70), pal.text_dim);
            draw_button(rt, "cat_refresh", D2D1::RectF(pc.right - 98, pc.top + 44, pc.right - 12, pc.top + 72),
                        "Refresh", pal.card_hover, pal.border, pal.text, false, [this]() {
                            start_mod_catalog_fetch();
                        });

            const D2D1_RECT_F list_view{pc.left + 8.0f, pc.top + 78.0f, pc.right - 16.0f, pc.bottom - 10.0f};
            const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
            const float row_pitch = 84.0f;
            const float total_h = static_cast<float>(cat_snap.mods.size()) * row_pitch;
            tools_mods_max_scroll_ = std::max(0.0f, total_h - list_h);
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_, 0.0f, tools_mods_max_scroll_);

            rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            has_clip_rect_ = true;
            active_clip_rect_ = list_view;
            float py = list_view.top - tools_mods_scroll_;
            for (std::size_t ci = 0; ci < cat_snap.mods.size(); ++ci) {
                const auto &cm = cat_snap.mods[ci];
                const D2D1_RECT_F rr{list_view.left + 4.0f, py, list_view.right - 4.0f, py + 76.0f};
                if (rr.bottom >= list_view.top && rr.top <= list_view.bottom) {
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.card_hover, 0.72f), &b)) && b) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), b);
                        b->Release();
                    }
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.65f), &b)) && b) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 8, 8), b, 1.0f);
                        b->Release();
                    }
                    const std::string title = cm.name + "  v" + cm.version;
                    draw_text(rt, title, fmt_body_, D2D1::RectF(rr.left + 12, rr.top + 7, rr.right - 122, rr.top + 27), pal.text);
                    const std::string tags = (cm.install_scope == "shared" ? "SHARED" : game_profile(active_game_).short_name) +
                                             std::string("  |  ") + (cm.coop_safe ? "CO-OP SAFE" : "GAMEPLAY") +
                                             "  |  " + cm.category + "  |  by " + cm.author;
                    draw_text(rt, tags, fmt_pill_, D2D1::RectF(rr.left + 12, rr.top + 27, rr.right - 122, rr.top + 43),
                              cm.coop_safe ? pal.good : pal.accent);
                    draw_text(rt, cm.description, fmt_small_, D2D1::RectF(rr.left + 12, rr.top + 45, rr.right - 122, rr.bottom - 5), pal.text_dim);

                    const bool is_busy = (inst_id == cm.id);
                    const bool is_upd = (cm.status == "update_available");
                    const bool is_inst = (cm.status == "installed");
                    const std::string btn_lbl = is_busy ? "Installing..."
                                              : is_upd ? "Update"
                                              : is_inst ? "Reinstall"
                                              : "Install";
                    const D2D1_COLOR_F btn_bg = is_upd ? with_a(pal.accent, 0.35f)
                                              : is_inst ? pal.card_bg
                                              : with_a(pal.accent_crimson, 0.72f);
                    const std::string mid = cm.id;
                    draw_button(rt, "cat_inst_" + std::to_string(ci),
                                D2D1::RectF(rr.right - 112, rr.top + 20, rr.right - 10, rr.top + 54),
                                btn_lbl, btn_bg, is_inst ? pal.border : pal.accent, pal.text, false,
                                [this, mid]() { start_mod_catalog_install(mid); });
                }
                py += row_pitch;
            }
            if (cat_snap.mods.empty() && !cat_snap.loading) {
                draw_text(rt, "No catalog mods found. Click Refresh to check GitHub.", fmt_small_,
                          D2D1::RectF(list_view.left + 16, list_view.top + 18, list_view.right - 16, list_view.top + 48), pal.text_dim);
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();
        } else if (packs_view_mode_ == 2 && config_mod_index_ >= 0) {
            // Drill-in per-mod Settings sub-view
            auto &cm = state_.mods[static_cast<std::size_t>(config_mod_index_)];
            draw_button(rt, "mod_cfg_back", D2D1::RectF(pc.left + 12, pc.top + 46, pc.left + 90, pc.top + 74),
                        "< Back", pal.card_hover, pal.border, pal.text, false, [this]() {
                            config_mod_index_ = -1;
                            tools_mods_scroll_ = 0.0f;
        config_mod_index_ = -1;
                        });
            draw_text(rt, cm.name + " — Mod Settings", fmt_body_,
                      D2D1::RectF(pc.left + 98, pc.top + 48, pc.right - 134, pc.top + 74), pal.accent);
            draw_button(rt, "mod_cfg_reset", D2D1::RectF(pc.right - 128, pc.top + 46, pc.right - 12, pc.top + 74),
                        "Reset Defaults", pal.card_bg, pal.border, pal.warn, false, [this]() {
                            if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                mod_engine::reset_mod_settings(m.settings);
                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                show_toast("Reset settings for " + m.name + " to defaults");
                            }
                        });

            const D2D1_RECT_F list_view{pc.left + 8.0f, pc.top + 82.0f, pc.right - 16.0f, pc.bottom - 10.0f};
            const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
            const float row_pitch = 62.0f;
            const float total_h = static_cast<float>(cm.settings.size()) * row_pitch;
            tools_mods_max_scroll_ = std::max(0.0f, total_h - list_h);
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_, 0.0f, tools_mods_max_scroll_);

            rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            has_clip_rect_ = true;
            active_clip_rect_ = list_view;

            float py = list_view.top + 4.0f - tools_mods_scroll_;
            for (std::size_t si = 0; si < cm.settings.size(); ++si) {
                const auto &sd = cm.settings[si];
                const D2D1_RECT_F row{pc.left + 12.0f, py, list_view.right - 4.0f, py + 54.0f};
                if (row.bottom >= list_view.top - 4.0f && row.top <= list_view.bottom + 4.0f) {
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.card_hover, 0.85f), &b)) && b) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b);
                        b->Release();
                    }
                    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.45f), &b)) && b) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b, 1.0f);
                        b->Release();
                    }
                    const std::string sub = !sd.description.empty()
                        ? sd.description
                        : (sd.type == "hotkey" ? "Mod trigger key (saved to mod_config.ini)"
                          : (sd.type == "choice" ? "Select option (saved to mod_config.ini)"
                            : (sd.type == "bool" ? "Toggle ON / OFF" : "Range: " + std::to_string(static_cast<int>(sd.min_val)) + " .. " + std::to_string(static_cast<int>(sd.max_val)))));
                    draw_text(rt, sd.label, fmt_body_,
                              D2D1::RectF(row.left + 12, row.top + 6, row.right - 172, row.top + 27), pal.text);
                    draw_text(rt, sub, fmt_small_,
                              D2D1::RectF(row.left + 12, row.top + 28, row.right - 172, row.top + 48), pal.text_dim);

                    const std::string val_txt = mod_engine::format_mod_setting_value(sd);
                    if (sd.type == "bool") {
                        const bool on = (sd.current_val >= 0.5);
                        draw_button(rt, "mcfg_tog_" + std::to_string(si),
                                    D2D1::RectF(row.right - 92, row.top + 11, row.right - 10, row.top + 43),
                                    val_txt, on ? with_a(pal.good, 0.30f) : pal.card_bg,
                                    on ? pal.good : pal.border, on ? pal.text : pal.text_dim, false, [this, si]() {
                                        if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                            auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                            if (si < m.settings.size()) {
                                                mod_engine::step_mod_setting(m.settings[si], 1);
                                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                                show_toast(m.settings[si].label + ": " + mod_engine::format_mod_setting_value(m.settings[si]));
                                            }
                                        }
                                    });
                    } else {
                        draw_button(rt, "mcfg_dec_" + std::to_string(si),
                                    D2D1::RectF(row.right - 166, row.top + 11, row.right - 134, row.top + 43),
                                    "<", pal.card_bg, pal.border, pal.text, false, [this, si]() {
                                        if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                            auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                            if (si < m.settings.size()) {
                                                mod_engine::step_mod_setting(m.settings[si], -1);
                                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                                show_toast(m.settings[si].label + ": " + mod_engine::format_mod_setting_value(m.settings[si]));
                                            }
                                        }
                                    });
                        draw_text(rt, val_txt, fmt_body_,
                                  D2D1::RectF(row.right - 130, row.top + 11, row.right - 46, row.top + 43),
                                  pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        draw_button(rt, "mcfg_inc_" + std::to_string(si),
                                    D2D1::RectF(row.right - 42, row.top + 11, row.right - 10, row.top + 43),
                                    ">", pal.card_bg, pal.border, pal.text, false, [this, si]() {
                                        if (config_mod_index_ >= 0 && config_mod_index_ < static_cast<int>(state_.mods.size())) {
                                            auto &m = state_.mods[static_cast<std::size_t>(config_mod_index_)];
                                            if (si < m.settings.size()) {
                                                mod_engine::step_mod_setting(m.settings[si], 1);
                                                mod_engine::Engine::save_mod_settings(m.path, m.settings, m.config_path);
                                                show_toast(m.settings[si].label + ": " + mod_engine::format_mod_setting_value(m.settings[si]));
                                            }
                                        }
                                    });
                    }
                }
                py += row_pitch;
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();

            if (tools_mods_max_scroll_ > 1.0f) {
                const D2D1_RECT_F sb{pc.right - 12.0f, list_view.top, pc.right - 6.0f, list_view.bottom};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 24, 38, 0.85f), &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
                    b->Release();
                }
                const float th = std::max(30.0f, list_h * (list_h / std::max(1.0f, total_h)));
                const float ty = list_view.top + (list_h - th) * (tools_mods_scroll_ / tools_mods_max_scroll_);
                fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                                   pal.accent_crimson, pal.accent);
            }
        } else if (active_list_count == 0) {
            if (packs_view_mode_ == 0) {
                draw_text(rt, "No HD texture packs found in texture_packs/ yet.", fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, "Drop pack folders into games/" + std::string(game_profile(active_game_).slug) +
                              "/texture_packs/<PackName>/, or click '1-Click: Dump All Disc Textures & AI Upscale (4x)' on the right.",
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 156), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            } else if (packs_view_mode_ == 1) {
                draw_text(rt, "No HD video packs found in video_packs/ yet.", fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, "Drop video pack folders or <hash>.mp4 cutscenes into games/" + std::string(game_profile(active_game_).slug) +
                              "/video_packs/, or click '1-Click: Dump All Disc FMVs & AI Upscale' on the right.",
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 156), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            } else {
                draw_text(rt, "No gameplay mods installed in mods/ yet.", fmt_body_,
                          D2D1::RectF(pc.left + 18, pc.top + 60, pc.right - 18, pc.top + 84), pal.text);
                draw_text(rt, "Drop gameplay mods into games/" + std::string(game_profile(active_game_).slug) +
                              "/mods/<ModName>/ with mod.json, files/ (Layer 1 disc overrides), patches/*.pnach (Layer 2 memory patches), or scripts/*.lua (Layer 3 event hooks).",
                          fmt_small_, D2D1::RectF(pc.left + 18, pc.top + 88, pc.right - 18, pc.top + 166), pal.text_dim,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            }
            tools_mods_max_scroll_ = 0.0f;
        } else {
            const D2D1_RECT_F list_view{pc.left + 8.0f, pc.top + 46.0f, pc.right - 16.0f, pc.bottom - 10.0f};
            const float list_h = std::max(1.0f, list_view.bottom - list_view.top);
            const float row_pitch = (packs_view_mode_ == 2) ? 74.0f : 60.0f;
            const float total_h = static_cast<float>(active_list_count) * row_pitch;
            tools_mods_max_scroll_ = std::max(0.0f, total_h - list_h);
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_, 0.0f, tools_mods_max_scroll_);

            rt->PushAxisAlignedClip(list_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            has_clip_rect_ = true;
            active_clip_rect_ = list_view;

            float py = list_view.top + 4.0f - tools_mods_scroll_;
            for (std::size_t i = 0; i < active_list_count; ++i) {
                const bool is_mod = (packs_view_mode_ == 2);
                const bool en = (packs_view_mode_ == 0) ? state_.texture_packs[i].enabled
                              : (packs_view_mode_ == 1) ? state_.video_packs[i].enabled
                              : state_.mods[i].enabled;
                const bool has_conflict = is_mod && !state_.mods[i].conflicts_with.empty();
                const float rh = is_mod ? 66.0f : 52.0f;
                const D2D1_RECT_F row{pc.left + 12.0f, py, list_view.right - 4.0f, py + rh};
                if (row.bottom >= list_view.top - 4.0f && row.top <= list_view.bottom + 4.0f) {
                    if (SUCCEEDED(rt->CreateSolidColorBrush(en ? with_a(pal.card_hover, 0.9f) : with_a(pal.card_bg, 0.5f), &b)) && b) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b);
                        b->Release();
                    }
                    const D2D1_COLOR_F bdr_c = has_conflict ? pal.warn : (en ? with_a(pal.border_hi, 0.5f) : with_a(pal.border, 0.35f));
                    if (SUCCEEDED(rt->CreateSolidColorBrush(bdr_c, &b)) && b) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(row, 8, 8), b, has_conflict ? 1.5f : 1.0f);
                        b->Release();
                    }
                    draw_button(rt, "pk_tog_" + std::to_string(i), D2D1::RectF(row.left + 8, row.top + 11, row.left + 58, row.top + 41),
                                en ? "ON" : "OFF", en ? with_a(pal.good, 0.30f) : pal.card_bg,
                                en ? pal.good : pal.border, en ? pal.text : pal.text_dim, false, [this, i]() {
                                    if (packs_view_mode_ == 0 && toggle_texture_pack(state_, i)) persist_settings("Updated HD texture pack state");
                                    else if (packs_view_mode_ == 1 && toggle_video_pack(state_, i)) persist_settings("Updated HD video pack state");
                                    else if (packs_view_mode_ == 2 && toggle_mod(state_, i)) persist_settings("Updated gameplay mod state");
                                });

                    if (packs_view_mode_ == 0) {
                        const auto &pk = state_.texture_packs[i];
                        draw_text(rt, pk.name, fmt_body_, D2D1::RectF(row.left + 68, row.top + 7, row.right - 92, row.top + 27),
                                  en ? pal.text : pal.text_dim);
                        const std::string meta = std::to_string(pk.png_count) + " textures  |  " + format_bytes(pk.bytes);
                        draw_text(rt, meta, fmt_small_, D2D1::RectF(row.left + 68, row.top + 27, row.right - 92, row.top + 45), pal.text_dim);
                    } else if (packs_view_mode_ == 1) {
                        const auto &vp = state_.video_packs[i];
                        draw_text(rt, vp.name, fmt_body_, D2D1::RectF(row.left + 68, row.top + 7, row.right - 92, row.top + 27),
                                  en ? pal.text : pal.text_dim);
                        const std::string meta = std::to_string(vp.mp4_count) + " cutscenes (.mp4)  |  " + format_bytes(vp.bytes);
                        draw_text(rt, meta, fmt_small_, D2D1::RectF(row.left + 68, row.top + 27, row.right - 92, row.top + 45), pal.text_dim);
                    } else {
                        const auto &m = state_.mods[i];
                        const float text_r = m.settings.empty() ? (row.right - 92) : (row.right - 152);
                        const std::string title = m.name + "  v" + m.version + "  by " + m.author;
                        draw_text(rt, title, fmt_body_, D2D1::RectF(row.left + 68, row.top + 6, text_r, row.top + 25),
                                  en ? pal.text : pal.text_dim);
                        draw_text(rt, m.description, fmt_small_, D2D1::RectF(row.left + 68, row.top + 25, text_r, row.top + 43), pal.text_dim);
                        std::string layer_line;
                        if (has_conflict) {
                            layer_line = "CONFLICT with: " + m.conflicts_with.front() + " (top priority wins)";
                        } else {
                            layer_line = "Files: " + std::to_string(m.file_override_count) +
                                         "  •  Patches: " + std::to_string(m.pnach_patch_count) +
                                         "  •  Lua Hooks: " + std::to_string(m.lua_hook_count);
                        }
                        draw_text(rt, layer_line, fmt_pill_, D2D1::RectF(row.left + 68, row.top + 44, text_r, row.top + 62),
                                  has_conflict ? pal.warn : pal.accent);
                    }

                    if (is_mod) {
                        const bool armed = (armed_delete_mod_ == static_cast<int>(i));
                        if (!state_.mods[i].settings.empty()) {
                            draw_button(rt, "pk_cfg_" + std::to_string(i), D2D1::RectF(row.right - 146, row.top + 6, row.right - 88, row.top + 31),
                                        "Config", with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this, i]() {
                                            armed_delete_mod_ = -1;
                                            config_mod_index_ = static_cast<int>(i);
                                            tools_mods_scroll_ = 0.0f;
                                        });
                        }
                        draw_button(rt, "pk_exp_" + std::to_string(i), D2D1::RectF(row.right - 146, row.top + 35, row.right - 88, row.top + 60),
                                    "Share", pal.card_bg, pal.border, pal.accent, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        std::filesystem::path pkg;
                                        std::string msg;
                                        if (export_mod_package(state_, i, &pkg, &msg)) {
                                            show_toast(msg);
                                            open_in_explorer(pkg.parent_path());
                                        } else {
                                            show_toast(msg);
                                        }
                                    });
                        draw_button(rt, "pk_up_" + std::to_string(i), D2D1::RectF(row.right - 84, row.top + 6, row.right - 46, row.top + 31),
                                    "Up", pal.card_bg, pal.border, i > 0 ? pal.text : pal.text_dim, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        if (move_mod(state_, i, -1)) persist_settings("Moved mod priority up");
                                    });
                        draw_button(rt, "pk_dn_" + std::to_string(i), D2D1::RectF(row.right - 42, row.top + 6, row.right - 6, row.top + 31),
                                    "Dn", pal.card_bg, pal.border, (i + 1 < active_list_count) ? pal.text : pal.text_dim, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        if (move_mod(state_, i, +1)) persist_settings("Moved mod priority down");
                                    });
                        draw_button(rt, "pk_cp_" + std::to_string(i), D2D1::RectF(row.right - 84, row.top + 35, row.right - 46, row.top + 60),
                                    "Copy", pal.card_bg, pal.border, pal.text, false, [this, i]() {
                                        armed_delete_mod_ = -1;
                                        std::string msg;
                                        if (duplicate_mod(state_, i, &msg)) persist_settings(msg);
                                        else show_toast(msg);
                                    });
                        draw_button(rt, "pk_del_" + std::to_string(i), D2D1::RectF(row.right - 42, row.top + 35, row.right - 6, row.top + 60),
                                    armed ? "Sure?" : "Del",
                                    armed ? with_a(pal.accent_crimson, 0.85f) : pal.card_bg,
                                    armed ? pal.warn : pal.border,
                                    armed ? pal.text : pal.warn, false, [this, i, armed]() {
                                        if (!armed) {
                                            armed_delete_mod_ = static_cast<int>(i);
                                            show_toast("Click 'Sure?' to permanently delete this mod folder");
                                            return;
                                        }
                                        armed_delete_mod_ = -1;
                                        std::string msg;
                                        if (delete_mod(state_, i, &msg)) persist_settings(msg);
                                        else show_toast(msg);
                                    });
                    } else {
                        draw_button(rt, "pk_up_" + std::to_string(i), D2D1::RectF(row.right - 82, row.top + 11, row.right - 46, row.top + 41),
                                    "Up", pal.card_bg, pal.border, i > 0 ? pal.text : pal.text_dim, false, [this, i]() {
                                        if (packs_view_mode_ == 0 && move_texture_pack(state_, i, -1)) persist_settings("Moved texture pack priority up");
                                        else if (packs_view_mode_ == 1 && move_video_pack(state_, i, -1)) persist_settings("Moved video pack priority up");
                                    });
                        draw_button(rt, "pk_dn_" + std::to_string(i), D2D1::RectF(row.right - 42, row.top + 11, row.right - 6, row.top + 41),
                                    "Dn", pal.card_bg, pal.border, (i + 1 < active_list_count) ? pal.text : pal.text_dim, false, [this, i]() {
                                        if (packs_view_mode_ == 0 && move_texture_pack(state_, i, +1)) persist_settings("Moved texture pack priority down");
                                        else if (packs_view_mode_ == 1 && move_video_pack(state_, i, +1)) persist_settings("Moved video pack priority down");
                                    });
                    }
                }
                py += row_pitch;
            }
            has_clip_rect_ = false;
            rt->PopAxisAlignedClip();

            if (tools_mods_max_scroll_ > 1.0f) {
                const D2D1_RECT_F sb{pc.right - 12.0f, list_view.top, pc.right - 6.0f, list_view.bottom};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 24, 38, 0.85f), &b)) && b) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
                    b->Release();
                }
                const float th = std::max(30.0f, list_h * (list_h / std::max(1.0f, total_h)));
                const float ty = list_view.top + (list_h - th) * (tools_mods_scroll_ / tools_mods_max_scroll_);
                fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                                   pal.accent_crimson, pal.accent);
            }
        }

        // Right: HD Toggles, FMV Summary & Batch Upscaler Actions
        const D2D1_RECT_F mc{right_x, y, right_x + right_w, y + panel_h};
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(mc, 11, 11), b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(mc, 11, 11), b, 1.0f);
            b->Release();
        }
        draw_text(rt, "CONTENT PACKS, MOD ENGINE & AI UPSCALERS", fmt_pill_, D2D1::RectF(mc.left + 16, mc.top + 12, mc.right - 16, mc.top + 28), pal.accent);

        float my = mc.top + 32.0f;
        const float mw = right_w - 32.0f;
        draw_toggle_row(rt, "mod_hd_tex", mc.left + 16, my, mw, "HD Texture Packs (texture_packs/)",
                        "Async zero-hitch 2x/4x/8x texture loading", state_.settings.hd_textures, pal, [this](bool v) {
                            state_.settings.hd_textures = v;
                            persist_settings(v ? "HD Texture Packs enabled" : "HD Texture Packs disabled");
                        });
        my += 42.0f;
        const std::string fmv_sub = state_.fmv_mods.mp4_count > 0
            ? (std::to_string(state_.fmv_mods.mp4_count) + " .mp4 cutscene(s) in video_packs/ (" + format_bytes(state_.fmv_mods.bytes) + ")")
            : "Drop <hash>.mp4 cutscenes in video_packs/ (WMF HW decode)";
        draw_toggle_row(rt, "mod_hd_fmv", mc.left + 16, my, mw, "HD Video Packs (video_packs/)",
                        fmv_sub, state_.settings.hd_fmv, pal, [this](bool v) {
                            state_.settings.hd_fmv = v;
                            persist_settings(v ? "HD Video Packs enabled" : "HD Video Packs disabled");
                        });
        my += 42.0f;
        draw_toggle_row(rt, "mod_tex_dump", mc.left + 16, my, mw, "Runtime GPU Texture Dumping",
                        "Saves static textures to dumps/textures/ (" + std::to_string(state_.dumped_tex_count) + " PNGs)",
                        state_.settings.tex_dump, pal, [this](bool v) {
                            state_.settings.tex_dump = v;
                            persist_settings(v ? "Texture dumping ON (skips render targets & FMVs)" : "Texture dumping OFF");
                        });
        my += 42.0f;
        draw_toggle_row(rt, "mod_fmv_dump", mc.left + 16, my, mw, "Log & Dump FMV Streams",
                        "Saves cutscene dumps in dumps/fmv/ (" + std::to_string(state_.dumped_fmv_count) + " saved)",
                        state_.settings.fmv_dump, pal, [this](bool v) {
                            state_.settings.fmv_dump = v;
                            persist_settings(v ? "FMV stream dumping ON" : "FMV stream dumping OFF");
                        });
        my += 46.0f;

        auto resolve_disc1_and_py = [this](std::filesystem::path &disc_layer0, std::wstring &py_exe) -> bool {
            std::error_code ec;
            if (state_.paths.extract_pkb_script.empty() || !std::filesystem::is_regular_file(state_.paths.extract_pkb_script, ec)) {
                show_toast(game_profile(active_game_).coming_soon_msg);
                return false;
            }
            disc_layer0 = state_.paths.game_dir / "disc1_files" / "layer0";
            if (!std::filesystem::is_directory(disc_layer0, ec)) {
                disc_layer0 = state_.paths.disc1_path / "layer0";
            }
            if (!std::filesystem::is_directory(disc_layer0, ec)) {
                show_toast("Unpacked disc1_files/layer0 not found — unpack Disc 1 first");
                return false;
            }
            const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
            const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
            py_exe = std::filesystem::is_regular_file(portable_py, ec)
                ? (L"\"" + portable_py.wstring() + L"\"")
                : std::wstring(L"python");
            return true;
        };

        const std::string hd_pack_name = (active_game_ == GameId::ShadowHearts1) ? "SH1_HD_Pack"
                                       : (active_game_ == GameId::FromTheNewWorld) ? "SH3_HD_Pack"
                                       : (active_game_ == GameId::Koudelka) ? "Koudelka_HD_Pack"
                                       : "SH2_HD_Pack";
        const std::wstring hd_pack_wname(hd_pack_name.begin(), hd_pack_name.end());

        auto launch_disc_extract = [this, resolve_disc1_and_py, hd_pack_name, hd_pack_wname](bool also_upscale) {
            std::error_code ec;
            std::filesystem::create_directories(state_.paths.texture_packs_dir, ec);
            std::filesystem::create_directories(state_.paths.dumps_textures_dir, ec);
            std::filesystem::path disc_layer0;
            std::wstring py_exe;
            if (!resolve_disc1_and_py(disc_layer0, py_exe)) return;
            std::wstring cmd = py_exe + L" \"" + state_.paths.extract_pkb_script.wstring() +
                               L"\" --disc \"" + disc_layer0.wstring() +
                               L"\" --extract-tex \"" + state_.paths.dumps_textures_dir.wstring() +
                               L"\" --clean";
            if (also_upscale) {
                cmd += L" --upscale --output \"" + (state_.paths.texture_packs_dir / hd_pack_wname).wstring() +
                       L"\" --scale 4";
                if (!state_.settings.hd_textures) {
                    state_.settings.hd_textures = true;
                    persist_settings("HD Texture Packs enabled for upcoming " + hd_pack_name);
                }
            }
            const std::wstring params = L"/k \"" + cmd + L"\"";
            ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), state_.paths.root_dir.c_str(), SW_SHOWNORMAL);
            show_toast(also_upscale ? "Started 1-Click Full-Disc Texture Dump & 4x AI Upscale -> texture_packs/"
                                    : "Started Full-Disc Texture Dump (~20s)");
        };

        auto launch_fmv_extract = [this, resolve_disc1_and_py](bool also_upscale) {
            std::error_code ec;
            std::filesystem::create_directories(state_.paths.video_packs_dir, ec);
            std::filesystem::create_directories(state_.paths.dumps_fmv_dir, ec);
            std::filesystem::path disc_layer0;
            std::wstring py_exe;
            if (!resolve_disc1_and_py(disc_layer0, py_exe)) return;
            const int sc = (fmv_upscale_scale_ == 3 || fmv_upscale_scale_ == 4) ? fmv_upscale_scale_ : 2;
            std::wstring cmd = py_exe + L" \"" + state_.paths.extract_pkb_script.wstring() +
                               L"\" --disc \"" + disc_layer0.wstring() +
                               L"\" --extract-fmv \"" + state_.paths.dumps_fmv_dir.wstring() +
                               L"\" --clean";
            if (also_upscale) {
                cmd += L" --upscale-fmv --fmv-output \"" + state_.paths.video_packs_dir.wstring() +
                       L"\" --fmv-scale " + std::to_wstring(sc);
                if (!state_.settings.hd_fmv) {
                    state_.settings.hd_fmv = true;
                    persist_settings("HD Video Packs enabled for upcoming AI upscale");
                }
            }
            const std::wstring params = L"/k \"" + cmd + L"\"";
            ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), state_.paths.root_dir.c_str(), SW_SHOWNORMAL);
            show_toast(also_upscale
                ? ("Started 1-Click Full-Disc FMV Dump & " + std::to_string(sc) + "x AI Upscale -> video_packs/")
                : "Started Full-Disc FMV Dump (Playable MP4 + 48kHz Audio)");
        };

        // --- Textures Section ---
        const char *tex_hdr = (game_profile(active_game_).disc_count >= 2) ? "TEXTURES (DISC 1 & 2)" : "TEXTURES (DISC 1)";
        draw_text(rt, tex_hdr, fmt_pill_, D2D1::RectF(mc.left + 16, my, mc.right - 16, my + 16), pal.text_dim);
        my += 18.0f;

        draw_button(rt, "mod_oneclick_all", D2D1::RectF(mc.left + 16, my, mc.left + 16 + mw, my + 34),
                    "1-Click: Dump All Disc Textures & AI Upscale (4x)", with_a(pal.accent_crimson, 0.65f), pal.border_hi, pal.text, false,
                    [launch_disc_extract]() { launch_disc_extract(true); });
        my += 39.0f;

        const float hw = (mw - 10.0f) * 0.5f;
        draw_button(rt, "mod_dump_all_disc", D2D1::RectF(mc.left + 16, my, mc.left + 16 + hw, my + 30),
                    "Dump All Disc Textures Only", pal.card_hover, pal.border_hi, pal.text, false,
                    [launch_disc_extract]() { launch_disc_extract(false); });
        draw_button(rt, "mod_run_upscaler", D2D1::RectF(mc.left + 26 + hw, my, mc.left + 16 + mw, my + 30),
                    "AI Upscale Texture Dumps", pal.card_hover, pal.border_hi, pal.text, false, [this, hd_pack_wname]() {
                        std::error_code ec;
                        std::filesystem::create_directories(state_.paths.texture_packs_dir, ec);
                        std::filesystem::create_directories(state_.paths.dumps_textures_dir, ec);
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec)
                            ? (L"\"" + portable_py.wstring() + L"\"")
                            : std::wstring(L"python");
                        const std::wstring params = L"/k \"" + py_exe + L" \"" + state_.paths.upscale_script.wstring() + L"\" --input \"" +
                                                    state_.paths.dumps_textures_dir.wstring() + L"\" --output \"" +
                                                    (state_.paths.texture_packs_dir / hd_pack_wname).wstring() + L"\" --scale 4 --auto-setup\"";
                        ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast("Launched AI Texture Upscaler console");
                    });
        my += 36.0f;

        // --- FMV Cutscenes Section ---
        const char *fmv_hdr = (game_profile(active_game_).disc_count >= 2) ? "FMV CUTSCENES (DISC 1 & 2)" : "FMV CUTSCENES (DISC 1)";
        draw_text(rt, fmv_hdr, fmt_pill_, D2D1::RectF(mc.left + 16, my + 4, mc.left + 16 + mw - 180, my + 22), pal.text_dim);
        draw_text(rt, "AI Scale:", fmt_small_, D2D1::RectF(mc.right - 196, my + 3, mc.right - 134, my + 22), pal.text_dim,
                  DWRITE_TEXT_ALIGNMENT_TRAILING);
        const int fmv_scales[3] = {2, 3, 4};
        for (int si = 0; si < 3; ++si) {
            const int sc = fmv_scales[si];
            const float px = mc.right - 130.0f + si * 38.0f;
            const bool active = (fmv_upscale_scale_ == sc);
            draw_button(rt, "mod_fmv_scale_" + std::to_string(sc), D2D1::RectF(px, my, px + 34.0f, my + 24.0f),
                        std::to_string(sc) + "x",
                        active ? with_a(pal.accent_crimson, 0.70f) : pal.card_hover,
                        active ? pal.border_hi : pal.border,
                        active ? pal.text : pal.text_dim, false, [this, sc]() {
                            fmv_upscale_scale_ = sc;
                            show_toast("FMV AI upscale scale set to " + std::to_string(sc) + "x");
                        });
        }
        my += 28.0f;

        draw_button(rt, "mod_fmv_oneclick", D2D1::RectF(mc.left + 16, my, mc.left + 16 + mw, my + 34),
                    "1-Click: Dump All Disc FMVs & AI Upscale (" + std::to_string(fmv_upscale_scale_) + "x)",
                    with_a(pal.accent_crimson, 0.65f), pal.border_hi, pal.text, false,
                    [launch_fmv_extract]() { launch_fmv_extract(true); });
        my += 39.0f;

        draw_button(rt, "mod_fmv_dump_all", D2D1::RectF(mc.left + 16, my, mc.left + 16 + hw, my + 30),
                    "Dump All Disc FMVs (MP4)", pal.card_hover, pal.border_hi, pal.text, false,
                    [launch_fmv_extract]() { launch_fmv_extract(false); });
        draw_button(rt, "mod_fmv_upscale", D2D1::RectF(mc.left + 26 + hw, my, mc.left + 16 + mw, my + 30),
                    "AI Upscale Dumped FMVs (" + std::to_string(fmv_upscale_scale_) + "x)", pal.card_hover, pal.border_hi, pal.text, false, [this]() {
                        std::error_code ec;
                        std::filesystem::create_directories(state_.paths.video_packs_dir, ec);
                        std::filesystem::create_directories(state_.paths.dumps_fmv_dir, ec);
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec)
                            ? (L"\"" + portable_py.wstring() + L"\"")
                            : std::wstring(L"python");
                        const int sc = (fmv_upscale_scale_ == 3 || fmv_upscale_scale_ == 4) ? fmv_upscale_scale_ : 2;
                        const std::wstring params = L"/k \"" + py_exe + L" \"" + state_.paths.upscale_fmv_script.wstring() +
                                                    L"\" --input \"" + state_.paths.dumps_fmv_dir.wstring() +
                                                    L"\" --output \"" + state_.paths.video_packs_dir.wstring() +
                                                    L"\" --scale " + std::to_wstring(sc) + L" --auto-setup\"";
                        ShellExecuteW(hwnd_, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast("Launched " + std::to_string(sc) + "x AI FMV Upscaler console");
                    });
        my += 36.0f;

        const float qw = (mw - 16.0f) / 3.0f;
        draw_button(rt, "mod_dir_texpacks", D2D1::RectF(mc.left + 16, my, mc.left + 16 + qw, my + 32),
                    "texture_packs/", pal.card_hover, pal.border, pal.text_dim, false, [this]() {
                        open_in_explorer(state_.paths.texture_packs_dir);
                    });
        draw_button(rt, "mod_dir_vidpacks", D2D1::RectF(mc.left + 24 + qw, my, mc.left + 24 + qw * 2.0f, my + 32),
                    "video_packs/", pal.card_hover, pal.border, pal.text_dim, false, [this]() {
                        open_in_explorer(state_.paths.video_packs_dir);
                    });
        draw_button(rt, "mod_dir_mods", D2D1::RectF(mc.left + 32 + qw * 2.0f, my, mc.left + 16 + mw, my + 32),
                    "mods/ & dumps/", pal.card_hover, pal.border, pal.text_dim, false, [this]() {
                        open_in_explorer(packs_view_mode_ == 2 ? state_.paths.mods_dir : state_.paths.game_dir / "dumps");
                    });
        my += 38.0f;
        const float iw = (mw - 8.0f) * 0.5f;
        draw_button(rt, "mod_import_zip", D2D1::RectF(mc.left + 16, my, mc.left + 16 + iw, my + 32),
                    "Import .zip / .nocturne-mod", with_a(pal.accent_crimson, 0.52f), pal.border_hi, pal.accent, false, [this]() {
                        IFileOpenDialog *dlg = nullptr;
                        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
                            COMDLG_FILTERSPEC filters[2] = {
                                {L"Nocturne Mod / Pack Archives (*.zip;*.nocturne-mod)", L"*.zip;*.nocturne-mod"},
                                {L"All Files (*.*)", L"*.*"}
                            };
                            dlg->SetFileTypes(2, filters);
                            dlg->SetTitle(L"Import Mod or HD Pack Archive");
                            if (SUCCEEDED(dlg->Show(hwnd_))) {
                                IShellItem *item = nullptr;
                                if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                                    PWSTR wpath = nullptr;
                                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wpath)) && wpath) {
                                        ArchivePackKind kind = ArchivePackKind::Unknown;
                                        std::string msg;
                                        if (import_mod_or_pack_archive(state_.paths, std::filesystem::path(wpath), &kind, &msg)) {
                                            refresh_all(state_);
                                            if (kind == ArchivePackKind::GameplayMod) packs_view_mode_ = 2;
                                            else if (kind == ArchivePackKind::VideoPack) packs_view_mode_ = 1;
                                            else if (kind == ArchivePackKind::TexturePack) packs_view_mode_ = 0;
                                        }
                                        show_toast(msg);
                                        CoTaskMemFree(wpath);
                                    }
                                    item->Release();
                                }
                            }
                            dlg->Release();
                        }
                    });
        draw_button(rt, "mod_new_scaffold", D2D1::RectF(mc.left + 24 + iw, my, mc.left + 16 + mw, my + 32),
                    "New Mod Scaffold", pal.card_hover, pal.border, pal.text, false, [this]() {
                        std::string msg;
                        if (create_mod_scaffold(state_.paths, "MyCustomMod", &msg)) {
                            refresh_all(state_);
                            packs_view_mode_ = 2;
                        }
                        show_toast(msg);
                    });
        return;
    }

    // Left: Health Checklist Card
    const D2D1_RECT_F hc{x, y, x + left_w, y + panel_h};
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(hc, 11, 11), b);
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(hc, 11, 11), b, 1.0f);
        b->Release();
    }
    draw_text(rt, "INSTALLATION & DISC HEALTH", fmt_pill_, D2D1::RectF(hc.left + 16, hc.top + 14, hc.right - 16, hc.top + 30), pal.accent);

    float hy = hc.top + 38.0f;
    const float row_pitch = state_.health.size() >= 8 ? 48.0f : 56.0f;
    for (const auto &item : state_.health) {
        if (SUCCEEDED(rt->CreateSolidColorBrush(item.ok ? pal.good : pal.warn, &b)) && b) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hc.left + 24, hy + 10), 4.5f, 4.5f), b);
            b->Release();
        }
        draw_text(rt, item.label, fmt_body_, D2D1::RectF(hc.left + 38, hy, hc.right - 16, hy + 19), pal.text);
        draw_text(rt, item.detail, fmt_small_, D2D1::RectF(hc.left + 38, hy + 19, hc.right - 16, hy + 36), pal.text_dim);
        hy += row_pitch;
    }

    // Right: Maintenance Actions & Quick Folders
    const D2D1_RECT_F ac{right_x, y, right_x + right_w, y + panel_h};
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &b)) && b) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b);
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &b)) && b) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(ac, 11, 11), b, 1.0f);
        b->Release();
    }
    draw_text(rt, "MAINTENANCE ACTIONS", fmt_pill_, D2D1::RectF(ac.left + 16, ac.top + 14, ac.right - 16, ac.top + 30), pal.accent);

    float ay = ac.top + 38.0f;
    const float bw = right_w - 32.0f;
    const bool show_dc_btn = (active_game_ == GameId::Covenant);
    const float btn_h = show_dc_btn ? 34.0f : 40.0f;
    const float btn_step = show_dc_btn ? 40.0f : 48.0f;
    if (show_dc_btn) {
        const std::string dc_btn_lbl = state_.dc_upgraded
            ? (state_.dc_edition == "undub"
                   ? "Director's Cut (UnDub) Active — Re-run / Switch Audio"
                   : "Director's Cut Active — Re-run / Switch to UnDub")
            : "Upgrade Covenant to Director's Cut (Scan JP ISOs)";
        draw_button(rt, "tool_dc_upgrade", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                    dc_btn_lbl,
                    state_.dc_upgraded ? with_a(pal.accent, 0.22f) : with_a(pal.accent_crimson, 0.78f),
                    pal.accent, pal.text, !state_.dc_upgraded, [this]() {
                        std::error_code ec;
                        if (state_.paths.dc_upgrade_script.empty() || !std::filesystem::is_regular_file(state_.paths.dc_upgrade_script, ec)) {
                            show_toast("scripts/sh2_dc_upgrade.py not found in Nocturne folder");
                            return;
                        }
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
                        wchar_t self_exe[MAX_PATH * 4] = {};
                        GetModuleFileNameW(nullptr, self_exe, static_cast<DWORD>(std::size(self_exe)));
                        std::wstring params = L"\"" + state_.paths.dc_upgrade_script.wstring() + L"\" --install-dir \"" +
                                              state_.paths.root_dir.wstring() + L"\" --relaunch --wait-pid " +
                                              std::to_wstring(GetCurrentProcessId());
                        if (self_exe[0] != L'\0') {
                            params += L" --launcher-exe \"" + std::wstring(self_exe) + L"\"";
                        }
                        ShellExecuteW(nullptr, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    });
        ay += btn_step;
    }
    if (active_game_ != GameId::Koudelka) {
        const bool has_unbaked_vu1 = state_.vu1_cache.unbaked_count > 0;
        const std::string vu_btn_lbl = has_unbaked_vu1
            ? ("Bake Captured VU1 Programs into game.dll (+" + std::to_string(state_.vu1_cache.unbaked_count) + " new)")
            : ("Pre-Compile Captured VU1 Programs (" + std::to_string(state_.vu1_cache.baked_programs) + " baked)");
        draw_button(rt, "tool_bake_vu1", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                    vu_btn_lbl,
                    has_unbaked_vu1 ? with_a(pal.accent_crimson, 0.72f) : pal.card_hover,
                    has_unbaked_vu1 ? pal.border_hi : pal.border, pal.text, false, [this]() {
                        std::error_code ec;
                        if (state_.paths.precompile_vu1_script.empty() || !std::filesystem::is_regular_file(state_.paths.precompile_vu1_script, ec)) {
                            show_toast(game_profile(active_game_).coming_soon_msg);
                            return;
                        }
                        const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                        const std::filesystem::path portable_py = sr / "tools" / "portable" / "python" / "python.exe";
                        const std::wstring py_exe = std::filesystem::is_regular_file(portable_py, ec) ? portable_py.wstring() : L"python";
                        const std::wstring params = L"\"" + state_.paths.precompile_vu1_script.wstring() + L"\" --pause";
                        ShellExecuteW(hwnd_, L"open", py_exe.c_str(), params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                        show_toast("Baking captured VU1 programs into game.dll (click Refresh when done)...");
                    });
        ay += btn_step;
    }
    draw_button(rt, "tool_export_bundle", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                "Export Full Save & State Bundle (.nocturne-save.zip)", with_a(pal.accent_crimson, 0.55f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    export_save_bundle(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    ay += btn_step;
    draw_button(rt, "tool_backup", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                (active_game_ == GameId::Koudelka ? "Backup PS1 Memory Card (memcard.mcr)" : "Backup PS2 Memory Card (memcard.ps2)"), with_a(pal.accent_crimson, 0.35f), pal.border_hi, pal.text, false, [this]() {
                    std::string msg;
                    backup_memcard(state_.paths, nullptr, &msg);
                    show_toast(msg);
                });
    ay += btn_step;
    draw_button(rt, "tool_cache", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                "Clear Live Recompiler Caches (ee-live / vu1-live)", pal.card_hover, pal.border, pal.text, false, [this]() {
                    const int n = clear_live_caches(state_.paths);
                    refresh_all(state_);
                    show_toast("Cleared " + std::to_string(n) + " cached file(s)");
                });
    ay += btn_step;
    draw_button(rt, "tool_rebuild", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + bw, ay + btn_h),
                "Run Builder / Verify Discs (Closes Launcher)", pal.card_hover, pal.border, pal.text, false, [this]() {
                    std::error_code ec;
                    if (state_.paths.build_cmd.empty() || !std::filesystem::is_regular_file(state_.paths.build_cmd, ec)) {
                        show_toast(game_profile(active_game_).coming_soon_msg);
                        return;
                    }
                    // Wait 1 second so Shadow Hearts Nocturne.exe exits & unlocks before the builder checks file locks.
                    const std::wstring build_arg = (active_game_ == GameId::ShadowHearts1) ? L"build-sh1"
                                                 : (active_game_ == GameId::FromTheNewWorld) ? L"build-sh3"
                                                 : (active_game_ == GameId::Koudelka) ? L"build-koudelka"
                                                 : L"build-sh2";
                    const std::filesystem::path sr = state_.paths.scripts_root.empty() ? state_.paths.root_dir : state_.paths.scripts_root;
                    const std::wstring params = L"/c \"timeout /t 1 /nobreak >nul & call \"" + state_.paths.build_cmd.wstring() + L"\" " + build_arg + L"\"";
                    ShellExecuteW(nullptr, L"open", L"cmd.exe", params.c_str(), sr.c_str(), SW_SHOWNORMAL);
                    if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                });
    ay += btn_step + 4.0f;

    draw_text(rt, "QUICK OPEN FOLDERS", fmt_pill_, D2D1::RectF(ac.left + 16, ay, ac.right - 16, ay + 18), pal.accent);
    ay += 28.0f;
    const float hw = (bw - 10.0f) * 0.5f;
    draw_button(rt, "dir_game", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + hw, ay + 36),
                "Game Data", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.game_dir); });
    draw_button(rt, "dir_shots", D2D1::RectF(ac.left + 26 + hw, ay, ac.left + 16 + bw, ay + 36),
                "Screenshots", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.screenshots_dir); });
    ay += 46.0f;
    draw_button(rt, "dir_states", D2D1::RectF(ac.left + 16, ay, ac.left + 16 + hw, ay + 36),
                "Save States", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.states_dir); });
    draw_button(rt, "dir_logs", D2D1::RectF(ac.left + 26 + hw, ay, ac.left + 16 + bw, ay + 36),
                "Logs", pal.card_hover, pal.border, pal.text_dim, false, [this]() { open_in_explorer(state_.paths.logs_dir); });
}

void LauncherApp::render_focus_ring(ID2D1RenderTarget *rt, const Palette &pal) {
    if (!gamepad_nav_active_ || focused_id_.empty() || !lightbox_image_.empty()) return;
    for (const auto &h : hits_) {
        if (h.id != focused_id_) continue;
        const float pulse = 0.72f + 0.28f * std::sin(time_sec_ * 4.5f);
        const D2D1_RECT_F outer{h.rect.left - 3.5f, h.rect.top - 3.5f, h.rect.right + 3.5f, h.rect.bottom + 3.5f};
        const D2D1_RECT_F inner{h.rect.left - 1.5f, h.rect.top - 1.5f, h.rect.right + 1.5f, h.rect.bottom + 1.5f};
        ID2D1SolidColorBrush *b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent_crimson, 0.36f * pulse), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(outer, 10.0f, 10.0f), b, 3.2f);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(col_rgba(248, 218, 142), 0.92f * pulse), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(inner, 8.5f, 8.5f), b, 2.0f);
            b->Release();
        }
        return;
    }
}

void LauncherApp::render_status_toast(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (status_toast_.empty() || time_sec_ > status_toast_until_) return;
    const float tw = std::min(520.0f, std::max(240.0f, static_cast<float>(status_toast_.size()) * 7.5f + 42.0f));
    const D2D1_RECT_F r{w - tw - 24.0f, h - 54.0f, w - 24.0f, h - 18.0f};
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 10, 10);
    fill_hgrad_rounded(rt, rr, col_rgba(24, 18, 36, 0.96f), col_rgba(52, 22, 38, 0.96f));
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &b)) && b) {
        rt->DrawRoundedRectangle(rr, b, 1.4f);
        b->Release();
    }
    draw_text(rt, status_toast_, fmt_body_, r, pal.text, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void LauncherApp::render_lightbox(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (lightbox_image_.empty()) return;
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(4, 4, 10, 0.88f), &b)) && b) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), b);
        b->Release();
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
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &b)) && b) {
            rt->DrawRectangle(D2D1::RectF(dx, dy, dx + dw, dy + dh), b, 1.8f);
            b->Release();
        }
    }
    draw_text(rt, lightbox_title_ + "   (Click anywhere or press Esc to close)", fmt_body_,
              D2D1::RectF(box.left, box.bottom - 34, box.right, box.bottom), pal.accent,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    hits_.clear();
    hits_.push_back({"lightbox_close", D2D1::RectF(0, 0, w, h), [this]() { lightbox_image_.clear(); }, nullptr, false});
}

std::filesystem::path LauncherApp::pick_book_file_dialog(const std::wstring &title) {
    wchar_t path_buf[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Books & Comics (*.pdf;*.cbz;*.zip)\0*.pdf;*.cbz;*.zip\0PDF Documents (*.pdf)\0*.pdf\0CBZ / ZIP Archives (*.cbz;*.zip)\0*.cbz;*.zip\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = path_buf;
    ofn.nMaxFile = 4096;
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::filesystem::path(path_buf);
    }
    return {};
}

void LauncherApp::open_library_reader(const std::string &item_id) {
    const LibraryItem *found = nullptr;
    for (const auto &it : state_.library) {
        if (it.id == item_id) { found = &it; break; }
    }
    if (!found || found->file_path.empty()) {
        show_toast("Import a PDF or CBZ file for this item first.");
        return;
    }
    reader_open_ = true;
    reader_item_id_ = found->id;
    reader_title_ = found->title;
    reader_file_path_ = found->file_path;
    reader_page_ = std::max(0, found->last_page);
    reader_spread_ = found->saved_spread;
    reader_rtl_ = found->has_progress ? found->saved_rtl : found->default_rtl;
    reader_zoom_idx_ = 0;
    reader_pan_x_ = 0.0f;
    reader_pan_y_ = 0.0f;
    reader_panning_ = false;
    reader_open_start_ms_ = global_cfg_.library_animations ? GetTickCount64() : 0;
    reader_flipping_ = false;
    library_reader_.open(found->id, found->file_path, state_.paths.library_dir / ".cache", reader_page_);
    audio_.play(SoundCue::PageTurn);
}

void LauncherApp::close_library_reader() {
    if (!reader_open_) return;
    const int total = library_reader_.page_count();
    save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, total, reader_spread_, reader_rtl_);
    library_reader_.close();
    reader_open_ = false;
    reader_panning_ = false;
    reader_flipping_ = false;
    load_library(state_);
}

void LauncherApp::reader_turn_page(int delta) {
    if (!reader_open_) return;
    const int total = library_reader_.page_count();
    const int step = reader_spread_ ? 2 : 1;
    int next = reader_page_;
    if (delta <= -99999) next = 0;
    else if (delta >= 99999) next = (total > 0) ? (total - 1) : 0;
    else next = reader_page_ + (delta > 0 ? step : -step);

    if (total > 0) next = std::clamp(next, 0, total - 1);
    else next = std::max(0, next);

    if (next != reader_page_) {
        if (global_cfg_.library_animations) {
            reader_flip_from_page_ = reader_page_;
            reader_flip_dir_ = (next > reader_page_) ? +1 : -1;
            reader_flip_start_ms_ = GetTickCount64();
            reader_flipping_ = true;
        } else {
            reader_flipping_ = false;
        }
        reader_page_ = next;
        reader_pan_x_ = 0.0f;
        reader_pan_y_ = 0.0f;
        library_reader_.ensure_pages(reader_page_, reader_spread_ ? 4 : 3);
        save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, total, reader_spread_, reader_rtl_);
        audio_.play(SoundCue::PageTurn);
    }
}

void LauncherApp::render_library(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float w_full = area.right - area.left;
    const float h_full = area.bottom - area.top;
    ID2D1SolidColorBrush *b = nullptr;

    // 1. 1890s Victorian / Gothic Library Backdrop (warm candlelit mahogany + arched mullioned windows)
    {
        fill_hgrad_rounded(rt, D2D1::RoundedRect(area, 0, 0),
                           col_rgba(24, 15, 14, 1.0f), col_rgba(14, 9, 12, 1.0f));
        // Optional user drop-in library/backdrop.png
        const std::filesystem::path custom_bg = state_.paths.library_dir / "backdrop.png";
        std::error_code ec;
        if (std::filesystem::is_regular_file(custom_bg, ec)) {
            if (ID2D1Bitmap *bg_bmp = load_bitmap_cached(rt, custom_bg, 1280, 760)) {
                rt->DrawBitmap(bg_bmp, area, 0.24f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
        }
        // Subtle 1890s tall gothic arched window silhouettes with silver-blue moonlight glow
        for (int wi = 0; wi < 3; ++wi) {
            const float wx = area.left + w_full * (0.20f + 0.30f * static_cast<float>(wi));
            const float wy = area.top + 88.0f;
            const float ww = 128.0f, wh = h_full * 0.52f;
            fill_radial_glow(rt, wx, wy + wh * 0.32f, 150.0f, wh * 0.65f,
                             col_rgba(110, 130, 168, 0.09f), col_rgba(20, 14, 18, 0.0f));
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(92, 68, 52, 0.14f), &b)) && b) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(wx - ww * 0.5f, wy, wx + ww * 0.5f, wy + wh), ww * 0.5f, ww * 0.5f), b, 1.6f);
                rt->DrawLine(D2D1::Point2F(wx, wy + 12.0f), D2D1::Point2F(wx, wy + wh), b, 1.2f);
                rt->DrawLine(D2D1::Point2F(wx - ww * 0.46f, wy + wh * 0.42f), D2D1::Point2F(wx + ww * 0.46f, wy + wh * 0.42f), b, 1.2f);
                rt->DrawLine(D2D1::Point2F(wx - ww * 0.46f, wy + wh * 0.72f), D2D1::Point2F(wx + ww * 0.46f, wy + wh * 0.72f), b, 1.2f);
                b->Release();
            }
        }
        // Subtle recessed dark mahogany wall paneling / wainscoting & warm candle reading-lamp glow
        fill_radial_glow(rt, area.left + w_full * 0.5f, area.top + h_full * 0.55f,
                         w_full * 0.55f, h_full * 0.55f,
                         col_rgba(218, 156, 82, 0.10f), col_rgba(12, 8, 10, 0.0f));
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(58, 34, 24, 0.32f), &b)) && b) {
            rt->DrawLine(D2D1::Point2F(area.left, area.top + 114.0f), D2D1::Point2F(area.right, area.top + 114.0f), b, 1.4f);
            b->Release();
        }
    }

    const float pad = 32.0f;
    const float x = area.left + pad;
    const float w = w_full - pad * 2.0f;
    float y = area.top + 16.0f;

    draw_button(rt, "lib_back_quad", D2D1::RectF(x, y + 4.0f, x + 132.0f, y + 38.0f),
                "< Quadrilogy", pal.card_hover, pal.border_hi, pal.accent, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    page_ = Page::Trilogy;
                });

    draw_text(rt, "LIBRARY", fmt_h1_, D2D1::RectF(x + 148.0f, y, x + w - 600.0f, y + 32.0f), pal.accent);
    draw_text(rt, "1898 Nemeton Collection  •  Select a category & open any leather-bound tome",
              fmt_small_, D2D1::RectF(x + 148.0f, y + 34.0f, x + w - 600.0f, y + 52.0f), pal.text_dim);

    // Top-right controls: Hide Unshelved toggle, Animations toggle, + Import Custom Book, Open library/
    draw_button(rt, "lib_hide_unshelved", D2D1::RectF(x + w - 594.0f, y + 6.0f, x + w - 458.0f, y + 40.0f),
                global_cfg_.library_hide_unshelved ? "Hide Unshelved: ON" : "Hide Unshelved: OFF",
                global_cfg_.library_hide_unshelved ? with_a(pal.accent_crimson, 0.62f) : pal.card_bg,
                global_cfg_.library_hide_unshelved ? pal.border_hi : pal.border,
                global_cfg_.library_hide_unshelved ? pal.text : pal.text_dim, false, [this]() {
                    global_cfg_.library_hide_unshelved = !global_cfg_.library_hide_unshelved;
                    save_global_config(state_.paths.root_dir, global_cfg_);
                    library_scroll_ = 0.0f;
                    show_toast(global_cfg_.library_hide_unshelved ? "Hiding unshelved books & empty categories" : "Showing all library categories & slots");
                });
    draw_button(rt, "lib_anim_tog", D2D1::RectF(x + w - 450.0f, y + 6.0f, x + w - 338.0f, y + 40.0f),
                global_cfg_.library_animations ? "Anim: ON" : "Anim: OFF",
                global_cfg_.library_animations ? with_a(pal.accent_crimson, 0.55f) : pal.card_bg,
                global_cfg_.library_animations ? pal.border_hi : pal.border,
                global_cfg_.library_animations ? pal.text : pal.text_dim, false, [this]() {
                    global_cfg_.library_animations = !global_cfg_.library_animations;
                    save_global_config(state_.paths.root_dir, global_cfg_);
                    show_toast(global_cfg_.library_animations ? "Book & page-turn animations: ON" : "Book & page-turn animations: OFF (Instant)");
                });
    draw_button(rt, "lib_import_custom", D2D1::RectF(x + w - 330.0f, y + 6.0f, x + w - 164.0f, y + 40.0f),
                "+ Import Custom Book", with_a(pal.accent, 0.22f), pal.accent, pal.text, false, [this]() {
                    const auto picked = pick_book_file_dialog(L"Import Custom PDF or CBZ Book / Manga");
                    if (!picked.empty()) {
                        std::string cid, msg;
                        if (import_custom_library_file(state_, picked, &cid, &msg)) {
                            library_filter_ = 3; // switch to Custom category
                            show_toast(msg);
                            open_library_reader(cid);
                        } else {
                            show_toast(msg);
                        }
                    }
                });
    draw_button(rt, "lib_open_dir", D2D1::RectF(x + w - 156.0f, y + 6.0f, x + w, y + 40.0f),
                "Open library/ Folder", pal.card_bg, pal.border, pal.text_dim, false, [this]() {
                    std::error_code ec;
                    std::filesystem::create_directories(state_.paths.library_dir, ec);
                    open_in_explorer(state_.paths.library_dir);
                });

    // Strictly Categorized Tabs (Game Manuals live exclusively on each game's Home Hub)
    y += 58.0f;
    const char *const kCats[4] = {"Manga", "Strategy Guides", "Novels & Lore", "Custom"};
    const auto matches_cat = [](LibraryKind k, int cat) -> bool {
        if (cat == 0) return k == LibraryKind::Manga;
        if (cat == 1) return k == LibraryKind::StrategyGuide;
        if (cat == 2) return k == LibraryKind::Novel || k == LibraryKind::Guidebook;
        if (cat == 3) return k == LibraryKind::Custom;
        return false;
    };

    int cat_shelved[4] = {};
    for (const auto &it : state_.library) {
        if (it.kind == LibraryKind::Manual || it.file_path.empty()) continue;
        for (int c = 0; c < 4; ++c) {
            if (matches_cat(it.kind, c)) ++cat_shelved[c];
        }
    }

    std::vector<int> visible_cats;
    for (int c = 0; c < 4; ++c) {
        if (global_cfg_.library_hide_unshelved && cat_shelved[c] == 0) continue;
        visible_cats.push_back(c);
    }

    if (library_filter_ < 0 || library_filter_ > 3 ||
        (global_cfg_.library_hide_unshelved && cat_shelved[library_filter_] == 0)) {
        library_filter_ = visible_cats.empty() ? 0 : visible_cats.front();
    }

    float fx = x;
    for (int f : visible_cats) {
        const float fw = 142.0f;
        const bool act = (library_filter_ == f);
        draw_button(rt, "lib_flt_" + std::to_string(f), D2D1::RectF(fx, y, fx + fw, y + 32.0f),
                    kCats[f], act ? with_a(pal.accent_crimson, 0.72f) : col_rgba(28, 18, 18, 0.86f),
                    act ? pal.border_hi : with_a(pal.border, 0.65f), act ? col_rgba(255, 248, 224) : pal.text_dim,
                    false, [this, f]() {
                        library_filter_ = f;
                        library_scroll_ = 0.0f;
                    });
        fx += fw + 10.0f;
    }

    y += 46.0f;
    const D2D1_RECT_F shelf_view{x, y, x + w - 12.0f, area.bottom - 16.0f};
    const float view_w = std::max(1.0f, shelf_view.right - shelf_view.left);
    const float view_h = std::max(1.0f, shelf_view.bottom - shelf_view.top);

    std::vector<std::size_t> filtered;
    if (!visible_cats.empty()) {
        for (std::size_t i = 0; i < state_.library.size(); ++i) {
            const auto &it = state_.library[i];
            if (!matches_cat(it.kind, library_filter_)) continue;
            if (global_cfg_.library_hide_unshelved && it.file_path.empty()) continue;
            filtered.push_back(i);
        }
    }

    if (filtered.empty()) {
        const std::string empty_msg = global_cfg_.library_hide_unshelved
            ? "No shelved tomes yet. Turn 'Hide Unshelved' OFF to import Manga / Strategy Guides, or click '+ Import Custom Book'."
            : "No custom tomes shelved yet. Click '+ Import Custom Book' above to add any PDF or CBZ.";
        draw_text(rt, empty_msg,
                  fmt_body_, shelf_view, pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        library_max_scroll_ = 0.0f;
        return;
    }

    // Quadrilogy-Style Portrait Grimoire / Tome Grid standing on mahogany shelves
    const int cols = (filtered.size() <= 3) ? static_cast<int>(filtered.size()) : 4;
    const float col_gap = 20.0f;
    const float tome_w = std::min(276.0f, (view_w - col_gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
    const float tome_h = std::clamp(view_h - 46.0f, 340.0f, 440.0f);
    const float row_pitch = tome_h + 44.0f;
    const int num_rows = (static_cast<int>(filtered.size()) + cols - 1) / cols;
    const float total_h = static_cast<float>(num_rows) * row_pitch;
    library_max_scroll_ = std::max(0.0f, total_h - view_h);
    library_scroll_ = std::clamp(library_scroll_, 0.0f, library_max_scroll_);

    rt->PushAxisAlignedClip(shelf_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = shelf_view;

    // Category-authentic leather binding colors
    auto leather_colors = [&](LibraryKind k) -> std::pair<D2D1_COLOR_F, D2D1_COLOR_F> {
        switch (k) {
        case LibraryKind::Manga:         return {col_rgba(78, 22, 28, 0.98f), col_rgba(44, 12, 18, 0.98f)};
        case LibraryKind::StrategyGuide: return {col_rgba(22, 54, 42, 0.98f), col_rgba(12, 32, 26, 0.98f)};
        case LibraryKind::Novel:
        case LibraryKind::Guidebook:     return {col_rgba(32, 28, 62, 0.98f), col_rgba(18, 15, 38, 0.98f)};
        case LibraryKind::Manual:        return {col_rgba(44, 38, 36, 0.98f), col_rgba(24, 20, 22, 0.98f)};
        case LibraryKind::Custom:
        default:                         return {col_rgba(68, 42, 24, 0.98f), col_rgba(38, 22, 14, 0.98f)};
        }
    };

    for (int r_idx = 0; r_idx < num_rows; ++r_idx) {
        const float row_y = shelf_view.top + 8.0f + static_cast<float>(r_idx) * row_pitch - library_scroll_;
        const int row_start = r_idx * cols;
        const int row_end = std::min(static_cast<int>(filtered.size()), row_start + cols);
        const int row_count = row_end - row_start;
        const float row_total_w = static_cast<float>(row_count) * tome_w + static_cast<float>(row_count - 1) * col_gap;
        const float row_x0 = shelf_view.left + (view_w - row_total_w) * 0.5f;

        // Mahogany wooden bookshelf ledge beneath this row of tomes
        const float shelf_y = row_y + tome_h + 6.0f;
        if (shelf_y + 18.0f >= shelf_view.top && row_y <= shelf_view.bottom) {
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(shelf_view.left, shelf_y, shelf_view.right - 4.0f, shelf_y + 14.0f), 4, 4),
                               col_rgba(68, 38, 24, 0.95f), col_rgba(42, 22, 14, 0.95f));
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(168, 124, 68, 0.45f), &b)) && b) {
                rt->DrawLine(D2D1::Point2F(shelf_view.left + 2, shelf_y + 1), D2D1::Point2F(shelf_view.right - 6, shelf_y + 1), b, 1.2f);
                b->Release();
            }
        }

        for (int c_idx = 0; c_idx < row_count; ++c_idx) {
            const auto &item = state_.library[filtered[static_cast<std::size_t>(row_start + c_idx)]];
            const bool ready = !item.file_path.empty();
            const std::string tid = "lib_tome_" + item.id;
            const bool hov = (hovered_id_ == tid || (gamepad_nav_active_ && focused_id_ == tid));
            const float lift = hov ? -6.0f : 0.0f;

            const float tx = row_x0 + static_cast<float>(c_idx) * (tome_w + col_gap);
            const D2D1_RECT_F tr{tx, row_y + lift, tx + tome_w, row_y + tome_h + lift};
            if (tr.bottom < shelf_view.top - 10.0f || tr.top > shelf_view.bottom + 10.0f) continue;

            // Warm candlelight glow on hover
            if (hov || ready) {
                fill_radial_glow(rt, (tr.left + tr.right) * 0.5f, (tr.top + tr.bottom) * 0.5f,
                                 tome_w * 0.65f, tome_h * 0.55f,
                                 with_a(pal.accent, hov ? 0.24f : 0.08f), with_a(pal.accent, 0.0f));
            }

            // Crimson silk bookmark tab peeking out the bottom edge when reading is in progress
            if (ready && item.has_progress && item.last_page > 0) {
                const float rbx = tr.left + tome_w * 0.62f;
                const D2D1_RECT_F rib{rbx, tr.bottom - 2.0f, rbx + 14.0f, tr.bottom + 15.0f};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(156, 26, 36, 0.96f), &b)) && b) {
                    rt->FillRectangle(rib, b);
                    b->Release();
                }
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.75f), &b)) && b) {
                    rt->DrawLine(D2D1::Point2F(rib.left + 2, rib.top), D2D1::Point2F(rib.left + 2, rib.bottom - 2), b, 0.9f);
                    rt->DrawLine(D2D1::Point2F(rib.right - 2, rib.top), D2D1::Point2F(rib.right - 2, rib.bottom - 2), b, 0.9f);
                    b->Release();
                }
            }

            // Book cast shadow on shelf
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(0, 0, 0, 0.55f), &b)) && b) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tr.left + 5, tr.top + 6, tr.right + 7, tr.bottom + 7), 8, 8), b);
                b->Release();
            }

            // Main leather grimoire cover
            const auto [lc0, lc1] = leather_colors(item.kind);
            const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 8.0f, 8.0f);
            fill_hgrad_rounded(rt, trr,
                               hov ? lerp_col(lc0, pal.accent, 0.12f) : lc0,
                               hov ? lerp_col(lc1, pal.accent_crimson, 0.14f) : lc1);

            // Left raised leather spine + 5 horizontal gilded spine ribs (bands)
            const float spine_w = 22.0f;
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(tr.left, tr.top, tr.left + spine_w, tr.bottom), 6, 6),
                               col_rgba(0, 0, 0, 0.35f), col_rgba(0, 0, 0, 0.08f));
            if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.55f), &b)) && b) {
                rt->DrawLine(D2D1::Point2F(tr.left + spine_w, tr.top + 4), D2D1::Point2F(tr.left + spine_w, tr.bottom - 4), b, 1.1f);
                for (int rib = 0; rib < 5; ++rib) {
                    const float ry = tr.top + 28.0f + static_cast<float>(rib) * ((tome_h - 56.0f) / 4.0f);
                    rt->DrawLine(D2D1::Point2F(tr.left + 2, ry), D2D1::Point2F(tr.left + spine_w - 2, ry), b, 2.0f);
                }
                b->Release();
            }

            // Outer gilded border + double-line leather tooling + brass corner clasps
            if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? pal.border_hi : with_a(pal.accent, ready ? 0.72f : 0.42f), &b)) && b) {
                rt->DrawRoundedRectangle(trr, b, hov ? 2.0f : 1.2f);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tr.left + spine_w + 6, tr.top + 7, tr.right - 7, tr.bottom - 7), 4, 4), b, 0.85f);
                const float cl = 14.0f;
                auto clasp = [&](float x0, float y0, float dx, float dy) {
                    rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0 + dx * cl, y0), b, 2.4f);
                    rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0, y0 + dy * cl), b, 2.4f);
                };
                clasp(tr.right - 3, tr.top + 3, -1, +1);
                clasp(tr.right - 3, tr.bottom - 3, -1, -1);
                b->Release();
            }

            // Front cover inset: framed Page 1 cover thumbnail if cached, else gothic occult crest
            const float fx0 = tr.left + spine_w + 16.0f;
            const float fx1 = tr.right - 16.0f;
            const float fw_in = std::max(40.0f, fx1 - fx0);
            const D2D1_RECT_F art_r{fx0, tr.top + 18.0f, fx1, tr.top + tome_h * 0.56f};
            const std::filesystem::path cov_path = ready ? find_cached_cover_page(state_.paths.library_dir, item.id) : std::filesystem::path{};
            ID2D1Bitmap *cov_bmp = !cov_path.empty() ? load_bitmap_cached(rt, cov_path, 320, 420) : nullptr;

            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 7, 10, 0.72f), &b)) && b) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(art_r, 5, 5), b);
                b->Release();
            }
            if (cov_bmp) {
                rt->PushAxisAlignedClip(art_r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                const D2D1_SIZE_F bs = cov_bmp->GetSize();
                const float aw = art_r.right - art_r.left, ah = art_r.bottom - art_r.top;
                const float sc = std::min(aw / std::max(1.0f, bs.width), ah / std::max(1.0f, bs.height));
                const float dw = bs.width * sc, dh = bs.height * sc;
                const float dx = art_r.left + (aw - dw) * 0.5f;
                const float dy = art_r.top + (ah - dh) * 0.5f;
                rt->DrawBitmap(cov_bmp, D2D1::RectF(dx, dy, dx + dw, dy + dh), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                rt->PopAxisAlignedClip();
            } else {
                // Procedural gilded gothic crest emblem inside the cover frame
                const float cx = (art_r.left + art_r.right) * 0.5f;
                const float cy = (art_r.top + art_r.bottom) * 0.5f;
                const float rad = std::min(fw_in, art_r.bottom - art_r.top) * 0.30f;
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, ready ? 0.65f : 0.38f), &b)) && b) {
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), b, 1.5f);
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad * 0.72f, rad * 0.72f), b, 1.0f);
                    rt->DrawLine(D2D1::Point2F(cx, cy - rad * 1.15f), D2D1::Point2F(cx, cy + rad * 1.15f), b, 1.2f);
                    rt->DrawLine(D2D1::Point2F(cx - rad * 1.15f, cy), D2D1::Point2F(cx + rad * 1.15f, cy), b, 1.2f);
                    b->Release();
                }
                draw_text(rt, ready ? "OPEN TO READ" : "UNSHELVED", fmt_pill_,
                          D2D1::RectF(art_r.left + 6, art_r.bottom - 22, art_r.right - 6, art_r.bottom - 4),
                          ready ? pal.accent : pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.58f), &b)) && b) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(art_r, 5, 5), b, 1.1f);
                b->Release();
            }

            // Embossed gold title plate & metadata below the cover inset
            const float ty = art_r.bottom + 10.0f;
            draw_text(rt, item.timeline_tag, fmt_pill_,
                      D2D1::RectF(fx0, ty, fx1, ty + 16.0f), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text(rt, item.title, fmt_card_title_,
                      D2D1::RectF(fx0, ty + 18.0f, fx1, ty + 54.0f),
                      ready ? col_rgba(255, 246, 222) : pal.text_dim,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);

            std::string status_txt;
            if (!ready) status_txt = "Click to Import PDF / CBZ";
            else if (item.total_pages > 0) status_txt = "Page " + std::to_string(item.last_page + 1) + " / " + std::to_string(item.total_pages);
            else status_txt = "Ready  •  " + format_bytes(item.bytes);
            draw_text(rt, status_txt, fmt_small_,
                      D2D1::RectF(fx0, tr.bottom - (ready ? 58.0f : 36.0f), fx1, tr.bottom - (ready ? 38.0f : 14.0f)),
                      ready ? pal.good : pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

            // Clicking the grimoire opens it (if imported) or prompts to import
            const std::string item_id = item.id;
            const D2D1_RECT_F main_click_r{tr.left, tr.top, tr.right, ready ? (tr.bottom - 38.0f) : tr.bottom};
            hits_.push_back({tid, main_click_r, [this, item_id, ready]() {
                if (ready) {
                    open_library_reader(item_id);
                } else {
                    const auto picked = pick_book_file_dialog(L"Import PDF or CBZ Tome into Library");
                    if (!picked.empty()) {
                        std::string msg;
                        if (import_library_file(state_, item_id, picked, &msg)) {
                            show_toast(msg);
                            open_library_reader(item_id);
                        } else {
                            show_toast(msg);
                        }
                    }
                }
            }, nullptr, false});

            if (ready) {
                const float btn_y = tr.bottom - 34.0f;
                const float half_b = (fw_in - 8.0f) * 0.5f;
                draw_button(rt, "lib_rep_" + item_id, D2D1::RectF(fx0, btn_y, fx0 + half_b, btn_y + 24.0f),
                            "Swap", col_rgba(22, 14, 16, 0.85f), pal.border, pal.text_dim, false, [this, item_id]() {
                                const auto picked = pick_book_file_dialog(L"Select Replacement PDF or CBZ File");
                                if (!picked.empty()) {
                                    std::string msg;
                                    import_library_file(state_, item_id, picked, &msg);
                                    show_toast(msg);
                                }
                            });
                draw_button(rt, "lib_rm_" + item_id, D2D1::RectF(fx0 + half_b + 8.0f, btn_y, fx1, btn_y + 24.0f),
                            "Remove", col_rgba(22, 14, 16, 0.85f), pal.border, pal.warn, false, [this, item_id]() {
                                std::string msg;
                                if (remove_library_file(state_, item_id, &msg)) show_toast(msg);
                            });
            }
        }
    }

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    if (library_max_scroll_ > 1.0f) {
        const D2D1_RECT_F sb{x + w - 8.0f, shelf_view.top, x + w - 2.0f, shelf_view.bottom};
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 24, 38, 0.85f), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 3, 3), b);
            b->Release();
        }
        const float th = std::max(30.0f, view_h * (view_h / std::max(1.0f, total_h)));
        const float ty = shelf_view.top + (view_h - th) * (library_scroll_ / library_max_scroll_);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(sb.left + 1, ty, sb.right - 1, ty + th), 2, 2),
                           pal.accent_crimson, pal.accent);
    }
}

void LauncherApp::render_reader_overlay(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!reader_open_) return;
    library_reader_.poll();

    // Replace underlying page hits so clicks stay inside the Tome Reader
    hits_.clear();

    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(7, 5, 8, 0.96f), &b)) && b) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), b);
        b->Release();
    }

    // Top Gothic Reader Toolbar
    const float bar_h = 50.0f;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(20, 14, 18, 0.98f), &b)) && b) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, bar_h), b);
        b->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border_hi, 0.55f), &b)) && b) {
        rt->DrawLine(D2D1::Point2F(0, bar_h), D2D1::Point2F(w, bar_h), b, 1.0f);
        b->Release();
    }

    const int total = library_reader_.page_count();
    if (total > 0 && reader_page_ >= total) reader_page_ = total - 1;
    library_reader_.ensure_pages(reader_page_, reader_spread_ ? 4 : 3);

    std::string page_lbl;
    if (total > 0) {
        if (reader_spread_ && reader_page_ + 1 < total) {
            page_lbl = "Pages " + std::to_string(reader_page_ + 1) + "-" + std::to_string(reader_page_ + 2) +
                       " / " + std::to_string(total);
        } else {
            page_lbl = "Page " + std::to_string(reader_page_ + 1) + " / " + std::to_string(total);
        }
    } else {
        page_lbl = "Opening tome...";
    }

    draw_text(rt, reader_title_, fmt_card_title_, D2D1::RectF(16, 6, w - 664.0f, 26), pal.accent);
    draw_text(rt, page_lbl + "   •   " + (reader_rtl_ ? "RTL (Manga)" : "LTR (Book)") +
                  "   •   Arrows / Wheel / Click Edges to turn pages",
              fmt_small_, D2D1::RectF(16, 26, w - 664.0f, 46), pal.text_dim);

    float bx = w - 654.0f;
    const auto bar_btn = [&](const std::string &id, float bw, const std::string &lbl, bool active, std::function<void()> fn) {
        draw_button(rt, id, D2D1::RectF(bx, 9, bx + bw, 41), lbl,
                    active ? with_a(pal.accent_crimson, 0.65f) : pal.card_bg,
                    active ? pal.border_hi : pal.border, active ? pal.text : pal.text_dim, false, std::move(fn));
        bx += bw + 6.0f;
    };

    bar_btn("rdr_prev", 50, "Prev", false, [this]() { reader_turn_page(-1); });
    bar_btn("rdr_next", 50, "Next", false, [this]() { reader_turn_page(+1); });
    bar_btn("rdr_spread", 74, reader_spread_ ? "2-Page" : "1-Page", reader_spread_, [this]() {
        reader_spread_ = !reader_spread_;
        reader_pan_x_ = reader_pan_y_ = 0.0f;
        library_reader_.ensure_pages(reader_page_, reader_spread_ ? 4 : 3);
        save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, library_reader_.page_count(), reader_spread_, reader_rtl_);
    });
    bar_btn("rdr_dir", 54, reader_rtl_ ? "RTL" : "LTR", reader_rtl_, [this]() {
        reader_rtl_ = !reader_rtl_;
        save_library_progress(state_.paths.library_dir, reader_item_id_, reader_page_, library_reader_.page_count(), reader_spread_, reader_rtl_);
    });
    static const char *const kZoomLbls[4] = {"Fit", "125%", "150%", "200%"};
    static constexpr float kZoomVals[4] = {1.0f, 1.25f, 1.50f, 2.0f};
    bar_btn("rdr_zoom", 72, std::string("Z: ") + kZoomLbls[reader_zoom_idx_], reader_zoom_idx_ > 0, [this]() {
        reader_zoom_idx_ = (reader_zoom_idx_ + 1) % 4;
        if (reader_zoom_idx_ == 0) reader_pan_x_ = reader_pan_y_ = 0.0f;
    });
    bar_btn("rdr_anim", 86, global_cfg_.library_animations ? "Anim: ON" : "Anim: OFF", global_cfg_.library_animations, [this]() {
        global_cfg_.library_animations = !global_cfg_.library_animations;
        if (!global_cfg_.library_animations) reader_flipping_ = false;
        save_global_config(state_.paths.root_dir, global_cfg_);
    });
    bar_btn("rdr_ext", 104, "Open External", false, [this]() {
        ShellExecuteW(nullptr, L"open", reader_file_path_.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });
    bar_btn("rdr_close", 98, "Close (Esc)", true, [this]() { close_library_reader(); });

    // Page viewport
    const D2D1_RECT_F vp{16.0f, bar_h + 10.0f, w - 16.0f, h - 16.0f};
    const float vp_w = std::max(1.0f, vp.right - vp.left);
    const float vp_h = std::max(1.0f, vp.bottom - vp.top);

    const std::string err = library_reader_.error();
    if (!err.empty()) {
        draw_text(rt, err, fmt_h2_, vp, pal.warn, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    const int p_first = reader_page_;
    const int p_second = (reader_spread_ && (total == 0 || reader_page_ + 1 < total)) ? (reader_page_ + 1) : -1;
    const auto path1 = library_reader_.page_image_path(p_first);
    const auto path2 = (p_second >= 0) ? library_reader_.page_image_path(p_second) : std::filesystem::path{};

    if (path1.empty()) {
        draw_text(rt, "Rendering page " + std::to_string(reader_page_ + 1) + "...",
                  fmt_h2_, vp, pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    ID2D1Bitmap *bmp1 = load_bitmap_cached(rt, path1, 1600, 1600);
    ID2D1Bitmap *bmp2 = !path2.empty() ? load_bitmap_cached(rt, path2, 1600, 1600) : nullptr;
    if (!bmp1) {
        draw_text(rt, "Could not decode page image (" + path1.filename().string() + ") — try Open External.",
                  fmt_h2_, vp, pal.warn, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    // Book-Open Unfold animation (220ms ease-out) & Hinged Page-Turn animation (280ms ease-in-out)
    const std::uint64_t now_ms = GetTickCount64();
    float open_scale = 1.0f;
    float open_alpha = 1.0f;
    if (global_cfg_.library_animations && reader_open_start_ms_ != 0) {
        const float u = std::clamp(static_cast<float>(now_ms - reader_open_start_ms_) / 220.0f, 0.0f, 1.0f);
        const float ease = 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u);
        open_scale = 0.86f + 0.14f * ease;
        open_alpha = 0.25f + 0.75f * ease;
        if (u >= 1.0f) reader_open_start_ms_ = 0;
    }

    float flip_t = 1.0f;
    if (global_cfg_.library_animations && reader_flipping_) {
        const float u = std::clamp(static_cast<float>(now_ms - reader_flip_start_ms_) / 280.0f, 0.0f, 1.0f);
        flip_t = u * u * (3.0f - 2.0f * u); // smoothstep ease-in-out
        if (u >= 1.0f) reader_flipping_ = false;
    } else {
        reader_flipping_ = false;
    }

    const float zoom = kZoomVals[reader_zoom_idx_] * open_scale;
    rt->PushAxisAlignedClip(vp, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Helper: draw Gothic Leather-Bound Tome cover board, brass corner brackets & stacked parchment page edges
    const bool is_manual = (reader_item_id_.rfind("manual_", 0) == 0);
    const auto draw_leather_tome_frame = [&](D2D1_RECT_F pages_rect) {
        if (is_manual) {
            if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border_hi, 0.55f * open_alpha), &b)) && b) {
                rt->DrawRectangle(pages_rect, b, 1.2f);
                b->Release();
            }
            return;
        }
        const float pad_x = 18.0f, pad_y = 14.0f;
        const D2D1_RECT_F cover{pages_rect.left - pad_x, pages_rect.top - pad_y,
                                pages_rect.right + pad_x, pages_rect.bottom + pad_y};
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(0, 0, 0, 0.65f * open_alpha), &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cover.left + 6, cover.top + 8, cover.right + 10, cover.bottom + 12), 10, 10), b);
            b->Release();
        }
        fill_hgrad_rounded(rt, D2D1::RoundedRect(cover, 9.0f, 9.0f),
                           col_rgba(56, 20, 24, 0.98f * open_alpha), col_rgba(34, 13, 18, 0.98f * open_alpha));
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.74f * open_alpha), &b)) && b) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(cover, 9.0f, 9.0f), b, 1.8f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cover.left + 4, cover.top + 4, cover.right - 4, cover.bottom - 4), 6.0f, 6.0f), b, 0.9f);
            const float c = 16.0f;
            auto corner = [&](float x0, float y0, float dx, float dy) {
                rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0 + dx * c, y0), b, 2.4f);
                rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x0, y0 + dy * c), b, 2.4f);
            };
            corner(cover.left + 3, cover.top + 3, +1, +1);
            corner(cover.right - 3, cover.top + 3, -1, +1);
            corner(cover.left + 3, cover.bottom - 3, +1, -1);
            corner(cover.right - 3, cover.bottom - 3, -1, -1);
            b->Release();
        }
        for (int s = 3; s >= 1; --s) {
            const float off = static_cast<float>(s) * 2.5f;
            const float shade = 0.88f - static_cast<float>(s) * 0.08f;
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(222 * shade, 206 * shade, 178 * shade, 0.92f * open_alpha), &b)) && b) {
                rt->FillRectangle(D2D1::RectF(pages_rect.left - off, pages_rect.top + 2, pages_rect.left - off + 2.2f, pages_rect.bottom - 2), b);
                rt->FillRectangle(D2D1::RectF(pages_rect.right + off - 2.2f, pages_rect.top + 2, pages_rect.right + off, pages_rect.bottom - 2), b);
                b->Release();
            }
        }
    };

    // Helper: draw spine gutter shadow + draped crimson silk bookmark ribbon with V-notch tail
    const auto draw_spine_and_ribbon = [&](float spine_x, float top_y, float bot_y) {
        if (is_manual) return;
        const float sw = 22.0f;
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(spine_x - sw, top_y, spine_x, bot_y), 0, 0),
                           col_rgba(0, 0, 0, 0.0f), col_rgba(8, 4, 6, 0.42f * open_alpha));
        fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(spine_x, top_y, spine_x + sw, bot_y), 0, 0),
                           col_rgba(8, 4, 6, 0.42f * open_alpha), col_rgba(0, 0, 0, 0.0f));
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(12, 6, 8, 0.65f * open_alpha), &b)) && b) {
            rt->DrawLine(D2D1::Point2F(spine_x, top_y), D2D1::Point2F(spine_x, bot_y), b, 1.2f);
            b->Release();
        }
        // Crimson silk bookmark ribbon draped from top of spine
        const float rw = 10.0f;
        const float rh = std::min(72.0f, (bot_y - top_y) * 0.14f);
        const D2D1_RECT_F rib{spine_x - rw * 0.5f, top_y - 12.0f, spine_x + rw * 0.5f, top_y + rh};
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(154, 24, 34, 0.94f * open_alpha), &b)) && b) {
            rt->FillRectangle(rib, b);
            b->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.72f * open_alpha), &b)) && b) {
            rt->DrawLine(D2D1::Point2F(rib.left + 1.5f, rib.top), D2D1::Point2F(rib.left + 1.5f, rib.bottom - 5), b, 0.8f);
            rt->DrawLine(D2D1::Point2F(rib.right - 1.5f, rib.top), D2D1::Point2F(rib.right - 1.5f, rib.bottom - 5), b, 0.8f);
            b->Release();
        }
        // Classic V-notch shadow at ribbon tip
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(14, 8, 10, 0.85f * open_alpha), &b)) && b) {
            rt->DrawLine(D2D1::Point2F(rib.left, rib.bottom), D2D1::Point2F(spine_x, rib.bottom - 6.0f), b, 2.2f);
            rt->DrawLine(D2D1::Point2F(rib.right, rib.bottom), D2D1::Point2F(spine_x, rib.bottom - 6.0f), b, 2.2f);
            b->Release();
        }
    };

    // Helper: draw hinged page-turn leaf sweeping across the spine/edge
    const auto draw_page_flip_leaf = [&](ID2D1Bitmap *from_bmp, ID2D1Bitmap *to_bmp,
                                         float spine_x, float top_y, float leaf_w, float leaf_h, bool sweep_right_to_left) {
        // cos_a sweeps 1.0 -> 0.0 -> -1.0 as flip_t goes 0.0 -> 0.5 -> 1.0
        const float cos_a = std::cos(flip_t * 3.14159265f);
        const float cur_w = std::max(2.0f, std::abs(cos_a) * leaf_w);
        const bool first_half = (flip_t < 0.5f);
        // Determine which side of the spine the turning leaf currently sits on
        const bool on_right = sweep_right_to_left ? first_half : !first_half;
        const D2D1_RECT_F leaf_r = on_right
            ? D2D1::RectF(spine_x, top_y, spine_x + cur_w, top_y + leaf_h)
            : D2D1::RectF(spine_x - cur_w, top_y, spine_x, top_y + leaf_h);

        // Cast shadow underneath the lifted turning page
        const float shadow_w = cur_w * 0.35f + 12.0f;
        const float shadow_alpha = 0.42f * std::sin(flip_t * 3.14159265f);
        if (on_right) {
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(leaf_r.right, top_y, std::min(spine_x + leaf_w, leaf_r.right + shadow_w), top_y + leaf_h), 0, 0),
                               col_rgba(0, 0, 0, shadow_alpha), col_rgba(0, 0, 0, 0.0f));
        } else {
            fill_hgrad_rounded(rt, D2D1::RoundedRect(D2D1::RectF(std::max(spine_x - leaf_w, leaf_r.left - shadow_w), top_y, leaf_r.left, top_y + leaf_h), 0, 0),
                               col_rgba(0, 0, 0, 0.0f), col_rgba(0, 0, 0, shadow_alpha));
        }

        ID2D1Bitmap *leaf_bmp = first_half ? from_bmp : to_bmp;
        if (leaf_bmp) {
            rt->DrawBitmap(leaf_bmp, leaf_r, open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        // Subtle parchment curl highlight + outer page edge line
        const float edge_x = on_right ? leaf_r.right : leaf_r.left;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 246, 224, 0.38f * std::sin(flip_t * 3.14159265f)), &b)) && b) {
            rt->DrawLine(D2D1::Point2F(edge_x, top_y), D2D1::Point2F(edge_x, top_y + leaf_h), b, 2.2f);
            b->Release();
        }
    };

    // Load outgoing page bitmap if a flip animation is active
    ID2D1Bitmap *from_bmp1 = nullptr;
    if (reader_flipping_) {
        const auto fp = library_reader_.page_image_path(reader_flip_from_page_);
        if (!fp.empty()) from_bmp1 = load_bitmap_cached(rt, fp, 1600, 1600);
    }

    if (bmp2) {
        // 2-Page Book Spread: in RTL (Manga), page N is on the RIGHT and page N+1 is on the LEFT!
        ID2D1Bitmap *left_bmp = reader_rtl_ ? bmp2 : bmp1;
        ID2D1Bitmap *right_bmp = reader_rtl_ ? bmp1 : bmp2;
        const D2D1_SIZE_F ls = left_bmp->GetSize();
        const D2D1_SIZE_F rs = right_bmp->GetSize();
        const float pad_m = is_manual ? 4.0f : 22.0f;
        const float avail_w = std::max(100.0f, vp_w - pad_m * 2.0f);
        const float avail_h = std::max(100.0f, vp_h - pad_m * 2.0f);
        const float half_w = avail_w * 0.5f;
        const float sc = std::min(std::min(half_w / std::max(1.0f, ls.width), avail_h / std::max(1.0f, ls.height)),
                                  std::min(half_w / std::max(1.0f, rs.width), avail_h / std::max(1.0f, rs.height))) * zoom;
        const float lw = ls.width * sc, lh = ls.height * sc;
        const float rw = rs.width * sc, rh = rs.height * sc;
        const float total_w = lw + rw;
        const float max_h = std::max(lh, rh);
        const float x0 = vp.left + (vp_w - total_w) * 0.5f + reader_pan_x_;
        const float ly = vp.top + (vp_h - lh) * 0.5f + reader_pan_y_;
        const float ry = vp.top + (vp_h - rh) * 0.5f + reader_pan_y_;
        const float top_y = std::min(ly, ry);
        draw_leather_tome_frame(D2D1::RectF(x0, top_y, x0 + total_w, top_y + max_h));
        rt->DrawBitmap(left_bmp, D2D1::RectF(x0, ly, x0 + lw, ly + lh), open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        rt->DrawBitmap(right_bmp, D2D1::RectF(x0 + lw, ry, x0 + lw + rw, ry + rh), open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (reader_flipping_ && from_bmp1) {
            const bool rtl_turn = reader_rtl_ ? (reader_flip_dir_ < 0) : (reader_flip_dir_ > 0);
            draw_page_flip_leaf(from_bmp1, rtl_turn ? left_bmp : right_bmp,
                                x0 + lw, top_y, std::min(lw, rw), max_h, rtl_turn);
        }
        draw_spine_and_ribbon(x0 + lw, top_y, top_y + max_h);
    } else {
        const D2D1_SIZE_F bs = bmp1->GetSize();
        const float pad_m = is_manual ? 4.0f : 22.0f;
        const float avail_w = std::max(100.0f, vp_w - pad_m * 2.0f);
        const float avail_h = std::max(100.0f, vp_h - pad_m * 2.0f);
        const float sc = std::min(avail_w / std::max(1.0f, bs.width), avail_h / std::max(1.0f, bs.height)) * zoom;
        const float dw = bs.width * sc, dh = bs.height * sc;
        const float dx = vp.left + (vp_w - dw) * 0.5f + reader_pan_x_;
        const float dy = vp.top + (vp_h - dh) * 0.5f + reader_pan_y_;
        draw_leather_tome_frame(D2D1::RectF(dx, dy, dx + dw, dy + dh));
        rt->DrawBitmap(bmp1, D2D1::RectF(dx, dy, dx + dw, dy + dh), open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (reader_flipping_ && from_bmp1) {
            // Single-page hinged sweep from binding edge
            const bool sweep_r2l = reader_rtl_ ? (reader_flip_dir_ < 0) : (reader_flip_dir_ > 0);
            const float hinge_x = sweep_r2l ? dx : (dx + dw);
            const float cur_w = std::max(2.0f, (1.0f - flip_t) * dw);
            const D2D1_RECT_F leaf_r = sweep_r2l
                ? D2D1::RectF(hinge_x, dy, hinge_x + cur_w, dy + dh)
                : D2D1::RectF(hinge_x - cur_w, dy, hinge_x, dy + dh);
            rt->DrawBitmap(from_bmp1, leaf_r, open_alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            const float edge_x = sweep_r2l ? leaf_r.right : leaf_r.left;
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 246, 224, 0.40f * std::sin(flip_t * 3.14159265f)), &b)) && b) {
                rt->DrawLine(D2D1::Point2F(edge_x, dy), D2D1::Point2F(edge_x, dy + dh), b, 2.2f);
                b->Release();
            }
        }
        draw_spine_and_ribbon(reader_rtl_ ? (dx + dw) : dx, dy, dy + dh);
    }

    rt->PopAxisAlignedClip();

    // Click left/right page edge to turn pages when at Fit zoom
    if (reader_zoom_idx_ == 0) {
        const float edge_w = std::min(140.0f, vp_w * 0.22f);
        hits_.push_back({"rdr_edge_l", D2D1::RectF(vp.left, vp.top, vp.left + edge_w, vp.bottom),
                         [this]() { reader_turn_page(reader_rtl_ ? +1 : -1); }, nullptr, false});
        hits_.push_back({"rdr_edge_r", D2D1::RectF(vp.right - edge_w, vp.top, vp.right, vp.bottom),
                         [this]() { reader_turn_page(reader_rtl_ ? -1 : +1); }, nullptr, false});
    }
}

void LauncherApp::draw_collectible_card(ID2D1RenderTarget *rt, const cards::CardDef &def,
                                        const cards::OwnedCard *owned, int display_finish,
                                        D2D1_RECT_F rect, bool hovered, bool inspect_mode,
                                        float tilt_x, float tilt_y, bool flipped, const Palette &pal) {
    const float cw = rect.right - rect.left;
    const float ch = rect.bottom - rect.top;
    const bool unlocked = (owned != nullptr && owned->unlocked());
    const cards::Rarity rar = def.rarity;
    const int eff_fin_idx = (display_finish >= 0 && display_finish < cards::kFinishCount)
        ? display_finish
        : (unlocked ? owned->highest_finish_index() : 0);
    const cards::CardFinish fin = static_cast<cards::CardFinish>(eff_fin_idx);
    const bool is_foil = cards::finish_is_foil(fin);
    const bool is_anim = cards::finish_is_animated(fin);
    const bool show_front = !flipped && (unlocked || inspect_mode);
    const bool compact = (cw < 148.0f);

    auto rgb_col = [](std::uint32_t rgb, float a = 1.0f) -> D2D1_COLOR_F {
        return D2D1::ColorF(
            static_cast<float>((rgb >> 16) & 255u) / 255.0f,
            static_cast<float>((rgb >> 8) & 255u) / 255.0f,
            static_cast<float>(rgb & 255u) / 255.0f,
            std::clamp(a, 0.0f, 1.0f));
    };

    float flourish = 0.0f;
    float breathe = 0.0f;
    if (is_anim && show_front) {
        const float period = std::max(6.0f, def.anim_interval_sec);
        const float phase = std::fmod(time_sec_, period);
        if (phase < 2.2f) {
            flourish = std::sin((phase / 2.2f) * kPi);
        }
        breathe = 0.5f + 0.5f * std::sin(time_sec_ * 1.45f);
    }

    D2D1_COLOR_F rar_col = rgb_col(cards::rarity_color_rgb(rar));
    if (is_anim) {
        const float mix = 0.5f + 0.5f * std::sin(time_sec_ * 1.8f);
        rar_col = lerp_col(rar_col, rgb_col(0xFF96D0u), mix * 0.45f);
    }
    const D2D1_COLOR_F aura_col = rgb_col(def.aura_rgb);
    const D2D1_COLOR_F elem_col = rgb_col(cards::element_color_rgb(def.element));

    const float lift = (hovered && !inspect_mode) ? -3.0f : 0.0f;
    D2D1_RECT_F r{rect.left, rect.top + lift, rect.right, rect.bottom + lift};
    const float rad_c = compact ? 7.0f : 11.0f;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, rad_c, rad_c);

    if (show_front && (rar >= cards::Rarity::Rare || is_anim || hovered || inspect_mode)) {
        const float glow_a = is_anim ? (0.28f + 0.28f * flourish)
                           : (rar == cards::Rarity::Legendary ? 0.26f : (hovered ? 0.22f : 0.12f));
        fill_radial_glow(rt, (r.left + r.right) * 0.5f, (r.top + r.bottom) * 0.5f,
                         cw * 0.65f, ch * 0.60f,
                         with_a(is_anim ? aura_col : rar_col, glow_a),
                         with_a(rar_col, 0.0f));
    }

    fill_hgrad_rounded(rt, rr,
                       show_front ? col_rgba(22, 16, 30, 0.98f) : col_rgba(16, 13, 22, 0.96f),
                       show_front ? col_rgba(12, 10, 18, 0.99f) : col_rgba(10, 8, 15, 0.98f));

    const float pad = inspect_mode ? 10.0f : (compact ? 4.0f : 6.0f);
    const D2D1_RECT_F art_r{r.left + pad, r.top + pad, r.right - pad, r.bottom - pad};
    rt->PushAxisAlignedClip(art_r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (!show_front) {
        const std::filesystem::path back_path = state_.paths.root_dir / "assets" / "cards" / "koudelka" / "card_back.png";
        if (ID2D1Bitmap *back_bmp = load_bitmap_cached(rt, back_path, 480, 800)) {
            rt->DrawBitmap(back_bmp, art_r, flipped ? 0.30f : 0.85f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        if (flipped && inspect_mode) {
            ID2D1SolidColorBrush *br = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(12, 10, 18, 0.78f), &br)) && br) {
                rt->FillRectangle(art_r, br);
                br->Release();
            }
            draw_text(rt, def.arcana, fmt_small_,
                      D2D1::RectF(art_r.left + 12, art_r.top + 16, art_r.right - 12, art_r.top + 34),
                      pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text(rt, def.name, fmt_h2_,
                      D2D1::RectF(art_r.left + 12, art_r.top + 36, art_r.right - 12, art_r.top + 64),
                      pal.text, DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text(rt, def.subtitle, fmt_small_,
                      D2D1::RectF(art_r.left + 12, art_r.top + 64, art_r.right - 12, art_r.top + 82),
                      pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, def.lore, fmt_body_,
                      D2D1::RectF(art_r.left + 16, art_r.top + 98, art_r.right - 16, art_r.bottom - 112),
                      col_rgba(236, 230, 218), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

            const std::string hist_line = unlocked
                ? ("First Acquired: " + owned->first_acquired + "\nLast Source: " + owned->last_source)
                : ("How to Obtain:\n" + def.obtain_hint);
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, hist_line, fmt_small_,
                      D2D1::RectF(art_r.left + 14, art_r.bottom - 92, art_r.right - 14, art_r.bottom - 12),
                      pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    } else {
        const std::filesystem::path art_path = state_.paths.root_dir / def.art_rel_path;
        if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, art_path, 512, 820)) {
            const float zoom = is_anim ? (1.02f + 0.03f * breathe + 0.05f * flourish) : (hovered ? 1.025f : 1.0f);
            const float px = (tilt_x * (inspect_mode ? 8.0f : 2.0f)) + (is_anim ? std::sin(time_sec_ * 0.9f) * 3.0f : 0.0f);
            const float py = (tilt_y * (inspect_mode ? 8.0f : 2.0f)) + (is_anim ? std::cos(time_sec_ * 0.7f) * 2.0f : 0.0f);
            const float aw = art_r.right - art_r.left;
            const float ah = art_r.bottom - art_r.top;
            const float cx = (art_r.left + art_r.right) * 0.5f + px;
            const float cy = (art_r.top + art_r.bottom) * 0.5f + py;
            const D2D1_RECT_F dst{cx - aw * 0.5f * zoom, cy - ah * 0.5f * zoom,
                                  cx + aw * 0.5f * zoom, cy + ah * 0.5f * zoom};
            rt->DrawBitmap(bmp, dst, unlocked ? 1.0f : 0.62f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            // Refined Gothic Placeholder Portrait Frame (auto-replaces when PNG is placed at def.art_rel_path)
            const float acx = (art_r.left + art_r.right) * 0.5f + tilt_x * (inspect_mode ? 5.0f : 1.5f);
            const float acy = (art_r.top + art_r.bottom) * 0.40f + tilt_y * (inspect_mode ? 5.0f : 1.5f);
            const float aw = art_r.right - art_r.left;
            const float ah = art_r.bottom - art_r.top;
            fill_radial_glow(rt, acx, acy, aw * 0.72f, ah * 0.54f,
                             with_a(aura_col, unlocked ? 0.36f : 0.20f),
                             col_rgba(10, 8, 16, 0.96f));
            ID2D1SolidColorBrush *mbr = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(rar_col, 0.62f), &mbr)) && mbr) {
                const float rx_e = aw * 0.34f;
                const float ry_e = std::min(rx_e, ah * 0.26f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(acx, acy), rx_e, ry_e), mbr, compact ? 1.2f : 1.8f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(acx, acy), rx_e * 0.82f, ry_e * 0.82f), mbr, 0.85f);
                mbr->Release();
            }
            const std::size_t sp = def.arcana.find(' ');
            const std::string roman = (sp != std::string::npos) ? def.arcana.substr(0, sp) : def.arcana;
            draw_text(rt, roman, inspect_mode ? fmt_hero_ : (compact ? fmt_h2_ : fmt_h1_),
                      D2D1::RectF(art_r.left + 4, acy - (compact ? 16 : 28), art_r.right - 4, acy + (compact ? 8 : 14)),
                      with_a(lerp_col(aura_col, col_rgba(255, 244, 210), 0.55f), 0.94f),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (!compact) {
                draw_text(rt, std::string(cards::element_name(def.element)) + " • " +
                              (def.is_boss ? "BOSS" : cards::category_short(def.category, false)),
                          fmt_pill_,
                          D2D1::RectF(art_r.left + 6, acy + 14, art_r.right - 6, acy + 32),
                          with_a(elem_col, 0.92f), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }

        // Animated Finish FX Layer
        if (is_anim) {
            const float acx = (art_r.left + art_r.right) * 0.5f;
            const float acy = (art_r.top + art_r.bottom) * 0.44f;
            fill_radial_glow(rt, acx, acy, cw * 0.52f, ch * 0.42f,
                             with_a(aura_col, 0.14f + 0.24f * flourish), with_a(aura_col, 0.0f));
            ID2D1SolidColorBrush *ebr = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(lerp_col(aura_col, col_rgba(255, 245, 210), 0.55f), 0.72f), &ebr)) && ebr) {
                const int motes = compact ? 5 : 10;
                for (int m = 0; m < motes; ++m) {
                    const float seed = static_cast<float>(m) * 1.73f;
                    const float t_m = std::fmod(time_sec_ * (0.22f + (m % 3) * 0.07f) + seed, 1.0f);
                    const float mx = art_r.left + (art_r.right - art_r.left) *
                                     (0.12f + 0.76f * std::fmod(seed * 0.618f + 0.05f * std::sin(time_sec_ + seed), 1.0f));
                    const float my = art_r.bottom - t_m * (art_r.bottom - art_r.top);
                    const float rad = (inspect_mode ? 2.4f : 1.5f) * (0.6f + 0.7f * flourish);
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mx, my), rad, rad), ebr);
                }
                ebr->Release();
            }
            if (flourish > 0.02f) {
                const float ring_r = (cw * 0.18f) + flourish * (cw * 0.34f);
                ID2D1SolidColorBrush *fbr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(lerp_col(aura_col, col_rgba(255, 250, 232), 0.6f), flourish * 0.85f), &fbr)) && fbr) {
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(acx, acy), ring_r, ring_r), fbr, inspect_mode ? 2.4f : 1.4f);
                    fbr->Release();
                }
            }
        }

        // Foil Holographic Diagonal Shimmer
        if (is_foil) {
            const float sweep = inspect_mode
                ? (0.5f + tilt_x * 0.55f + 0.18f * std::sin(time_sec_ * 1.4f))
                : std::fmod(time_sec_ * 0.28f + (r.left * 0.0013f), 1.6f) - 0.3f;
            const float sx = art_r.left + sweep * (art_r.right - art_r.left);
            const float sy = art_r.top + (sweep + tilt_y * 0.25f) * (art_r.bottom - art_r.top);
            D2D1_GRADIENT_STOP stops[5] = {
                {0.00f, col_rgba(255, 255, 255, 0.0f)},
                {0.34f, col_rgba(110, 225, 255, is_anim ? 0.26f : 0.20f)},
                {0.50f, col_rgba(255, 250, 224, is_anim ? 0.44f : 0.36f)},
                {0.66f, col_rgba(255, 130, 220, is_anim ? 0.26f : 0.20f)},
                {1.00f, col_rgba(255, 255, 255, 0.0f)},
            };
            ID2D1GradientStopCollection *gsc = nullptr;
            if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 5, &gsc)) && gsc) {
                ID2D1LinearGradientBrush *lbr = nullptr;
                const float span = cw * 0.65f;
                const auto props = D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(sx - span, sy - span * 0.7f),
                    D2D1::Point2F(sx + span, sy + span * 0.7f));
                if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &lbr)) && lbr) {
                    rt->FillRectangle(art_r, lbr);
                    lbr->Release();
                }
                gsc->Release();
            }
        }

        // Bottom dark nameplate gradient (enlarged legible card text!)
        const float plate_h = inspect_mode ? 104.0f : (compact ? 48.0f : 70.0f);
        const D2D1_RECT_F plate{art_r.left, art_r.bottom - plate_h, art_r.right, art_r.bottom};
        {
            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, col_rgba(10, 8, 16, 0.14f)},
                {0.34f, col_rgba(10, 8, 16, 0.94f)},
            };
            ID2D1GradientStopCollection *gsc = nullptr;
            if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc)) && gsc) {
                ID2D1LinearGradientBrush *lbr = nullptr;
                const auto props = D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(plate.left, plate.top), D2D1::Point2F(plate.left, plate.bottom));
                if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &lbr)) && lbr) {
                    rt->FillRectangle(plate, lbr);
                    lbr->Release();
                }
                gsc->Release();
            }
        }

        draw_text(rt, def.name, inspect_mode ? fmt_h2_ : (compact ? fmt_card_name_ : fmt_card_title_),
                  D2D1::RectF(plate.left + 3, plate.top + (inspect_mode ? 14.0f : (compact ? 5.0f : 10.0f)),
                              plate.right - 3, plate.top + (inspect_mode ? 42.0f : (compact ? 25.0f : 32.0f))),
                  col_rgba(252, 248, 240), DWRITE_TEXT_ALIGNMENT_CENTER);
        if (!compact) {
            draw_text(rt, def.subtitle, fmt_body_,
                      D2D1::RectF(plate.left + 6, plate.top + (inspect_mode ? 42.0f : 32.0f),
                                  plate.right - 6, plate.bottom - (inspect_mode ? 34.0f : 22.0f)),
                      col_rgba(220, 214, 204), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        const std::string badge = cards::card_tier_label(rar, fin);
        draw_text(rt, badge, compact ? fmt_small_ : fmt_card_stat_,
                  D2D1::RectF(plate.left + 3, plate.bottom - (compact ? 20.0f : 23.0f), plate.right - 3, plate.bottom - 2.0f),
                  rar_col, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    rt->PopAxisAlignedClip();

    // Ornate Rarity Border
    ID2D1SolidColorBrush *bbr = nullptr;
    const float bw = is_anim ? (2.6f + 0.9f * flourish) : (rar >= cards::Rarity::Exotic ? 2.2f : (hovered ? 1.9f : 1.35f));
    if (SUCCEEDED(rt->CreateSolidColorBrush(show_front ? rar_col : with_a(pal.accent, 0.55f), &bbr)) && bbr) {
        rt->DrawRoundedRectangle(rr, bbr, bw);
        if (!compact) {
            const D2D1_ROUNDED_RECT inner_rr = D2D1::RoundedRect(
                D2D1::RectF(r.left + 4.0f, r.top + 4.0f, r.right - 4.0f, r.bottom - 4.0f), 7.0f, 7.0f);
            rt->DrawRoundedRectangle(inner_rr, bbr, 0.8f);
        }
        bbr->Release();
    }

    // Duel Stats Gems: Top-Left Soul Cost (blue), Top-Right Power (gold/crimson) — enlarged legible numbers!
    if (show_front) {
        const float gem_r = compact ? 11.5f : 14.5f;
        const D2D1_POINT_2F c_pt{r.left + gem_r + 3.0f, r.top + gem_r + 3.0f};
        const D2D1_POINT_2F p_pt{r.right - gem_r - 3.0f, r.top + gem_r + 3.0f};
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(18, 28, 56, 0.94f), &br)) && br) {
            rt->FillEllipse(D2D1::Ellipse(c_pt, gem_r, gem_r), br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(110, 200, 255, 0.92f), &br)) && br) {
            rt->DrawEllipse(D2D1::Ellipse(c_pt, gem_r, gem_r), br, 1.3f);
            br->Release();
        }
        draw_text(rt, std::to_string(def.cost), fmt_card_stat_,
                  D2D1::RectF(c_pt.x - gem_r, c_pt.y - gem_r, c_pt.x + gem_r, c_pt.y + gem_r),
                  col_rgba(224, 246, 255), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        if (SUCCEEDED(rt->CreateSolidColorBrush(def.is_spell() ? col_rgba(44, 18, 62, 0.95f) : (def.is_boss ? col_rgba(62, 20, 28, 0.95f) : col_rgba(44, 26, 18, 0.94f)), &br)) && br) {
            rt->FillEllipse(D2D1::Ellipse(p_pt, gem_r, gem_r), br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(def.is_spell() ? col_rgba(216, 136, 255, 0.94f) : col_rgba(255, 208, 108, 0.92f), &br)) && br) {
            rt->DrawEllipse(D2D1::Ellipse(p_pt, gem_r, gem_r), br, 1.3f);
            br->Release();
        }
        draw_text(rt, def.is_spell() ? "SP" : std::to_string(def.power), fmt_card_stat_,
                  D2D1::RectF(p_pt.x - gem_r, p_pt.y - gem_r, p_pt.x + gem_r, p_pt.y + gem_r),
                  def.is_spell() ? col_rgba(240, 200, 255) : col_rgba(255, 242, 196),
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Copy count badge at bottom-right when owned in binder
        if (unlocked && !inspect_mode && owned->total_copies() > 1) {
            const D2D1_RECT_F cp{r.right - 30.0f, r.bottom - 38.0f, r.right - 4.0f, r.bottom - 22.0f};
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(12, 10, 20, 0.88f), &br)) && br) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(cp, 4, 4), br);
                br->Release();
            }
            draw_text(rt, "x" + std::to_string(owned->total_copies()), fmt_pill_, cp, rar_col,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
}

void LauncherApp::sync_card_music(bool force_next) {
    if (page_ != Page::CardAlbum || !audio_.music_enabled()) {
        if (audio_.current_music_path().empty() == false) audio_.stop_music();
        return;
    }
    // Keep BGM paused while the Game Over / Match Result screen & fanfare are showing
    if (!force_next && card_view_mode_ == 2 && card_duel_.phase == card_game::DuelPhase::Finished) {
        if (!audio_.current_music_path().empty()) audio_.stop_music();
        return;
    }
    const std::filesystem::path mdir = state_.paths.root_dir / "assets" / "cards" / "music";
    std::error_code ec;

    auto is_result_cue_stem = [](const std::string &stem) -> bool {
        return stem == "win" || stem == "victory" ||
               stem == "lose" || stem == "loose" || stem == "defeat" || stem == "gameover" || stem == "game_over" ||
               stem == "draw" || stem == "tie";
    };

    if (!card_music_scanned_ || force_next) {
        std::filesystem::create_directories(mdir, ec);
        card_music_tracks_.clear();
        if (std::filesystem::is_directory(mdir, ec)) {
            for (const auto &ent : std::filesystem::directory_iterator(mdir, ec)) {
                if (!ent.is_regular_file(ec)) continue;
                std::string ext = ent.path().extension().string();
                for (char &ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".mp3" || ext == ".wav") {
                    std::string stem = ent.path().stem().string();
                    for (char &ch : stem) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (is_result_cue_stem(stem)) continue;
                    card_music_tracks_.push_back(ent.path());
                }
            }
        }
        std::sort(card_music_tracks_.begin(), card_music_tracks_.end());
        card_music_scanned_ = true;
    }
    if (card_music_tracks_.empty()) return;

    if (force_next) {
        audio_.stop_sfx();
        card_music_idx_ = (card_music_idx_ + 1) % static_cast<int>(card_music_tracks_.size());
        audio_.play_music_file(card_music_tracks_[static_cast<std::size_t>(card_music_idx_)]);
        return;
    }

    // Smart prefix matching: boss_* (Hard Duel), duel_* (Duel), binder_* (Binder), bgm*, else first track
    auto find_prefix = [&](const std::string &pref) -> int {
        for (int i = 0; i < static_cast<int>(card_music_tracks_.size()); ++i) {
            std::string stem = card_music_tracks_[static_cast<std::size_t>(i)].stem().string();
            for (char &ch : stem) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (stem.rfind(pref, 0) == 0) return i;
        }
        return -1;
    };
    const int desired_ctx = (card_view_mode_ == 2) ? (card_duel_difficulty_ >= 2 ? 2 : 1) : 0;
    static int last_music_ctx = -1;
    if (!audio_.current_music_path().empty() && last_music_ctx == desired_ctx) return;

    int pick = -1;
    if (card_view_mode_ == 2) {
        if (card_duel_difficulty_ >= 2) pick = find_prefix("boss_");
        if (pick < 0) pick = find_prefix("duel_");
    } else {
        pick = find_prefix("binder_");
    }
    if (pick < 0) pick = find_prefix("bgm");
    if (pick < 0) pick = std::clamp(card_music_idx_, 0, static_cast<int>(card_music_tracks_.size()) - 1);
    last_music_ctx = desired_ctx;
    const auto &chosen = card_music_tracks_[static_cast<std::size_t>(pick)];
    if (!audio_.current_music_path().empty() && audio_.current_music_path() == chosen) return;
    card_music_idx_ = pick;
    audio_.play_music_file(chosen);
}

void LauncherApp::render_card_album(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    card_collection_.reload_if_changed();
    sync_card_music(false);
    const float pad_x = 22.0f;
    float y = area.top + 14.0f;

    // Top Navigation Bar: Back (if Trilogy), Title, Mode Switcher (Binder / Deck Builder / Judgment Ring Duel), Essence
    float title_x = area.left + pad_x;
    if (card_album_from_trilogy_) {
        const D2D1_RECT_F back_r{title_x, y + 2.0f, title_x + 132.0f, y + 32.0f};
        draw_button(rt, "album_back", back_r, "< Quadrilogy",
                    col_rgba(24, 18, 34, 0.90f), pal.border, pal.accent, false, [this]() {
                        audio_.play(SoundCue::TabSwitch);
                        card_inspect_id_.clear();
                        return_to_trilogy();
                    });
        title_x += 144.0f;
    }

    draw_text(rt, "NOCTURNE CARD BINDER", fmt_h2_,
              D2D1::RectF(title_x, y - 1.0f, title_x + 250.0f, y + 22.0f), pal.accent);
    const std::string stats_sub =
        std::to_string(card_collection_.unique_cards_owned()) + "/" + std::to_string(cards::catalog().size()) +
        " Collected • " + std::to_string(card_collection_.total_foils_owned()) + " Foil • " +
        std::to_string(card_collection_.total_animated_owned()) + " Anim";
    draw_text(rt, stats_sub, fmt_small_,
              D2D1::RectF(title_x, y + 21.0f, title_x + 260.0f, y + 37.0f), pal.text_dim);

    // 3 Mode Tabs centered-right
    const float mode_x = area.right - 716.0f;
    const std::string deck_lbl = "Deck (" + std::to_string(card_collection_.active_deck.size()) + "/20)";
    const std::array<std::string, 3> mode_lbls = {"Card Binder", deck_lbl, "Judgment Ring Duel"};
    const std::array<float, 3> mode_ws = {112.0f, 118.0f, 164.0f};
    float mx = mode_x;
    for (int m = 0; m < 3; ++m) {
        const bool act = (card_view_mode_ == m);
        const D2D1_RECT_F mr{mx, y + 2.0f, mx + mode_ws[static_cast<std::size_t>(m)], y + 32.0f};
        draw_button(rt, "card_mode_" + std::to_string(m), mr, mode_lbls[static_cast<std::size_t>(m)],
                    act ? with_a(pal.accent_crimson, 0.72f) : col_rgba(22, 18, 34, 0.86f),
                    act ? pal.border_hi : with_a(pal.border, 0.55f),
                    act ? col_rgba(255, 248, 232) : pal.text_dim, act, [this, m]() {
                        audio_.play(SoundCue::TabSwitch);
                        card_view_mode_ = m;
                        card_inspect_id_.clear();
                        if (m == 2) {
                            if (!card_collection_.duel_rules_seen) {
                                card_rules_open_ = true;
                            }
                            if (!card_duel_started_) {
                                const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
                                card_duel_use_trial_ = !dv.valid;
                                card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                                 card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                                card_duel_started_ = true;
                                card_duel_selected_hand_ = -1;
                                card_last_reward_msg_.clear();
                            }
                        }
                    });
        mx += mode_ws[static_cast<std::size_t>(m)] + 8.0f;
    }

    // Essence Pill + Custom Card Music Controls (ON/OFF & Next Track)
    const D2D1_RECT_F mus_r{area.right - 294.0f, y + 2.0f, area.right - 208.0f, y + 32.0f};
    draw_button(rt, "card_music_toggle", mus_r,
                audio_.music_enabled() ? "BGM: ON" : "BGM: OFF",
                audio_.music_enabled() ? col_rgba(32, 24, 52, 0.92f) : col_rgba(20, 16, 28, 0.72f),
                audio_.music_enabled() ? pal.border_hi : with_a(pal.border, 0.42f),
                audio_.music_enabled() ? col_rgba(248, 224, 150) : pal.text_dim, false, [this]() {
                    audio_.set_music_enabled(!audio_.music_enabled());
                    if (audio_.music_enabled()) {
                        card_music_scanned_ = false;
                        sync_card_music(false);
                        if (card_music_tracks_.empty()) {
                            show_toast("Drop .mp3 or .wav tracks into assets/cards/music/ to play custom Card Game music!");
                        }
                    }
                });
    const D2D1_RECT_F nxt_r{area.right - 204.0f, y + 2.0f, area.right - 154.0f, y + 32.0f};
    draw_button(rt, "card_music_next", nxt_r, ">>",
                col_rgba(26, 20, 40, 0.90f), with_a(pal.border, 0.65f), pal.accent, false, [this]() {
                    sync_card_music(true);
                    if (!audio_.current_music_name().empty()) {
                        show_toast("Now Playing: " + audio_.current_music_name());
                    } else {
                        show_toast("Drop .mp3 or .wav files into assets/cards/music/!");
                    }
                });
    const D2D1_RECT_F ess_r{area.right - 148.0f, y + 2.0f, area.right - pad_x, y + 32.0f};
    {
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(32, 18, 44, 0.92f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(ess_r, 8, 8), br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.72f), &br)) && br) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(ess_r, 8, 8), br, 1.0f);
            br->Release();
        }
        draw_text(rt, "Cards: " + std::to_string(card_collection_.total_copies_owned()) + "/" +
                      std::to_string(cards::catalog().size()), fmt_small_, ess_r,
                  col_rgba(248, 220, 140), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    const D2D1_RECT_F sub_area{area.left, y + 42.0f, area.right, area.bottom};
    if (card_view_mode_ == 1) {
        render_card_deck_builder(rt, sub_area, pal);
    } else if (card_view_mode_ == 2) {
        render_card_duel(rt, sub_area, pal);
    } else {
        render_card_binder(rt, sub_area, pal);
    }
}

void LauncherApp::render_card_binder(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad_x = 22.0f;
    float y = area.top + 2.0f;

    // Row 1: Game Index Tabs (binder divider tabs) + Category Filter
    static constexpr const char *kSeriesTabs[5] = {"All Games", "Koudelka", "SH I", "Covenant", "FTNW"};
    float tx = area.left + pad_x;
    for (int i = 0; i < 5; ++i) {
        const int fval = i - 1;
        const bool act = (card_game_filter_ == fval);
        const float tw = (i == 0 || i == 3) ? 92.0f : 76.0f;
        draw_button(rt, "card_gfilt_" + std::to_string(i), D2D1::RectF(tx, y, tx + tw, y + 24.0f), kSeriesTabs[i],
                    act ? with_a(pal.accent_crimson, 0.62f) : col_rgba(24, 18, 32, 0.85f),
                    act ? pal.border_hi : with_a(pal.border, 0.50f),
                    act ? col_rgba(255, 246, 224) : pal.text_dim, false, [this, fval]() {
                        card_game_filter_ = fval;
                        card_binder_spread_ = 0;
                    });
        tx += tw + 5.0f;
    }

    tx += 8.0f;
    static constexpr const char *kCatNames[5] = {"All", "Main", "NPCs", "Beasts", "Crests"};
    for (int i = 0; i < 5; ++i) {
        const int cval = i - 1;
        const bool act = (card_cat_filter_ == cval);
        const float tw = 56.0f;
        draw_button(rt, "card_cfilt_" + std::to_string(i), D2D1::RectF(tx, y, tx + tw, y + 24.0f), kCatNames[i],
                    act ? col_rgba(52, 28, 60, 0.94f) : col_rgba(20, 16, 30, 0.78f),
                    act ? pal.border_hi : with_a(pal.border, 0.45f),
                    act ? col_rgba(255, 244, 214) : pal.text_dim, false, [this, cval]() {
                        card_cat_filter_ = cval;
                        card_binder_spread_ = 0;
                    });
        tx += tw + 4.0f;
    }

    // Rarity / Finish pills on right side of Row 1
    static constexpr const char *kRarTabs[8] = {"All", "Com", "Unc", "Rare", "Exo", "Leg", "Foil", "Anim"};
    float rx = area.right - pad_x;
    for (int i = 7; i >= 0; --i) {
        const int rval = i - 1;  // -1=All, 0..4=Fixed Rarity, 5=Foil, 6=Animated
        const bool act = (card_rarity_filter_ == rval);
        const float tw = 44.0f;
        rx -= tw;
        draw_button(rt, "card_rfilt_" + std::to_string(i), D2D1::RectF(rx, y, rx + tw, y + 24.0f), kRarTabs[i],
                    act ? col_rgba(44, 28, 58, 0.94f) : col_rgba(18, 15, 26, 0.72f),
                    act ? pal.border_hi : with_a(pal.border, 0.40f),
                    act ? pal.accent : pal.text_dim, false, [this, rval]() {
                        card_rarity_filter_ = rval;
                        card_binder_spread_ = 0;
                    });
        rx -= 4.0f;
    }
    y += 28.0f;

    // Row 2: Per-Chronicle Completion Progress Bar + Owned / Missing / All Quick Filter
    {
        int scope_owned = 0, scope_total = 0;
        for (const auto &c : cards::catalog()) {
            if (card_game_filter_ >= 0 && static_cast<int>(c.game) != card_game_filter_) continue;
            ++scope_total;
            if (const auto *oc = card_collection_.find_owned(c.id); oc && oc->unlocked()) ++scope_owned;
        }
        const float pct = (scope_total > 0) ? (static_cast<float>(scope_owned) / static_cast<float>(scope_total)) : 0.0f;
        const std::string scope_name = (card_game_filter_ >= 0)
            ? cards::series_game_name(static_cast<cards::SeriesGame>(card_game_filter_))
            : "All Chronicles";
        const std::string comp_lbl = scope_name + " Completion: " + std::to_string(scope_owned) + "/" +
                                     std::to_string(scope_total) + " (" + std::to_string(static_cast<int>(pct * 100.0f + 0.5f)) + "%)";
        draw_text(rt, comp_lbl, fmt_pill_,
                  D2D1::RectF(area.left + pad_x, y, area.left + pad_x + 270.0f, y + 18.0f), pal.accent);

        const D2D1_RECT_F pbar{area.left + pad_x + 276.0f, y + 4.0f, area.right - pad_x - 216.0f, y + 14.0f};
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(14, 11, 22, 0.94f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbar, 5, 5), br);
            br->Release();
        }
        if (pct > 0.0f && SUCCEEDED(rt->CreateSolidColorBrush(pct >= 1.0f ? col_rgba(248, 206, 92, 0.96f) : col_rgba(88, 214, 154, 0.94f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(pbar.left, pbar.top, pbar.left + (pbar.right - pbar.left) * pct, pbar.bottom), 5, 5), br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.55f), &br)) && br) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pbar, 5, 5), br, 1.0f);
            br->Release();
        }

        static constexpr const char *kOwnTabs[3] = {"All", "Owned", "Missing"};
        float ox = area.right - pad_x - 204.0f;
        for (int oi = 0; oi < 3; ++oi) {
            const bool act = (card_owned_filter_ == oi);
            const float ow = (oi == 0) ? 50.0f : 72.0f;
            draw_button(rt, "card_ofilt_" + std::to_string(oi), D2D1::RectF(ox, y - 1.0f, ox + ow, y + 19.0f),
                        kOwnTabs[oi], act ? col_rgba(48, 30, 64, 0.95f) : col_rgba(18, 15, 26, 0.78f),
                        act ? pal.border_hi : with_a(pal.border, 0.42f),
                        act ? col_rgba(255, 246, 224) : pal.text_dim, false, [this, oi]() {
                            card_owned_filter_ = oi;
                            card_binder_spread_ = 0;
                        });
            ox += ow + 5.0f;
        }
        y += 24.0f;
    }

    // Build filtered catalog list
    std::vector<const cards::CardDef *> visible;
    for (const auto &c : cards::catalog()) {
        if (card_game_filter_ >= 0 && static_cast<int>(c.game) != card_game_filter_) continue;
        if (card_cat_filter_ >= 0 && static_cast<int>(c.category) != card_cat_filter_) continue;
        const cards::OwnedCard *oc = card_collection_.find_owned(c.id);
        const bool is_owned = (oc && oc->unlocked());
        if (card_owned_filter_ == 1 && !is_owned) continue;
        if (card_owned_filter_ == 2 && is_owned) continue;
        if (card_rarity_filter_ >= 0 && card_rarity_filter_ <= 4) {
            if (static_cast<int>(c.rarity) != card_rarity_filter_) continue;
        } else if (card_rarity_filter_ == 5) {
            if (!oc || !oc->has_foil()) continue;
        } else if (card_rarity_filter_ == 6) {
            if (!oc || !oc->has_animated()) continue;
        }
        visible.push_back(&c);
    }

    constexpr int kPerPage = 9;      // 3x3 sleeves per page
    constexpr int kPerSpread = 18;   // 2 pages open side by side
    const int total_spreads = std::max(1, static_cast<int>((visible.size() + kPerSpread - 1) / kPerSpread));
    card_binder_max_spread_ = total_spreads - 1;
    card_binder_spread_ = std::clamp(card_binder_spread_, 0, card_binder_max_spread_);

    // Open 2-Page Gothic Leather 3-Ring Binder Frame
    const float foot_h = 44.0f;
    const D2D1_RECT_F binder_outer{area.left + pad_x, y, area.right - pad_x, area.bottom - foot_h};
    const float bw = binder_outer.right - binder_outer.left;
    const float bh = binder_outer.bottom - binder_outer.top;

    // 1. Dark stitched Gothic leather cover
    fill_hgrad_rounded(rt, D2D1::RoundedRect(binder_outer, 14.0f, 14.0f),
                       col_rgba(34, 22, 28, 0.98f), col_rgba(20, 14, 20, 0.98f));
    {
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.55f), &br)) && br) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(binder_outer, 14.0f, 14.0f), br, 1.8f);
            br->Release();
        }
        // Subtle leather stitching inset
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(128, 96, 74, 0.35f), &br)) && br) {
            const D2D1_RECT_F st{binder_outer.left + 6.0f, binder_outer.top + 6.0f,
                                 binder_outer.right - 6.0f, binder_outer.bottom - 6.0f};
            rt->DrawRoundedRectangle(D2D1::RoundedRect(st, 10.0f, 10.0f), br, 1.0f);
            br->Release();
        }
    }

    // 2. Left & Right Binder Pages + Central 3-Ring Spine
    const float spine_w = 34.0f;
    const float mid_x = (binder_outer.left + binder_outer.right) * 0.5f;
    const float page_pad = 12.0f;
    const D2D1_RECT_F left_page{binder_outer.left + page_pad, binder_outer.top + page_pad,
                                mid_x - spine_w * 0.5f, binder_outer.bottom - page_pad};
    const D2D1_RECT_F right_page{mid_x + spine_w * 0.5f, binder_outer.top + page_pad,
                                 binder_outer.right - page_pad, binder_outer.bottom - page_pad};
    const D2D1_RECT_F spine_r{mid_x - spine_w * 0.5f, binder_outer.top + 4.0f,
                              mid_x + spine_w * 0.5f, binder_outer.bottom - 4.0f};

    // Dark obsidian velvet binder sheets
    fill_hgrad_rounded(rt, D2D1::RoundedRect(left_page, 8.0f, 8.0f),
                       col_rgba(15, 13, 21, 0.98f), col_rgba(20, 17, 28, 0.98f));
    fill_hgrad_rounded(rt, D2D1::RoundedRect(right_page, 8.0f, 8.0f),
                       col_rgba(20, 17, 28, 0.98f), col_rgba(15, 13, 21, 0.98f));

    // Spine groove + 3 metallic binder rings
    {
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 8, 14, 0.96f), &br)) && br) {
            rt->FillRectangle(spine_r, br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(70, 62, 82, 0.55f), &br)) && br) {
            rt->DrawLine(D2D1::Point2F(mid_x, spine_r.top + 8), D2D1::Point2F(mid_x, spine_r.bottom - 8), br, 2.0f);
            br->Release();
        }
        const float ring_ys[3] = {
            binder_outer.top + bh * 0.22f,
            binder_outer.top + bh * 0.50f,
            binder_outer.top + bh * 0.78f
        };
        for (float ry : ring_ys) {
            // Punched page holes
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(8, 6, 12, 0.98f), &br)) && br) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(left_page.right - 7.0f, ry), 4.0f, 4.0f), br);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(right_page.left + 7.0f, ry), 4.0f, 4.0f), br);
                br->Release();
            }
            // Curved metallic D-ring clasp
            const D2D1_RECT_F ring_bar{left_page.right - 7.0f, ry - 4.5f, right_page.left + 7.0f, ry + 4.5f};
            fill_hgrad_rounded(rt, D2D1::RoundedRect(ring_bar, 4.5f, 4.5f),
                               col_rgba(210, 194, 158, 0.95f), col_rgba(128, 114, 88, 0.95f));
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 246, 220, 0.75f), &br)) && br) {
                rt->DrawLine(D2D1::Point2F(ring_bar.left + 4.0f, ry - 1.5f),
                             D2D1::Point2F(ring_bar.right - 4.0f, ry - 1.5f), br, 1.2f);
                br->Release();
            }
        }
    }

    // 3. Draw 3x3 Protective Card Sleeves on Left Page (0..8) and Right Page (9..17)
    auto render_binder_page = [&](D2D1_RECT_F page_r, int page_offset, int page_num_1based) {
        const float inner_pad_x = 16.0f;
        const float inner_pad_y = 12.0f;
        const float gap_x = 10.0f;
        const float gap_y = 8.0f;
        const float avail_w = (page_r.right - page_r.left) - inner_pad_x * 2.0f - gap_x * 2.0f;
        const float avail_h = (page_r.bottom - page_r.top) - inner_pad_y * 2.0f - 14.0f - gap_y * 2.0f;
        const float slot_w = std::max(72.0f, avail_w / 3.0f);
        const float slot_h = std::max(92.0f, avail_h / 3.0f);

        for (int s = 0; s < kPerPage; ++s) {
            const int col = s % 3;
            const int row = s / 3;
            const float sx = page_r.left + inner_pad_x + static_cast<float>(col) * (slot_w + gap_x);
            const float sy = page_r.top + inner_pad_y + static_cast<float>(row) * (slot_h + gap_y);
            const D2D1_RECT_F pocket{sx, sy, sx + slot_w, sy + slot_h};

            // Recessed plastic sleeve pocket border
            {
                ID2D1SolidColorBrush *br = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 9, 15, 0.92f), &br)) && br) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(pocket, 7.0f, 7.0f), br);
                    br->Release();
                }
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(140, 148, 175, 0.24f), &br)) && br) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(pocket, 7.0f, 7.0f), br, 1.0f);
                    br->Release();
                }
            }

            const std::size_t idx = static_cast<std::size_t>(card_binder_spread_ * kPerSpread + page_offset + s);
            if (idx < visible.size()) {
                const cards::CardDef &def = *visible[idx];
                const cards::OwnedCard *oc = card_collection_.find_owned(def.id);
                const bool owned_ok = (oc && oc->unlocked());
                const D2D1_RECT_F cr{pocket.left + 3.0f, pocket.top + 3.0f, pocket.right - 3.0f, pocket.bottom - 3.0f};
                const std::string cid_hit = "binder_card_" + def.id;
                const bool hov = (hovered_id_ == cid_hit || (gamepad_nav_active_ && focused_id_ == cid_hit));

                if (owned_ok) {
                    draw_collectible_card(rt, def, oc, oc->highest_finish_index(), cr, hov, false, 0.0f, 0.0f, false, pal);
                } else {
                    // Empty binder sleeve placeholder showing fixed rarity & obtain hint
                    const std::uint32_t rrgb = cards::rarity_color_rgb(def.rarity);
                    const D2D1_COLOR_F rcol = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                                           ((rrgb >> 8) & 255u) / 255.0f,
                                                           (rrgb & 255u) / 255.0f, 0.72f);
                    ID2D1SolidColorBrush *br = nullptr;
                    if (SUCCEEDED(rt->CreateSolidColorBrush(hov ? with_a(rcol, 0.55f) : with_a(rcol, 0.24f), &br)) && br) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(cr, 6.0f, 6.0f), br, 1.0f);
                        br->Release();
                    }
                    draw_text(rt, "#" + std::to_string(idx + 1) + " • " + cards::rarity_name(def.rarity), fmt_pill_,
                              D2D1::RectF(cr.left + 4, cr.top + 6, cr.right - 4, cr.top + 22),
                              rcol, DWRITE_TEXT_ALIGNMENT_CENTER);
                    draw_text(rt, def.name, fmt_small_,
                              D2D1::RectF(cr.left + 4, cr.top + 26, cr.right - 4, cr.top + 46),
                              with_a(pal.text, 0.78f), DWRITE_TEXT_ALIGNMENT_CENTER);
                    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                    draw_text(rt, def.obtain_hint, fmt_small_,
                              D2D1::RectF(cr.left + 6, cr.top + 48, cr.right - 6, cr.bottom - 18),
                              with_a(pal.text_dim, 0.78f), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    draw_text(rt, "EMPTY SLEEVE", fmt_pill_,
                              D2D1::RectF(cr.left + 4, cr.bottom - 18, cr.right - 4, cr.bottom - 3),
                              with_a(pal.text_dim, 0.45f), DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                // Translucent plastic sleeve diagonal sheen overlay
                D2D1_GRADIENT_STOP gl_stops[3] = {
                    {0.00f, col_rgba(255, 255, 255, 0.08f)},
                    {0.35f, col_rgba(255, 255, 255, 0.02f)},
                    {1.00f, col_rgba(255, 255, 255, 0.00f)},
                };
                ID2D1GradientStopCollection *gsc = nullptr;
                if (SUCCEEDED(rt->CreateGradientStopCollection(gl_stops, 3, &gsc)) && gsc) {
                    ID2D1LinearGradientBrush *lbr = nullptr;
                    const auto props = D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(pocket.left, pocket.top),
                        D2D1::Point2F(pocket.right, pocket.top + (pocket.bottom - pocket.top) * 0.55f));
                    if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &lbr)) && lbr) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(pocket, 7.0f, 7.0f), lbr);
                        lbr->Release();
                    }
                    gsc->Release();
                }

                const std::string open_id = def.id;
                const int best_fin = owned_ok ? oc->highest_finish_index() : 0;
                hits_.push_back({cid_hit, pocket, [this, open_id, best_fin]() {
                    card_inspect_id_ = open_id;
                    card_inspect_finish_ = best_fin;
                    card_inspect_flipped_ = false;
                }, nullptr, false});
            }
        }

        // Page number footer
        draw_text(rt, "Page " + std::to_string(page_num_1based), fmt_pill_,
                  D2D1::RectF(page_r.left + 12, page_r.bottom - 16, page_r.right - 12, page_r.bottom - 2),
                  with_a(pal.text_dim, 0.72f), DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    render_binder_page(left_page, 0, card_binder_spread_ * 2 + 1);
    render_binder_page(right_page, kPerPage, card_binder_spread_ * 2 + 2);

    // Animated Page-Turn Gilded Wipe Overlay when flipping binder spreads!
    if (card_binder_flip_t_ > 0.01f) {
        const float u = 1.0f - card_binder_flip_t_;
        const float sweep_x = (card_binder_flip_dir_ > 0)
            ? (right_page.right - u * (right_page.right - left_page.left))
            : (left_page.left + u * (right_page.right - left_page.left));
        const float band_w = 96.0f * std::sin(u * kPi);
        const D2D1_RECT_F wipe_r{sweep_x - band_w * 0.5f, binder_outer.top + 10.0f,
                                 sweep_x + band_w * 0.5f, binder_outer.bottom - 10.0f};
        D2D1_GRADIENT_STOP wstops[3] = {
            {0.0f, col_rgba(255, 232, 168, 0.0f)},
            {0.5f, col_rgba(255, 224, 148, 0.24f * card_binder_flip_t_)},
            {1.0f, col_rgba(255, 232, 168, 0.0f)},
        };
        ID2D1GradientStopCollection *gsc = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(wstops, 3, &gsc)) && gsc) {
            ID2D1LinearGradientBrush *lbr = nullptr;
            const auto props = D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(wipe_r.left, wipe_r.top), D2D1::Point2F(wipe_r.right, wipe_r.top));
            if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &lbr)) && lbr) {
                rt->FillRectangle(wipe_r, lbr);
                lbr->Release();
            }
            gsc->Release();
        }
    }

    // Bottom Page-Turn Bar
    const float fy = area.bottom - 36.0f;
    const bool has_prev = (card_binder_spread_ > 0);
    const bool has_next = (card_binder_spread_ < card_binder_max_spread_);
    draw_button(rt, "binder_prev", D2D1::RectF(area.left + pad_x, fy, area.left + pad_x + 124.0f, fy + 28.0f),
                "< Prev Pages",
                has_prev ? col_rgba(32, 22, 44, 0.92f) : col_rgba(18, 15, 24, 0.55f),
                has_prev ? pal.border_hi : with_a(pal.border, 0.35f),
                has_prev ? pal.accent : pal.text_dim, false, [this]() {
                    if (card_binder_spread_ > 0) {
                        --card_binder_spread_;
                        card_binder_flip_t_ = 1.0f;
                        card_binder_flip_dir_ = -1;
                        audio_.play(SoundCue::PageTurn);
                    }
                });
    draw_button(rt, "binder_next", D2D1::RectF(area.right - pad_x - 124.0f, fy, area.right - pad_x, fy + 28.0f),
                "Next Pages >",
                has_next ? col_rgba(32, 22, 44, 0.92f) : col_rgba(18, 15, 24, 0.55f),
                has_next ? pal.border_hi : with_a(pal.border, 0.35f),
                has_next ? pal.accent : pal.text_dim, false, [this]() {
                    if (card_binder_spread_ < card_binder_max_spread_) {
                        ++card_binder_spread_;
                        card_binder_flip_t_ = 1.0f;
                        card_binder_flip_dir_ = 1;
                        audio_.play(SoundCue::PageTurn);
                    }
                });

    const std::string page_info =
        "Spread " + std::to_string(card_binder_spread_ + 1) + "/" + std::to_string(total_spreads) +
        "  •  " + std::to_string(visible.size()) + " Cards Shown  •  Fixed Rarity by Creature/Boss Tier (Wheel or Left/Right to Turn Pages)";
    draw_text(rt, page_info, fmt_small_,
              D2D1::RectF(area.left + pad_x + 132.0f, fy, area.right - pad_x - 132.0f, fy + 28.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    (void)bw;
}

void LauncherApp::render_card_deck_builder(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad_x = 22.0f;
    const float y0 = area.top + 6.0f;
    const float total_w = (area.right - area.left) - pad_x * 2.0f;
    const float left_w = total_w * 0.58f;
    const float right_x = area.left + pad_x + left_w + 16.0f;
    const float right_w = area.right - pad_x - right_x;

    // Left Panel: Owned Cards Pool
    const D2D1_RECT_F left_box{area.left + pad_x, y0, area.left + pad_x + left_w, area.bottom - 14.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(left_box, 10.0f, 10.0f),
                       col_rgba(18, 14, 28, 0.92f), col_rgba(12, 10, 20, 0.94f));
    draw_text(rt, "YOUR COLLECTED CARDS (EARNED IN-GAME) — CLICK TO ADD TO DECK", fmt_pill_,
              D2D1::RectF(left_box.left + 12, left_box.top + 8, left_box.right - 12, left_box.top + 26), pal.accent);

    std::unordered_map<std::string, int> deck_freq;
    for (const auto &cid : card_collection_.active_deck) ++deck_freq[cid];

    std::vector<const cards::CardDef *> owned_list;
    for (const auto &c : cards::catalog()) {
        if (const auto *oc = card_collection_.find_owned(c.id); oc && oc->unlocked()) {
            owned_list.push_back(&c);
        }
    }

    const D2D1_RECT_F vp{left_box.left + 10, left_box.top + 30, left_box.right - 10, left_box.bottom - 10};
    rt->PushAxisAlignedClip(vp, D2D1_ANTIALIAS_MODE_ALIASED);
    if (owned_list.empty()) {
        draw_text(rt, "No cards collected yet!\nEarn cards by defeating enemies, bosses, and finding relics in Koudelka & Shadow Hearts.\nYou can practice immediately in Judgment Ring Duel using the Trial Deck.",
                  fmt_body_, vp, pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        card_deck_max_scroll_ = 0.0f;
    } else {
        const float row_h = 34.0f;
        card_deck_max_scroll_ = std::max(0.0f, static_cast<float>(owned_list.size()) * (row_h + 4.0f) - (vp.bottom - vp.top));
        card_deck_scroll_ = std::clamp(card_deck_scroll_, 0.0f, card_deck_max_scroll_);
        for (std::size_t i = 0; i < owned_list.size(); ++i) {
            const cards::CardDef &def = *owned_list[i];
            const auto *oc = card_collection_.find_owned(def.id);
            const int in_deck = deck_freq[def.id];
            const float ry = vp.top + static_cast<float>(i) * (row_h + 4.0f) - card_deck_scroll_;
            const D2D1_RECT_F rr{vp.left, ry, vp.right, ry + row_h};
            if (rr.bottom < vp.top || rr.top > vp.bottom) continue;

            const std::uint32_t rrgb = cards::rarity_color_rgb(def.rarity);
            const D2D1_COLOR_F rcol = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                                   ((rrgb >> 8) & 255u) / 255.0f,
                                                   (rrgb & 255u) / 255.0f, 1.0f);
            const std::string lbl = "[" + std::to_string(def.cost) + "E / " + std::to_string(def.power) + "P] " +
                                    def.name + "  (" + cards::rarity_name(def.rarity) + " • " +
                                    cards::ability_name(def.ability) + ")   In Deck: " +
                                    std::to_string(in_deck) + "/" + std::to_string(std::min(card_game::kMaxCopiesPerCard, oc ? oc->total_copies() : 0));
            draw_button(rt, "deck_add_" + def.id, rr, lbl,
                        in_deck > 0 ? col_rgba(36, 24, 52, 0.92f) : col_rgba(20, 16, 30, 0.85f),
                        with_a(rcol, in_deck > 0 ? 0.85f : 0.42f), rcol, false, [this, def]() {
                            auto &dk = card_collection_.active_deck;
                            if (static_cast<int>(dk.size()) >= card_game::kDeckSize) {
                                show_toast("Deck is full (20/20). Remove a card on the right first.");
                                return;
                            }
                            dk.push_back(def.id);
                            auto v = card_game::validate_deck(dk, &card_collection_);
                            if (!v.valid && static_cast<int>(dk.size()) <= card_game::kDeckSize &&
                                v.error.find("needs exactly") == std::string::npos) {
                                dk.pop_back();
                                show_toast(v.error);
                            } else {
                                card_collection_.save();
                            }
                        });
        }
    }
    rt->PopAxisAlignedClip();

    // Right Panel: Active 20-Card Deck
    const D2D1_RECT_F right_box{right_x, y0, right_x + right_w, area.bottom - 14.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(right_box, 10.0f, 10.0f),
                       col_rgba(22, 16, 32, 0.94f), col_rgba(14, 11, 22, 0.95f));
    const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
    draw_text(rt, "ACTIVE 20-CARD DECK (" + std::to_string(dv.count) + "/20)", fmt_card_title_,
              D2D1::RectF(right_box.left + 12, right_box.top + 8, right_box.right - 12, right_box.top + 28),
              dv.valid ? pal.good : pal.accent);
    // Deck Builder Caps (Strictly 1 Unique Copy per Card — No Duplicates)
    draw_text(rt, "Caps: Max 1/Card (No Duplicates) • Legendary " + std::to_string(dv.legendary_count) + "/2 • Exotic " +
                  std::to_string(dv.exotic_count) + "/3", fmt_small_,
              D2D1::RectF(right_box.left + 12, right_box.top + 28, right_box.right - 12, right_box.top + 44), pal.text_dim);

    // Deck list (click any entry to remove)
    float dy = right_box.top + 50.0f;
    const float list_bot = right_box.bottom - 94.0f;
    for (std::size_t i = 0; i < card_collection_.active_deck.size(); ++i) {
        if (dy + 22.0f > list_bot) break;
        const std::string &cid = card_collection_.active_deck[i];
        const cards::CardDef *def = cards::find_card_def(cid);
        if (!def) continue;
        const std::string row_lbl = std::to_string(i + 1) + ". [" + std::to_string(def->cost) + "E/" +
                                    std::to_string(def->power) + "P] " + def->name + "   [Remove]";
        draw_button(rt, "deck_rem_" + std::to_string(i),
                    D2D1::RectF(right_box.left + 10, dy, right_box.right - 10, dy + 21.0f),
                    row_lbl, col_rgba(24, 19, 34, 0.84f), with_a(pal.border, 0.42f), pal.text, false, [this, i]() {
                        if (i < card_collection_.active_deck.size()) {
                            card_collection_.active_deck.erase(card_collection_.active_deck.begin() + static_cast<std::ptrdiff_t>(i));
                            card_collection_.save();
                        }
                    });
        dy += 23.0f;
    }

    // Bottom buttons: Auto-Fill, Clear, Play Duel
    const float by = right_box.bottom - 82.0f;
    const float bw2 = (right_w - 28.0f) * 0.5f;
    draw_button(rt, "deck_autofill", D2D1::RectF(right_box.left + 10, by, right_box.left + 10 + bw2, by + 30.0f),
                "Auto-Fill Owned", col_rgba(32, 24, 48, 0.92f), pal.border, pal.accent, false, [this]() {
                    card_collection_.active_deck = card_game::build_auto_deck(card_collection_);
                    card_collection_.save();
                    show_toast("Auto-filled " + std::to_string(card_collection_.active_deck.size()) + "/20 owned cards.");
                });
    draw_button(rt, "deck_clear", D2D1::RectF(right_box.left + 18 + bw2, by, right_box.right - 10, by + 30.0f),
                "Clear Deck", col_rgba(40, 20, 28, 0.90f), pal.border, pal.text_dim, false, [this]() {
                    card_collection_.active_deck.clear();
                    card_collection_.save();
                });

    draw_button(rt, "deck_play_now", D2D1::RectF(right_box.left + 10, by + 38.0f, right_box.right - 10, by + 72.0f),
                dv.valid ? "Play Duel with Custom Deck" : "Practice Duel with Trial Deck (Need 20 Owned Cards)",
                with_a(pal.accent_crimson, 0.78f), pal.border_hi, col_rgba(255, 248, 232), true, [this, dv]() {
                    card_duel_use_trial_ = !dv.valid;
                    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                    card_duel_started_ = true;
                    card_duel_selected_hand_ = -1;
                    card_view_mode_ = 2;
                });
}

void LauncherApp::configure_npc_duel(const std::string &npc_id, int difficulty, int custom_bet,
                                     const std::string &ante_card_id,
                                     const std::filesystem::path &result_file) {
    npc_duel_mode_ = true;
    npc_duel_id_ = npc_id;
    npc_duel_custom_bet_ = std::max(0, custom_bet);
    npc_duel_ante_card_ = ante_card_id;
    npc_duel_result_file_ = result_file;
    npc_card_pick_pending_ = false;
    npc_claimed_card_id_.clear();
    duel_gp_zone_ = 0;
    duel_gp_hand_idx_ = 0;
    duel_gp_pillar_idx_ = 0;
    duel_gp_claim_idx_ = 0;
    card_duel_difficulty_ = std::clamp(difficulty, 0, 2);

    const auto *npc = card_game::find_npc_challenger(npc_id);
    card_duel_opp_idx_ = npc ? npc->opponent_profile_idx : 0;
    card_album_from_trilogy_ = true;
    page_ = Page::CardAlbum;
    card_view_mode_ = 2;

    const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
    card_duel_use_trial_ = !dv.valid;
    card_duel_.use_difficulty_override = true;
    card_duel_.difficulty_override = static_cast<card_game::AiDifficulty>(card_duel_difficulty_);
    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
    card_duel_started_ = true;
    card_duel_selected_hand_ = -1;
    card_last_drop_id_.clear();
    card_last_reward_msg_.clear();
    // Always show Rules Grimoire first before Opening Mulligan on every NPC challenge!
    card_rules_open_ = true;
}

void LauncherApp::render_card_duel(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    if (!card_duel_started_) {
        const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
        card_duel_use_trial_ = !dv.valid;
        card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                         card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
        card_duel_started_ = true;
        card_duel_selected_hand_ = -1;
    }

    // Claim match result once:
    //  - NPC In-Game Challenge: writes result file and settles True Triple Triad Card Wager or Money Wager!
    //  - Launcher Exhibition Duel: pure practice + Duelist Rank/W-L stats (cards are ONLY earned in the 4 RPGs & NPC Wagers!)
    if (card_duel_.phase == card_game::DuelPhase::Finished && !card_duel_.reward_claimed) {
        card_duel_.reward_claimed = true;
        audio_.stop_music();

        auto play_custom_result_sound = [&](const std::initializer_list<const char *> &stems, SoundCue fallback_cue) {
            const std::filesystem::path dirs[2] = {
                state_.paths.root_dir / "assets" / "cards" / "music",
                state_.paths.root_dir / "assets" / "cards" / "sfx"
            };
            std::error_code sec;
            for (const auto &d : dirs) {
                if (!std::filesystem::is_directory(d, sec)) continue;
                for (const char *stem : stems) {
                    for (const char *ext : {".mp3", ".wav"}) {
                        const std::filesystem::path cand = d / (std::string(stem) + ext);
                        if (std::filesystem::is_regular_file(cand, sec)) {
                            if (audio_.play_sfx_file(cand)) return;
                        }
                    }
                }
            }
            audio_.play(fallback_cue);
        };

        if (!npc_duel_result_file_.empty()) {
            std::ofstream rf(npc_duel_result_file_, std::ios::binary | std::ios::trunc);
            if (rf.is_open()) {
                rf << "winner=" << card_duel_.winner << "\n";
                rf << "difficulty=" << card_duel_difficulty_ << "\n";
            }
        }
        if (card_duel_.winner == 0) {
            ++card_collection_.duel_wins;
            ++card_collection_.duel_win_streak;
            if (card_collection_.duel_win_streak > card_collection_.duel_best_streak) {
                card_collection_.duel_best_streak = card_collection_.duel_win_streak;
            }
            play_custom_result_sound({"win", "victory"}, SoundCue::DuelVictory);

            if (npc_duel_mode_) {
                if (const auto *npc = card_game::find_npc_challenger(npc_duel_id_)) {
                    if (npc->wager_type == card_game::WagerType::Card) {
                        // True Triple Triad: Player chooses 1 card directly from CPU's match hand!
                        npc_card_pick_pending_ = !card_duel_.initial_hand[1].empty();
                        duel_gp_claim_idx_ = 0;
                        card_last_drop_id_.clear();
                        card_collection_.save();
                        card_last_reward_msg_ = "CARD BET WON! Select 1 card from " + npc->name + "'s hand below to claim!";
                    } else if (npc->wager_type == card_game::WagerType::Money && npc_duel_custom_bet_ > 0) {
                        const int profit = card_game::money_bet_win_profit(
                            npc_duel_custom_bet_, static_cast<card_game::AiDifficulty>(card_duel_difficulty_));
                        const int total_ret = npc_duel_custom_bet_ + profit;
                        card_collection_.save();
                        card_last_drop_id_.clear();
                        card_last_reward_msg_ = "MONEY BET WON! +" + std::to_string(profit) + " Cash profit" +
                                                (card_duel_difficulty_ == 2 ? " (+75% Hard Bonus!)" : "") +
                                                " (Total Return: " + std::to_string(total_ret) + " Cash)";
                    } else {
                        card_collection_.save();
                        card_last_drop_id_.clear();
                        card_last_reward_msg_ = "Friendly Victory vs " + npc->name + "! (No Bet)";
                    }
                }
            } else {
                card_collection_.save();
                card_last_drop_id_.clear();
                card_last_reward_msg_ = "Practice Victory! Rank & Streak updated. (Earn cards via RPG Story, Trophies & NPC Card Bets!)";
            }
            show_toast(card_last_reward_msg_);
        } else if (card_duel_.winner == 1) {
            ++card_collection_.duel_losses;
            card_collection_.duel_win_streak = 0;
            card_last_drop_id_.clear();
            play_custom_result_sound({"lose", "loose", "defeat", "gameover", "game_over"}, SoundCue::ClashHit);
            if (npc_duel_mode_) {
                if (const auto *npc = card_game::find_npc_challenger(npc_duel_id_)) {
                    if (npc->wager_type == card_game::WagerType::Card) {
                        // True Triple Triad: CPU chooses the strongest owned card from the Player's match hand!
                        std::string taken;
                        int best_score = -1;
                        for (const auto &cid : card_duel_.initial_hand[0]) {
                            const auto *oc = card_collection_.find_owned(cid);
                            const auto *cdef = cards::find_card_def(cid);
                            if (oc && oc->unlocked() && cdef) {
                                const int sc = static_cast<int>(cdef->rarity) * 100 + cdef->power * 10 + cdef->cost;
                                if (sc > best_score) {
                                    best_score = sc;
                                    taken = cid;
                                }
                            }
                        }
                        if (taken.empty()) taken = npc_duel_ante_card_;
                        if (!taken.empty()) {
                            card_collection_.remove_card_copy(taken);
                            npc_claimed_card_id_ = taken;
                            card_last_drop_id_ = taken;
                            const auto *tdef = cards::find_card_def(taken);
                            card_last_reward_msg_ = "CARD BET LOST! " + npc->name + " took [" +
                                                    std::string(tdef ? cards::rarity_name(tdef->rarity) : "Card") + "] " +
                                                    (tdef ? tdef->name : taken) + " from your hand!";
                            if (!npc_duel_result_file_.empty()) {
                                std::ofstream rf(npc_duel_result_file_, std::ios::binary | std::ios::app);
                                if (rf.is_open()) rf << "lost_card=" << taken << "\n";
                            }
                        } else {
                            card_collection_.save();
                            card_last_reward_msg_ = "Defeat vs " + npc->name + " (No owned cards in hand to forfeit).";
                        }
                    } else if (npc->wager_type == card_game::WagerType::Money && npc_duel_custom_bet_ > 0) {
                        card_collection_.save();
                        card_last_reward_msg_ = "MONEY BET LOST! -" + std::to_string(npc_duel_custom_bet_) + " Cash deducted from your RPG wallet.";
                    } else {
                        card_collection_.save();
                        card_last_reward_msg_ = "Friendly Defeat vs " + npc->name + " (No Bet lost).";
                    }
                }
            } else {
                card_collection_.save();
                card_last_reward_msg_ = "Defeat — Streak reset. Adjust your deck or press Rematch!";
            }
        } else {
            card_last_drop_id_.clear();
            play_custom_result_sound({"draw", "tie"}, SoundCue::ChainBell);
            card_last_reward_msg_ = "Draw — All Bets returned!";
        }
    }

    const float pad_x = 22.0f;
    float y = area.top + 4.0f;

    // Top Match Controls: 6-Duelist Anthology Ladder Selector, Rank/Streak Badge, Deck Mode, Live Ring, ? Rules, New Duel
    const auto &opps = card_game::opponents();
    const int opp_cnt = static_cast<int>(opps.size());
    card_duel_opp_idx_ = std::clamp(card_duel_opp_idx_, 0, opp_cnt - 1);
    const auto *active_npc = npc_duel_mode_ ? card_game::find_npc_challenger(npc_duel_id_) : nullptr;
    const std::string opp_display_name = active_npc ? active_npc->name : opps[static_cast<std::size_t>(card_duel_opp_idx_)].name;
    float cx = area.left + pad_x;

    if (npc_duel_mode_ && active_npc) {
        const D2D1_RECT_F olbl{cx, y, cx + 308.0f, y + 26.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(olbl, 6, 6), col_rgba(56, 22, 42, 0.96f), col_rgba(26, 14, 34, 0.96f));
        ID2D1SolidColorBrush *nbr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &nbr)) && nbr) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(olbl, 6, 6), nbr, 1.3f);
            nbr->Release();
        }
        draw_text(rt, "VS  " + active_npc->name, fmt_card_stat_, olbl,
                  col_rgba(255, 236, 176), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        cx += 318.0f;
    } else {
        draw_button(rt, "duel_opp_prev", D2D1::RectF(cx, y, cx + 28.0f, y + 26.0f), "<",
                    col_rgba(24, 18, 36, 0.90f), pal.border, pal.accent, false, [this, opp_cnt]() {
                        card_duel_opp_idx_ = (card_duel_opp_idx_ + opp_cnt - 1) % opp_cnt;
                        card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                         card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                        card_duel_selected_hand_ = -1;
                        card_last_reward_msg_.clear();
                    });
        cx += 32.0f;
        {
            const D2D1_RECT_F olbl{cx, y, cx + 244.0f, y + 26.0f};
            fill_hgrad_rounded(rt, D2D1::RoundedRect(olbl, 6, 6), col_rgba(44, 22, 48, 0.94f), col_rgba(24, 16, 36, 0.95f));
            draw_text(rt, opps[static_cast<std::size_t>(card_duel_opp_idx_)].title, fmt_small_, olbl,
                      col_rgba(255, 240, 206), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        cx += 248.0f;
        draw_button(rt, "duel_opp_next", D2D1::RectF(cx, y, cx + 28.0f, y + 26.0f), ">",
                    col_rgba(24, 18, 36, 0.90f), pal.border, pal.accent, false, [this, opp_cnt]() {
                        card_duel_opp_idx_ = (card_duel_opp_idx_ + 1) % opp_cnt;
                        card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                         card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                        card_duel_selected_hand_ = -1;
                        card_last_reward_msg_.clear();
                    });
        cx += 38.0f;
    }

    // Live 3-Difficulty Selector (Strictly Easy / Normal / Hard!)
    {
        static constexpr const char *kDiffLbls[3] = {"Easy", "Normal", "Hard"};
        for (int di = 0; di < 3; ++di) {
            const bool act = (card_duel_difficulty_ == di);
            const float dw = 56.0f;
            draw_button(rt, "duel_diff_" + std::to_string(di), D2D1::RectF(cx, y, cx + dw, y + 26.0f), kDiffLbls[di],
                        act ? col_rgba(58, 28, 56, 0.96f) : col_rgba(20, 16, 30, 0.80f),
                        act ? pal.border_hi : with_a(pal.border, 0.42f),
                        act ? col_rgba(255, 240, 196) : pal.text_dim, false, [this, di]() {
                            if (npc_duel_mode_) return;  // Locked to difficulty chosen in-game
                            card_duel_difficulty_ = di;
                            card_duel_.use_difficulty_override = true;
                            card_duel_.difficulty_override = static_cast<card_game::AiDifficulty>(di);
                            card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                             card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                            card_duel_selected_hand_ = -1;
                            card_last_drop_id_.clear();
                            card_last_reward_msg_.clear();
                        });
            cx += dw + 4.0f;
        }
        cx += 6.0f;
    }

    // Live Betting Mode Pill (in NPC Duel) or Duelist Rank + W/L Pill (in Exhibition)
    if (npc_duel_mode_) {
        const auto *npc = card_game::find_npc_challenger(npc_duel_id_);
        std::string btxt = "FRIENDLY MATCH (No Bet)";
        D2D1_COLOR_F bcol = col_rgba(164, 224, 255);
        D2D1_COLOR_F bbg0 = col_rgba(18, 28, 46, 0.94f);
        if (npc && npc->wager_type == card_game::WagerType::Money && npc_duel_custom_bet_ > 0) {
            const int profit = card_game::money_bet_win_profit(
                npc_duel_custom_bet_, static_cast<card_game::AiDifficulty>(card_duel_difficulty_));
            btxt = "MONEY BET: " + std::to_string(npc_duel_custom_bet_) + " (Win +" + std::to_string(profit) + ")";
            bcol = col_rgba(255, 218, 108);
            bbg0 = col_rgba(46, 32, 14, 0.94f);
        } else if (npc && npc->wager_type == card_game::WagerType::Money) {
            btxt = "FRIENDLY (Easy — No Bet)";
        } else if (npc && npc->wager_type == card_game::WagerType::Card) {
            btxt = "CARD BET: Winner Picks From Hand";
            bcol = col_rgba(255, 132, 164);
            bbg0 = col_rgba(48, 14, 28, 0.94f);
        }
        const D2D1_RECT_F br{cx, y, cx + 236.0f, y + 26.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(br, 6, 6), bbg0, col_rgba(12, 10, 20, 0.96f));
        ID2D1SolidColorBrush *bbr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(bcol, 0.78f), &bbr)) && bbr) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 6, 6), bbr, 1.2f);
            bbr->Release();
        }
        draw_text(rt, btxt, fmt_pill_, br, bcol, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        cx += 242.0f;
    } else {
        const std::uint32_t rrgb = cards::duelist_rank_rgb(card_collection_.duel_wins);
        const D2D1_COLOR_F rcol = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                               ((rrgb >> 8) & 255u) / 255.0f,
                                               (rrgb & 255u) / 255.0f, 1.0f);
        const std::string rtxt = std::string(cards::duelist_rank_name(card_collection_.duel_wins)) + " • " +
                                 std::to_string(card_collection_.duel_wins) + "W-" +
                                 std::to_string(card_collection_.duel_losses) + "L";
        const D2D1_RECT_F rr{cx, y, cx + 178.0f, y + 26.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(rr, 6, 6), col_rgba(22, 18, 34, 0.90f), col_rgba(14, 12, 24, 0.92f));
        draw_text(rt, rtxt, fmt_pill_, rr, rcol, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        cx += 184.0f;
    }

    const auto dv = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
    draw_button(rt, "duel_deck_mode", D2D1::RectF(cx, y, cx + 132.0f, y + 26.0f),
                card_duel_use_trial_ ? "Trial Deck" : "Custom 20",
                col_rgba(26, 20, 38, 0.88f), pal.border, pal.accent, false, [this, dv]() {
                    if (card_duel_use_trial_ && !dv.valid) {
                        show_toast("Build a valid 20-card deck from RPG drops first to switch off Trial Deck.");
                        return;
                    }
                    card_duel_use_trial_ = !card_duel_use_trial_;
                    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                    card_duel_selected_hand_ = -1;
                    card_last_reward_msg_.clear();
                });
    cx += 138.0f;

    draw_button(rt, "duel_live_ring", D2D1::RectF(cx, y, cx + 114.0f, y + 26.0f),
                card_duel_live_ring_ ? "Live Ring: ON" : "Live Ring: OFF",
                card_duel_live_ring_ ? col_rgba(62, 34, 24, 0.94f) : col_rgba(20, 16, 30, 0.82f),
                card_duel_live_ring_ ? col_rgba(255, 208, 104, 0.92f) : with_a(pal.border, 0.45f),
                card_duel_live_ring_ ? col_rgba(255, 232, 164) : pal.text_dim, false, [this]() {
                    card_duel_live_ring_ = !card_duel_live_ring_;
                    card_duel_.live_ring_enabled = card_duel_live_ring_;
                });

    draw_button(rt, "duel_rules_btn", D2D1::RectF(area.right - pad_x - 186.0f, y, area.right - pad_x - 102.0f, y + 26.0f),
                "? Rules", col_rgba(30, 26, 50, 0.94f), pal.border_hi, col_rgba(255, 236, 174), false, [this]() {
                    card_rules_open_ = true;
                });
    draw_button(rt, "duel_restart", D2D1::RectF(area.right - pad_x - 96.0f, y, area.right - pad_x, y + 26.0f),
                "New Duel", col_rgba(40, 22, 34, 0.92f), pal.border, pal.text, false, [this]() {
                    card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                     card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                    card_duel_selected_hand_ = -1;
                    card_last_reward_msg_.clear();
                });
    y += 32.0f;

    // Full-Width Cinematic Arena Layout:
    //  - Top Strip (38px): Opponent Sanity Bar + Fanned Gold Tarot Card-Backs (Opponent Hand) + Element Key
    //  - Full-Width Center: 3D Perspective Gothic Altar Board with Real Vertical Tarot Cards on all 5 Pillars + 3D Deck/Graveyard Stacks
    //  - Bottom Strip (136px): Left = Your Sanity/Soul/Channel | Center = Fanned Tarot Hand | Right = Sweep Judgment Ring Button
    const auto &opp = opps[static_cast<std::size_t>(card_duel_.opponent_idx)];
    const D2D1_RECT_F opp_bar{area.left + pad_x, y, area.right - pad_x, y + 36.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(opp_bar, 8.0f, 8.0f),
                       col_rgba(24, 15, 32, 0.94f), col_rgba(14, 10, 22, 0.96f));
    {
        // Left: Opponent Name, Crimson Sanity Bar & Seals
        const bool ob = card_duel_.players[1].is_berserk();
        draw_text(rt, opp_display_name + (ob ? " [BERSERK +1P]" : ""), fmt_small_,
                  D2D1::RectF(opp_bar.left + 12, opp_bar.top + 3, opp_bar.left + 210, opp_bar.top + 18),
                  ob ? col_rgba(255, 190, 88) : col_rgba(255, 168, 178));
        draw_text(rt, std::to_string(card_duel_.players[1].sanity) + "/20 SP  •  Seals " +
                      std::to_string(card_duel_.count_seals(1)) + "/5", fmt_pill_,
                  D2D1::RectF(opp_bar.left + 212, opp_bar.top + 3, opp_bar.left + 356, opp_bar.top + 18),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
        const D2D1_RECT_F sbar{opp_bar.left + 12, opp_bar.top + 21, opp_bar.left + 356, opp_bar.top + 30};
        const float ofrac = std::clamp(static_cast<float>(card_duel_.players[1].sanity) / 20.0f, 0.0f, 1.0f);
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 8, 16, 0.96f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(sbar, 4, 4), br);
            br->Release();
        }
        if (ofrac > 0.0f && SUCCEEDED(rt->CreateSolidColorBrush(ob ? col_rgba(255, 146, 56, 0.96f) : col_rgba(232, 82, 106, 0.95f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(sbar.left, sbar.top, sbar.left + (sbar.right - sbar.left) * ofrac, sbar.bottom), 4, 4), br);
            br->Release();
        }

        // Center: Opponent's Hidden Hand rendered as Ornate Koudelka Gold Tarot Card-Backs!
        const int ohc = static_cast<int>(card_duel_.players[1].hand.size());
        const float ob_cx = (opp_bar.left + opp_bar.right) * 0.5f;
        const float cb_w = 24.0f, cb_h = 32.0f, cb_step = 20.0f;
        const float cb_start = ob_cx - (static_cast<float>(std::max(0, ohc - 1)) * cb_step + cb_w) * 0.5f;
        ID2D1Bitmap *back_bmp = load_bitmap_cached(rt, state_.paths.root_dir / "assets" / "cards" / "koudelka" / "card_back.png", 96, 140);
        for (int k = 0; k < ohc; ++k) {
            const D2D1_RECT_F cbr{cb_start + static_cast<float>(k) * cb_step, opp_bar.top + 2.0f,
                                  cb_start + static_cast<float>(k) * cb_step + cb_w, opp_bar.top + 2.0f + cb_h};
            if (back_bmp) {
                rt->DrawBitmap(back_bmp, cbr, 0.95f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(52, 34, 62, 0.95f), &br)) && br) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(cbr, 3, 3), br);
                br->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(240, 200, 114, 0.85f), &br)) && br) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(cbr, 3, 3), br, 1.0f);
                br->Release();
            }
        }
        draw_text(rt, "Foe Hand: " + std::to_string(ohc), fmt_pill_,
                  D2D1::RectF(ob_cx + 88, opp_bar.top, ob_cx + 184, opp_bar.bottom),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Right: Compact Elemental Counter Legend
        draw_text(rt, "Fire > Wind > Earth > Water > Fire (+1P)  •  Light <-> Dark (+1 Dmg)", fmt_pill_,
                  D2D1::RectF(opp_bar.right - 390, opp_bar.top, opp_bar.right - 12, opp_bar.bottom),
                  with_a(pal.accent, 0.86f), DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    y += 42.0f;

    const float hand_h = 136.0f;
    const D2D1_RECT_F ring_area{area.left + pad_x, y, area.right - pad_x, area.bottom - hand_h - 8.0f};
    const D2D1_RECT_F bottom_area{area.left + pad_x, area.bottom - hand_h - 2.0f, area.right - pad_x, area.bottom - 6.0f};

    // Track hovered card for MTG-Arena style floating Large Card Zoom overlay!
    std::string zoom_card_id;
    int zoom_node_idx = -1;
    int zoom_player_idx = -1;
    bool zoom_on_left = false;

    // 3D Perspective Gothic Altar Arena Backdrop (BRIGHTENED luminous cathedral lighting!)
    const float shake_x = (duel_shake_ > 0.005f) ? (std::sin(time_sec_ * 68.0f) * duel_shake_ * 7.5f) : 0.0f;
    const float shake_y = (duel_shake_ > 0.005f) ? (std::cos(time_sec_ * 57.0f) * duel_shake_ * 5.5f) : 0.0f;
    fill_hgrad_rounded(rt, D2D1::RoundedRect(ring_area, 12.0f, 12.0f),
                       col_rgba(36, 26, 58, 0.98f), col_rgba(20, 15, 36, 0.99f));

    rt->PushAxisAlignedClip(ring_area, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const float aw = ring_area.right - ring_area.left;
    const float ah = ring_area.bottom - ring_area.top;
    const float rcx = (ring_area.left + ring_area.right) * 0.5f + shake_x;
    const float rcy = ring_area.top + ah * 0.50f + shake_y;

    auto project_3d = [&](float nx, float nz, float elev = 0.0f) -> D2D1_POINT_2F {
        const float cam_d = 2.75f;
        const float persp = cam_d / (cam_d - nz * 0.64f);
        const float sx = rcx + nx * (aw * 0.31f) * persp;
        const float sy = rcy + nz * (ah * 0.30f) * persp - elev * persp;
        return D2D1::Point2F(sx, sy);
    };
    auto depth_scale = [&](float nz) -> float {
        return 2.75f / (2.75f - nz * 0.64f);
    };
    auto rgb_to_col = [](std::uint32_t rgb, float a = 1.0f) -> D2D1_COLOR_F {
        return D2D1::ColorF(((rgb >> 16) & 255u) / 255.0f,
                            ((rgb >> 8) & 255u) / 255.0f,
                            (rgb & 255u) / 255.0f, std::clamp(a, 0.0f, 1.0f));
    };

    // 1. Bright Warm Cathedral Stained-Glass & Candlelight Glow
    fill_radial_glow(rt, rcx, rcy - ah * 0.06f, aw * 0.58f, ah * 0.56f,
                     col_rgba(148, 66, 118, 0.42f), col_rgba(20, 14, 36, 0.0f));
    fill_radial_glow(rt, rcx, rcy + ah * 0.04f, aw * 0.42f, ah * 0.28f,
                     col_rgba(250, 198, 102, 0.30f), col_rgba(24, 18, 42, 0.0f));

    // 2. Extruded 3D Illuminated Stone Altar Tabletop
    {
        const D2D1_POINT_2F tl = project_3d(-1.55f, -1.26f, 0.0f);
        const D2D1_POINT_2F tr = project_3d( 1.55f, -1.26f, 0.0f);
        const D2D1_POINT_2F br_p = project_3d( 1.55f,  1.26f, 0.0f);
        const D2D1_POINT_2F bl = project_3d(-1.55f,  1.26f, 0.0f);
        const float slab_h = 16.0f;

        if (d2d_factory_) {
            ID2D1PathGeometry *rim_geo = nullptr;
            if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&rim_geo)) && rim_geo) {
                ID2D1GeometrySink *sink = nullptr;
                if (SUCCEEDED(rim_geo->Open(&sink)) && sink) {
                    sink->BeginFigure(bl, D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(br_p);
                    sink->AddLine(D2D1::Point2F(br_p.x, br_p.y + slab_h));
                    sink->AddLine(D2D1::Point2F(bl.x, bl.y + slab_h));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    sink->Release();
                }
                ID2D1SolidColorBrush *rbr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(64, 50, 86, 0.96f), &rbr)) && rbr) {
                    rt->FillGeometry(rim_geo, rbr);
                    rbr->Release();
                }
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.72f), &rbr)) && rbr) {
                    rt->DrawGeometry(rim_geo, rbr, 1.4f);
                    rbr->Release();
                }
                rim_geo->Release();
            }
            ID2D1PathGeometry *top_geo = nullptr;
            if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&top_geo)) && top_geo) {
                ID2D1GeometrySink *sink = nullptr;
                if (SUCCEEDED(top_geo->Open(&sink)) && sink) {
                    sink->BeginFigure(tl, D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(tr);
                    sink->AddLine(br_p);
                    sink->AddLine(bl);
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                    sink->Release();
                }
                D2D1_GRADIENT_STOP tstops[2] = {
                    {0.0f, col_rgba(56, 44, 82, 0.96f)},
                    {1.0f, col_rgba(34, 26, 54, 0.98f)},
                };
                ID2D1GradientStopCollection *gsc = nullptr;
                if (SUCCEEDED(rt->CreateGradientStopCollection(tstops, 2, &gsc)) && gsc) {
                    ID2D1LinearGradientBrush *lbr = nullptr;
                    const auto props = D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(rcx, tl.y), D2D1::Point2F(rcx, bl.y));
                    if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &lbr)) && lbr) {
                        rt->FillGeometry(top_geo, lbr);
                        lbr->Release();
                    }
                    gsc->Release();
                }
                ID2D1SolidColorBrush *bbr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.80f), &bbr)) && bbr) {
                    rt->DrawGeometry(top_geo, bbr, 1.8f);
                    bbr->Release();
                }
                top_geo->Release();
            }
        }
    }

    // 3. 3D Stacked Deck & Graveyard Piles on the Left Edge of the Tabletop
    {
        ID2D1Bitmap *back_bmp = load_bitmap_cached(rt, state_.paths.root_dir / "assets" / "cards" / "koudelka" / "card_back.png", 120, 180);
        auto draw_card_stack = [&](float x, float y_top, int count, const std::string &label,
                                   const std::string &top_card_id, D2D1_COLOR_F accent_c) {
            const float sw = 54.0f, sh = 74.0f;
            const int layers = std::min(5, std::max(1, (count + 3) / 4));
            ID2D1SolidColorBrush *br = nullptr;
            for (int l = layers - 1; l >= 0; --l) {
                const float off = static_cast<float>(l) * 2.0f;
                const D2D1_RECT_F sr{x + off, y_top - off, x + sw + off, y_top + sh - off};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 16, 32, 0.94f), &br)) && br) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 5, 5), br);
                    br->Release();
                }
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(accent_c, 0.55f), &br)) && br) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(sr, 5, 5), br, 1.0f);
                    br->Release();
                }
            }
            const D2D1_RECT_F top_r{x, y_top, x + sw, y_top + sh};
            if (count > 0) {
                if (!top_card_id.empty()) {
                    if (const auto *td = cards::find_card_def(top_card_id)) {
                        draw_collectible_card(rt, *td, card_collection_.find_owned(td->id), 0, top_r, false, true, 0, 0, false, pal);
                    }
                } else if (back_bmp) {
                    rt->DrawBitmap(back_bmp, D2D1::RectF(top_r.left + 2, top_r.top + 2, top_r.right - 2, top_r.bottom - 2),
                                   0.92f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
            } else {
                draw_text(rt, "EMPTY", fmt_pill_, top_r, with_a(pal.text_dim, 0.45f),
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            draw_text(rt, label + " (" + std::to_string(count) + ")", fmt_pill_,
                      D2D1::RectF(x - 10, y_top + sh + 3, x + sw + 10, y_top + sh + 17),
                      accent_c, DWRITE_TEXT_ALIGNMENT_CENTER);
        };

        const float sx_l = ring_area.left + 22.0f;
        const std::string opp_gy_top = card_duel_.players[1].graveyard.empty() ? "" : card_duel_.players[1].graveyard.back();
        const std::string plr_gy_top = card_duel_.players[0].graveyard.empty() ? "" : card_duel_.players[0].graveyard.back();
        draw_card_stack(sx_l, ring_area.top + 22.0f, static_cast<int>(card_duel_.players[1].deck.size()),
                        "Foe Deck", "", col_rgba(232, 98, 120, 0.90f));
        draw_card_stack(sx_l + 68.0f, ring_area.top + 22.0f, static_cast<int>(card_duel_.players[1].graveyard.size()),
                        "Foe Grave", opp_gy_top, col_rgba(180, 120, 160, 0.85f));
        draw_card_stack(sx_l, ring_area.bottom - 98.0f, static_cast<int>(card_duel_.players[0].deck.size()),
                        "Your Deck", "", col_rgba(92, 224, 164, 0.90f));
        draw_card_stack(sx_l + 68.0f, ring_area.bottom - 98.0f, static_cast<int>(card_duel_.players[0].graveyard.size()),
                        "Your Grave", plr_gy_top, col_rgba(160, 148, 220, 0.85f));
    }

    // Floating Compact Combat Log Ticker (top-right corner of the 3D Arena)
    {
        const D2D1_RECT_F log_r{ring_area.right - 224.0f, ring_area.top + 10.0f, ring_area.right - 10.0f, ring_area.top + 114.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(log_r, 8.0f, 8.0f),
                           col_rgba(14, 11, 24, 0.78f), col_rgba(10, 8, 18, 0.82f));
        draw_text(rt, "DUEL LOG", fmt_pill_, D2D1::RectF(log_r.left + 8, log_r.top + 4, log_r.right - 8, log_r.top + 18), pal.accent);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        std::string log_blob;
        const int start_l = std::max(0, static_cast<int>(card_duel_.log.size()) - 4);
        for (int i = start_l; i < static_cast<int>(card_duel_.log.size()); ++i) {
            if (!log_blob.empty()) log_blob += "\n";
            log_blob += card_duel_.log[static_cast<std::size_t>(i)];
        }
        draw_text(rt, log_blob, fmt_small_, D2D1::RectF(log_r.left + 8, log_r.top + 19, log_r.right - 8, log_r.bottom - 4),
                  col_rgba(218, 214, 206), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    // 4. Perspective-Projected 3D Arcane Judgment Ring & Rotating Runes
    D2D1_POINT_2F node_pts[card_game::kNodeCount]{};
    float node_nz[card_game::kNodeCount]{};
    float node_nx[card_game::kNodeCount]{};
    for (int i = 0; i < card_game::kNodeCount; ++i) {
        const float ang = -kPi * 0.5f + static_cast<float>(i) * (2.0f * kPi / 5.0f);
        node_nx[i] = std::cos(ang) * 0.94f;
        node_nz[i] = std::sin(ang) * 0.90f;
        node_pts[i] = project_3d(node_nx[i], node_nz[i], 0.0f);
    }

    {
        auto draw_3d_ring = [&](float radius_n, D2D1_COLOR_F col, float width) {
            ID2D1SolidColorBrush *br = nullptr;
            if (!SUCCEEDED(rt->CreateSolidColorBrush(col, &br)) || !br) return;
            constexpr int kSegs = 48;
            D2D1_POINT_2F prev = project_3d(radius_n, 0.0f, 0.0f);
            for (int s = 1; s <= kSegs; ++s) {
                const float a = static_cast<float>(s) * (2.0f * kPi / static_cast<float>(kSegs));
                const D2D1_POINT_2F cur = project_3d(std::cos(a) * radius_n, std::sin(a) * radius_n, 0.0f);
                rt->DrawLine(prev, cur, br, width);
                prev = cur;
            }
            br->Release();
        };
        draw_3d_ring(0.97f, with_a(pal.accent, 0.55f), 2.2f);
        draw_3d_ring(0.88f, with_a(pal.accent, 0.25f), 1.0f);
        draw_3d_ring(0.40f, with_a(pal.accent, 0.42f), 1.4f);

        ID2D1SolidColorBrush *tbr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.45f), &tbr)) && tbr) {
            for (int k = 0; k < 12; ++k) {
                const float a = time_sec_ * 0.22f + static_cast<float>(k) * (2.0f * kPi / 12.0f);
                rt->DrawLine(project_3d(std::cos(a) * 0.87f, std::sin(a) * 0.87f, 0.0f),
                             project_3d(std::cos(a) * 0.98f, std::sin(a) * 0.98f, 0.0f), tbr, 1.5f);
            }
            for (int i = 0; i < card_game::kNodeCount; ++i) {
                rt->DrawLine(node_pts[i], node_pts[(i + 2) % card_game::kNodeCount], tbr, 0.95f);
            }
            tbr->Release();
        }

        // Glowing 3D Elemental Harmony Arcs between adjacent same-element friendly Pillars!
        for (int i = 0; i < card_game::kNodeCount; ++i) {
            const int nxt = (i + 1) % card_game::kNodeCount;
            const auto &u0 = card_duel_.nodes[i].slots[0];
            const auto &u1 = card_duel_.nodes[nxt].slots[0];
            if (u0.occupied && u1.occupied && u0.element == u1.element) {
                const D2D1_COLOR_F ecol = rgb_to_col(cards::element_color_rgb(u0.element), 0.92f);
                ID2D1SolidColorBrush *ebr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(ecol, 0.36f), &ebr)) && ebr) {
                    rt->DrawLine(node_pts[i], node_pts[nxt], ebr, 8.0f);
                    ebr->Release();
                }
                if (SUCCEEDED(rt->CreateSolidColorBrush(ecol, &ebr)) && ebr) {
                    rt->DrawLine(node_pts[i], node_pts[nxt], ebr, 2.5f);
                    ebr->Release();
                }
            }
        }

        // Sweeping 3D Golden Judgment Blade with Glowing Comet Trail (CW or Reversed CCW!)
        const D2D1_POINT_2F hub_pt = project_3d(0.0f, 0.0f, 2.0f);
        const int active_sw_node = card_duel_.sweep_node_for_step(card_duel_.sweep_cursor);
        const float target_ang = (card_duel_.phase == card_game::DuelPhase::Sweeping)
            ? (-kPi * 0.5f + static_cast<float>(active_sw_node) * (2.0f * kPi / 5.0f))
            : (-kPi * 0.5f + std::fmod(time_sec_ * (card_duel_.reverse_sweep_this_round ? -0.42f : 0.42f), 2.0f * kPi));
        const float blade_ang = (card_duel_.phase == card_game::DuelPhase::Sweeping) ? duel_sweep_visual_angle_ : target_ang;
        const bool hot_sweep = (card_duel_.phase == card_game::DuelPhase::Sweeping);
        for (int tr_i = 5; tr_i >= 0; --tr_i) {
            const float dir_sgn = card_duel_.reverse_sweep_this_round ? -1.0f : 1.0f;
            const float a = blade_ang - dir_sgn * static_cast<float>(tr_i) * (hot_sweep ? 0.11f : 0.07f);
            const float alpha = (hot_sweep ? 0.92f : 0.36f) * (1.0f - static_cast<float>(tr_i) * 0.16f);
            ID2D1SolidColorBrush *bbr = nullptr;
            const D2D1_COLOR_F bcol_s = card_duel_.reverse_sweep_this_round
                ? col_rgba(110, 245, 200, alpha) : col_rgba(255, 218, 114, alpha);
            if (SUCCEEDED(rt->CreateSolidColorBrush(bcol_s, &bbr)) && bbr) {
                const D2D1_POINT_2F tip = project_3d(std::cos(a) * 0.90f, std::sin(a) * 0.90f, 4.0f);
                rt->DrawLine(hub_pt, tip, bbr, (tr_i == 0) ? (hot_sweep ? 4.2f : 2.2f) : 2.0f);
                bbr->Release();
            }
        }
    }

    // Consume pending VFX events (sparks, shockwaves, floating combat text, AND Summon Slam triggers!)
    while (!card_duel_.pending_vfx.empty()) {
        const auto ev = card_duel_.pending_vfx.front();
        card_duel_.pending_vfx.erase(card_duel_.pending_vfx.begin());
        const D2D1_POINT_2F org = (ev.node_idx >= 0 && ev.node_idx < card_game::kNodeCount)
            ? node_pts[ev.node_idx] : project_3d(0.0f, 0.0f, 10.0f);
        duel_shake_ = std::max(duel_shake_, ev.shake);
        if (ev.is_summon && ev.node_idx >= 0 && ev.node_idx < 5 && ev.player_idx >= 0 && ev.player_idx <= 1) {
            duel_slam_t_[ev.node_idx][ev.player_idx] = 1.0f;
        }
        if (ev.sfx_kind == 1) audio_.play(SoundCue::CardSlam);
        else if (ev.sfx_kind == 2) audio_.play(SoundCue::CardFuse);
        else if (ev.sfx_kind == 3) audio_.play(SoundCue::ClashHit);
        else if (ev.sfx_kind == 4) audio_.play(SoundCue::ChainBell);
        else if (ev.sfx_kind == 5) audio_.play(SoundCue::WardBlock);
        if (ev.shockwave) {
            duel_waves_.push_back({org.x, org.y, 0.0f, 0.55f, 88.0f, ev.rgb});
        }
        duel_floats_.push_back({org.x, org.y - 34.0f, 0.0f, 1.35f, ev.text, ev.rgb});
        for (int k = 0; k < 18; ++k) {
            const float ang = static_cast<float>(k) * (2.0f * kPi / 18.0f) + std::fmod(time_sec_ * 3.1f, 1.0f);
            const float spd = 48.0f + static_cast<float>((k * 37) % 90);
            duel_sparks_.push_back({org.x, org.y, std::cos(ang) * spd, std::sin(ang) * spd - 26.0f,
                                    0.0f, 0.55f + static_cast<float>(k % 4) * 0.12f, 2.7f, ev.rgb});
        }
    }

    // Center 3D Raised Altar Medallion
    {
        const D2D1_POINT_2F cp = project_3d(0.0f, 0.0f, 4.0f);
        fill_radial_glow(rt, cp.x, cp.y, 72.0f, 40.0f, col_rgba(34, 22, 52, 0.92f), col_rgba(12, 9, 20, 0.0f));
        draw_text(rt, "ROUND " + std::to_string(card_duel_.round_num), fmt_card_title_,
                  D2D1::RectF(cp.x - 68, cp.y - 24, cp.x + 68, cp.y - 4), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
        std::string ph_txt;
        if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
            ph_txt = card_duel_.ai_deployed_first ? "COUNTER-DEPLOY" : "YOU LEAD";
        } else if (card_duel_.phase == card_game::DuelPhase::LiveRing) {
            ph_txt = "LIVE RING!";
        } else if (card_duel_.phase == card_game::DuelPhase::Sweeping) {
            ph_txt = (card_duel_.chain_streak >= 2)
                ? ("CHAIN x" + std::to_string(card_duel_.chain_streak) + "!")
                : "SWEEPING CW";
        } else {
            ph_txt = (card_duel_.winner == 0 ? "VICTORY!" : (card_duel_.winner == 1 ? "DEFEAT" : "DRAW"));
        }
        draw_text(rt, ph_txt, fmt_pill_,
                  D2D1::RectF(cp.x - 76, cp.y - 2, cp.x + 76, cp.y + 16),
                  (card_duel_.chain_streak >= 2) ? col_rgba(255, 220, 96) : col_rgba(248, 240, 224),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, card_duel_.reverse_sweep_this_round ? "5->4->3->2->1 CCW!" : "1->2->3->4->5 CW", fmt_pill_,
                  D2D1::RectF(cp.x - 74, cp.y + 16, cp.x + 74, cp.y + 30),
                  card_duel_.reverse_sweep_this_round ? col_rgba(110, 248, 200) : with_a(pal.text_dim, 0.72f),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // 5. Draw the 5 Depth-Sorted 3D Stone Altar Pillars with REAL VERTICAL TAROT CARDS standing on them!
    static constexpr int kDepthOrder[5] = {0, 1, 4, 2, 3};
    D2D1_POINT_2F hovered_target_pt{0.0f, 0.0f};
    bool has_hovered_target = false;

    for (int oi = 0; oi < card_game::kNodeCount; ++oi) {
        const int i = kDepthOrder[oi];
        const float sc = depth_scale(node_nz[i]);
        const float p_rad_x = 84.0f * (0.86f + 0.14f * sc);
        const float p_rad_y = 34.0f * (0.86f + 0.14f * sc);
        const D2D1_POINT_2F pt = node_pts[i];
        const D2D1_RECT_F hit_nr{pt.x - p_rad_x, pt.y - 54.0f * sc, pt.x + p_rad_x, pt.y + 52.0f * sc};
        duel_node_rects_[i] = hit_nr;

        const auto &nd = card_duel_.nodes[i];
        const bool sweep_hi = (card_duel_.phase == card_game::DuelPhase::Sweeping &&
                               card_duel_.sweep_node_for_step(card_duel_.sweep_cursor) == i);
        card_game::PlayPreview pv{};
        if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy && card_duel_selected_hand_ >= 0) {
            pv = card_duel_.preview_play(card_duel_selected_hand_, i);
        }
        const std::string node_hit = "duel_node_" + std::to_string(i);
        const bool node_hov = (hovered_id_ == node_hit) ||
                              (gamepad_nav_active_ && duel_gp_zone_ == 1 && duel_gp_pillar_idx_ == i);
        if (pv.legal && node_hov) {
            hovered_target_pt = pt;
            has_hovered_target = true;
        }

        // Vertical Seal Light Beam rising from claimed Altar Pillar
        if (nd.seal_owner >= 0) {
            const D2D1_COLOR_F beam_col = (nd.seal_owner == 0) ? col_rgba(72, 232, 156, 0.24f) : col_rgba(242, 72, 98, 0.24f);
            D2D1_GRADIENT_STOP bstops[2] = {{0.0f, col_rgba(0, 0, 0, 0.0f)}, {1.0f, beam_col}};
            ID2D1GradientStopCollection *gsc = nullptr;
            if (SUCCEEDED(rt->CreateGradientStopCollection(bstops, 2, &gsc)) && gsc) {
                ID2D1LinearGradientBrush *lbr = nullptr;
                const D2D1_RECT_F beam_r{pt.x - p_rad_x * 0.72f, pt.y - 96.0f * sc, pt.x + p_rad_x * 0.72f, pt.y + 8.0f};
                const auto props = D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(pt.x, beam_r.top), D2D1::Point2F(pt.x, beam_r.bottom));
                if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &lbr)) && lbr) {
                    rt->FillRectangle(beam_r, lbr);
                    lbr->Release();
                }
                gsc->Release();
            }
        }

        D2D1_COLOR_F bcol = (nd.seal_owner == 0) ? col_rgba(88, 224, 156, 0.96f)
                          : (nd.seal_owner == 1) ? col_rgba(240, 86, 108, 0.96f)
                          : with_a(pal.border, 0.68f);
        if (sweep_hi) bcol = col_rgba(255, 228, 118, 1.0f);
        else if (pv.legal) bcol = pv.is_fusion ? col_rgba(228, 126, 255, 0.98f)
                                : (pv.projected_margin > 0 ? col_rgba(98, 244, 176, 0.98f) : col_rgba(120, 218, 255, 0.96f));

        // 3D Stone Altar Pillar Base (extruded elliptical stone dais!)
        {
            ID2D1SolidColorBrush *br = nullptr;
            // Drop shadow
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(3, 2, 7, 0.78f), &br)) && br) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pt.x + 2, pt.y + 14.0f), p_rad_x * 1.04f, p_rad_y * 1.08f), br);
                br->Release();
            }
            // Extruded stone cylinder side wall (brightened stone contrast!)
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(50, 40, 72, 0.98f), &br)) && br) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pt.x, pt.y + 9.0f), p_rad_x, p_rad_y), br);
                br->Release();
            }
            // Pillar top face
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(70, 56, 98, 0.98f), &br)) && br) {
                rt->FillEllipse(D2D1::Ellipse(pt, p_rad_x, p_rad_y), br);
                br->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(bcol, &br)) && br) {
                rt->DrawEllipse(D2D1::Ellipse(pt, p_rad_x, p_rad_y), br, (sweep_hi || pv.legal) ? 2.6f : 1.5f);
                br->Release();
            }
        }

        // Physical Clash Lunge offset during active clockwise sweep!
        const float lunge = (sweep_hi && nd.slots[0].occupied && nd.slots[1].occupied)
            ? (std::sin(std::clamp(card_duel_.sweep_timer / 0.36f, 0.0f, 1.0f) * kPi) * 14.0f)
            : 0.0f;

        // Render Real Vertical Collectible Tarot Cards standing on the Pillar!
        // Left-back = Opponent card (slots[1]), Right-front = Player card (slots[0])
        const float card_w = 64.0f * (0.86f + 0.14f * sc);
        const float card_h = 90.0f * (0.86f + 0.14f * sc);

        auto draw_pillar_card = [&](int p_idx, float cx_card, float cy_card, float lunge_dx) {
            const auto &u = nd.slots[p_idx];
            if (!u.occupied) {
                // Empty carved card socket on the pillar
                const D2D1_RECT_F er{cx_card - card_w * 0.45f, cy_card - card_h * 0.42f,
                                     cx_card + card_w * 0.45f, cy_card + card_h * 0.42f};
                ID2D1SolidColorBrush *br = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(
                        (p_idx == 0 && pv.legal) ? with_a(bcol, 0.65f) : col_rgba(120, 114, 148, 0.22f), &br)) && br) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(er, 6, 6), br, (p_idx == 0 && pv.legal) ? 1.8f : 1.0f);
                    br->Release();
                }
                if (p_idx == 0 && pv.legal) {
                    draw_text(rt, "SUMMON", fmt_pill_, er, col_rgba(148, 240, 255),
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
                return;
            }
            const auto *def = cards::find_card_def(u.card_id);
            if (!def) return;

            // Summon slam drop-in + bounce!
            const float slam = duel_slam_t_[i][p_idx];
            const float drop_y = -slam * slam * 34.0f;
            const float scale_b = 1.0f + slam * 0.22f;
            const float w_now = card_w * scale_b;
            const float h_now = card_h * scale_b;
            const float fx = cx_card + lunge_dx;
            const float fy = cy_card + drop_y;
            const D2D1_RECT_F cr{fx - w_now * 0.5f, fy - h_now * 0.5f, fx + w_now * 0.5f, fy + h_now * 0.5f};

            const std::string unit_hit = "duel_unit_" + std::to_string(i) + "_" + std::to_string(p_idx);
            const bool uhov = (hovered_id_ == unit_hit);
            if (uhov) {
                zoom_card_id = u.card_id;
                zoom_node_idx = i;
                zoom_player_idx = p_idx;
                zoom_on_left = (fx > rcx);
            }

            // Underglow distinguishing Your Card (Emerald) vs Opponent Card (Crimson)
            fill_radial_glow(rt, fx, fy + h_now * 0.15f, w_now * 0.72f, h_now * 0.65f,
                             p_idx == 0 ? col_rgba(68, 224, 152, uhov ? 0.44f : 0.24f)
                                        : col_rgba(238, 72, 98, uhov ? 0.44f : 0.24f),
                             col_rgba(0, 0, 0, 0.0f));

            // Dedicated Clean Battlefield Pillar Card Frame (zero microscopic subtitle clutter!)
            const cards::OwnedCard *oc = (p_idx == 0) ? card_collection_.find_owned(def->id) : nullptr;
            const int fin = (oc && oc->unlocked()) ? oc->highest_finish_index() : 0;
            const bool is_foil = (fin >= 1);
            const D2D1_COLOR_F r_col = rgb_to_col(cards::rarity_color_rgb(def->rarity), 0.96f);
            const D2D1_COLOR_F e_col = rgb_to_col(cards::element_color_rgb(u.element), 0.96f);
            const D2D1_COLOR_F aura_c = rgb_to_col(def->aura_rgb, 0.95f);

            const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 7.0f, 7.0f);
            fill_hgrad_rounded(rt, crr, col_rgba(22, 16, 32, 0.98f), col_rgba(12, 9, 20, 0.99f));

            const D2D1_RECT_F inner_art{cr.left + 3.0f, cr.top + 3.0f, cr.right - 3.0f, cr.bottom - 3.0f};
            rt->PushAxisAlignedClip(inner_art, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, state_.paths.root_dir / def->art_rel_path, 256, 384)) {
                rt->DrawBitmap(bmp, inner_art, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                // Clean Gothic Battlefield Emblem (large legible Arcana + Element glow)
                const float icx = (inner_art.left + inner_art.right) * 0.5f;
                const float icy = inner_art.top + (inner_art.bottom - inner_art.top) * 0.42f;
                fill_radial_glow(rt, icx, icy, w_now * 0.65f, h_now * 0.46f, with_a(aura_c, 0.42f), col_rgba(10, 8, 16, 0.96f));
                ID2D1SolidColorBrush *ebr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(e_col, 0.72f), &ebr)) && ebr) {
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(icx, icy), w_now * 0.30f, w_now * 0.30f), ebr, 1.5f);
                    ebr->Release();
                }
                const std::size_t sp_pos = def->arcana.find(' ');
                const std::string rom = (sp_pos != std::string::npos) ? def->arcana.substr(0, sp_pos) : def->arcana;
                draw_text(rt, rom, fmt_card_title_,
                          D2D1::RectF(inner_art.left + 2, icy - 12, inner_art.right - 2, icy + 12),
                          col_rgba(255, 244, 212), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            if (is_foil) {
                const float sw = std::fmod(time_sec_ * 0.32f + cr.left * 0.002f, 1.6f) - 0.3f;
                const float sx = inner_art.left + sw * (inner_art.right - inner_art.left);
                D2D1_GRADIENT_STOP fstops[3] = {
                    {0.0f, col_rgba(255, 255, 255, 0.0f)},
                    {0.5f, col_rgba(255, 248, 224, 0.30f)},
                    {1.0f, col_rgba(255, 255, 255, 0.0f)},
                };
                ID2D1GradientStopCollection *gsc = nullptr;
                if (SUCCEEDED(rt->CreateGradientStopCollection(fstops, 3, &gsc)) && gsc) {
                    ID2D1LinearGradientBrush *lbr = nullptr;
                    const auto props = D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(sx - 26, inner_art.top), D2D1::Point2F(sx + 26, inner_art.bottom));
                    if (SUCCEEDED(rt->CreateLinearGradientBrush(props, gsc, &lbr)) && lbr) {
                        rt->FillRectangle(inner_art, lbr);
                        lbr->Release();
                    }
                    gsc->Release();
                }
            }
            // Crisp single-line bottom nameplate (enlarged legible font!)
            const D2D1_RECT_F np{inner_art.left, inner_art.bottom - 22.0f, inner_art.right, inner_art.bottom};
            ID2D1SolidColorBrush *nbr = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(12, 9, 22, 0.92f), &nbr)) && nbr) {
                rt->FillRectangle(np, nbr);
                nbr->Release();
            }
            draw_text(rt, def->name, fmt_card_stat_, D2D1::RectF(np.left + 2, np.top, np.right - 2, np.bottom),
                      col_rgba(252, 248, 240), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            rt->PopAxisAlignedClip();

            // Bold Rarity Frame + Top-Left Element Gem
            ID2D1SolidColorBrush *fbr = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(uhov ? col_rgba(255, 244, 200, 1.0f) : r_col, &fbr)) && fbr) {
                rt->DrawRoundedRectangle(crr, fbr, uhov ? 2.2f : 1.5f);
                fbr->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(e_col, &fbr)) && fbr) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cr.left + 9.0f, cr.top + 9.0f), 5.5f, 5.5f), fbr);
                fbr->Release();
            }
            // Soul Erosion crack badge (-N) at bottom-left above nameplate if worn down
            if (u.erosion > 0) {
                const D2D1_RECT_F er_b{cr.left + 3.0f, cr.bottom - 36.0f, cr.left + 25.0f, cr.bottom - 22.0f};
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(128, 22, 34, 0.94f), &fbr)) && fbr) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(er_b, 4, 4), fbr);
                    fbr->Release();
                }
                draw_text(rt, "-" + std::to_string(u.erosion), fmt_pill_, er_b, col_rgba(255, 206, 206),
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }

            // Cyan Ward Aegis halo if protected
            if (u.ward_active) {
                ID2D1SolidColorBrush *wbr = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(116, 232, 255, 0.94f), &wbr)) && wbr) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(cr.left - 2.0f, cr.top - 2.0f, cr.right + 2.0f, cr.bottom + 2.0f), 8, 8), wbr, 2.0f);
                    wbr->Release();
                }
            }

            // Live Effective Power Crest (green if buffed, red if debuffed, gold if base)
            const int eff_p = card_duel_.effective_power(i, p_idx);
            const D2D1_COLOR_F p_col = (eff_p > u.base_power) ? col_rgba(116, 255, 168)
                                     : (eff_p < u.base_power) ? col_rgba(255, 118, 128)
                                     : col_rgba(255, 232, 148);
            const D2D1_POINT_2F p_pt{cr.right - 6.0f, cr.top + 8.0f};
            ID2D1SolidColorBrush *pbr = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(p_idx == 0 ? col_rgba(14, 42, 30, 0.98f) : col_rgba(52, 16, 24, 0.98f), &pbr)) && pbr) {
                rt->FillEllipse(D2D1::Ellipse(p_pt, 12.0f, 12.0f), pbr);
                pbr->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(p_col, &pbr)) && pbr) {
                rt->DrawEllipse(D2D1::Ellipse(p_pt, 12.0f, 12.0f), pbr, 1.6f);
                pbr->Release();
            }
            draw_text(rt, std::to_string(eff_p), fmt_card_title_,
                      D2D1::RectF(p_pt.x - 12, p_pt.y - 12, p_pt.x + 12, p_pt.y + 12),
                      p_col, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            // Register hover/click hit — clicking ANY card on a valid target Pillar deploys/fuses/casts cleanly!
            hits_.push_back({unit_hit, cr, [this, i]() {
                if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy && card_duel_selected_hand_ >= 0) {
                    if (card_duel_.play_card(0, card_duel_selected_hand_, i)) {
                        card_duel_selected_hand_ = -1;
                    }
                }
            }, nullptr, false});
        };

        // Draw Opponent Card (left-back of Pillar) and Player Card (right-front of Pillar)
        draw_pillar_card(1, pt.x - card_w * 0.56f, pt.y - 10.0f * sc, +lunge);
        draw_pillar_card(0, pt.x + card_w * 0.56f, pt.y + 4.0f * sc, -lunge);

        // Pillar Seal Banner / Live Clash Preview Ribbon along the front rim of the stone Pillar!
        const D2D1_RECT_F rib{pt.x - p_rad_x * 0.92f, pt.y + p_rad_y + 2.0f,
                              pt.x + p_rad_x * 0.92f, pt.y + p_rad_y + 20.0f};
        {
            ID2D1SolidColorBrush *br = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(12, 9, 22, 0.92f), &br)) && br) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rib, 5, 5), br);
                br->Release();
            }
            if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(bcol, 0.85f), &br)) && br) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(rib, 5, 5), br, 1.1f);
                br->Release();
            }
        }
        if (pv.legal) {
            std::string prev_s;
            if (pv.is_spell) {
                prev_s = "CAST CREST (" + std::to_string(pv.eff_cost) + "E)";
            } else {
                prev_s = (pv.is_fusion ? ("FUSE " + std::to_string(pv.eff_cost) + "E")
                                       : ("PLAY " + std::to_string(pv.eff_cost) + "E"));
                if (nd.slots[1].occupied) {
                    if (pv.projected_margin > 0) prev_s += " • WIN +" + std::to_string(pv.projected_margin);
                    else if (pv.projected_margin == 0) prev_s += " • TIE";
                    else prev_s += " • LOSE " + std::to_string(pv.projected_margin);
                } else {
                    prev_s += " • " + std::to_string(pv.projected_power) + "P";
                }
                if (pv.elem_advantage) prev_s += " [E+]";
                else if (pv.harmony_active) prev_s += " [H+]";
            }
            draw_text(rt, prev_s, fmt_pill_, rib,
                      pv.is_spell ? col_rgba(230, 154, 255) : ((pv.projected_margin > 0 || !nd.slots[1].occupied) ? col_rgba(140, 250, 196) : col_rgba(255, 200, 128)),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            const std::string seal_s = "ALTAR " + std::to_string(i + 1) +
                (nd.seal_owner == 0 ? " • YOUR SEAL" : (nd.seal_owner == 1 ? " • FOE SEAL" : ""));
            draw_text(rt, seal_s, fmt_pill_, rib, bcol, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        if (pv.legal) {
            hits_.push_back({node_hit, hit_nr, [this, i]() {
                if (card_duel_.play_card(0, card_duel_selected_hand_, i)) {
                    audio_.play(SoundCue::Click);
                    card_duel_selected_hand_ = -1;
                }
            }, nullptr, false});
        }
    }

    // 6. Live Shockwave Rings, Spark Bursts, Floating Combat Numbers & Targeting Beam
    for (const auto &w : duel_waves_) {
        const float t = std::clamp(w.life / std::max(0.01f, w.max_life), 0.0f, 1.0f);
        const float rad = 14.0f + t * w.max_r;
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(rgb_to_col(w.rgb, (1.0f - t) * 0.90f), &br)) && br) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(w.x, w.y), rad, rad * 0.62f), br, 3.2f * (1.0f - t) + 0.8f);
            br->Release();
        }
    }
    for (const auto &sp : duel_sparks_) {
        const float t = std::clamp(sp.life / std::max(0.01f, sp.max_life), 0.0f, 1.0f);
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(rgb_to_col(sp.rgb, (1.0f - t) * 0.95f), &br)) && br) {
            const float r = sp.size * (1.0f - t * 0.6f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sp.x, sp.y), r, r), br);
            br->Release();
        }
    }
    for (const auto &fl : duel_floats_) {
        const float t = std::clamp(fl.life / std::max(0.01f, fl.max_life), 0.0f, 1.0f);
        const float fy_pos = fl.y - t * 38.0f;
        const float alpha = (t < 0.7f) ? 1.0f : (1.0f - (t - 0.7f) / 0.3f);
        draw_text(rt, fl.text, fmt_card_title_,
                  D2D1::RectF(fl.x - 110.0f, fy_pos - 12.0f, fl.x + 110.0f, fy_pos + 14.0f),
                  rgb_to_col(fl.rgb, alpha), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // Floating Drag-and-Drop Card Ghost + Glowing Energy Tether while dragging from Hand!
    if (card_duel_dragging_ && card_duel_selected_hand_ >= 0 &&
        card_duel_selected_hand_ < static_cast<int>(card_duel_.players[0].hand.size()) &&
        card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
        const D2D1_POINT_2F start_p{rcx, ring_area.bottom - 2.0f};
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(130, 236, 255, 0.36f), &br)) && br) {
            rt->DrawLine(start_p, mouse_pt_, br, 6.0f);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(224, 250, 255, 0.94f), &br)) && br) {
            rt->DrawLine(start_p, mouse_pt_, br, 2.0f);
            br->Release();
        }
        if (const auto *gdef = cards::find_card_def(card_duel_.players[0].hand[static_cast<std::size_t>(card_duel_selected_hand_)])) {
            const D2D1_RECT_F gr{mouse_pt_.x - 42.0f, mouse_pt_.y - 58.0f, mouse_pt_.x + 42.0f, mouse_pt_.y + 58.0f};
            draw_collectible_card(rt, *gdef, card_collection_.find_owned(gdef->id), 0, gr, true, true, 0, 0, false, pal);
        }
    } else if (has_hovered_target) {
        const D2D1_POINT_2F start_p{rcx, ring_area.bottom - 2.0f};
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(120, 232, 255, 0.34f), &br)) && br) {
            rt->DrawLine(start_p, hovered_target_pt, br, 6.0f);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(220, 250, 255, 0.94f), &br)) && br) {
            rt->DrawLine(start_p, hovered_target_pt, br, 2.0f);
            br->Release();
        }
    }

    // Optional Live Judgment Ring Overlay when spinning
    if (card_duel_.phase == card_game::DuelPhase::LiveRing) {
        const float lr = 76.0f;
        fill_radial_glow(rt, rcx, rcy, lr + 24, lr + 24, col_rgba(12, 8, 22, 0.92f), col_rgba(12, 8, 22, 0.0f));
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(240, 206, 110, 0.92f), &br)) && br) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rcx, rcy), lr, lr), br, 4.0f);
            br->Release();
        }
        auto deg_pt = [&](float deg, float rad) {
            const float a = (deg - 90.0f) * (kPi / 180.0f);
            return D2D1::Point2F(rcx + std::cos(a) * rad, rcy + std::sin(a) * rad);
        };
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(92, 214, 148, 0.90f), &br)) && br) {
            rt->DrawLine(deg_pt(205.0f, lr - 12), deg_pt(205.0f, lr + 10), br, 3.0f);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 82, 82, 0.98f), &br)) && br) {
            rt->DrawLine(deg_pt(270.0f, lr - 12), deg_pt(270.0f, lr + 10), br, 3.5f);
            rt->DrawLine(deg_pt(298.0f, lr - 12), deg_pt(298.0f, lr + 10), br, 3.5f);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 250, 232, 0.98f), &br)) && br) {
            rt->DrawLine(D2D1::Point2F(rcx, rcy), deg_pt(card_duel_.live_ring_angle, lr + 8), br, 3.0f);
            br->Release();
        }
        draw_button(rt, "duel_ring_strike", D2D1::RectF(rcx - 74, rcy + lr + 12, rcx + 74, rcy + lr + 44),
                    "STRIKE! [Space]", col_rgba(168, 42, 54, 0.96f), col_rgba(255, 220, 128, 1.0f),
                    col_rgba(255, 250, 236), true, [this]() {
                        card_duel_.trigger_live_ring_press();
                    });
    }

    // Floating Boss Arena Modifier Plaque (top-center of the 3D Obsidian Tabletop!)
    {
        const D2D1_RECT_F ar{rcx - 240.0f, ring_area.top + 6.0f, rcx + 240.0f, ring_area.top + 28.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(ar, 7, 7), col_rgba(24, 15, 36, 0.84f), col_rgba(14, 10, 24, 0.88f));
        ID2D1SolidColorBrush *abr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.55f), &abr)) && abr) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(ar, 7, 7), abr, 1.0f);
            abr->Release();
        }
        draw_text(rt, "ARENA: " + opp.arena_name + "  —  " + opp.arena_desc, fmt_pill_, ar,
                  col_rgba(255, 228, 152), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // Opening 1-Time Mulligan Overlay (click any opening cards to mark REDRAW, then Confirm!)
    if (card_duel_.phase == card_game::DuelPhase::Mulligan) {
        const float mw_m = 610.0f;
        const float mh_m = 278.0f;
        const D2D1_RECT_F mr{rcx - mw_m * 0.5f, rcy - mh_m * 0.5f, rcx + mw_m * 0.5f, rcy + mh_m * 0.5f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(mr, 14, 14),
                           col_rgba(24, 16, 38, 0.96f), col_rgba(12, 9, 22, 0.98f));
        ID2D1SolidColorBrush *mbr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &mbr)) && mbr) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(mr, 14, 14), mbr, 2.0f);
            mbr->Release();
        }
        draw_text(rt, "OPENING MULLIGAN  •  CLICK CARDS TO REDRAW", fmt_card_title_,
                  D2D1::RectF(mr.left + 16, mr.top + 12, mr.right - 16, mr.top + 34),
                  pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, "Replace high-cost bricks or keep your strongest early curve before Round 1 begins.", fmt_small_,
                  D2D1::RectF(mr.left + 16, mr.top + 34, mr.right - 16, mr.top + 52),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

        const auto &mhand = card_duel_.players[0].hand;
        const int mc = std::min<int>(static_cast<int>(mhand.size()), card_game::kStartingHandSize);
        const float cw_m = 122.0f, ch_m = 156.0f, gap_m = 14.0f;
        const float start_mx = rcx - (static_cast<float>(mc) * cw_m + static_cast<float>(std::max(0, mc - 1)) * gap_m) * 0.5f;
        for (int mi = 0; mi < mc; ++mi) {
            const auto *mdef = cards::find_card_def(mhand[static_cast<std::size_t>(mi)]);
            if (!mdef) continue;
            const bool marked = card_duel_.mulligan_marks[static_cast<std::size_t>(mi)];
            const float x = start_mx + static_cast<float>(mi) * (cw_m + gap_m);
            const D2D1_RECT_F cr{x, mr.top + 58.0f + (marked ? 6.0f : 0.0f),
                                 x + cw_m, mr.top + 58.0f + (marked ? 6.0f : 0.0f) + ch_m};
            const auto *oc = card_collection_.find_owned(mdef->id);
            const int fin = (oc && oc->unlocked()) ? oc->highest_finish_index() : 0;
            draw_collectible_card(rt, *mdef, oc, fin, cr, !marked, true, 0.0f, 0.0f, false, pal);

            // REDRAW / KEEP status strip across bottom of card
            const D2D1_RECT_F tag_r{cr.left + 8, cr.bottom - 24, cr.right - 8, cr.bottom - 4};
            if (SUCCEEDED(rt->CreateSolidColorBrush(marked ? col_rgba(182, 40, 56, 0.94f) : col_rgba(24, 68, 50, 0.90f), &mbr)) && mbr) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(tag_r, 5, 5), mbr);
                mbr->Release();
            }
            draw_text(rt, marked ? "REDRAW" : "KEEP", fmt_pill_, tag_r,
                      marked ? col_rgba(255, 224, 224) : col_rgba(164, 252, 206),
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            hits_.push_back({"mulligan_card_" + std::to_string(mi), cr, [this, mi]() {
                card_duel_.toggle_mulligan_mark(mi);
                audio_.play(SoundCue::Click);
            }, nullptr, false});
        }

        const int rc_n = card_duel_.mulligan_mark_count();
        const std::string cbtn = (rc_n > 0)
            ? ("Confirm & Redraw " + std::to_string(rc_n) + " Card(s) [Space]")
            : "Keep Opening Hand [Space]";
        draw_button(rt, "mulligan_confirm",
                    D2D1::RectF(rcx - 146.0f, mr.bottom - 46.0f, rcx + 146.0f, mr.bottom - 12.0f),
                    cbtn, with_a(pal.accent_crimson, 0.88f), pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                        card_duel_.confirm_mulligan();
                        audio_.play(SoundCue::PageTurn);
                    });
    }

    // Full-Arena Gothic Game Over / Victory / Draw Screen
    if (card_duel_.phase == card_game::DuelPhase::Finished) {
        const bool is_win = (card_duel_.winner == 0);
        const bool is_loss = (card_duel_.winner == 1);
        const D2D1_COLOR_F vcol = is_win ? col_rgba(250, 210, 96, 1.0f)
                                : (is_loss ? col_rgba(242, 78, 98, 1.0f) : col_rgba(198, 178, 255, 1.0f));
        const D2D1_COLOR_F veil_top = is_win ? col_rgba(24, 18, 10, 0.84f)
                                    : (is_loss ? col_rgba(28, 6, 12, 0.88f) : col_rgba(16, 14, 28, 0.86f));
        const D2D1_COLOR_F veil_bot = col_rgba(6, 4, 10, 0.94f);
        fill_hgrad_rounded(rt, D2D1::RoundedRect(ring_area, 12, 12), veil_top, veil_bot);
        fill_radial_glow(rt, rcx, rcy - 30.0f, 340.0f, 220.0f,
                         with_a(vcol, is_win ? 0.22f : 0.18f), col_rgba(0, 0, 0, 0.0f));

        const int p_seals = card_duel_.count_seals(0);
        const int o_seals = card_duel_.count_seals(1);

        const float bw_v = npc_card_pick_pending_ ? 760.0f : 590.0f;
        const float bh_v = npc_card_pick_pending_ ? 412.0f : (card_last_drop_id_.empty() ? 316.0f : 368.0f);
        const D2D1_RECT_F vr{rcx - bw_v * 0.5f, rcy - bh_v * 0.5f, rcx + bw_v * 0.5f, rcy + bh_v * 0.5f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(vr, 16, 16),
                           is_loss ? col_rgba(36, 14, 22, 0.98f) : col_rgba(28, 20, 44, 0.98f),
                           col_rgba(10, 7, 18, 0.99f));
        ID2D1SolidColorBrush *vbr = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(vcol, &vbr)) && vbr) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(vr, 16, 16), vbr, 2.4f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vr.left + 6, vr.top + 6, vr.right - 6, vr.bottom - 6), 11, 11), vbr, 0.8f);
            vbr->Release();
        }

        const std::string hero_title = is_win ? "VICTORY" : (is_loss ? "GAME OVER" : "DRAW");
        const std::string sub_title = is_win ? "JUDGMENT RING TRIUMPH"
                                    : (is_loss ? "SANITY SHATTERED — DEFEAT" : "ALTAR DEADLOCK — STALEMATE");
        draw_text(rt, hero_title, fmt_hero_,
                  D2D1::RectF(vr.left + 20, vr.top + 16, vr.right - 20, vr.top + 62),
                  vcol, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, sub_title, fmt_h2_,
                  D2D1::RectF(vr.left + 20, vr.top + 62, vr.right - 20, vr.top + 86),
                  col_rgba(246, 238, 224), DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, card_duel_.win_reason, fmt_small_,
                  D2D1::RectF(vr.left + 20, vr.top + 88, vr.right - 20, vr.top + 106),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Scoreboard Strip: Final Sanity, Seals Controlled, Turns & Career Record
        const D2D1_RECT_F sb_r{vr.left + 24.0f, vr.top + 114.0f, vr.right - 24.0f, vr.top + 174.0f};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(sb_r, 10, 10),
                           col_rgba(18, 13, 30, 0.94f), col_rgba(12, 9, 22, 0.96f));
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(vcol, 0.45f), &vbr)) && vbr) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sb_r, 10, 10), vbr, 1.0f);
            vbr->Release();
        }
        const float col_w = (sb_r.right - sb_r.left) / 3.0f;
        draw_text(rt, "FINAL SANITY", fmt_pill_,
                  D2D1::RectF(sb_r.left + 6, sb_r.top + 8, sb_r.left + col_w - 6, sb_r.top + 24),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, "YOU " + std::to_string(card_duel_.players[0].sanity) + "  vs  " +
                      std::to_string(card_duel_.players[1].sanity) + " FOE",
                  fmt_card_stat_,
                  D2D1::RectF(sb_r.left + 6, sb_r.top + 28, sb_r.left + col_w - 6, sb_r.top + 52),
                  col_rgba(255, 244, 214), DWRITE_TEXT_ALIGNMENT_CENTER);

        draw_text(rt, "SEALS CONTROLLED", fmt_pill_,
                  D2D1::RectF(sb_r.left + col_w + 6, sb_r.top + 8, sb_r.left + col_w * 2.0f - 6, sb_r.top + 24),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, std::to_string(p_seals) + " / 5  vs  " + std::to_string(o_seals) + " / 5",
                  fmt_card_stat_,
                  D2D1::RectF(sb_r.left + col_w + 6, sb_r.top + 28, sb_r.left + col_w * 2.0f - 6, sb_r.top + 52),
                  vcol, DWRITE_TEXT_ALIGNMENT_CENTER);

        draw_text(rt, "ROUNDS  •  RECORD", fmt_pill_,
                  D2D1::RectF(sb_r.left + col_w * 2.0f + 6, sb_r.top + 8, sb_r.right - 6, sb_r.top + 24),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(rt, "R" + std::to_string(card_duel_.round_num) + "  •  " +
                      std::to_string(card_collection_.duel_wins) + "W-" + std::to_string(card_collection_.duel_losses) + "L",
                  fmt_card_stat_,
                  D2D1::RectF(sb_r.left + col_w * 2.0f + 6, sb_r.top + 28, sb_r.right - 6, sb_r.top + 52),
                  col_rgba(218, 224, 246), DWRITE_TEXT_ALIGNMENT_CENTER);

        // Reward / Wager Result Panel (or Triple Triad CPU Hand Card Picker on Card Bet Victory!)
        if (npc_card_pick_pending_ && !card_duel_.initial_hand[1].empty()) {
            draw_text(rt, "CHOOSE 1 CARD TO CLAIM FROM OPPONENT'S HAND (Click or D-Pad + A/Cross):", fmt_body_,
                      D2D1::RectF(vr.left + 20, sb_r.bottom + 8, vr.right - 20, sb_r.bottom + 30),
                      col_rgba(255, 226, 134), DWRITE_TEXT_ALIGNMENT_CENTER);
            const auto &chand = card_duel_.initial_hand[1];
            const int cn = static_cast<int>(chand.size());
            const float cw_c = 92.0f, ch_c = 128.0f, cgap = 8.0f;
            const float total_cw = cn * cw_c + std::max(0, cn - 1) * cgap;
            float ccx = rcx - total_cw * 0.5f;
            const float ccy = sb_r.bottom + 36.0f;
            for (int ci = 0; ci < cn; ++ci) {
                const auto *cdef = cards::find_card_def(chand[static_cast<std::size_t>(ci)]);
                if (!cdef) { ccx += cw_c + cgap; continue; }
                const std::string cid_btn = "duel_claim_cpu_card_" + std::to_string(ci);
                const bool chov = (hovered_id_ == cid_btn) || (gamepad_nav_active_ && duel_gp_claim_idx_ == ci);
                const float clift = chov ? -8.0f : 0.0f;
                const D2D1_RECT_F dcr{ccx, ccy + clift, ccx + cw_c, ccy + ch_c + clift};
                const auto *owned_c = card_collection_.find_owned(cdef->id);
                draw_collectible_card(rt, *cdef, owned_c, 0, dcr, true, chov, 0.0f, 0.0f, false, pal);
                if (chov) {
                    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 224, 118, 0.98f), &vbr)) && vbr) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(dcr, 8, 8), vbr, 2.6f);
                        vbr->Release();
                    }
                }
                if (owned_c && owned_c->unlocked()) {
                    draw_text(rt, "OWNED", fmt_pill_,
                              D2D1::RectF(dcr.left, dcr.bottom + 2, dcr.right, dcr.bottom + 16),
                              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    draw_text(rt, "NEW!", fmt_pill_,
                              D2D1::RectF(dcr.left, dcr.bottom + 2, dcr.right, dcr.bottom + 16),
                              col_rgba(124, 248, 176), DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                hits_.push_back({cid_btn, dcr, [this, card_id = cdef->id]() {
                    const auto *npc = card_game::find_npc_challenger(npc_duel_id_);
                    const std::string src = "Card Bet vs " + (npc ? npc->name : std::string("NPC"));
                    const auto drop = card_collection_.grant_card(card_id, cards::CardFinish::Standard, src);
                    const auto *dd = cards::find_card_def(drop.card_id);
                    npc_claimed_card_id_ = drop.card_id;
                    card_last_drop_id_ = drop.card_id;
                    card_last_drop_finish_ = static_cast<int>(drop.finish);
                    npc_card_pick_pending_ = false;
                    card_last_reward_msg_ = std::string("CLAIMED [") + cards::rarity_name(drop.rarity) + "] " +
                                            (dd ? dd->name : drop.card_id) + " from " + (npc ? npc->name : "Opponent") + "'s hand!";
                    if (!npc_duel_result_file_.empty()) {
                        std::ofstream rf(npc_duel_result_file_, std::ios::binary | std::ios::app);
                        if (rf.is_open()) rf << "claimed_card=" << drop.card_id << "\n";
                    }
                    audio_.play(SoundCue::CardFuse);
                    show_toast(card_last_reward_msg_);
                }, nullptr});
                ccx += cw_c + cgap;
            }
        } else if (!card_last_drop_id_.empty()) {
            if (const auto *ddef = cards::find_card_def(card_last_drop_id_)) {
                const D2D1_RECT_F dcr{vr.left + 32.0f, sb_r.bottom + 12.0f, vr.left + 114.0f, sb_r.bottom + 126.0f};
                draw_collectible_card(rt, *ddef, card_collection_.find_owned(ddef->id), card_last_drop_finish_,
                                      dcr, true, true, 0.0f, 0.0f, false, pal);
                if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                const std::string hdr_lbl = is_loss ? "CARD FORFEITED TO OPPONENT:\n" : "CARD CLAIMED!\n";
                draw_text(rt, hdr_lbl + card_last_reward_msg_, fmt_body_,
                          D2D1::RectF(dcr.right + 16.0f, sb_r.bottom + 18.0f, vr.right - 24.0f, sb_r.bottom + 118.0f),
                          is_loss ? col_rgba(255, 168, 178) : col_rgba(255, 240, 194),
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        } else {
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, card_last_reward_msg_, fmt_body_,
                      D2D1::RectF(vr.left + 26, sb_r.bottom + 12, vr.right - 26, vr.bottom - 58),
                      col_rgba(244, 236, 226), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
            if (fmt_body_) fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }

        const float by_v = vr.bottom - 48.0f;
        if (npc_duel_mode_) {
            if (!npc_card_pick_pending_) {
                draw_button(rt, "duel_banner_return_game",
                            D2D1::RectF(vr.left + 120.0f, by_v, vr.right - 120.0f, by_v + 36.0f),
                            "Return to Game  [A / Cross]",
                            with_a(pal.accent_crimson, 0.90f), pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                                audio_.stop_sfx();
                                if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                            });
            }
        } else {
            const bool has_next_opp = (is_win && card_duel_opp_idx_ + 1 < opp_cnt);
            const float btn_gap = 10.0f;
            const float inner_w = (vr.right - 24.0f) - (vr.left + 24.0f);
            const int n_btns = has_next_opp ? 3 : 2;
            const float btn_w = (inner_w - btn_gap * static_cast<float>(n_btns - 1)) / static_cast<float>(n_btns);
            float bx = vr.left + 24.0f;

            draw_button(rt, "duel_banner_rematch",
                        D2D1::RectF(bx, by_v, bx + btn_w, by_v + 36.0f),
                        "Rematch", with_a(pal.accent_crimson, 0.88f), pal.border_hi, col_rgba(255, 250, 236), true, [this]() {
                            audio_.stop_sfx();
                            card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                             card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                            card_duel_selected_hand_ = -1;
                            card_last_drop_id_.clear();
                            card_last_reward_msg_.clear();
                            sync_card_music(false);
                        });
            bx += btn_w + btn_gap;

            if (has_next_opp) {
                draw_button(rt, "duel_banner_next",
                            D2D1::RectF(bx, by_v, bx + btn_w, by_v + 36.0f),
                            "Next: " + opps[static_cast<std::size_t>(card_duel_opp_idx_ + 1)].name + " >",
                            col_rgba(52, 34, 72, 0.96f), pal.border_hi, col_rgba(255, 240, 190), false, [this]() {
                                audio_.stop_sfx();
                                ++card_duel_opp_idx_;
                                card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                                 card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                                card_duel_selected_hand_ = -1;
                                card_last_drop_id_.clear();
                                card_last_reward_msg_.clear();
                                sync_card_music(false);
                            });
                bx += btn_w + btn_gap;
            }

            draw_button(rt, "duel_banner_binder",
                        D2D1::RectF(bx, by_v, bx + btn_w, by_v + 36.0f),
                        "Card Binder", col_rgba(28, 22, 44, 0.94f), pal.border, pal.text, false, [this]() {
                            audio_.stop_sfx();
                            card_view_mode_ = 0;
                            sync_card_music(false);
                        });
        }
    }

    rt->PopAxisAlignedClip();

    // Bottom Strip: Left = Player Sanity / Soul Energy Orbs / Channel | Center = Fanned Tarot Hand | Right = Sweep Judgment Ring
    fill_hgrad_rounded(rt, D2D1::RoundedRect(bottom_area, 10.0f, 10.0f),
                       col_rgba(16, 12, 26, 0.95f), col_rgba(10, 8, 18, 0.98f));
    const float left_hud_w = 242.0f;
    const float right_hud_w = 224.0f;
    const D2D1_RECT_F hand_area{bottom_area.left + left_hud_w + 8.0f, bottom_area.top + 4.0f,
                                bottom_area.right - right_hud_w - 8.0f, bottom_area.bottom - 4.0f};

    // Left Bottom HUD: Your Sanity Bar + Soul Energy Orbs + Channel Button
    {
        float ly = bottom_area.top + 8.0f;
        const float lx = bottom_area.left + 12.0f;
        const float lw = left_hud_w - 18.0f;
        const bool pb = card_duel_.players[0].is_berserk();
        draw_text(rt, pb ? "YOU [BERSERK +1P]" : "YOU (HARMONIXER)", fmt_small_,
                  D2D1::RectF(lx, ly, lx + lw - 54, ly + 16), pb ? col_rgba(255, 190, 88) : col_rgba(110, 238, 174));
        draw_text(rt, std::to_string(card_duel_.players[0].sanity) + "/20 SP", fmt_pill_,
                  D2D1::RectF(lx + lw - 56, ly, lx + lw, ly + 16), pal.text, DWRITE_TEXT_ALIGNMENT_TRAILING);
        ly += 18.0f;

        const D2D1_RECT_F pbar{lx, ly, lx + lw, ly + 9.0f};
        const float pfrac = std::clamp(static_cast<float>(card_duel_.players[0].sanity) / 20.0f, 0.0f, 1.0f);
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(10, 8, 16, 0.96f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pbar, 4, 4), br);
            br->Release();
        }
        if (pfrac > 0.0f && SUCCEEDED(rt->CreateSolidColorBrush(pb ? col_rgba(255, 148, 56, 0.96f) : col_rgba(88, 224, 156, 0.95f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(pbar.left, pbar.top, pbar.left + (pbar.right - pbar.left) * pfrac, pbar.bottom), 4, 4), br);
            br->Release();
        }
        ly += 16.0f;

        draw_text(rt, "Soul:", fmt_pill_, D2D1::RectF(lx, ly, lx + 42, ly + 18), col_rgba(160, 224, 255));
        ID2D1SolidColorBrush *on_br = nullptr, *off_br = nullptr;
        rt->CreateSolidColorBrush(col_rgba(102, 208, 255, 0.96f), &on_br);
        rt->CreateSolidColorBrush(col_rgba(44, 52, 74, 0.72f), &off_br);
        for (int e = 0; e < card_game::kMaxSoulEnergy; ++e) {
            const D2D1_POINT_2F ep{lx + 52.0f + static_cast<float>(e) * 20.0f, ly + 9.0f};
            if (e < card_duel_.players[0].soul_energy && on_br) {
                rt->FillEllipse(D2D1::Ellipse(ep, 6.5f, 6.5f), on_br);
            } else if (off_br) {
                rt->FillEllipse(D2D1::Ellipse(ep, 5.2f, 5.2f), off_br);
            }
        }
        if (on_br) on_br->Release();
        if (off_br) off_br->Release();
        ly += 24.0f;

        const bool can_chan = (card_duel_selected_hand_ >= 0 &&
                               card_duel_.can_channel_card(0, card_duel_selected_hand_));
        draw_button(rt, "duel_channel_btn", D2D1::RectF(lx, ly, lx + lw, ly + 28.0f),
                    can_chan ? "Channel Card (+1 Soul, +1 SP)"
                             : (card_duel_.players[0].channeled_this_round ? "Channeled This Round" : "Select Card -> Channel (+1)"),
                    can_chan ? col_rgba(26, 46, 72, 0.94f) : col_rgba(18, 16, 26, 0.65f),
                    can_chan ? col_rgba(110, 210, 255, 0.92f) : with_a(pal.border, 0.35f),
                    can_chan ? col_rgba(216, 244, 255) : pal.text_dim, false, [this]() {
                        if (card_duel_.channel_card(0, card_duel_selected_hand_)) {
                            audio_.play(SoundCue::Click);
                            card_duel_selected_hand_ = -1;
                        }
                    });
        draw_text(rt, "Altar Seals Held: " + std::to_string(card_duel_.count_seals(0)) + "/5", fmt_pill_,
                  D2D1::RectF(lx, ly + 31.0f, lx + lw, bottom_area.bottom - 4.0f),
                  pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Center Bottom: Fanned Curved Hand of Real Collectible Tarot Cards!
    const auto &hand = card_duel_.players[0].hand;
    if (hand.empty()) {
        draw_text(rt, "Hand Empty — Click 'Sweep Judgment Ring' to resolve clashes and draw next round.",
                  fmt_body_, hand_area, pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        const int hc = static_cast<int>(hand.size());
        const float cw = std::min(104.0f, ((hand_area.right - hand_area.left) - 12.0f - 8.0f * std::max(0, hc - 1)) /
                                          static_cast<float>(hc));
        const float ch = (hand_area.bottom - hand_area.top) - 4.0f;
        const float total_hw = static_cast<float>(hc) * cw + static_cast<float>(hc - 1) * 8.0f;
        float hx = (hand_area.left + hand_area.right - total_hw) * 0.5f;
        for (int i = 0; i < hc; ++i) {
            const cards::CardDef *def = cards::find_card_def(hand[static_cast<std::size_t>(i)]);
            if (!def) continue;
            const std::string h_id = "duel_hand_" + std::to_string(i);
            const bool sel = (card_duel_selected_hand_ == i);
            const bool hov = (hovered_id_ == h_id);
            if (hov) {
                zoom_card_id = def->id;
                zoom_node_idx = -1;
                zoom_player_idx = 0;
                zoom_on_left = (hx + cw * 0.5f > rcx);
            }
            const float norm = (hc > 1) ? (static_cast<float>(i) / static_cast<float>(hc - 1) * 2.0f - 1.0f) : 0.0f;
            const float arc_drop = norm * norm * 6.0f;
            const float lift = sel ? -20.0f : (hov ? -12.0f : 0.0f);
            const D2D1_RECT_F hr{hx, hand_area.top + 2.0f + arc_drop + lift,
                                 hx + cw, hand_area.top + 2.0f + arc_drop + lift + ch};

            const cards::OwnedCard *oc = card_collection_.find_owned(def->id);
            const int fin = (oc && oc->unlocked()) ? oc->highest_finish_index() : 0;
            draw_collectible_card(rt, *def, oc, fin, hr, hov || sel, true, 0.0f, 0.0f, false, pal);

            if (sel) {
                ID2D1SolidColorBrush *br = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(120, 236, 255, 0.98f), &br)) && br) {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(hr, 8.0f, 8.0f), br, 2.6f);
                    br->Release();
                }
            }
            hits_.push_back({h_id, hr, [this, i]() {
                if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
                    card_duel_selected_hand_ = (card_duel_selected_hand_ == i) ? -1 : i;
                }
            }, nullptr, false});
            hx += cw + 8.0f;
        }
    }

    // Right Bottom HUD: Primary Sweep / Rematch Button + Hover Tip
    {
        const float rx_b = bottom_area.right - right_hud_w + 4.0f;
        const float rw_b = right_hud_w - 16.0f;
        if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
            draw_button(rt, "duel_sweep_btn",
                        D2D1::RectF(rx_b, bottom_area.top + 14.0f, rx_b + rw_b, bottom_area.top + 68.0f),
                        "SWEEP RING [Space]",
                        with_a(pal.accent_crimson, 0.86f), pal.border_hi, col_rgba(255, 248, 232), true, [this]() {
                            card_duel_selected_hand_ = -1;
                            card_duel_.end_player_deploy();
                        });
        } else if (card_duel_.phase == card_game::DuelPhase::Finished) {
            draw_button(rt, "duel_rematch_btn",
                        D2D1::RectF(rx_b, bottom_area.top + 14.0f, rx_b + rw_b, bottom_area.top + 68.0f),
                        "REMATCH",
                        col_rgba(48, 28, 68, 0.95f), pal.border_hi, pal.accent, true, [this]() {
                            card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                             card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                            card_duel_selected_hand_ = -1;
                        });
        } else {
            draw_text(rt, card_duel_.phase == card_game::DuelPhase::LiveRing ? "PRESS SPACE!" : "SWEEPING...",
                      fmt_card_title_, D2D1::RectF(rx_b, bottom_area.top + 14.0f, rx_b + rw_b, bottom_area.top + 68.0f),
                      pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        draw_text(rt, card_duel_.phase == card_game::DuelPhase::Finished
                      ? card_duel_.win_reason
                      : "Hover any Pillar or Hand card for MTG-style Full Zoom & Power Breakdown.",
                  fmt_small_, D2D1::RectF(rx_b, bottom_area.top + 74.0f, rx_b + rw_b, bottom_area.bottom - 6.0f),
                  pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    // 7. Floating MTG-Arena Style Large Card Zoom Overlay on Hover!
    if (!zoom_card_id.empty()) {
        if (const cards::CardDef *zdef = cards::find_card_def(zoom_card_id)) {
            const float zw = 228.0f;
            const float z_card_h = 310.0f;
            const float z_info_h = 104.0f;
            const float zx = zoom_on_left ? (ring_area.left + 14.0f) : (ring_area.right - zw - 14.0f);
            const float zy = std::max(ring_area.top + 8.0f,
                                      (ring_area.top + ring_area.bottom - (z_card_h + z_info_h)) * 0.5f);
            const D2D1_RECT_F z_bg{zx - 8.0f, zy - 8.0f, zx + zw + 8.0f, zy + z_card_h + z_info_h + 8.0f};
            fill_hgrad_rounded(rt, D2D1::RoundedRect(z_bg, 12.0f, 12.0f),
                               col_rgba(14, 10, 24, 0.96f), col_rgba(8, 6, 16, 0.98f));
            ID2D1SolidColorBrush *br = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &br)) && br) {
                rt->DrawRoundedRectangle(D2D1::RoundedRect(z_bg, 12.0f, 12.0f), br, 1.6f);
                br->Release();
            }

            const cards::OwnedCard *zoc = (zoom_player_idx == 0) ? card_collection_.find_owned(zdef->id) : nullptr;
            const int zfin = (zoc && zoc->unlocked()) ? zoc->highest_finish_index() : 0;
            draw_collectible_card(rt, *zdef, zoc, zfin, D2D1::RectF(zx, zy, zx + zw, zy + z_card_h),
                                  true, true, 0.0f, 0.0f, false, pal);

            float iy = zy + z_card_h + 6.0f;
            draw_text(rt, std::string(cards::element_name(zdef->element)) + " • " + cards::ability_name(zdef->ability),
                      fmt_pill_, D2D1::RectF(zx, iy, zx + zw, iy + 16.0f), pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
            iy += 17.0f;
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            draw_text(rt, cards::ability_description(zdef->ability), fmt_small_,
                      D2D1::RectF(zx + 4, iy, zx + zw - 4, iy + 40.0f),
                      col_rgba(224, 220, 214), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
            if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            iy += 42.0f;

            // Live Power Breakdown when hovering a card standing on an Altar Pillar!
            if (zoom_node_idx >= 0 && zoom_player_idx >= 0) {
                const auto pb = card_duel_.effective_power_breakdown(zoom_node_idx, zoom_player_idx);
                std::string bd = "Power: Base " + std::to_string(pb.base);
                if (pb.fusion != 0) bd += " + Fuse " + std::to_string(pb.fusion);
                if (pb.harmony != 0) bd += " + Harm " + std::to_string(pb.harmony);
                if (pb.elem_adv != 0) bd += " + Elem 1";
                if (pb.covenant != 0) bd += " + Cov " + std::to_string(pb.covenant);
                if (pb.berserk != 0) bd += " + Bsk 1";
                if (pb.round_buff != 0) bd += (pb.round_buff > 0 ? (" + Buff " + std::to_string(pb.round_buff))
                                                                 : (" " + std::to_string(pb.round_buff)));
                bd += " = " + std::to_string(pb.total);
                if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                draw_text(rt, bd, fmt_small_, D2D1::RectF(zx + 4, iy, zx + zw - 4, iy + 36.0f),
                          col_rgba(140, 248, 196), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            } else {
                draw_text(rt, "Cost: " + std::to_string(zdef->cost) + " Soul  •  Base Power: " + std::to_string(zdef->power),
                          fmt_small_, D2D1::RectF(zx + 4, iy + 6, zx + zw - 4, iy + 30.0f),
                          col_rgba(248, 224, 150), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }
}

void LauncherApp::render_card_inspector(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (card_inspect_id_.empty()) return;
    const cards::CardDef *def = cards::find_card_def(card_inspect_id_);
    if (!def) {
        card_inspect_id_.clear();
        return;
    }
    const cards::OwnedCard *oc = card_collection_.find_owned(def->id);
    card_inspect_finish_ = std::clamp(card_inspect_finish_, 0, cards::kFinishCount - 1);
    const cards::CardFinish sel_fin = static_cast<cards::CardFinish>(card_inspect_finish_);

    // Dimmed full-screen modal backdrop
    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(5, 4, 10, 0.88f), &br)) && br) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
        br->Release();
    }

    const float mw = std::min(980.0f, w - 64.0f);
    const float mh = std::min(620.0f, h - 64.0f);
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 14.0f, 14.0f);
    fill_hgrad_rounded(rt, mrr, col_rgba(24, 17, 36, 0.98f), col_rgba(14, 11, 22, 0.98f));
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &br)) && br) {
        rt->DrawRoundedRectangle(mrr, br, 1.5f);
        br->Release();
    }

    hits_.clear();
    hits_.push_back({"card_insp_bg", D2D1::RectF(0, 0, w, h), [this]() {
        card_inspect_id_.clear();
    }, nullptr, false});
    hits_.push_back({"card_insp_modal", modal, []() {}, nullptr, false});

    // Left: Large interactive Tarot Card with mouse-tilt Foil shimmer
    const float card_w = 316.0f;
    const float card_h = std::min(506.0f, mh - 86.0f);
    const D2D1_RECT_F card_r{modal.left + 32.0f, modal.top + 32.0f, modal.left + 32.0f + card_w, modal.top + 32.0f + card_h};
    const float ccx = (card_r.left + card_r.right) * 0.5f;
    const float ccy = (card_r.top + card_r.bottom) * 0.5f;
    const float tilt_x = std::clamp((mouse_pt_.x - ccx) / (card_w * 0.65f), -1.0f, 1.0f);
    const float tilt_y = std::clamp((mouse_pt_.y - ccy) / (card_h * 0.65f), -1.0f, 1.0f);

    draw_collectible_card(rt, *def, oc, card_inspect_finish_, card_r, true, true,
                          tilt_x, tilt_y, card_inspect_flipped_, pal);
    hits_.push_back({"card_insp_flip_card", card_r, [this]() {
        card_inspect_flipped_ = !card_inspect_flipped_;
    }, nullptr, false});

    draw_button(rt, "card_insp_flip_btn",
                D2D1::RectF(card_r.left, card_r.bottom + 12.0f, card_r.left + 150.0f, card_r.bottom + 42.0f),
                card_inspect_flipped_ ? "Show Portrait" : "Flip for Lore",
                col_rgba(32, 22, 46, 0.92f), pal.border, pal.accent, false, [this]() {
                    card_inspect_flipped_ = !card_inspect_flipped_;
                });
    const std::string cycle_txt = (sel_fin == cards::CardFinish::Animated)
        ? ("Flourish every " + std::to_string(static_cast<int>(def->anim_interval_sec)) + "s")
        : "Move mouse to tilt Foil";
    draw_text(rt, cycle_txt, fmt_small_,
              D2D1::RectF(card_r.left + 156.0f, card_r.bottom + 12.0f, card_r.right, card_r.bottom + 42.0f),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Right panel: Fixed Rarity, Judgment Ring Duel Stats, Obtain Hint, 3 Cosmetic Finishes, Dismantle / Craft
    const float rx = card_r.right + 30.0f;
    const float rw = modal.right - 28.0f - rx;
    float ry = modal.top + 26.0f;

    draw_button(rt, "card_insp_close", D2D1::RectF(modal.right - 108.0f, ry, modal.right - 24.0f, ry + 30.0f),
                "Close [ESC]", col_rgba(40, 20, 30, 0.90f), pal.border, pal.text, false, [this]() {
                    card_inspect_id_.clear();
                });

    draw_text(rt, def->arcana + "  •  FIXED RARITY: " + cards::rarity_name(def->rarity), fmt_small_,
              D2D1::RectF(rx, ry, rx + rw - 116.0f, ry + 18.0f), pal.accent);
    ry += 18.0f;
    draw_text(rt, def->name, fmt_h1_, D2D1::RectF(rx, ry, rx + rw - 116.0f, ry + 32.0f), pal.text);
    ry += 32.0f;
    draw_text(rt, std::string(cards::series_game_name(def->game)) + "  •  " +
                  cards::category_name(def->category) + (def->is_boss ? " (★ Boss)" : "") +
                  "  •  " + def->subtitle, fmt_body_,
              D2D1::RectF(rx, ry, rx + rw, ry + 22.0f), pal.text_dim);
    ry += 28.0f;

    // Judgment Ring Duel Stats Box
    const D2D1_RECT_F stat_box{rx, ry, rx + rw, ry + 66.0f};
    fill_hgrad_rounded(rt, D2D1::RoundedRect(stat_box, 8.0f, 8.0f),
                       col_rgba(28, 20, 42, 0.92f), col_rgba(18, 14, 28, 0.94f));
    draw_text(rt, "JUDGMENT RING DUEL:  Cost " + std::to_string(def->cost) + " Soul  •  Power " +
                  std::to_string(def->power) + "  •  Element: " + cards::element_name(def->element) +
                  "  •  Ability: " + cards::ability_name(def->ability),
              fmt_pill_, D2D1::RectF(stat_box.left + 10, stat_box.top + 8, stat_box.right - 10, stat_box.top + 26),
              col_rgba(255, 226, 150));
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    draw_text(rt, cards::ability_description(def->ability), fmt_small_,
              D2D1::RectF(stat_box.left + 10, stat_box.top + 28, stat_box.right - 10, stat_box.bottom - 6),
              col_rgba(226, 222, 214), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ry += 76.0f;

    // How to Obtain + Lore
    draw_text(rt, "Obtain: " + def->obtain_hint, fmt_small_,
              D2D1::RectF(rx, ry, rx + rw, ry + 20.0f), col_rgba(148, 224, 184));
    ry += 22.0f;
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    draw_text(rt, def->lore, fmt_small_, D2D1::RectF(rx, ry, rx + rw, ry + 56.0f),
              col_rgba(222, 218, 210), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ry += 64.0f;

    // 3 Cosmetic Finishes (Standard / Foil / Animated)
    draw_text(rt, "COSMETIC FINISHES (FIXED " + std::string(cards::rarity_name(def->rarity)) + " RARITY)", fmt_pill_,
              D2D1::RectF(rx, ry, rx + rw, ry + 18.0f), pal.accent);
    ry += 24.0f;

    const float vbw = (rw - 16.0f) / 3.0f;
    const std::uint32_t rrgb = cards::rarity_color_rgb(def->rarity);
    const D2D1_COLOR_F rc = D2D1::ColorF(((rrgb >> 16) & 255u) / 255.0f,
                                         ((rrgb >> 8) & 255u) / 255.0f,
                                         (rrgb & 255u) / 255.0f, 1.0f);
    for (int fi = 0; fi < cards::kFinishCount; ++fi) {
        const float vx = rx + static_cast<float>(fi) * (vbw + 8.0f);
        const D2D1_RECT_F vr{vx, ry, vx + vbw, ry + 42.0f};
        const int cnt = oc ? oc->counts[static_cast<std::size_t>(fi)] : 0;
        const bool sel = (card_inspect_finish_ == fi);
        const std::string lbl = std::string(cards::finish_name(fi)) + "  (" + std::to_string(cnt) + ")";
        draw_button(rt, "card_fin_" + std::to_string(fi), vr, lbl,
                    sel ? with_a(rc, 0.28f) : (cnt > 0 ? col_rgba(28, 22, 42, 0.90f) : col_rgba(16, 13, 24, 0.65f)),
                    sel ? rc : with_a(rc, cnt > 0 ? 0.60f : 0.25f),
                    cnt > 0 || sel ? rc : pal.text_dim, false, [this, fi]() {
                        card_inspect_finish_ = fi;
                    });
    }
    ry += 58.0f;

    // Unique Card Ownership Status (No Duplicates / No Dismantling)
    const bool owns_any = (oc && oc->unlocked());
    draw_text(rt, owns_any ? ("UNIQUE CARD  •  OWNED (" + cards::card_tier_label(def->rarity, oc->best_finish()) + ")")
                           : "UNIQUE CARD  •  NOT YET DISCOVERED (Earn via RPG Story, Trophies & NPC Card Bets)",
              fmt_body_, D2D1::RectF(rx, ry, rx + rw, ry + 26.0f),
              owns_any ? col_rgba(248, 224, 150) : pal.text_dim);
    ry += 38.0f;

    // 1-Click Add to 20-Card Deck directly from Card Inspector!
    int in_deck = 0;
    for (const auto &cid : card_collection_.active_deck) {
        if (cid == def->id) ++in_deck;
    }
    const bool can_add_deck = owns_any && (in_deck < 1) &&
                              (static_cast<int>(card_collection_.active_deck.size()) < card_game::kDeckSize);
    draw_button(rt, "card_insp_add_deck", D2D1::RectF(rx, ry, rx + rw, ry + 34.0f),
                owns_any ? (in_deck > 0 ? ("In 20-Card Deck (1/1  •  Total " +
                                           std::to_string(card_collection_.active_deck.size()) + "/20)")
                                        : ("+ Add to 20-Card Deck (Unique 0/1  •  Total " +
                                           std::to_string(card_collection_.active_deck.size()) + "/20)"))
                         : "Collect this card in-game or via Duel Rewards to add to your 20-Card Deck",
                can_add_deck ? col_rgba(26, 48, 42, 0.94f) : col_rgba(20, 16, 28, 0.62f),
                can_add_deck ? col_rgba(98, 228, 168, 0.90f) : with_a(pal.border, 0.32f),
                can_add_deck ? col_rgba(206, 252, 228) : pal.text_dim, false, [this, def, can_add_deck]() {
                    if (!can_add_deck) return;
                    card_collection_.active_deck.push_back(def->id);
                    const auto v = card_game::validate_deck(card_collection_.active_deck, &card_collection_);
                    if (!v.valid && v.error.find("needs exactly") == std::string::npos) {
                        card_collection_.active_deck.pop_back();
                        show_toast(v.error);
                    } else {
                        card_collection_.save();
                        show_toast("Added " + def->name + " to your 20-Card Deck (" +
                                   std::to_string(card_collection_.active_deck.size()) + "/20)!");
                    }
                });
}

void LauncherApp::render_card_rules_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!card_rules_open_) return;

    ID2D1SolidColorBrush *br = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(5, 4, 10, 0.90f), &br)) && br) {
        rt->FillRectangle(D2D1::RectF(0, 0, w, h), br);
        br->Release();
    }

    const float mw = std::min(960.0f, w - 56.0f);
    const float mh = std::min(600.0f, h - 56.0f);
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const D2D1_RECT_F modal{mx, my, mx + mw, my + mh};
    const D2D1_ROUNDED_RECT mrr = D2D1::RoundedRect(modal, 14.0f, 14.0f);
    fill_hgrad_rounded(rt, mrr, col_rgba(26, 18, 38, 0.99f), col_rgba(13, 10, 22, 0.99f));
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border_hi, &br)) && br) {
        rt->DrawRoundedRectangle(mrr, br, 1.8f);
        br->Release();
    }

    auto dismiss = [this]() {
        card_rules_open_ = false;
        if (!card_collection_.duel_rules_seen) {
            card_collection_.duel_rules_seen = true;
            card_collection_.save();
        }
    };

    hits_.clear();
    hits_.push_back({"rules_bg", D2D1::RectF(0, 0, w, h), dismiss, nullptr, false});
    hits_.push_back({"rules_modal", modal, []() {}, nullptr, false});

    // Header
    draw_text(rt, "JUDGMENT RING DUEL  •  GRIMOIRE OF RULES", fmt_h1_,
              D2D1::RectF(modal.left + 26, modal.top + 18, modal.right - 26, modal.top + 50),
              pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_text(rt, "An original Shadow Hearts: Nocturne tactical card game — Master the 5-Node Ring, Combo Chains & Harmonixer Fusion!",
              fmt_small_, D2D1::RectF(modal.left + 26, modal.top + 50, modal.right - 26, modal.top + 68),
              pal.text_dim, DWRITE_TEXT_ALIGNMENT_CENTER);

    // 6 Illustrated Rule Cards (2 columns x 3 rows)
    struct RulePanel { const char *badge; const char *title; const char *body; D2D1_COLOR_F accent; };
    const RulePanel panels[6] = {
        {"1. THE 5-NODE ALTAR RING", "Clockwise Sweep & Initiative",
         "Deploy cards onto any of the 5 Stone Pillars using Soul Energy (grows 1->6 per round). Odd rounds: Foe deploys first so you counter-deploy. Even rounds: You lead! Press SPACE to sweep the Golden Judgment Blade clockwise (Altar 1->2->3->4->5).",
         col_rgba(248, 206, 98, 0.95f)},
        {"2. JUDGMENT COMBO CHAINS", "Snowball Clockwise Momentum",
         "Winning consecutive Altars clockwise builds a live CHAIN (x2..x5). Every chained win grants +1 Chain Power to the next clockwise Pillar AND deals +1 bonus Sanity damage! Block Altar 2 to shatter your opponent's combo.",
         col_rgba(255, 168, 86, 0.95f)},
        {"3. HARMONIXER FUSION", "Evolve Cards on the Pillar",
         "Play a strictly higher-cost card directly onto your own card on a Pillar to FUSE! Its Soul Cost is discounted by the sacrificed card's cost (min 1) and it inherits +1 Power (+2 Power with the Harmonixer ability).",
         col_rgba(216, 120, 255, 0.95f)},
        {"4. ELEMENTS & RING HARMONY", "Every Element Matters",
         "Fire > Wind > Earth > Water > Fire grants +1 Clash Power. Light <-> Dark triggers a Volatile Clash (+1 bonus Sanity damage). Placing two adjacent friendly cards of the same Element lights up Ring Harmony (+1 Power; +3 with Resonance)!",
         col_rgba(92, 224, 168, 0.95f)},
        {"5. CHANNEL & BERSERK SURGE", "Never Brick a Hand",
         "Once per round, select any card in hand and click Channel (+1 Soul Energy & +1 Sanity) to turn high-cost cards into early tempo. Dropping to <= 6 Sanity triggers BERSERK (+1 Power to all your units, risking -1 SP/round under 2 Seals).",
         col_rgba(110, 210, 255, 0.95f)},
        {"6. VICTORY & DUELIST LADDER", "3 Ways to Win + Card Drops",
         "Win by: (A) Shattering Foe Sanity to 0, (B) Controlling 4+ Altar Seals at once, or (C) Holding 3+ Seals for 2 sweeps in a row. Climb the 6-Duelist Ladder to rank up, build Win-Streak Essence multipliers, and win Signature Card Drops!",
         col_rgba(242, 102, 128, 0.95f)},
    };

    const float px0 = modal.left + 26.0f;
    const float py0 = modal.top + 80.0f;
    const float gap = 14.0f;
    const float pw = (mw - 52.0f - gap) * 0.5f;
    const float ph = (mh - 166.0f - gap * 2.0f) / 3.0f;

    for (int i = 0; i < 6; ++i) {
        const int col = i % 2;
        const int row = i / 2;
        const float x = px0 + static_cast<float>(col) * (pw + gap);
        const float y = py0 + static_cast<float>(row) * (ph + gap);
        const D2D1_RECT_F pr{x, y, x + pw, y + ph};
        fill_hgrad_rounded(rt, D2D1::RoundedRect(pr, 10.0f, 10.0f),
                           col_rgba(20, 15, 32, 0.94f), col_rgba(14, 11, 24, 0.96f));
        if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(panels[i].accent, 0.65f), &br)) && br) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(pr, 10.0f, 10.0f), br, 1.3f);
            br->Release();
        }
        draw_text(rt, panels[i].badge, fmt_pill_, D2D1::RectF(x + 12, y + 8, x + pw - 12, y + 24), panels[i].accent);
        draw_text(rt, panels[i].title, fmt_card_title_, D2D1::RectF(x + 12, y + 24, x + pw - 12, y + 44), pal.text);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        draw_text(rt, panels[i].body, fmt_small_, D2D1::RectF(x + 12, y + 46, x + pw - 12, y + ph - 8),
                  col_rgba(218, 214, 206), DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
        if (fmt_small_) fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    // Bottom CTA button
    draw_button(rt, "rules_start_duel",
                D2D1::RectF(modal.left + mw * 0.5f - 140.0f, modal.bottom - 56.0f,
                            modal.left + mw * 0.5f + 140.0f, modal.bottom - 16.0f),
                "Got It — Enter the Altar!",
                with_a(pal.accent_crimson, 0.88f), pal.border_hi, col_rgba(255, 250, 236), true, dismiss);
}

void LauncherApp::render_frame(ID2D1RenderTarget *rt, float w, float h) {
    hits_.clear();
    has_clip_rect_ = false;
    const Palette pal = current_palette();
    rt->BeginDraw();
    rt->Clear(pal.bg_top);
    rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, w, h), D2D1_ANTIALIAS_MODE_ALIASED);
    render_background(rt, w, h, pal);
    render_titlebar(rt, w, pal);

    if (page_ != Page::CardAlbum && !audio_.current_music_path().empty()) {
        audio_.stop_music();
    }
    if (page_ == Page::Trilogy) {
        render_trilogy(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
    } else if (page_ == Page::Library) {
        render_library(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
    } else if (page_ == Page::CardAlbum && card_album_from_trilogy_) {
        render_card_album(rt, D2D1::RectF(0.0f, kTitlebarH, w, h), pal);
    } else {
        render_sidebar(rt, h, pal);
        const D2D1_RECT_F content{kSidebarW, kTitlebarH, w, h};
        switch (page_) {
        case Page::Home: render_home(rt, content, pal); break;
        case Page::Settings: render_settings(rt, content, pal); break;
        case Page::Trophies: render_trophies(rt, content, pal); break;
        case Page::CardAlbum: render_card_album(rt, content, pal); break;
        case Page::SavesMedia: render_saves_media(rt, content, pal); break;
        case Page::Tools: render_tools(rt, content, pal); break;
        case Page::Coop: render_coop_lobby(rt, content, pal); break;
        case Page::RingDojo: render_ring_dojo(rt, content, pal); break;
        default: break;
        }
    }

    render_focus_ring(rt, pal);
    render_status_toast(rt, w, h, pal);
    render_lightbox(rt, w, h, pal);
    render_card_inspector(rt, w, h, pal);
    render_card_rules_modal(rt, w, h, pal);
    render_reader_overlay(rt, w, h, pal);

    // Subtle outer gilded hairline border
    ID2D1SolidColorBrush *b = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.72f), &b)) && b) {
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), b, 1.0f);
        b->Release();
    }
    rt->PopAxisAlignedClip();
    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        release_device_resources();
    }
}

void LauncherApp::persist_settings(const std::string &toast_msg) {
    save_settings(state_.paths.keys_ini, state_.settings);
    if (!toast_msg.empty()) show_toast(toast_msg);
}

void LauncherApp::show_toast(const std::string &msg) {
    status_toast_ = msg;
    status_toast_until_ = time_sec_ + 3.4f;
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

void LauncherApp::bind_coop_transport_callbacks() {
    coop_callbacks_bound_ = true;
    coop::TransportCallbacks cb;
    cb.on_room_created = [this](const std::string &code, std::uint32_t) {
        show_toast("Co-op Room Ready — Code: " + coop::format_room_code_pretty(code));
    };
    cb.on_joined_room = [this](std::uint8_t slot, std::uint32_t) {
        coop_in_lobby_ = true;
        coop_hosting_ = false;
        coop_lobby_chat_.clear();
        show_toast("Joined Co-op Lobby as Player " + std::to_string(unsigned(slot) + 1u));
    };
    cb.on_error = [this](const std::string &why) {
        show_toast("Co-op: " + why);
    };
    cb.on_kicked = [this](const std::string &reason) {
        coop_net_.close();
        coop_in_lobby_ = false;
        coop_hosting_ = false;
        coop_ready_ = false;
        coop_lobby_chat_.clear();
        coop_chat_input_.clear();
        if (coop_edit_field_ == 6) coop_edit_field_ = 0;
        show_toast("Kicked: " + reason);
    };
    cb.on_peer_joined = [this](std::uint8_t slot, const coop::PeerInfo &p) {
        audio_.play(SoundCue::TabSwitch);
        show_toast(p.name + " joined as P" + std::to_string(unsigned(slot) + 1u));
    };
    cb.on_lobby_config = [this](const coop::LobbySettings &cfg) {
        const bool keep_pub = coop_settings_.is_public;
        const std::string keep_note = coop_settings_.room_note;
        coop_settings_ = cfg;
        coop_settings_.is_public = keep_pub;
        coop_settings_.room_note = keep_note;
    };
    cb.on_launch_together = [this](const coop::LobbySettings &cfg, std::uint16_t game_port,
                                   bool use_relay, const std::string &game_room_code) {
        if (game_running_) return;
        const GameId target_gid = (cfg.game == coop::GameKind::Koudelka) ? GameId::Koudelka
                                : (cfg.game == coop::GameKind::SH1) ? GameId::ShadowHearts1
                                : (cfg.game == coop::GameKind::SH3) ? GameId::FromTheNewWorld
                                : GameId::Covenant;
        if (active_game_ != target_gid || state_.game_id != target_gid) {
            select_game(target_gid, false);
        }
        coop::LaunchConfig lc;
        lc.enabled = true;
        lc.is_host = false;
        lc.player_name = global_cfg_.coop_player_name;
        if (use_relay && !game_room_code.empty() && !global_cfg_.coop_relay_url.empty()) {
            lc.relay_addr = global_cfg_.coop_relay_url;
            lc.room_code = game_room_code;
        } else {
            lc.relay_addr.clear();
            lc.room_code.clear();
            lc.direct_addr = coop_net_.peers()[0].direct_ep.valid()
                                 ? (coop::Endpoint{coop_net_.peers()[0].direct_ep.ipv4, game_port}.to_string())
                                 : coop_join_input_;
        }
        lc.settings = cfg;
        coop_net_.close();
        coop_in_lobby_ = false;
        coop_lobby_chat_.clear();
        launch_game_with_args(-1, coop::build_coop_cli_args(lc), true);
    };
    cb.on_chat_message = [this](std::uint8_t sender, const std::string &sname, const std::string &text) {
        if (text.empty()) return;
        coop::ChatLine ln;
        ln.sender_slot = sender;
        ln.sender_name = sname.empty() ? ("P" + std::to_string(unsigned(sender) + 1u)) : sname;
        ln.text = text;
        ln.received_ms = coop::steady_now_ms();
        coop_lobby_chat_.push_back(std::move(ln));
        if (coop_lobby_chat_.size() > 32u) {
            coop_lobby_chat_.erase(coop_lobby_chat_.begin(),
                                   coop_lobby_chat_.begin() + static_cast<std::ptrdiff_t>(coop_lobby_chat_.size() - 32u));
        }
    };
    cb.on_public_rooms_listed = [this](const std::vector<coop::PublicRoomInfo> &rooms) {
        coop_public_rooms_ = rooms;
    };
    cb.on_lan_room_found = [this](const coop::LanRoomInfo &info) {
        for (auto &r : coop_lan_rooms_) {
            if (r.endpoint == info.endpoint) { r = info; return; }
        }
        if (coop_lan_rooms_.size() < 6) coop_lan_rooms_.push_back(info);
    };
    coop_net_.set_callbacks(std::move(cb));
}

void LauncherApp::send_coop_lobby_chat() {
    if (!coop_in_lobby_ || coop_chat_input_.empty()) return;
    std::string msg = coop_chat_input_;
    while (!msg.empty() && msg.front() == ' ') msg.erase(msg.begin());
    while (!msg.empty() && msg.back() == ' ') msg.pop_back();
    coop_chat_input_.clear();
    if (msg.empty()) return;
    coop_net_.send_chat_message(msg);
    coop::ChatLine ln;
    ln.sender_slot = coop_net_.local_slot();
    ln.sender_name = global_cfg_.coop_player_name.empty() ? "You" : global_cfg_.coop_player_name;
    ln.text = msg;
    ln.received_ms = coop::steady_now_ms();
    coop_lobby_chat_.push_back(std::move(ln));
    if (coop_lobby_chat_.size() > 32u) {
        coop_lobby_chat_.erase(coop_lobby_chat_.begin(),
                               coop_lobby_chat_.begin() + static_cast<std::ptrdiff_t>(coop_lobby_chat_.size() - 32u));
    }
}

void LauncherApp::poll_coop_lobby() {
    const std::uint64_t now = coop::steady_now_ms();
    if (page_ == Page::Coop && !coop_in_lobby_ && !global_cfg_.coop_relay_url.empty()) {
        if (!coop_callbacks_bound_) bind_coop_transport_callbacks();
        if (coop_last_public_poll_ms_ == 0 || now - coop_last_public_poll_ms_ >= 5000u) {
            coop_last_public_poll_ms_ = now;
            coop_net_.request_public_rooms(global_cfg_.coop_relay_url, coop_public_filter_);
        }
    }
    if (!coop_net_.is_open()) return;
    coop_net_.poll();

    // Relay handoff: wait for host's newly launched game process to register its live Relay room code,
    // then send LaunchTogether carrying that exact code to all guests before closing the lobby socket.
    if (coop_pending_relay_launch_) {
        if (coop_pending_live_code_.empty()) {
            std::ifstream ifs(coop_pending_code_file_, std::ios::binary);
            if (ifs.is_open()) {
                std::string raw;
                std::getline(ifs, raw);
                ifs.close();
                const std::string code = coop::normalize_room_code(raw);
                if (code.size() == 6) {
                    std::error_code ec;
                    std::filesystem::remove(coop_pending_code_file_, ec);
                    coop_pending_live_code_ = code;
                    coop_net_.send_launch_together(coop_settings_, coop_pending_game_port_, true, code);
                    coop_pending_resend_ms_ = now + 150;
                    coop_pending_close_ms_ = now + 900;
                    show_toast("Co-op synced! Partners joining room " + coop::format_room_code_pretty(code));
                }
            }
            if (coop_pending_live_code_.empty() && now - coop_pending_launch_start_ms_ > 20000) {
                std::error_code ec;
                std::filesystem::remove(coop_pending_code_file_, ec);
                coop_pending_relay_launch_ = false;
                coop_net_.close();
                coop_in_lobby_ = false;
                coop_hosting_ = false;
            }
        } else {
            if (coop_pending_resend_ms_ != 0 && now >= coop_pending_resend_ms_) {
                coop_net_.send_launch_together(coop_settings_, coop_pending_game_port_, true, coop_pending_live_code_);
                coop_pending_resend_ms_ = (now + 150 < coop_pending_close_ms_) ? (now + 150) : 0;
            }
            // Close early once all guests have already left the lobby to launch their game, or after 900ms
            if ((coop_pending_close_ms_ != 0 && now >= coop_pending_close_ms_) ||
                coop_net_.connected_peer_count() <= 1) {
                coop_net_.close();
                coop_in_lobby_ = false;
                coop_hosting_ = false;
                coop_pending_relay_launch_ = false;
                coop_pending_live_code_.clear();
                coop_pending_close_ms_ = 0;
            }
        }
    }

    // Prune stale LAN beacons (> 8s old)
    coop_lan_rooms_.erase(
        std::remove_if(coop_lan_rooms_.begin(), coop_lan_rooms_.end(),
                       [now](const coop::LanRoomInfo &r) { return now - r.last_seen_ms > 8000; }),
        coop_lan_rooms_.end());
}

void LauncherApp::render_coop_lobby(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x0 = area.left + pad;
    const float x1 = area.right - pad;
    const float w = x1 - x0;
    const GameProfile &prof = game_profile(active_game_);
    const int max_p = (active_game_ == GameId::Koudelka) ? 3 : 4;
    coop_settings_.max_players = static_cast<std::uint8_t>(max_p);
    coop_settings_.campaign_name = global_cfg_.coop_campaign.empty() ? "nocturne_coop" : global_cfg_.coop_campaign;
    coop_settings_.game = (active_game_ == GameId::Koudelka) ? coop::GameKind::Koudelka
                        : (active_game_ == GameId::ShadowHearts1) ? coop::GameKind::SH1
                        : (active_game_ == GameId::FromTheNewWorld) ? coop::GameKind::SH3
                        : coop::GameKind::SH2;

    // Ensure callbacks are bound
    auto bind_coop_callbacks = [&]() { bind_coop_transport_callbacks(); };
    if (!coop_callbacks_bound_) bind_coop_transport_callbacks();

    auto draw_coop_card = [&](D2D1_RECT_F r) {
        ID2D1SolidColorBrush *br = nullptr;
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 10.0f, 10.0f);
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &br)) && br) {
            rt->FillRoundedRectangle(rr, br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border, &br)) && br) {
            rt->DrawRoundedRectangle(rr, br, 1.1f);
            br->Release();
        }
    };
    auto coop_btn = [&](const std::string &id, const std::string &label, D2D1_RECT_F rect,
                        bool primary, std::function<void()> on_click) {
        draw_button(rt, id, rect, label,
                    primary ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    primary ? pal.border_hi : pal.border,
                    primary ? pal.accent : pal.text, primary, std::move(on_click));
    };

    float y = area.top + 18.0f;
    draw_text(rt, "NATIVE TURN-AUTHORITY CO-OP LOBBY", fmt_h1_, D2D1::RectF(x0, y, x1, y + 32.0f), pal.accent);
    y += 32.0f;
    draw_text(rt, std::string(prof.full_title) + "  •  Up to " + std::to_string(max_p) +
                  " Players  •  0 ms Local Judgment Ring  •  Isolated Auto-Mirrored Co-op Saves",
              fmt_small_, D2D1::RectF(x0, y, x1, y + 20.0f), pal.text_dim);
    y += 28.0f;

    const float col_gap = 18.0f;
    const float left_w = (w - col_gap) * 0.50f;
    const float rx0 = x0 + left_w + col_gap;
    const float right_w = x1 - rx0;

    // --- LEFT COLUMN: Connection, Room Code, Public Visibility & Profile ---
    const D2D1_RECT_F conn_card{x0, y, x0 + left_w, y + 292.0f};
    draw_coop_card(conn_card);
    float ly = conn_card.top + 12.0f;
    draw_text(rt, coop_in_lobby_ ? (coop_hosting_ ? "HOSTING CO-OP ROOM" : "CONNECTED TO CO-OP ROOM") : "HOST OR JOIN SESSION",
              fmt_card_title_, D2D1::RectF(x0 + 16, ly, conn_card.right - 16, ly + 22), pal.accent);
    ly += 26.0f;

    auto draw_field = [&](const std::string &id, const char *lbl, const std::string &val, int field_idx, float fy) {
        const bool editing = (coop_edit_field_ == field_idx);
        draw_text(rt, lbl, fmt_small_, D2D1::RectF(x0 + 16, fy, x0 + 132, fy + 24), pal.text_dim);
        const D2D1_RECT_F box{x0 + 134, fy, conn_card.right - 16, fy + 24};
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(editing ? col_rgba(32, 24, 48, 0.96f) : col_rgba(14, 13, 24, 0.88f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(editing ? pal.accent : pal.border, &br)) && br) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), br, editing ? 1.5f : 1.0f);
            br->Release();
        }
        std::string disp = val.empty()
            ? (field_idx == 3 ? "(Optional: host:47191 for Room Codes)"
               : (field_idx == 5 ? "(Optional 40-char note, e.g. Fresh SH2 run)" : "(click to type)"))
            : val;
        if (editing) disp += "|";
        draw_text(rt, disp, fmt_small_, D2D1::RectF(box.left + 8, box.top + 3, box.right - 8, box.bottom - 2),
                  val.empty() && !editing ? pal.text_dim : pal.text);
        hits_.push_back({id, box, [this, field_idx]() {
            coop_edit_field_ = (coop_edit_field_ == field_idx) ? 0 : field_idx;
            if (coop_edit_field_ == 0) save_global_config(state_.paths.root_dir, global_cfg_);
        }, nullptr, false});
    };

    draw_field("coop_f_name", "Player Name", global_cfg_.coop_player_name, 2, ly); ly += 29.0f;
    draw_field("coop_f_camp", "Campaign Save", global_cfg_.coop_campaign, 4, ly); ly += 29.0f;
    draw_field("coop_f_relay", "Relay Server", global_cfg_.coop_relay_url, 3, ly); ly += 29.0f;
    draw_field("coop_f_join", "Code or IP:Port", coop_join_input_, 1, ly); ly += 29.0f;
    draw_field("coop_f_note", "Public Note", coop_room_note_, 5, ly); ly += 31.0f;

    // Public Room toggle (Default Private; auto-unlists on Launch Together)
    {
        draw_text(rt, "List in Public Browser (waiting lobby only)", fmt_small_,
                  D2D1::RectF(x0 + 16, ly + 3, conn_card.right - 108, ly + 25), pal.text_dim);
        coop_btn("coop_tog_public", coop_settings_.is_public ? "PUBLIC" : "PRIVATE",
                 D2D1::RectF(conn_card.right - 100, ly, conn_card.right - 16, ly + 24),
                 coop_settings_.is_public,
                 [this]() {
                     coop_settings_.is_public = !coop_settings_.is_public;
                     coop_settings_.room_note = coop_room_note_;
                     if (coop_in_lobby_ && coop_hosting_) {
                         coop_net_.set_room_public(coop_settings_.is_public, coop_room_note_);
                         show_toast(coop_settings_.is_public ? "Room listed in Public Browser." : "Room set to Private (Code Only).");
                     }
                 });
        ly += 31.0f;
    }

    const float btn_w = (left_w - 44.0f) * 0.5f;
    if (!coop_in_lobby_) {
        coop_btn("coop_host_btn", "Host Co-op Room", D2D1::RectF(x0 + 16, ly, x0 + 16 + btn_w, ly + 34), true,
                 [this, bind_coop_callbacks]() {
                     save_global_config(state_.paths.root_dir, global_cfg_);
                     bind_coop_callbacks();
                     coop_settings_.room_note = coop_room_note_;
                     coop_lobby_chat_.clear();
                     if (coop_net_.host_room(global_cfg_.coop_player_name, coop_settings_, global_cfg_.coop_relay_url)) {
                         coop_in_lobby_ = true;
                         coop_hosting_ = true;
                         coop_ready_ = true;
                         show_toast("Hosting Co-op Room: " + coop::format_room_code_pretty(coop_net_.room_code()));
                     } else {
                         show_toast("Failed to bind Co-op UDP port.");
                     }
                 });
        coop_btn("coop_join_btn", "Join Room / IP", D2D1::RectF(x0 + 28 + btn_w, ly, conn_card.right - 16, ly + 34), false,
                 [this, bind_coop_callbacks]() {
                     save_global_config(state_.paths.root_dir, global_cfg_);
                     bind_coop_callbacks();
                     coop_lobby_chat_.clear();
                     const std::string norm = coop::normalize_room_code(coop_join_input_);
                     const bool looks_code = (norm.size() == 6 && coop_join_input_.find('.') == std::string::npos &&
                                              coop_join_input_.find(':') == std::string::npos);
                     if (looks_code && !global_cfg_.coop_relay_url.empty()) {
                         coop_net_.join_by_code(global_cfg_.coop_player_name, norm, global_cfg_.coop_relay_url);
                         show_toast("Joining Room " + coop::format_room_code_pretty(norm) + "...");
                     } else {
                         coop_net_.join_direct(global_cfg_.coop_player_name, coop_join_input_);
                         show_toast("Connecting to " + coop_join_input_ + "...");
                     }
                 });
    } else {
        const std::string code_lbl = "Code: " + coop::format_room_code_pretty(coop_net_.room_code()) +
                                     "  (Port " + std::to_string(coop_net_.local_port()) + ")";
        coop_btn("coop_copy_code", code_lbl, D2D1::RectF(x0 + 16, ly, x0 + 16 + btn_w, ly + 34), false,
                 [this]() {
                     const std::string txt = coop::format_room_code_pretty(coop_net_.room_code());
                     if (OpenClipboard(hwnd_)) {
                         EmptyClipboard();
                         HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, txt.size() + 1);
                         if (hg) {
                             std::memcpy(GlobalLock(hg), txt.c_str(), txt.size() + 1);
                             GlobalUnlock(hg);
                             SetClipboardData(CF_TEXT, hg);
                         }
                         CloseClipboard();
                     }
                     show_toast("Copied Room Code: " + txt);
                 });
        coop_btn("coop_leave_btn", "Leave Room", D2D1::RectF(x0 + 28 + btn_w, ly, conn_card.right - 16, ly + 34), false,
                 [this]() {
                     coop_net_.close();
                     coop_in_lobby_ = false;
                     coop_hosting_ = false;
                     coop_ready_ = false;
                     coop_lobby_chat_.clear();
                     coop_chat_input_.clear();
                     if (coop_edit_field_ == 6) coop_edit_field_ = 0;
                     coop_last_public_poll_ms_ = 0;
                     show_toast("Left Co-op Lobby.");
                 });
    }

    // --- LEFT BOTTOM: Public Room Browser + LAN Discovery (when browsing) OR Lobby Chat (when in room) ---
    const D2D1_RECT_F lan_card{x0, conn_card.bottom + 12.0f, x0 + left_w, area.bottom - 18.0f};
    draw_coop_card(lan_card);
    float dly = lan_card.top + 12.0f;

    if (coop_in_lobby_) {
        draw_text(rt, "ROOM CHAT  (Type below or press F8 in-game)",
                  fmt_card_title_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 22), pal.accent);
        dly += 26.0f;

        const float input_y = lan_card.bottom - 38.0f;
        const float log_bottom = input_y - 8.0f;
        const float line_h = 20.0f;
        const int max_vis = std::max(1, static_cast<int>((log_bottom - dly) / line_h));
        if (coop_lobby_chat_.empty()) {
            draw_text(rt, "No messages yet. Coordinate party slots, disc/save, or ready-up here!",
                      fmt_small_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 36), pal.text_dim);
        } else {
            const std::size_t start_i = (coop_lobby_chat_.size() > static_cast<std::size_t>(max_vis))
                                            ? (coop_lobby_chat_.size() - static_cast<std::size_t>(max_vis))
                                            : 0u;
            for (std::size_t i = start_i; i < coop_lobby_chat_.size() && dly + line_h <= log_bottom + 2.0f; ++i) {
                const auto &ln = coop_lobby_chat_[i];
                const std::string txt = ln.sender_name + ": " + ln.text;
                draw_text(rt, txt, fmt_small_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + line_h),
                          ln.sender_slot == coop_net_.local_slot() ? pal.accent : pal.text);
                dly += line_h;
            }
        }

        // Chat input box + Send button
        const bool chat_ed = (coop_edit_field_ == 6);
        const D2D1_RECT_F cbox{x0 + 16, input_y, lan_card.right - 88, input_y + 26};
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(chat_ed ? col_rgba(32, 24, 48, 0.96f) : col_rgba(14, 13, 24, 0.88f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(cbox, 5, 5), br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(chat_ed ? pal.accent : pal.border, &br)) && br) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(cbox, 5, 5), br, chat_ed ? 1.5f : 1.0f);
            br->Release();
        }
        std::string cdisp = coop_chat_input_.empty() && !chat_ed ? "Click to type message..." : (coop_chat_input_ + (chat_ed ? "|" : ""));
        draw_text(rt, cdisp, fmt_small_, D2D1::RectF(cbox.left + 8, cbox.top + 4, cbox.right - 8, cbox.bottom - 2),
                  coop_chat_input_.empty() && !chat_ed ? pal.text_dim : pal.text);
        hits_.push_back({"coop_f_chat", cbox, [this]() {
            coop_edit_field_ = (coop_edit_field_ == 6) ? 0 : 6;
        }, nullptr, false});
        coop_btn("coop_chat_send", "Send", D2D1::RectF(lan_card.right - 80, input_y, lan_card.right - 16, input_y + 26), true,
                 [this]() { send_coop_lobby_chat(); });
    } else {
        draw_text(rt, "PUBLIC ROOMS (" + std::to_string(coop_public_rooms_.size()) + ")  &  LAN (" + std::to_string(coop_lan_rooms_.size()) + ")",
                  fmt_card_title_, D2D1::RectF(x0 + 16, dly, lan_card.right - 96, dly + 22), pal.accent);
        coop_btn("coop_pub_refresh", "Refresh", D2D1::RectF(lan_card.right - 88, dly - 2, lan_card.right - 16, dly + 22), false,
                 [this]() {
                     if (global_cfg_.coop_relay_url.empty()) {
                         show_toast("Enter a Relay Server URL above to browse public rooms.");
                         return;
                     }
                     coop_last_public_poll_ms_ = coop::steady_now_ms();
                     coop_net_.request_public_rooms(global_cfg_.coop_relay_url, coop_public_filter_);
                     show_toast("Refreshing public co-op rooms...");
                 });
        dly += 26.0f;

        // Game filter pills: All / KDL / SH1 / SH2 / SH3
        struct FilterPill { std::uint8_t val; const char *lbl; };
        static constexpr FilterPill kFilters[5] = {
            {0xFFu, "All"}, {0u, "KDL"}, {1u, "SH1"}, {2u, "SH2"}, {3u, "SH3"}
        };
        float fx = x0 + 16.0f;
        const float fw = (left_w - 32.0f - 4.0f * 6.0f) / 5.0f;
        for (int fi = 0; fi < 5; ++fi) {
            const bool active = (coop_public_filter_ == kFilters[fi].val);
            coop_btn("coop_flt_" + std::to_string(fi), kFilters[fi].lbl,
                     D2D1::RectF(fx, dly, fx + fw, dly + 22.0f), active,
                     [this, fv = kFilters[fi].val]() {
                         coop_public_filter_ = fv;
                         coop_last_public_poll_ms_ = coop::steady_now_ms();
                         if (!global_cfg_.coop_relay_url.empty()) {
                             coop_net_.request_public_rooms(global_cfg_.coop_relay_url, coop_public_filter_);
                         }
                     });
            fx += fw + 6.0f;
        }
        dly += 28.0f;

        auto game_short = [](coop::GameKind gk) -> const char * {
            switch (gk) {
            case coop::GameKind::Koudelka: return "KDL";
            case coop::GameKind::SH1: return "SH1";
            case coop::GameKind::SH3: return "SH3";
            default: return "SH2";
            }
        };
        auto to_game_id = [](coop::GameKind gk) -> GameId {
            switch (gk) {
            case coop::GameKind::Koudelka: return GameId::Koudelka;
            case coop::GameKind::SH1: return GameId::ShadowHearts1;
            case coop::GameKind::SH3: return GameId::FromTheNewWorld;
            default: return GameId::Covenant;
            }
        };

        if (coop_public_rooms_.empty() && coop_lan_rooms_.empty()) {
            draw_text(rt, "No open public or LAN waiting rooms right now.\nToggle 'Public' above and click Host Co-op Room so others can find you!",
                      fmt_small_, D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 52), pal.text_dim);
        } else {
            for (std::size_t i = 0; i < coop_public_rooms_.size() && dly + 32.0f < lan_card.bottom - 8.0f; ++i) {
                const auto &rm = coop_public_rooms_[i];
                std::string lbl = std::string("[") + game_short(rm.game) + "] " + rm.host_name +
                                  " (" + std::to_string(rm.player_count) + "/" + std::to_string(rm.max_players) + ")";
                if (!rm.note.empty()) lbl += " — " + rm.note;
                coop_btn("coop_pub_" + std::to_string(i), lbl,
                         D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 28.0f), false,
                         [this, rm, to_game_id, bind_coop_callbacks]() {
                             const GameId gid = to_game_id(rm.game);
                             const LauncherPaths tp = resolve_paths(state_.paths.root_dir, gid);
                             if (!std::filesystem::exists(tp.game_dll) && !std::filesystem::exists(tp.game_exe)) {
                                 show_toast("Build/install " + std::string(game_profile(gid).full_title) + " first to join this room.");
                                 return;
                             }
                             if (active_game_ != gid || state_.game_id != gid) {
                                 select_game(gid, false);
                             }
                             coop_join_input_ = rm.room_code;
                             coop_lobby_chat_.clear();
                             bind_coop_callbacks();
                             coop_net_.join_by_code(global_cfg_.coop_player_name, rm.room_code, global_cfg_.coop_relay_url);
                             show_toast("Joining " + rm.host_name + "'s public room (" + coop::format_room_code_pretty(rm.room_code) + ")...");
                         });
                dly += 33.0f;
            }
            for (std::size_t i = 0; i < coop_lan_rooms_.size() && dly + 32.0f < lan_card.bottom - 8.0f; ++i) {
                const auto &rm = coop_lan_rooms_[i];
                const std::string lbl = std::string("[LAN] ") + rm.host_name + "  •  " + rm.campaign_name + " (" +
                                        std::to_string(rm.player_count) + "/" + std::to_string(rm.max_players) + ")";
                coop_btn("coop_lan_" + std::to_string(i), lbl,
                         D2D1::RectF(x0 + 16, dly, lan_card.right - 16, dly + 28.0f), false,
                         [this, rm, bind_coop_callbacks]() {
                             coop_join_input_ = rm.endpoint.to_string();
                             coop_lobby_chat_.clear();
                             bind_coop_callbacks();
                             coop_net_.join_direct(global_cfg_.coop_player_name, coop_join_input_);
                             show_toast("Joining LAN host " + rm.host_name + "...");
                         });
                dly += 33.0f;
            }
        }
    }

    // --- RIGHT COLUMN: Party Roster, Slot Split, Rules & Launch Together ---
    const D2D1_RECT_F right_card{rx0, y, rx0 + right_w, area.bottom - 18.0f};
    draw_coop_card(right_card);
    float ry = right_card.top + 14.0f;
    draw_text(rt, "PARTY ROSTER & TURN-AUTHORITY SPLIT",
              fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 22), pal.accent);
    ry += 28.0f;

    const auto &peers = coop_net_.peers();
    for (int i = 0; i < max_p; ++i) {
        const bool conn = coop_in_lobby_ ? peers[i].connected : (i == 0);
        const std::string pname = conn ? (coop_in_lobby_ ? peers[i].name : global_cfg_.coop_player_name) : "Open Slot";
        const std::string meta = conn
            ? ((i == 0 ? "HOST" : (peers[i].ready ? "READY" : "WAITING")) +
               (peers[i].rtt_ms > 0 ? ("  •  " + std::to_string(peers[i].rtt_ms) + " ms") : std::string()))
            : "Waiting for partner...";
        const D2D1_RECT_F pr{rx0 + 16, ry, right_card.right - 16, ry + 32.0f};
        ID2D1SolidColorBrush *br = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(conn ? col_rgba(26, 22, 42, 0.90f) : col_rgba(14, 13, 22, 0.55f), &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(pr, 6, 6), br);
            br->Release();
        }
        const bool show_kick = (coop_in_lobby_ && coop_hosting_ && i >= 1 && conn);
        const float meta_right = show_kick ? (pr.right - 68.0f) : (pr.right - 10.0f);
        draw_text(rt, "P" + std::to_string(i + 1) + "  " + pname, fmt_body_,
                  D2D1::RectF(pr.left + 10, pr.top + 6, meta_right - 130, pr.bottom - 4), conn ? pal.text : pal.text_dim);
        draw_text(rt, meta, fmt_small_,
                  D2D1::RectF(meta_right - 130, pr.top + 8, meta_right, pr.bottom - 4), conn ? pal.accent : pal.text_dim);
        if (show_kick) {
            coop_btn("coop_kick_" + std::to_string(i), "Kick",
                     D2D1::RectF(pr.right - 60, pr.top + 4, pr.right - 6, pr.bottom - 4), false,
                     [this, i, pname]() {
                         coop_net_.kick_peer(static_cast<std::uint8_t>(i));
                         show_toast("Kicked " + pname + " from this room.");
                     });
        }
        ry += 38.0f;
    }

    ry += 6.0f;
    draw_text(rt, "BATTLE PARTY SLOT OWNERSHIP (CLICK TO ASSIGN)", fmt_small_,
              D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 18), pal.text_dim);
    ry += 22.0f;
    const float sw = (right_w - 32.0f - (max_p - 1) * 8.0f) / static_cast<float>(max_p);
    static constexpr const char *kKoudelkaSlots[3] = {"Koudelka", "Edward", "James"};
    for (int s = 0; s < max_p; ++s) {
        const float sx = rx0 + 16.0f + s * (sw + 8.0f);
        const std::string slot_name = (coop_settings_.game == coop::GameKind::Koudelka && s < 3)
                                          ? std::string(kKoudelkaSlots[s])
                                          : ("Slot " + std::to_string(s + 1));
        const std::string slbl = slot_name + ": P" + std::to_string((coop_settings_.slot_owner[s] % max_p) + 1);
        coop_btn("coop_slot_" + std::to_string(s), slbl, D2D1::RectF(sx, ry, sx + sw, ry + 30.0f), false,
                 [this, s, max_p]() {
                     coop_settings_.slot_owner[s] = static_cast<std::uint8_t>((coop_settings_.slot_owner[s] + 1) % max_p);
                     if (coop_in_lobby_ && coop_hosting_) coop_net_.broadcast_lobby_config(coop_settings_);
                 });
    }
    ry += 40.0f;

    // Signature Co-op feature toggles
    auto draw_coop_toggle = [&](const std::string &id, const char *lbl, bool &flag) {
        const D2D1_RECT_F tr{rx0 + 16, ry, right_card.right - 16, ry + 26.0f};
        draw_text(rt, lbl, fmt_small_, D2D1::RectF(tr.left, tr.top + 3, tr.right - 70, tr.bottom), pal.text);
        coop_btn(id, flag ? "ON" : "OFF", D2D1::RectF(tr.right - 64, tr.top, tr.right, tr.bottom), flag,
                 [this, &flag]() {
                     flag = !flag;
                     if (coop_in_lobby_ && coop_hosting_) coop_net_.broadcast_lobby_config(coop_settings_);
                 });
        ry += 32.0f;
    };
    draw_coop_toggle("coop_tog_auto", "Auto Battle-Turn Authority", coop_settings_.auto_battle_turn);
    draw_coop_toggle("coop_tog_relay", "Relay Combos (Mid-Combo Ring Baton Pass)", coop_settings_.relay_combos);
    draw_coop_toggle("coop_tog_hud", "Turn Spotlight HUD & Partner Callouts", coop_settings_.show_hud);
    draw_coop_toggle("coop_tog_mc", "Auto-Mirror Isolated Co-op Memory Card", coop_settings_.mirror_memcard);

    // Bottom primary action: Launch Together (Host) or Toggle Ready (Guest)
    const D2D1_RECT_F launch_r{rx0 + 16, right_card.bottom - 52.0f, right_card.right - 16, right_card.bottom - 14.0f};
    if (!coop_in_lobby_ || coop_hosting_) {
        coop_btn("coop_launch_btn",
                 coop_in_lobby_ ? "LAUNCH CO-OP TOGETHER" : "START HOSTED CO-OP SESSION",
                 launch_r, true,
                 [this]() {
                     if (game_running_ || coop_pending_relay_launch_) return;
                     save_global_config(state_.paths.root_dir, global_cfg_);
                     const std::uint16_t game_port = coop::kDefaultGamePort;
                     const bool in_hosted_lobby = (coop_in_lobby_ && coop_hosting_);
                     const bool relay_mode = in_hosted_lobby ? coop_net_.using_relay()
                                                             : !global_cfg_.coop_relay_url.empty();
                     coop::LaunchConfig lc;
                     lc.enabled = true;
                     lc.is_host = true;
                     lc.player_name = global_cfg_.coop_player_name;
                     lc.relay_addr = relay_mode ? global_cfg_.coop_relay_url : std::string();
                     lc.local_port = game_port;
                     lc.settings = coop_settings_;

                     if (in_hosted_lobby && relay_mode) {
                         const std::filesystem::path code_path = state_.paths.root_dir / "coop_launch_code.tmp";
                         std::error_code ec;
                         std::filesystem::remove(code_path, ec);
                         lc.code_out_file = code_path.string();
                         coop_pending_relay_launch_ = true;
                         coop_pending_code_file_ = lc.code_out_file;
                         coop_pending_game_port_ = game_port;
                         coop_pending_launch_start_ms_ = coop::steady_now_ms();
                         coop_pending_live_code_.clear();
                         coop_pending_resend_ms_ = 0;
                         coop_pending_close_ms_ = 0;
                         show_toast("Launching Co-op — syncing live room code to partners...");
                         launch_game_with_args(-1, coop::build_coop_cli_args(lc), true);
                     } else {
                         if (in_hosted_lobby) {
                             for (int burst = 0; burst < 3; ++burst) {
                                 coop_net_.send_launch_together(coop_settings_, game_port, false, "");
                                 if (burst < 2) {
                                     Sleep(80);
                                     coop_net_.poll();
                                 }
                             }
                             Sleep(120);
                         }
                         coop_net_.close();
                         coop_in_lobby_ = false;
                         coop_hosting_ = false;
                         launch_game_with_args(-1, coop::build_coop_cli_args(lc), true);
                     }
                 });
    } else {
        coop_btn("coop_ready_btn", coop_ready_ ? "READY! (Waiting for Host)" : "CLICK TO READY UP",
                 launch_r, coop_ready_,
                 [this]() {
                     coop_ready_ = !coop_ready_;
                     coop_net_.set_ready(coop_ready_);
                 });
    }
}

void LauncherApp::trigger_ring_dojo_press() {
    const DojoGrade g = ring_dojo_.trigger_press();
    if (g == DojoGrade::Perfect) audio_.play(SoundCue::LaunchPlay);
    else if (g == DojoGrade::Hit) audio_.play(SoundCue::TabSwitch);
    if (ring_dojo_.best_streak() > global_cfg_.dojo_best_streak ||
        ring_dojo_.best_perfect_streak() > global_cfg_.dojo_best_perfect) {
        global_cfg_.dojo_best_streak = std::max(global_cfg_.dojo_best_streak, ring_dojo_.best_streak());
        global_cfg_.dojo_best_perfect = std::max(global_cfg_.dojo_best_perfect, ring_dojo_.best_perfect_streak());
        save_global_config(state_.paths.root_dir, global_cfg_);
    }
}

void LauncherApp::render_ring_dojo(ID2D1RenderTarget *rt, D2D1_RECT_F area, const Palette &pal) {
    const float pad = 26.0f;
    const float x0 = area.left + pad;
    const float x1 = area.right - pad;
    const float w = x1 - x0;
    float y = area.top + 18.0f;

    draw_text(rt, "JUDGMENT RING DOJO", fmt_h1_, D2D1::RectF(x0, y, x1, y + 32.0f), pal.accent);
    y += 32.0f;
    draw_text(rt, "0 ms Native Practice Simulator  •  Click Ring, press SPACE / ENTER, or Gamepad A to spin & strike",
              fmt_small_, D2D1::RectF(x0, y, x1, y + 20.0f), pal.text_dim);
    y += 28.0f;

    const float col_gap = 18.0f;
    const float left_w = (w - col_gap) * 0.52f;
    const float rx0 = x0 + left_w + col_gap;
    const float right_w = x1 - rx0;

    auto draw_panel = [&](D2D1_RECT_F r) {
        ID2D1SolidColorBrush *br = nullptr;
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 11.0f, 11.0f);
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.card_bg, &br)) && br) {
            rt->FillRoundedRectangle(rr, br);
            br->Release();
        }
        if (SUCCEEDED(rt->CreateSolidColorBrush(pal.border, &br)) && br) {
            rt->DrawRoundedRectangle(rr, br, 1.1f);
            br->Release();
        }
    };

    // --- LEFT PANEL: Interactive Direct2D Judgment Ring ---
    const D2D1_RECT_F ring_card{x0, y, x0 + left_w, area.bottom - 18.0f};
    draw_panel(ring_card);

    const float cx = (ring_card.left + ring_card.right) * 0.5f;
    const float cy = ring_card.top + (ring_card.bottom - ring_card.top - 96.0f) * 0.5f + 10.0f;
    const float outer_r = std::min(left_w * 0.36f, (ring_card.bottom - ring_card.top - 150.0f) * 0.48f);
    const float inner_r = outer_r * 0.24f;
    constexpr float kPi = 3.1415926535f;

    auto deg_pt = [&](float deg, float r) -> D2D1_POINT_2F {
        const float a = (deg - 90.0f) * (kPi / 180.0f);
        return D2D1::Point2F(cx + std::cos(a) * r, cy + std::sin(a) * r);
    };

    auto fill_wedge = [&](float a0, float a1, D2D1_COLOR_F col) {
        if (a1 <= a0 || !d2d_factory_) return;
        ID2D1PathGeometry *geo = nullptr;
        if (FAILED(d2d_factory_->CreatePathGeometry(&geo)) || !geo) return;
        ID2D1GeometrySink *sink = nullptr;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            const float rad_w = outer_r - 6.0f;
            sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(deg_pt(a0, rad_w));
            sink->AddArc(D2D1::ArcSegment(
                deg_pt(a1, rad_w), D2D1::SizeF(rad_w, rad_w), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE,
                (a1 - a0 > 180.0f) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
            ID2D1SolidColorBrush *br = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(col, &br)) && br) {
                rt->FillGeometry(geo, br);
                br->Release();
            }
        }
        geo->Release();
    };

    ID2D1SolidColorBrush *br = nullptr;
    // Obsidian base disc + brass rim
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(11, 10, 20, 0.96f), &br)) && br) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outer_r, outer_r), br);
        br->Release();
    }

    // Draw Hit (emerald) and Perfect Strike (crimson) wedges
    const float zalpha = ring_dojo_.zone_alpha();
    for (const auto &z : ring_dojo_.zones()) {
        float a = z.resolved ? 0.35f : zalpha;
        D2D1_COLOR_F hit_col = col_rgba(46, 172, 118, 0.62f * a);
        D2D1_COLOR_F str_col = col_rgba(220, 52, 62, 0.88f * a);
        if (z.resolved && z.result == DojoGrade::Perfect) {
            hit_col = col_rgba(240, 198, 74, 0.55f);
            str_col = col_rgba(255, 224, 96, 0.92f);
        } else if (z.resolved && z.result == DojoGrade::Miss) {
            hit_col = col_rgba(120, 42, 46, 0.35f);
            str_col = col_rgba(180, 42, 46, 0.55f);
        }
        fill_wedge(z.start_deg, z.strike_deg, hit_col);
        fill_wedge(z.strike_deg, z.end_deg, str_col);
    }

    // Radial tick marks every 30 degrees
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border, 0.45f), &br)) && br) {
        for (int deg = 0; deg < 360; deg += 30) {
            rt->DrawLine(deg_pt(static_cast<float>(deg), outer_r - 12.0f),
                         deg_pt(static_cast<float>(deg), outer_r - 2.0f), br, 1.2f);
        }
        br->Release();
    }

    // Double gilded brass outer ring
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.accent, &br)) && br) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outer_r, outer_r), br, 3.0f);
        br->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.border_hi, 0.60f), &br)) && br) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), outer_r - 6.0f, outer_r - 6.0f), br, 1.2f);
        br->Release();
    }

    // Rotating glowing golden needle
    const D2D1_POINT_2F tip = deg_pt(ring_dojo_.needle_deg(), outer_r - 3.0f);
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 226, 128, 0.38f), &br)) && br) {
        rt->DrawLine(D2D1::Point2F(cx, cy), tip, br, 7.0f);
        br->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(255, 242, 188, 1.0f), &br)) && br) {
        rt->DrawLine(D2D1::Point2F(cx, cy), tip, br, 2.6f);
        br->Release();
    }

    // Center gothic hub medallion
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(22, 16, 32, 0.98f), &br)) && br) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), inner_r, inner_r), br);
        br->Release();
    }
    if (SUCCEEDED(rt->CreateSolidColorBrush(pal.accent, &br)) && br) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), inner_r, inner_r), br, 2.0f);
        br->Release();
    }

    // Clickable hit region over the entire Judgment Ring
    const D2D1_RECT_F ring_hit{cx - outer_r, cy - outer_r, cx + outer_r, cy + outer_r};
    hits_.push_back({"dojo_ring_click", ring_hit, [this]() { trigger_ring_dojo_press(); }, nullptr, false});

    // Bottom readout banner inside left panel
    const D2D1_COLOR_F grade_col = (ring_dojo_.last_grade() == DojoGrade::Perfect) ? col_rgba(255, 218, 88)
                                 : (ring_dojo_.last_grade() == DojoGrade::Hit) ? col_rgba(92, 224, 156)
                                 : (ring_dojo_.last_grade() == DojoGrade::Miss) ? col_rgba(240, 88, 92)
                                 : pal.accent;
    draw_text(rt, ring_dojo_.last_label(), fmt_card_title_,
              D2D1::RectF(ring_card.left + 16, ring_card.bottom - 86, ring_card.right - 16, ring_card.bottom - 58),
              grade_col, DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_button(rt, "dojo_spin_btn",
                D2D1::RectF(ring_card.left + 24, ring_card.bottom - 50, ring_card.right - 24, ring_card.bottom - 14),
                ring_dojo_.sweeping() ? "STRIKE NOW!  (SPACE / CLICK / A)" : "SPIN JUDGMENT RING  (SPACE / CLICK / A)",
                with_a(pal.accent_crimson, 0.72f), pal.border_hi, pal.accent, true,
                [this]() { trigger_ring_dojo_press(); });

    // --- RIGHT PANEL: 6 Modes, Millisecond Timing Graph & Live Game HUD Toggles ---
    const D2D1_RECT_F right_card{rx0, y, rx0 + right_w, area.bottom - 18.0f};
    draw_panel(right_card);
    float ry = right_card.top + 14.0f;

    draw_text(rt, "PRACTICE RING MODE", fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 22), pal.accent);
    ry += 28.0f;
    const float mw = (right_w - 40.0f) * 0.5f;
    for (int m = 0; m < static_cast<int>(DojoMode::Count); ++m) {
        const auto dm = static_cast<DojoMode>(m);
        const bool sel = (ring_dojo_.mode() == dm);
        const float bx = rx0 + 16.0f + (m % 2) * (mw + 8.0f);
        const float by = ry + (m / 2) * 34.0f;
        draw_button(rt, "dojo_mode_" + std::to_string(m), D2D1::RectF(bx, by, bx + mw, by + 28.0f),
                    dojo_mode_name(dm), sel ? with_a(pal.accent_crimson, 0.65f) : pal.card_hover,
                    sel ? pal.border_hi : pal.border, sel ? pal.accent : pal.text, false,
                    [this, dm]() { ring_dojo_.set_mode(dm); audio_.play(SoundCue::TabSwitch); });
    }
    ry += 108.0f;
    draw_text(rt, dojo_mode_desc(ring_dojo_.mode()), fmt_small_,
              D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 34.0f), pal.text_dim);
    ry += 40.0f;

    // Session & Personal Best telemetry
    char stat1[128], stat2[128];
    std::snprintf(stat1, sizeof(stat1), "Hit Rate: %.0f%% (%d/%d)   •   Perfects: %d (%.0f%%)",
                  static_cast<double>(ring_dojo_.hit_rate_pct()), ring_dojo_.hits(), ring_dojo_.attempts(),
                  ring_dojo_.perfects(), static_cast<double>(ring_dojo_.perfect_rate_pct()));
    std::snprintf(stat2, sizeof(stat2), "Streak: %d  (Best: %d)   •   Perfect Streak: %d  (Best: %d)",
                  ring_dojo_.streak(), ring_dojo_.best_streak(),
                  ring_dojo_.perfect_streak(), ring_dojo_.best_perfect_streak());
    draw_text(rt, "PRECISION TELEMETRY", fmt_card_title_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 20), pal.accent);
    ry += 24.0f;
    draw_text(rt, stat1, fmt_small_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 18), pal.text); ry += 20.0f;
    draw_text(rt, stat2, fmt_small_, D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 18), pal.text_dim); ry += 24.0f;

    // Visual Timing Offset History Graph (-40 ms Early <-- 0 ms Perfect --> +40 ms Late)
    const D2D1_RECT_F gbox{rx0 + 16, ry, right_card.right - 16, ry + 78.0f};
    if (SUCCEEDED(rt->CreateSolidColorBrush(col_rgba(12, 11, 22, 0.90f), &br)) && br) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(gbox, 6, 6), br);
        br->Release();
    }
    const float mid_y = (gbox.top + gbox.bottom) * 0.5f;
    if (SUCCEEDED(rt->CreateSolidColorBrush(with_a(pal.accent, 0.55f), &br)) && br) {
        rt->DrawLine(D2D1::Point2F(gbox.left + 8, mid_y), D2D1::Point2F(gbox.right - 8, mid_y), br, 1.0f);
        br->Release();
    }
    const auto &hist = ring_dojo_.history();
    const float slot_w = (gbox.right - gbox.left - 24.0f) / 14.0f;
    for (std::size_t i = 0; i < hist.size(); ++i) {
        const float bx = gbox.left + 12.0f + static_cast<float>(i) * slot_w;
        const float norm = std::clamp(hist[i].delta_ms / 45.0f, -1.0f, 1.0f);
        const float h_px = std::max(4.0f, std::fabs(norm) * ((gbox.bottom - gbox.top) * 0.42f));
        const float y0 = (norm < 0.0f) ? (mid_y - h_px) : mid_y;
        const D2D1_COLOR_F bc = (hist[i].grade == DojoGrade::Perfect) ? col_rgba(255, 218, 88)
                              : (hist[i].grade == DojoGrade::Hit) ? col_rgba(88, 216, 148)
                              : col_rgba(232, 74, 82);
        if (SUCCEEDED(rt->CreateSolidColorBrush(bc, &br)) && br) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 2, y0, bx + slot_w - 4, y0 + h_px), 2, 2), br);
            br->Release();
        }
    }
    draw_text(rt, "EARLY (-ms)", fmt_small_, D2D1::RectF(gbox.left + 8, gbox.top + 3, gbox.left + 110, gbox.top + 18), pal.text_dim);
    draw_text(rt, "LATE (+ms)", fmt_small_, D2D1::RectF(gbox.left + 8, gbox.bottom - 18, gbox.left + 110, gbox.bottom - 3), pal.text_dim);
    ry += 90.0f;

    // Live In-Game Battle Ring HUD & Strict Ring Challenge toggles
    draw_toggle_row(rt, "dojo_ring_hud", rx0 + 10, ry, right_w - 20, "In-Game Battle Ring Streak HUD",
                    "Shows live Hit % & Perfect count in the corner during SH2/SH3 battles",
                    state_.settings.ring_hud, pal, [this](bool v) {
                        state_.settings.ring_hud = v;
                        persist_settings(v ? "Battle Ring Streak HUD: ON" : "Battle Ring Streak HUD: OFF");
                    });
    ry += 46.0f;
    draw_toggle_row(rt, "dojo_strict_ring", rx0 + 10, ry, right_w - 20, "Strict Ring Challenge Mode",
                    "Tracks an unbroken zero-miss Judgment Ring challenge badge live in-game",
                    state_.settings.strict_ring_challenge, pal, [this](bool v) {
                        state_.settings.strict_ring_challenge = v;
                        persist_settings(v ? "Strict Ring Challenge: ON" : "Strict Ring Challenge: OFF");
                    });
    ry += 50.0f;
    draw_button(rt, "dojo_reset_btn", D2D1::RectF(rx0 + 16, ry, right_card.right - 16, ry + 30.0f),
                "Reset Session Stats", pal.card_hover, pal.border, pal.text_dim, false,
                [this]() { ring_dojo_.reset_stats(); });
}

void LauncherApp::launch_game(int load_slot) {
    launch_game_with_args(load_slot, "", false);
}

void LauncherApp::launch_game_with_args(int load_slot, const std::string &extra_args, bool is_coop) {
    if (game_running_ || !state_.ready_to_play) return;
    game_launched_coop_ = is_coop;
    audio_.play(SoundCue::LaunchPlay);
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
    SetEnvironmentVariableW(L"PS2_ACTIVE_MODS", utf8_to_wide(state_.settings.active_mods).c_str());
    SetEnvironmentVariableW(L"PS2_GPU_HW", state_.settings.hw_rasterizer ? L"1" : L"0");
    SetEnvironmentVariableW(L"PS2_GPU_HW_DUAL", state_.settings.dual_source_blend ? L"1" : L"0");
    SetEnvironmentVariableW(L"PS2_VRAM_GUARD", state_.settings.vram_guard ? L"1" : L"0");
    SetEnvironmentVariableW(L"PS2_TEX_HOT_RELOAD", state_.settings.tex_hot_reload ? L"1" : L"0");
    SetEnvironmentVariableW(L"PS2_GPU_SUBMIT_THREAD", state_.settings.gpu_submit_thread ? L"1" : L"0");
    if (state_.settings.vram_budget > 0) {
        SetEnvironmentVariableW(L"PS2_VRAM_BUDGET_MB", std::to_wstring(state_.settings.vram_budget).c_str());
    } else {
        SetEnvironmentVariableW(L"PS2_VRAM_BUDGET_MB", nullptr);
    }
    std::wstring cmd = build_launch_command(state_.paths, state_.settings.launcher_fullscreen, load_slot, extra_args);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        state_.paths.root_dir.c_str(), &si, &pi)) {
        coop_pending_relay_launch_ = false;
        show_toast(std::string("Failed to launch ") + prof.exe_name);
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
        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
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
        CloseHandle(hproc);
        if (target_hwnd) PostMessageW(target_hwnd, kWmGameExited, 0, 0);
    }).detach();
}

namespace {
bool is_navigable_hit_id(const std::string &id) {
    if (id.empty()) return false;
    if (id == "tb_min" || id == "tb_max" || id == "tb_close" ||
        id == "win_min" || id == "win_close" || id == "lightbox_close") return false;
    if (id.size() >= 7 && id.compare(id.size() - 7, 7, "_scroll") == 0) return false;
    return true;
}
}  // namespace

void LauncherApp::ensure_valid_focus() {
    for (const auto &h : hits_) {
        if (h.id == focused_id_ && is_navigable_hit_id(h.id)) return;
    }
    if (page_ == Page::Trilogy) {
        const std::string want = "trilogy_card_" + std::to_string(static_cast<int>(active_game_));
        for (const auto &h : hits_) {
            if (h.id == want) { focused_id_ = h.id; return; }
        }
    }
    // Prefer primary hero action on Home
    if (page_ == Page::Home) {
        for (const auto &h : hits_) {
            if (h.id == "home_play") { focused_id_ = h.id; return; }
        }
    }
    // On other pages, prefer the first content item (not sidebar nav_*) as default initial focus
    for (const auto &h : hits_) {
        if (is_navigable_hit_id(h.id) && h.id.rfind("nav_", 0) != 0) {
            focused_id_ = h.id;
            return;
        }
    }
    for (const auto &h : hits_) {
        if (is_navigable_hit_id(h.id)) {
            focused_id_ = h.id;
            return;
        }
    }
    focused_id_.clear();
}

void LauncherApp::gamepad_switch_page(int delta) {
    if (!lightbox_image_.empty()) return;
    gamepad_nav_active_ = true;
    if (page_ == Page::Trilogy) {
        int cur_idx = static_cast<int>(active_game_);
        if (focused_id_.rfind("trilogy_card_", 0) == 0 && focused_id_.size() > 13) {
            cur_idx = std::atoi(focused_id_.c_str() + 13);
        }
        const int next_idx = ((cur_idx + delta) % 4 + 4) % 4;
        focused_id_ = "trilogy_card_" + std::to_string(next_idx);
        audio_.play(SoundCue::Hover);
        return;
    }
    if (page_ == Page::Library) return;
    // Cycle only the valid per-game hub sidebar tabs (never leaking into Trilogy or Library)
    static constexpr Page kSidebarPages[] = {
        Page::Home, Page::Settings, Page::Trophies, Page::CardAlbum,
        Page::SavesMedia, Page::Tools, Page::Coop, Page::RingDojo
    };
    constexpr int kTabCount = static_cast<int>(sizeof(kSidebarPages) / sizeof(kSidebarPages[0]));
    int cur_idx = 0;
    for (int i = 0; i < kTabCount; ++i) {
        if (kSidebarPages[i] == page_) { cur_idx = i; break; }
    }
    const int next_idx = ((cur_idx + delta) % kTabCount + kTabCount) % kTabCount;
    const Page next_page = kSidebarPages[next_idx];
    if (next_page != page_) {
        page_ = next_page;
        coop_edit_field_ = 0;
        if (page_ == Page::Coop && !coop_net_.is_open()) coop_net_.open(0);
        if (page_ == Page::CardAlbum) {
            card_album_from_trilogy_ = false;
            card_collection_.reload_if_changed();
        }
        if (page_ == Page::RingDojo) {
            ring_dojo_.set_best_streak(global_cfg_.dojo_best_streak, global_cfg_.dojo_best_perfect);
        }
        armed_delete_slot_ = -1;
        focused_id_.clear();
        sync_card_music();
        audio_.play(SoundCue::TabSwitch);
    }
}

void LauncherApp::gamepad_navigate(int dx, int dy) {
    if (dx == 0 && dy == 0) return;
    if (!lightbox_image_.empty()) return;
    gamepad_nav_active_ = true;
    ensure_valid_focus();

    const HitRegion *cur = nullptr;
    for (const auto &h : hits_) {
        if (h.id == focused_id_) { cur = &h; break; }
    }
    if (!cur) return;

    // Horizontal input on a focused slider adjusts its value directly
    if (dx != 0 && dy == 0 && cur->is_slider && cur->on_drag) {
        const float step = (cur->id == "set_scale") ? (1.0f / 7.0f) : 0.05f;
        const float next_val = std::clamp(cur->slider_val + static_cast<float>(dx) * step, 0.0f, 1.0f);
        auto fn = cur->on_drag;
        fn(next_val);
        audio_.play(SoundCue::Hover);
        return;
    }

    const float cx = (cur->rect.left + cur->rect.right) * 0.5f;
    const float cy = (cur->rect.top + cur->rect.bottom) * 0.5f;
    const HitRegion *best = nullptr;
    float best_score = 1e9f;
    for (const auto &h : hits_) {
        if (&h == cur || !is_navigable_hit_id(h.id)) continue;
        const float tx = (h.rect.left + h.rect.right) * 0.5f;
        const float ty = (h.rect.top + h.rect.bottom) * 0.5f;
        const float vx = tx - cx;
        const float vy = ty - cy;
        float primary = 0.0f, secondary = 0.0f;
        if (dx != 0) {
            primary = vx * static_cast<float>(dx);
            secondary = std::fabs(vy);
        } else {
            primary = vy * static_cast<float>(dy);
            secondary = std::fabs(vx);
        }
        if (primary <= 4.0f) continue;
        const float score = primary + secondary * 2.4f;
        if (score < best_score) {
            best_score = score;
            best = &h;
        }
    }

    if (best) {
        focused_id_ = best->id;
        audio_.play(SoundCue::Hover);
        return;
    }

    // No neighbor in direction: scroll active scrollable page if vertical input
    if (dy != 0) {
        const float step = dy > 0 ? 72.0f : -72.0f;
        if (page_ == Page::Settings) {
            settings_scroll_ = std::clamp(settings_scroll_ + step, 0.0f, settings_max_scroll_);
        } else if (page_ == Page::Trophies) {
            trophy_scroll_ = std::max(0, trophy_scroll_ + (dy > 0 ? 2 : -2));
        } else if (page_ == Page::SavesMedia) {
            media_scroll_ = std::clamp(media_scroll_ + step, 0.0f, media_max_scroll_);
        } else if (page_ == Page::Tools && tools_subtab_ == 1) {
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_ + step, 0.0f, tools_mods_max_scroll_);
        }
    }
}

bool LauncherApp::gamepad_activate() {
    gamepad_nav_active_ = true;
    if (!lightbox_image_.empty()) {
        lightbox_image_.clear();
        audio_.play(SoundCue::Click);
        return true;
    }
    ensure_valid_focus();
    HitRegion matched;
    bool found = false;
    for (const auto &h : hits_) {
        if (h.id == focused_id_) { matched = h; found = true; break; }
    }
    if (!found || !matched.on_click) return false;
    const bool silent_click = (matched.id == "home_play" || matched.id == "home_continue" ||
                               matched.id.rfind("play_slot_", 0) == 0 || matched.id.rfind("nav_", 0) == 0 ||
                               matched.id.rfind("trilogy_card_", 0) == 0);
    if (!silent_click) audio_.play(SoundCue::Click);
    matched.on_click();
    return true;
}

void LauncherApp::gamepad_back() {
    gamepad_nav_active_ = true;
    if (!lightbox_image_.empty()) {
        lightbox_image_.clear();
        audio_.play(SoundCue::Click);
        return;
    }
    if (reader_open_) {
        close_library_reader();
        audio_.play(SoundCue::Click);
        return;
    }
    if (card_rules_open_) {
        card_rules_open_ = false;
        if (!card_collection_.duel_rules_seen) {
            card_collection_.duel_rules_seen = true;
            card_collection_.save();
        }
        audio_.play(SoundCue::Click);
        return;
    }
    if (!card_inspect_id_.empty()) {
        card_inspect_id_.clear();
        audio_.play(SoundCue::Click);
        return;
    }
    if (page_ == Page::Library) {
        page_ = Page::Trilogy;
        audio_.play(SoundCue::TabSwitch);
        return;
    }
    if (page_ == Page::CardAlbum && card_album_from_trilogy_) {
        page_ = Page::Trilogy;
        sync_card_music();
        audio_.play(SoundCue::TabSwitch);
        return;
    }
    if (armed_delete_slot_ >= 0) {
        armed_delete_slot_ = -1;
        audio_.play(SoundCue::Click);
        return;
    }
    if (page_ == Page::Home) {
        return_to_trilogy();
        audio_.play(SoundCue::TabSwitch);
    } else if (page_ != Page::Trilogy) {
        page_ = Page::Home;
        focused_id_ = "home_play";
        sync_card_music();
        audio_.play(SoundCue::TabSwitch);
    }
}

void LauncherApp::set_gamepad_nav_preview(bool active, const std::string &focus_id, bool sony) {
    gamepad_nav_active_ = active;
    gamepad_connected_ = active;
    gamepad_is_sony_ = sony;
    focused_id_ = focus_id;
}

bool LauncherApp::handle_card_duel_gamepad(std::uint32_t pressed, int dx, int dy) {
    if (page_ != Page::CardAlbum || card_view_mode_ != 2) return false;
    gamepad_nav_active_ = true;

    // 1. Rules Grimoire Modal open -> A / B / Start closes it and begins Mulligan!
    if (card_rules_open_) {
        if (pressed & (GP_A | GP_B | GP_START)) {
            card_rules_open_ = false;
            card_collection_.duel_rules_seen = true;
            card_collection_.save();
            audio_.play(SoundCue::Click);
            return true;
        }
        return true;
    }

    // 2. Opening Mulligan Phase
    if (card_duel_.phase == card_game::DuelPhase::Mulligan) {
        const int hn = static_cast<int>(card_duel_.players[0].hand.size());
        if (hn > 0) {
            duel_gp_hand_idx_ = std::clamp(duel_gp_hand_idx_, 0, hn - 1);
            if (dx != 0) {
                duel_gp_hand_idx_ = (duel_gp_hand_idx_ + dx + hn) % hn;
                card_duel_selected_hand_ = duel_gp_hand_idx_;
                audio_.play(SoundCue::Hover);
                return true;
            }
            if (pressed & GP_A) {
                card_duel_.toggle_mulligan_mark(duel_gp_hand_idx_);
                audio_.play(SoundCue::Click);
                return true;
            }
        }
        if (pressed & (GP_START | GP_Y)) {
            card_duel_.confirm_mulligan();
            card_duel_selected_hand_ = card_duel_.players[0].hand.empty() ? -1 : 0;
            duel_gp_hand_idx_ = 0;
            duel_gp_zone_ = 0;
            audio_.play(SoundCue::CardSlam);
            return true;
        }
        return true;
    }

    // 3. Live Judgment Ring Strike Phase
    if (card_duel_.phase == card_game::DuelPhase::LiveRing) {
        if (pressed & (GP_A | GP_X | GP_START)) {
            card_duel_.trigger_live_ring_press();
            audio_.play(SoundCue::ChainBell);
            return true;
        }
        return true;
    }

    // 4. Finished / Game Over / Triple Triad Card Claim Phase
    if (card_duel_.phase == card_game::DuelPhase::Finished) {
        if (npc_card_pick_pending_) {
            const int cn = static_cast<int>(card_duel_.initial_hand[1].size());
            if (cn > 0) {
                duel_gp_claim_idx_ = std::clamp(duel_gp_claim_idx_, 0, cn - 1);
                if (dx != 0) {
                    duel_gp_claim_idx_ = (duel_gp_claim_idx_ + dx + cn) % cn;
                    audio_.play(SoundCue::Hover);
                    return true;
                }
                if (pressed & GP_A) {
                    const std::string cid = card_duel_.initial_hand[1][static_cast<std::size_t>(duel_gp_claim_idx_)];
                    const auto *npc = card_game::find_npc_challenger(npc_duel_id_);
                    const auto drop = card_collection_.grant_card(cid, cards::CardFinish::Standard,
                                                                  "Card Bet vs " + (npc ? npc->name : std::string("NPC")));
                    const auto *dd = cards::find_card_def(drop.card_id);
                    npc_claimed_card_id_ = drop.card_id;
                    card_last_drop_id_ = drop.card_id;
                    card_last_drop_finish_ = static_cast<int>(drop.finish);
                    npc_card_pick_pending_ = false;
                    card_last_reward_msg_ = std::string("CLAIMED [") + cards::rarity_name(drop.rarity) + "] " +
                                            (dd ? dd->name : drop.card_id) + " from " + (npc ? npc->name : "Opponent") + "'s hand!";
                    if (!npc_duel_result_file_.empty()) {
                        std::ofstream rf(npc_duel_result_file_, std::ios::binary | std::ios::app);
                        if (rf.is_open()) rf << "claimed_card=" << drop.card_id << "\n";
                    }
                    audio_.play(SoundCue::CardFuse);
                    show_toast(card_last_reward_msg_);
                    return true;
                }
            }
            return true;
        }
        if (pressed & (GP_A | GP_START)) {
            audio_.stop_sfx();
            if (npc_duel_mode_) {
                if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            } else {
                card_duel_.start(card_duel_use_trial_ ? card_game::trial_deck_ids() : card_collection_.active_deck,
                                 card_duel_opp_idx_, card_duel_use_trial_, card_duel_live_ring_);
                card_duel_selected_hand_ = -1;
                card_last_drop_id_.clear();
                card_last_reward_msg_.clear();
                duel_gp_zone_ = 0;
                sync_card_music(false);
            }
            return true;
        }
        if (pressed & GP_B) {
            audio_.stop_sfx();
            if (npc_duel_mode_) {
                if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            } else {
                card_view_mode_ = 0;
                sync_card_music(false);
            }
            return true;
        }
        return true;
    }

    // 5. Active Player Deploy Phase (Hand <-> Pillars 1..5 <-> Channel <-> Sweep)
    if (card_duel_.phase == card_game::DuelPhase::PlayerDeploy) {
        const int hn = static_cast<int>(card_duel_.players[0].hand.size());
        if (pressed & (GP_START | GP_Y)) {
            card_duel_.end_player_deploy();
            card_duel_selected_hand_ = -1;
            duel_gp_zone_ = 0;
            audio_.play(SoundCue::ChainBell);
            return true;
        }
        if (duel_gp_zone_ == 0) {
            // Hand Selection Mode
            if (hn > 0) {
                duel_gp_hand_idx_ = std::clamp(duel_gp_hand_idx_, 0, hn - 1);
                card_duel_selected_hand_ = duel_gp_hand_idx_;
                if (dx != 0) {
                    duel_gp_hand_idx_ = (duel_gp_hand_idx_ + dx + hn) % hn;
                    card_duel_selected_hand_ = duel_gp_hand_idx_;
                    audio_.play(SoundCue::Hover);
                    return true;
                }
                if ((pressed & GP_A) || dy < 0) {
                    duel_gp_zone_ = 1;
                    audio_.play(SoundCue::Click);
                    return true;
                }
                if (pressed & GP_X) {
                    if (card_duel_.channel_card(0, duel_gp_hand_idx_)) {
                        audio_.play(SoundCue::CardFuse);
                        duel_gp_hand_idx_ = std::clamp(duel_gp_hand_idx_, 0, std::max(0, static_cast<int>(card_duel_.players[0].hand.size()) - 1));
                        card_duel_selected_hand_ = card_duel_.players[0].hand.empty() ? -1 : duel_gp_hand_idx_;
                        show_toast("Channeled card for +1 Soul Energy & +1 Sanity!");
                        return true;
                    }
                }
            }
        } else {
            // Pillar 1..5 Targeting Mode
            if (dx != 0) {
                duel_gp_pillar_idx_ = (duel_gp_pillar_idx_ + dx + card_game::kNodeCount) % card_game::kNodeCount;
                audio_.play(SoundCue::Hover);
                return true;
            }
            if ((pressed & GP_B) || dy > 0) {
                duel_gp_zone_ = 0;
                audio_.play(SoundCue::Click);
                return true;
            }
            if (pressed & GP_A) {
                if (card_duel_selected_hand_ >= 0 && card_duel_selected_hand_ < hn) {
                    int cost = 0;
                    bool fusion = false;
                    if (card_duel_.can_play_card(0, card_duel_selected_hand_, duel_gp_pillar_idx_, &cost, &fusion)) {
                        card_duel_.play_card(0, card_duel_selected_hand_, duel_gp_pillar_idx_);
                        audio_.play(fusion ? SoundCue::CardFuse : SoundCue::CardSlam);
                        duel_gp_zone_ = 0;
                        const int nhn = static_cast<int>(card_duel_.players[0].hand.size());
                        duel_gp_hand_idx_ = std::clamp(duel_gp_hand_idx_, 0, std::max(0, nhn - 1));
                        card_duel_selected_hand_ = (nhn > 0) ? duel_gp_hand_idx_ : -1;
                        return true;
                    } else {
                        show_toast("Not enough Soul Energy (or invalid target) for Pillar " + std::to_string(duel_gp_pillar_idx_ + 1));
                        return true;
                    }
                }
            }
        }
    }
    return true;
}

void LauncherApp::poll_gamepad() {
#ifdef _WIN32
    if (!hwnd_ || game_running_ || GetForegroundWindow() != hwnd_) {
        gp_prev_mask_ = 0;
        gp_repeat_dx_ = gp_repeat_dy_ = 0;
        return;
    }
    const GamepadSample sample = sample_system_gamepad();
    gamepad_connected_ = sample.connected;
    gamepad_is_sony_ = sample.is_sony;
    if (!sample.connected) {
        gp_prev_mask_ = 0;
        gp_repeat_dx_ = gp_repeat_dy_ = 0;
        return;
    }

    const std::uint32_t m = sample.mask;
    const std::uint32_t pressed = m & ~gp_prev_mask_;
    gp_prev_mask_ = m;

    // Dedicated Controller-Friendly Judgment Ring Duel navigation!
    if (page_ == Page::CardAlbum && card_view_mode_ == 2) {
        const int dx_raw = ((m & GP_RIGHT) ? 1 : 0) - ((m & GP_LEFT) ? 1 : 0);
        const int dy_raw = ((m & GP_DOWN) ? 1 : 0) - ((m & GP_UP) ? 1 : 0);
        int step_dx = 0, step_dy = 0;
        if (dx_raw != 0 || dy_raw != 0) {
            if (dx_raw != gp_repeat_dx_ || dy_raw != gp_repeat_dy_) {
                gp_repeat_dx_ = dx_raw;
                gp_repeat_dy_ = dy_raw;
                gp_repeat_next_ = time_sec_ + 0.28f;
                step_dx = dx_raw;
                step_dy = dy_raw;
            } else if (time_sec_ >= gp_repeat_next_) {
                gp_repeat_next_ = time_sec_ + 0.12f;
                step_dx = dx_raw;
                step_dy = dy_raw;
            }
        } else {
            gp_repeat_dx_ = gp_repeat_dy_ = 0;
        }
        if ((pressed != 0 || step_dx != 0 || step_dy != 0) &&
            handle_card_duel_gamepad(pressed, step_dx, step_dy)) {
            if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return;
    }

    bool dirty = false;
    if (pressed & GP_LB) { gamepad_switch_page(-1); dirty = true; }
    if (pressed & GP_RB) { gamepad_switch_page(+1); dirty = true; }
    if (pressed & GP_A) { if (gamepad_activate()) dirty = true; }
    if (pressed & GP_B) { gamepad_back(); dirty = true; }
    if (pressed & GP_Y) {
        gamepad_nav_active_ = true;
        if (page_ == Page::SavesMedia) {
            saves_subtab_ = 1 - saves_subtab_;
            media_scroll_ = 0.0f;
            armed_delete_slot_ = -1;
            focused_id_.clear();
            audio_.play(SoundCue::TabSwitch);
            dirty = true;
        } else if (page_ == Page::Tools) {
            tools_subtab_ = (tools_subtab_ + 1) % 3;
            focused_id_.clear();
            audio_.play(SoundCue::TabSwitch);
            dirty = true;
        } else if (page_ == Page::Trophies) {
            trophy_status_ = (trophy_status_ + 1) % 3;
            trophy_scroll_ = 0;
            audio_.play(SoundCue::Click);
            dirty = true;
        }
    }
    if (pressed & GP_X) {
        gamepad_nav_active_ = true;
        if (page_ == Page::Tools && tools_subtab_ == 1) {
            packs_view_mode_ = (packs_view_mode_ + 1) % 4;
            tools_mods_scroll_ = 0.0f;
        config_mod_index_ = -1;
            focused_id_.clear();
            audio_.play(SoundCue::TabSwitch);
            dirty = true;
        } else if (page_ == Page::Trophies) {
            reveal_secrets_ = !reveal_secrets_;
            audio_.play(SoundCue::Click);
            dirty = true;
        }
    }
    if (pressed & GP_START) {
        gamepad_nav_active_ = true;
        if (page_ == Page::Trilogy) {
            if (gamepad_activate()) dirty = true;
        } else if (state_.ready_to_play) {
            if (focused_id_ == "home_continue" && state_.latest_slot >= 0) launch_game(state_.latest_slot);
            else launch_game(-1);
            dirty = true;
        }
    }

    // D-pad / Left Stick with clean initial delay + repeat rate
    const int dx = ((m & GP_RIGHT) ? 1 : 0) - ((m & GP_LEFT) ? 1 : 0);
    const int dy = ((m & GP_DOWN) ? 1 : 0) - ((m & GP_UP) ? 1 : 0);
    if (dx != 0 || dy != 0) {
        if (dx != gp_repeat_dx_ || dy != gp_repeat_dy_) {
            gp_repeat_dx_ = dx;
            gp_repeat_dy_ = dy;
            gp_repeat_next_ = time_sec_ + 0.30f;
            gamepad_navigate(dx, dy);
            dirty = true;
        } else if (time_sec_ >= gp_repeat_next_) {
            gp_repeat_next_ = time_sec_ + 0.11f;
            gamepad_navigate(dx, dy);
            dirty = true;
        }
    } else {
        gp_repeat_dx_ = gp_repeat_dy_ = 0;
    }

    if (dirty && hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
#endif
}

void LauncherApp::set_page(Page p) { page_ = p; }
void LauncherApp::set_trophy_tier(int tier_filter) { trophy_tier_ = std::clamp(tier_filter, -1, 6); }
void LauncherApp::set_reveal_secrets(bool show) { reveal_secrets_ = show; }
void LauncherApp::set_saves_subtab(int subtab) { saves_subtab_ = std::clamp(subtab, 0, 1); }
void LauncherApp::set_tools_subtab(int subtab) { tools_subtab_ = std::clamp(subtab, 0, 2); }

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
                trophy_tier_ = (i % 8) - 1;
                trophy_status_ = (i / 8) % 3;
                reveal_secrets_ = ((i % 2) == 1);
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
                save_global_config(state_.paths.root_dir, global_cfg_);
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
            poll_gamepad();
            poll_coop_lobby();
            poll_ra_state();
            if (!foreground && page_ != Page::RingDojo && page_ != Page::Coop) {
                return 0;  // Pause 60 Hz background repaints when unfocused to save GPU/CPU
            }
            time_sec_ += 0.016f;
            for (Ember &em : embers_) {
                em.x += em.vx * 0.016f;
                em.y += em.vy * 0.016f;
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
                constexpr float dt = 0.016f;
                if (card_binder_flip_t_ > 0.0f) {
                    card_binder_flip_t_ = std::max(0.0f, card_binder_flip_t_ - dt * 4.5f);
                }
                if (card_view_mode_ == 2 && card_duel_started_) {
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
        if (page_ == Page::Trophies && trophy_source_ == 1 && ra_edit_field_ != 0) {
            std::string *target = (ra_edit_field_ == 1) ? &ra_username_input_ : &ra_password_input_;
            const std::size_t max_len = (ra_edit_field_ == 1) ? 40u : 64u;
            const wchar_t ch = static_cast<wchar_t>(wp);
            if (ch == L'\b') {
                if (!target->empty()) target->pop_back();
            } else if (ch == L'\t') {
                ra_edit_field_ = (ra_edit_field_ == 1) ? 2 : 1;
            } else if (ch == L'\r') {
                if (ra_edit_field_ == 1 && ra_password_input_.empty()) {
                    ra_edit_field_ = 2;
                } else if (!ra_username_input_.empty() && !ra_password_input_.empty()) {
                    ra_edit_field_ = 0;
                    ra_token_persisted_ = false;
                    ra_client_.login_with_password(ra_username_input_, ra_password_input_);
                    ra_password_input_.clear();
                } else {
                    ra_edit_field_ = 0;
                }
            } else if (ch == 27) {
                ra_edit_field_ = 0;
            } else if (ch >= 32 && ch < 127 && target->size() < max_len) {
                target->push_back(static_cast<char>(ch));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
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
                        save_global_config(state_.paths.root_dir, global_cfg_);
                    }
                } else if (ch == 27) {
                    coop_edit_field_ = 0;
                    save_global_config(state_.paths.root_dir, global_cfg_);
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
                drag_fn(drag_id == "tr_scroll" ? std::clamp(vnorm, 0.0f, 1.0f) : std::clamp(norm, 0.0f, 1.0f));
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
            if (!hovered_id_.empty()) {
                gamepad_nav_active_ = false;
                audio_.play(SoundCue::Hover);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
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
                const float norm = (matched.id == "tr_scroll")
                    ? (d.y - matched.rect.top) / std::max(1.0f, matched.rect.bottom - matched.rect.top)
                    : (d.x - matched.rect.left) / std::max(1.0f, matched.rect.right - matched.rect.left);
                matched.on_drag(std::clamp(norm, 0.0f, 1.0f));
                audio_.play(SoundCue::Click);
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (matched.on_click) {
                if (matched.id != "home_play" && matched.id.rfind("nav_", 0) != 0 && matched.id.rfind("trilogy_card_", 0) != 0)
                    audio_.play(SoundCue::Click);
                matched.on_click();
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
    case WM_RBUTTONDOWN:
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
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (reader_open_) {
            reader_turn_page(delta > 0 ? -1 : 1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (page_ == Page::Settings) {
            settings_scroll_ = std::clamp(settings_scroll_ - (delta > 0 ? 48.0f : -48.0f), 0.0f, settings_max_scroll_);
        } else if (page_ == Page::Trophies) {
            if (trophy_source_ == 1) {
                ra_scroll_ = std::max(0, ra_scroll_ + (delta > 0 ? -1 : 1));
            } else {
                trophy_scroll_ = std::max(0, trophy_scroll_ + (delta > 0 ? -1 : 1));
            }
        } else if (page_ == Page::SavesMedia) {
            media_scroll_ = std::clamp(media_scroll_ - (delta > 0 ? 64.0f : -64.0f), 0.0f, media_max_scroll_);
        } else if (page_ == Page::Tools && tools_subtab_ == 1) {
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_ - (delta > 0 ? 60.0f : -60.0f), 0.0f, tools_mods_max_scroll_);
        } else if (page_ == Page::Library) {
            library_scroll_ = std::clamp(library_scroll_ - (delta > 0 ? 64.0f : -64.0f), 0.0f, library_max_scroll_);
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
        if (page_ == Page::CardAlbum && card_inspect_id_.empty() && !card_rules_open_) {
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
        if (page_ == Page::Trophies && trophy_source_ == 1 && ra_edit_field_ != 0) {
            if (wp == VK_ESCAPE) {
                ra_edit_field_ = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (page_ == Page::Coop && coop_edit_field_ != 0) {
            if (wp == VK_RETURN || wp == VK_ESCAPE) {
                coop_edit_field_ = 0;
                save_global_config(state_.paths.root_dir, global_cfg_);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;  // Let WM_CHAR handle typing (Space, letters, Backspace) without triggering navigation
        }
        if (page_ == Page::RingDojo && (wp == VK_SPACE || wp == VK_RETURN)) {
            trigger_ring_dojo_press();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            gamepad_back();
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
    case kWmGameExited:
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
        trilogy_summaries_ = load_trilogy_summaries(state_.paths.root_dir);
        audio_.set_enabled(global_cfg_.chimes);
        audio_.set_volume(state_.settings.chime_volume);
        ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        if (!state_.trophies.empty()) {
            show_toast("Welcome back!  " + std::to_string(state_.trophies_unlocked) + " / " +
                       std::to_string(state_.trophies.size()) + " Trophies unlocked");
        } else {
            show_toast(std::string("Welcome back to ") + game_profile(active_game_).full_title);
        }
        start_anim_timer();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && page_ == Page::Tools && tools_subtab_ == 1) {
            refresh_all(state_);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_DESTROY:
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
    start_anim_timer();
    start_update_check();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

}  // namespace launcher
