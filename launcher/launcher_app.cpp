#include "launcher_internal.hpp"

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
    bool is_winmm = false;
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
                out.is_winmm = false;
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
            out.is_winmm = true;
            JOYCAPSW caps{};
            const bool has_caps = (joyGetDevCapsW(id, &caps, sizeof(caps)) == JOYERR_NOERROR);
            out.is_sony = has_caps && (caps.wMid == 0x054Cu);       // Sony Interactive Entertainment (DS4 / DualSense)
            const bool is_nintendo = has_caps && (caps.wMid == 0x057Eu);  // Nintendo (Switch Pro / Joy-Con / Switch-mode pads)
            const bool is_switch_wired_hid =
                has_caps && caps.wNumButtons == 14u &&
                (caps.wMid == 0x0E6Fu || caps.wMid == 0x0F0Du || caps.wMid == 0x20D6u);  // PDP / HORI / PowerA Switch USB HID

            const DWORD btn = ji.dwButtons;
            // Reject uninitialized or noisy WinMM HID reports (e.g., Switch Pro over USB
            // without the 0x80 handshake, which streams raw status packets as stuck/garbage bits).
            if (std::popcount(static_cast<std::uint32_t>(btn)) >= 5) {
                return out;
            }
            if (is_nintendo && ji.dwXpos == 0u && ji.dwYpos == 0u) {
                return out;
            }

            // POV hat (hundredths of a degree; 65535 = centered)
            if (ji.dwPOV != 65535u && ji.dwPOV <= 36000u) {
                if (ji.dwPOV <= 4500u || ji.dwPOV >= 31500u) out.mask |= GP_UP;
                if (ji.dwPOV >= 4500u && ji.dwPOV <= 13500u) out.mask |= GP_RIGHT;
                if (ji.dwPOV >= 13500u && ji.dwPOV <= 22500u) out.mask |= GP_DOWN;
                if (ji.dwPOV >= 22500u && ji.dwPOV <= 31500u) out.mask |= GP_LEFT;
            }
            // Left stick (respect reported axis caps; default 0..65535, center ~32768)
            if (!has_caps || caps.wNumAxes >= 2) {
                const DWORD xmin = (has_caps && caps.wXmax > caps.wXmin) ? caps.wXmin : 0u;
                const DWORD xmax = (has_caps && caps.wXmax > caps.wXmin) ? caps.wXmax : 65535u;
                const DWORD ymin = (has_caps && caps.wYmax > caps.wYmin) ? caps.wYmin : 0u;
                const DWORD ymax = (has_caps && caps.wYmax > caps.wYmin) ? caps.wYmax : 65535u;
                const DWORD xlo = xmin + static_cast<DWORD>((static_cast<std::uint64_t>(xmax - xmin) * 275u) / 1000u);
                const DWORD xhi = xmin + static_cast<DWORD>((static_cast<std::uint64_t>(xmax - xmin) * 725u) / 1000u);
                const DWORD ylo = ymin + static_cast<DWORD>((static_cast<std::uint64_t>(ymax - ymin) * 275u) / 1000u);
                const DWORD yhi = ymin + static_cast<DWORD>((static_cast<std::uint64_t>(ymax - ymin) * 725u) / 1000u);
                if (ji.dwYpos < ylo) out.mask |= GP_UP;
                if (ji.dwYpos > yhi) out.mask |= GP_DOWN;
                if (ji.dwXpos < xlo) out.mask |= GP_LEFT;
                if (ji.dwXpos > xhi) out.mask |= GP_RIGHT;
            }

            if (out.is_sony) {
                // DS4/DualSense Windows HID: bit0=Square, bit1=Cross, bit2=Circle, bit3=Triangle, bit4=L1, bit5=R1, bit9=Options
                if (btn & (1u << 0)) out.mask |= GP_X;
                if (btn & (1u << 1)) out.mask |= GP_A;
                if (btn & (1u << 2)) out.mask |= GP_B;
                if (btn & (1u << 3)) out.mask |= GP_Y;
                if (btn & (1u << 4)) out.mask |= GP_LB;
                if (btn & (1u << 5)) out.mask |= GP_RB;
                if (btn & (1u << 9)) out.mask |= GP_START;
            } else if (is_nintendo) {
                // Nintendo Switch Pro Windows HID: bit0=B, bit1=A, bit2=Y, bit3=X, bit4=L, bit5=R, bit6=ZL, bit7=ZR, bit9=Plus(+)
                if (btn & (1u << 0)) out.mask |= GP_B;
                if (btn & (1u << 1)) out.mask |= GP_A;
                if (btn & (1u << 2)) out.mask |= GP_Y;
                if (btn & (1u << 3)) out.mask |= GP_X;
                if (btn & (1u << 4)) out.mask |= GP_LB;
                if (btn & (1u << 5)) out.mask |= GP_RB;
                if (btn & (1u << 9)) out.mask |= GP_START;
            } else if (is_switch_wired_hid) {
                // Licensed Switch 14-button USB HID (PDP 0x0E6F / HORI 0x0F0D / PowerA 0x20D6):
                // bit0=Y, bit1=B, bit2=A, bit3=X, bit4=L, bit5=R, bit6=ZL, bit7=ZR, bit8=Minus, bit9=Plus(+)
                if (btn & (1u << 0)) out.mask |= GP_X;
                if (btn & (1u << 1)) out.mask |= GP_B;
                if (btn & (1u << 2)) out.mask |= GP_A;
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
    if (catalog_thread_.joinable()) {
        catalog_thread_.join();
    }
    if (setup_thread_.joinable()) {
        setup_thread_.join();
    }
    if (credits_fetch_thread_.joinable()) {
        credits_fetch_thread_.join();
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
        saves_subtab_ = 0;
        tools_subtab_ = 0;
        armed_delete_slot_ = -1;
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

namespace {
std::string tooltip_for_control_id(const std::string &id) {
    const char *fallback = nullptr;
    if (id == "set_scale") fallback = "Multiplies the original PS1/PS2 internal rendering resolution (e.g. 4x = ~1440p/4K crispness). Higher values sharpen 3D geometry and text at higher GPU cost.";
    else if (id == "set_aspect") fallback = "Output aspect ratio. Auto matches your monitor; 16:9 / 21:9 / 32:9 work best with True Hor+ Widescreen enabled.";
    else if (id == "set_api") fallback = "Selects the GPU backend. Auto tries Vulkan first and falls back to Direct3D 12 automatically.";
    else if (id == "set_pm") fallback = "Mailbox: low-latency tear-free VSync (recommended). Fifo: standard locked VSync. Immediate: uncapped lowest latency (may tear).";
    else if (id == "set_kdl_rend") fallback = "D3D11 HW renders Koudelka at high resolution with PGXP and filters. CPU Soft uses authentic 1x PS1 software rasterization.";
    else if (id == "set_kdl_f3d") fallback = "Texture filtering for Koudelka's 3D characters and objects. Nearest = crisp PS1 pixels; Sharp = clean HD edges without blur.";
    else if (id == "set_kdl_preset") fallback = "Color & post-processing look for Koudelka (Raw PS1, atmospheric Noir, Crisp HD, or Vibrant).";
    else if (id == "set_hud_anchor") fallback = "Keeps 2D menus, battle HUD, and the Judgment Ring centered in a clean 4:3/16:9 safe zone on widescreen/ultrawide displays.";
    else if (id == "set_lod_bias") fallback = "Adjusts PS2 mipmap sharpness. Slightly negative values (-0.5) sharpen distant textures; too low can cause shimmering.";
    else if (id == "set_turbo") fallback = "Fast-forward multiplier when holding Tab / F3 / Select+R2 (or toggling L3). Max runs uncapped.";
    else if (id == "set_theme") fallback = "Changes the Launcher accent palette and in-game Trophy unlock toast style.";
    else if (id == "set_vram_budget") fallback = "Caps the GPU HD Texture Replacement pool (PS2_VRAM_BUDGET_MB). Auto uses the largest safe pool up to the 512 MiB WebGPU shader limit; lower values help 2-4 GB GPUs.";
    else if (id == "set_fsr") fallback = "AMD FidelityFX Super Resolution 1.0 edge-adaptive upscaling. Sharpens lower internal scales to fill 1440p/4K monitors.";
    else if (id == "set_cas") fallback = "AMD Contrast Adaptive Sharpening strength. Adds crisp detail without ringing artifacts.";
    else if (id == "set_aa") fallback = "Post-process anti-aliasing to smooth jagged polygon edges (Off, Fast FXAA, or Quality FXAA).";
    else if (id == "set_s2d") fallback = "Controls 2D text, HUD, and portrait scaling sharpness (HD Crisp-AA gives the cleanest edges).";
    else if (id == "set_crt_mask") fallback = "Optional subtle CRT phosphor grille overlay (Aperture or Shadow Mask).";
    else if (id == "set_ssao") fallback = "Screen-Space Ambient Occlusion adds soft contact shadows in corners and creases.";
    else if (id == "set_ssgi") fallback = "Screen-Space Global Illumination adds subtle bounced lighting from bright surfaces (heavier GPU cost).";
    else if (id == "set_bloom") fallback = "Soft glow around bright spells, lamps, and highlights.";
    else if (id == "set_vig") fallback = "Subtle dark gothic frame around the screen edges.";
    else if (id == "set_bright") fallback = "Adjusts overall screen brightness offset.";
    else if (id == "set_contrast") fallback = "Adjusts image contrast strength (100% = default).";
    else if (id == "set_gamma") fallback = "Adjusts display gamma curve (1.00 = default).";
    else if (id == "set_sat") fallback = "Adjusts overall color saturation (100% = original colors).";
    else if (id == "set_temp") fallback = "Shifts color temperature cooler (blue) or warmer (amber).";
    else if (id == "set_grain") fallback = "Adds subtle animated cinematic film grain.";
    else if (id == "set_mvol") fallback = "Master audio volume across the game and launcher.";
    else if (id == "set_bgm") fallback = "Music and voice volume (PS2 SPU2 Core 0).";
    else if (id == "set_sfx") fallback = "Sound effects volume (PS2 SPU2 Core 1).";
    else if (id == "set_cvol") fallback = "Launcher click chimes and in-game Trophy unlock chime volume.";
    else if (id == "set_preset_0") fallback = "Nocturne Turbo: Vulkan 4x scale, FSR Quality, CAS sharpening, and adaptive battle scaling for smooth high-FPS play.";
    else if (id == "set_preset_1") fallback = "Balanced 1080p: Vulkan 3x scale with Fast FXAA and subtle CAS sharpening — great default for most GPUs.";
    else if (id == "set_preset_2") fallback = "Authentic PS2: Original 4:3 aspect ratio and 1x native resolution with no post-processing.";
    else if (id == "set_preset_3") fallback = "4K Ultra: Vulkan 6x scale, FSR Ultra, Quality FXAA, SSAO, Bloom, and Filmic tone mapping for high-end GPUs.";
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
    else if (id == "mod_run_upscaler") fallback = "Runs the local 4x AI upscaler on PNGs already dumped in dumps/textures/ and outputs a ready-to-use HD Texture Pack.";
    else if (id == "mod_fmv_oneclick") fallback = "Extracts all cutscenes from your unpacked disc(s) and AI-upscales them into video_packs/ (.mp4).";
    else if (id == "mod_fmv_dump_all") fallback = "Extracts playable .mp4 cutscenes (with 48 kHz audio) from your unpacked disc(s) into dumps/fmv/.";
    else if (id == "mod_fmv_upscale") fallback = "AI-upscales already-dumped .mp4 cutscenes from dumps/fmv/ into video_packs/.";
    else if (id == "mod_import_zip") fallback = "Imports a .zip or .nocturne-mod archive containing a gameplay mod, HD texture pack, or HD video pack.";
    if (!fallback) return {};
    return nocturne::i18n::tr("launcher.tooltip." + id, fallback);
}
}  // namespace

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
    draw_text(rt, label, primary ? fmt_play_ : fmt_body_, rect, text_col,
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
    const D2D1_RECT_F hit{track.left - 4.0f, y + 18.0f, track.right + 4.0f, y + h};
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
        ? nocturne::i18n::tr("launcher.titlebar_collection_sub", "•  Émigré Collection  •  Native PC Ports")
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
    // Compact Country Flag Language Picker button (Left-Click / Right-Click / Gamepad Y opens dropdown)
    {
        const float fw = 42.0f;
        rx -= fw;
        const D2D1_RECT_F fr{rx, 8.0f, rx + fw, kTitlebarH - 8.0f};
        lang_flag_rect_ = fr;
        const bool hov = (hovered_id_ == "tb_lang_flag" || lang_popup_open_);
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(fr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(fr, 6.0f, 6.0f), b, 1.0f);
        }
        const D2D1_RECT_F icon_r{fr.left + 8.0f, fr.top + 6.0f, fr.right - 8.0f, fr.bottom - 6.0f};
        draw_flag_icon(rt, icon_r, nocturne::i18n::active_code());
        hits_.push_back({"tb_lang_flag", fr, [this]() {
            audio_.play(SoundCue::Click);
            nocturne::i18n::reload();
            launcher_settings_open_ = false;
            lang_popup_open_ = !lang_popup_open_;
        }, nullptr, false});
        register_tooltip(fr, nocturne::i18n::tr_fmt("launcher.tooltip.lang_flag",
            "Language: {0} — Click / Right-Click (or press Y / △ on controller) to choose language.",
            {nocturne::i18n::active_native_name()}));
        rx -= 8.0f;
    }
    // Compact GitHub Repository Icon Button (opens main or nightly branch matching active channel)
    {
        const float gw = 36.0f;
        rx -= gw;
        const D2D1_RECT_F gr{rx, 8.0f, rx + gw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_github");
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.card_hover : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(gr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(gr, 6.0f, 6.0f), b, 1.0f);
        }
        draw_github_icon(rt, D2D1::RectF(gr.left + 6.0f, gr.top + 3.0f, gr.right - 6.0f, gr.bottom - 3.0f),
                         hov ? col_rgba(255, 250, 236) : pal.accent);
        const bool is_nightly = (global_cfg_.update_channel == "nightly");
        hits_.push_back({"tb_github", gr, [this, is_nightly]() {
            audio_.play(SoundCue::Click);
            const wchar_t *url = is_nightly
                ? L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly"
                : L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne";
            ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
        }, nullptr, false});
        register_tooltip(gr, is_nightly
            ? nocturne::i18n::tr("launcher.tooltip.github_nightly", "Open Shadow Hearts: Nocturne on GitHub (Nightly branch).")
            : nocturne::i18n::tr("launcher.tooltip.github_main", "Open Shadow Hearts: Nocturne on GitHub (Main page)."));
        rx -= 8.0f;
    }
    // Official Reddit Community Icon Button (r/ShadowHeartsNocturne)
    {
        const float rw = 36.0f;
        rx -= rw;
        const D2D1_RECT_F rr{rx, 8.0f, rx + rw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_reddit");
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? col_rgba(58, 28, 24, 0.92f) : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? col_rgba(255, 110, 56) : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 6.0f, 6.0f), b, 1.0f);
        }
        draw_reddit_icon(rt, D2D1::RectF(rr.left + 6.0f, rr.top + 3.0f, rr.right - 6.0f, rr.bottom - 3.0f),
                         hov ? col_rgba(255, 128, 72) : col_rgba(235, 118, 74),
                         col_rgba(20, 20, 32));
        hits_.push_back({"tb_reddit", rr, [this]() {
            audio_.play(SoundCue::Click);
            ShellExecuteW(nullptr, L"open", kNocturneRedditUrlW, nullptr, nullptr, SW_SHOWNORMAL);
        }, nullptr, false});
        register_tooltip(rr, nocturne::i18n::tr("launcher.tooltip.reddit",
            "Join r/ShadowHeartsNocturne on Reddit — talk mods, HD packs, feature suggestions & Nocturne news."));
        rx -= 8.0f;
    }
    // 1-Click Bug Report & Diagnostic Stat Sheet Button
    {
        const float bw = 36.0f;
        rx -= bw;
        const D2D1_RECT_F br{rx, 8.0f, rx + bw, kTitlebarH - 8.0f};
        const bool hov = (hovered_id_ == "tb_bug_report");
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? with_a(pal.accent_crimson, 0.78f) : col_rgba(20, 20, 32, 0.72f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), b);
        }
        if (ID2D1SolidColorBrush *b = solid_brush(rt, hov ? pal.border_hi : with_a(pal.border, 0.55f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(br, 6.0f, 6.0f), b, 1.0f);
        }
        draw_bug_icon(rt, D2D1::RectF(br.left + 6.0f, br.top + 3.0f, br.right - 6.0f, br.bottom - 3.0f),
                      hov ? col_rgba(255, 250, 236) : pal.accent);
        hits_.push_back({"tb_bug_report", br, [this]() {
            audio_.play(SoundCue::Click);
            open_bug_report_modal();
        }, nullptr, false});
        register_tooltip(br, nocturne::i18n::tr("launcher.tooltip.bug_report",
            "Report a Bug or Feature Request — auto-collects hardware, disc serials, settings & privacy-scrubbed logs."));
        rx -= 8.0f;
    }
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
            res.error = "Updater script not found. Re-run Install Shadow Hearts Nocturne.cmd in this folder (saves & games are preserved), or verify source_repo in launcher.ini.";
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
    hover_tooltip_text_ = text;
}

void LauncherApp::render_hover_tooltip(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (hover_tooltip_text_.empty() || !dwrite_factory_ || !fmt_small_) return;
    if (!lightbox_image_.empty() || !card_inspect_id_.empty() || card_rules_open_ || reader_open_) return;

    const std::wstring ws = utf8_to_wide(hover_tooltip_text_);
    if (ws.empty()) return;

    constexpr float kMaxTextW = 360.0f;
    constexpr float kPadX = 12.0f;
    constexpr float kPadY = 8.0f;
    IDWriteTextLayout *layout = nullptr;
    if (FAILED(dwrite_factory_->CreateTextLayout(ws.c_str(), static_cast<UINT32>(ws.size()),
                                                 fmt_small_, kMaxTextW, 240.0f, &layout)) || !layout) {
        return;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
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
        rt->DrawTextLayout(D2D1::Point2F(tx + kPadX, ty + kPadY), layout, tb, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    layout->Release();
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
        draw_flag_icon(rt, fl, L.code);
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
            save_global_config(state_.paths.root_dir, global_cfg_);
            lang_popup_open_ = false;
            show_toast(nocturne::i18n::tr_fmt("launcher.lang_changed_toast", "Language: {0}", {nname}));
        }, nullptr, false});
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

void LauncherApp::render_frame(ID2D1RenderTarget *rt, float w, float h) {
    hits_.clear();
    hover_tooltip_text_.clear();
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

    render_focus_ring(rt, pal);
    render_status_toast(rt, w, h, pal);
    render_launcher_settings_modal(rt, w, h, pal);
    render_quick_update_modal(rt, w, h, pal);
    render_bug_report_modal(rt, w, h, pal);
    render_credits_rules_modal(rt, w, h, pal);
    render_lang_popup(rt, w, h, pal);
    render_hover_tooltip(rt, w, h, pal);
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
    state_.settings.experimental_beta = global_cfg_.experimental_beta;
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
    SetEnvironmentVariableW(L"PS2_ACTIVE_MODS",
        global_cfg_.experimental_beta ? utf8_to_wide(state_.settings.active_mods).c_str() : L"");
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

    // On the vertical Soul Chronicle timeline rail, pressing Right jumps straight to the right-side PLAY button
    if (page_ == Page::Trilogy && dx > 0 && dy == 0 && cur->id.rfind("trilogy_card_", 0) == 0) {
        for (const auto &h : hits_) {
            if (h.id == "animus_play_now") {
                focused_id_ = h.id;
                audio_.play(SoundCue::Hover);
                return;
            }
        }
    }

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
    {
        std::lock_guard<std::mutex> lk(bug_mu_);
        if (bug_modal_open_) {
            if (!bug_running_) {
                bug_modal_open_ = false;
                audio_.play(SoundCue::Click);
            }
            return;
        }
    }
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
    if (page_ == Page::Links && card_album_from_trilogy_) {
        page_ = Page::Trilogy;
        audio_.play(SoundCue::TabSwitch);
        return;
    }
    if (page_ == Page::SetupWizard && !setup_building_) {
        page_ = Page::Trilogy;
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
        gp_primed_ = false;
        gp_prev_mask_ = 0;
        gp_raw_prev_mask_ = 0;
        gp_repeat_dx_ = gp_repeat_dy_ = 0;
        return;
    }
    const GamepadSample sample = sample_system_gamepad();
    gamepad_connected_ = sample.connected;
    gamepad_is_sony_ = sample.is_sony;
    if (!sample.connected) {
        gp_primed_ = false;
        gp_prev_mask_ = 0;
        gp_raw_prev_mask_ = 0;
        gp_repeat_dx_ = gp_repeat_dy_ = 0;
        return;
    }

    // Seed baseline on first connected poll (startup, focus gain, or plug-in)
    // so held/stuck bits or uninitialized HID reports never fire on frame 1.
    if (!gp_primed_) {
        gp_primed_ = true;
        gp_prev_mask_ = sample.mask;
        gp_raw_prev_mask_ = sample.mask;
        gp_repeat_dx_ = gp_repeat_dy_ = 0;
        return;
    }

    // For WinMM HID pads, require any newly raised bit to persist across two
    // consecutive 16 ms polls to filter 1-frame USB HID noise/flicker.
    std::uint32_t m = sample.mask;
    if (sample.is_winmm) {
        const std::uint32_t newly_raised = m & ~gp_prev_mask_;
        const std::uint32_t confirmed_raised = newly_raised & gp_raw_prev_mask_;
        m = (m & gp_prev_mask_) | confirmed_raised;
    }
    gp_raw_prev_mask_ = sample.mask;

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
    const bool action_ready = (time_sec_ >= gp_action_cooldown_until_);
    if (action_ready) {
        if (pressed & GP_LB) {
            gamepad_switch_page(-1);
            gp_action_cooldown_until_ = time_sec_ + 0.15f;
            dirty = true;
        } else if (pressed & GP_RB) {
            gamepad_switch_page(+1);
            gp_action_cooldown_until_ = time_sec_ + 0.15f;
            dirty = true;
        } else if (pressed & GP_A) {
            if (gamepad_activate()) {
                gp_action_cooldown_until_ = time_sec_ + 0.25f;
                dirty = true;
            }
        } else if (pressed & GP_B) {
            if (lang_popup_open_) {
                lang_popup_open_ = false;
                audio_.play(SoundCue::Click);
            } else if (launcher_settings_open_) {
                launcher_settings_open_ = false;
                audio_.play(SoundCue::Click);
            } else {
                gamepad_back();
            }
            gp_action_cooldown_until_ = time_sec_ + 0.20f;
            dirty = true;
        } else if (pressed & GP_START) {
            gamepad_nav_active_ = true;
            if (page_ == Page::Trilogy) {
                if (gamepad_activate()) {
                    gp_action_cooldown_until_ = time_sec_ + 0.25f;
                    dirty = true;
                }
            } else if (state_.ready_to_play) {
                if (focused_id_ == "home_continue" && state_.latest_slot >= 0) launch_game(state_.latest_slot);
                else launch_game(-1);
                gp_action_cooldown_until_ = time_sec_ + 0.25f;
                dirty = true;
            }
        } else if (pressed & GP_Y) {
            gamepad_nav_active_ = true;
            if (page_ == Page::Trilogy || lang_popup_open_) {
                nocturne::i18n::reload();
                launcher_settings_open_ = false;
                lang_popup_open_ = !lang_popup_open_;
                focused_id_.clear();
                audio_.play(SoundCue::TabSwitch);
                dirty = true;
            } else if (page_ == Page::SavesMedia) {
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
        } else if (pressed & GP_X) {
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
            const bool busy_anim = (page_ == Page::SetupWizard && (setup_building_ || setup_scanning_)) ||
                                   updates_page_active_ || page_ == Page::RingDojo || page_ == Page::Coop;
            if (!foreground && !busy_anim) {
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
    case WM_RBUTTONDOWN: {
        const D2D1_POINT_2F rpt = to_logical(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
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
            settings_scroll_ = std::clamp(settings_scroll_ - (delta > 0 ? 48.0f : -48.0f), 0.0f, settings_max_scroll_);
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
