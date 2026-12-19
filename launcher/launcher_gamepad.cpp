// Written by NFG.
// Shadow Hearts: Nocturne Launcher - XInput/WinMM HID Gamepad Navigation (extracted from launcher_app.cpp)
#include "launcher_internal.hpp"
#include "../host/button_prompts.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <string>

#ifdef _WIN32
#include <mmsystem.h>
#ifdef DrawText
#undef DrawText
#endif
#endif

namespace launcher {
namespace {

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
    nocturne::prompts::Family family = nocturne::prompts::Family::Generic;  // for Button Icons on Auto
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
                out.family = nocturne::prompts::Family::Xbox;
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
    // 2. Native WinMM HID fallback across slots 0..15 (PS5 DualSense, DS4, Switch Pro, DirectInput gamepads)
    // Cache the connected slot & JOYCAPSW so idle polling with 0 controllers only scans every 500 ms.
    static int s_winmm_slot = -1;
    static JOYCAPSW s_winmm_caps{};
    static bool s_winmm_has_caps = false;
    static ULONGLONG s_winmm_last_scan_ms = 0;

    auto decode_winmm = [&](UINT id, const JOYINFOEX &ji, const JOYCAPSW &caps, bool has_caps) {
        out.connected = true;
        out.is_winmm = true;
        out.is_sony = has_caps && (caps.wMid == 0x054Cu);       // Sony Interactive Entertainment (DS4 / DualSense)
        out.family = has_caps ? nocturne::prompts::family_for_usb(caps.wMid, caps.wPid) : nocturne::prompts::Family::Generic;
        const bool is_nintendo = has_caps && (caps.wMid == 0x057Eu);  // Nintendo (Switch Pro / Joy-Con / Switch-mode pads)
        const bool is_switch_wired_hid =
            has_caps && caps.wNumButtons == 14u &&
            (caps.wMid == 0x0E6Fu || caps.wMid == 0x0F0Du || caps.wMid == 0x20D6u);  // PDP / HORI / PowerA Switch USB HID
        if (is_switch_wired_hid) out.family = nocturne::prompts::Family::Nintendo;
        (void)id;

        const DWORD btn = ji.dwButtons;
        // Reject uninitialized or noisy WinMM HID reports (e.g., Switch Pro over USB
        // without the 0x80 handshake, which streams raw status packets as stuck/garbage bits).
        if (std::popcount(static_cast<std::uint32_t>(btn)) >= 5) {
            return;
        }
        if (is_nintendo && ji.dwXpos == 0u && ji.dwYpos == 0u) {
            return;
        }

        // POV hat (hundredths of a degree; 65535 = centered), only on a device that says it has one
        if ((caps.wCaps & JOYCAPS_HASPOV) && ji.dwPOV != 65535u && ji.dwPOV <= 36000u) {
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
    };

    if (s_winmm_slot >= 0) {
        JOYINFOEX ji{};
        ji.dwSize = sizeof(ji);
        ji.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(static_cast<UINT>(s_winmm_slot), &ji) == JOYERR_NOERROR) {
            decode_winmm(static_cast<UINT>(s_winmm_slot), ji, s_winmm_caps, s_winmm_has_caps);
            return out;
        }
        s_winmm_slot = -1;
        s_winmm_has_caps = false;
    }

    const ULONGLONG now_ms = GetTickCount64();
    if (now_ms - s_winmm_last_scan_ms >= 500ull) {
        s_winmm_last_scan_ms = now_ms;
        for (UINT id = 0; id < 16; ++id) {
            JOYINFOEX ji{};
            ji.dwSize = sizeof(ji);
            ji.dwFlags = JOY_RETURNALL;
            if (joyGetPosEx(id, &ji) != JOYERR_NOERROR) continue;
            // WinMM lists every HID device that calls itself a joystick, not only pads. Some gaming mice add one (an ASUS
            // mouse, VID 0B05, shows 0 axes, 0 buttons, X 0, Y 0, POV 0), which read as Up held forever and scrolled the
            // launcher up on its own. Only a device with a stick and buttons counts, and the scan goes on past the others.
            JOYCAPSW caps{};
            if (joyGetDevCapsW(id, &caps, sizeof(caps)) != JOYERR_NOERROR || caps.wNumAxes < 2u || caps.wNumButtons < 4u) continue;
            s_winmm_slot = static_cast<int>(id);
            s_winmm_caps = caps;
            s_winmm_has_caps = true;
            decode_winmm(id, ji, s_winmm_caps, s_winmm_has_caps);
            return out;
        }
    }
    return out;
}
#endif

}  // namespace

namespace {
bool is_navigable_hit_id(const std::string &id) {
    if (LauncherApp::is_non_interactive_hit_id(id)) return false;
    if (id == "tb_min" || id == "tb_max" || id == "tb_close" ||
        id == "win_min" || id == "win_close") return false;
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
    if (any_modal_open() || page_ == Page::SetupWizard || updates_page_active_) return;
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
    // Cycle only the valid per-game hub sidebar tabs (respecting [BETA] visibility for Tools & Co-op)
    std::vector<Page> sidebar_pages = {
        Page::Home, Page::Settings, Page::Trophies, Page::CardAlbum,
        Page::SavesMedia
    };
    if (global_cfg_.experimental_beta) {
        sidebar_pages.push_back(Page::Tools);
        sidebar_pages.push_back(Page::Coop);
    }
    sidebar_pages.push_back(Page::RingDojo);
    const int kTabCount = static_cast<int>(sidebar_pages.size());
    int cur_idx = 0;
    for (int i = 0; i < kTabCount; ++i) {
        if (sidebar_pages[i] == page_) { cur_idx = i; break; }
    }
    const int next_idx = ((cur_idx + delta) % kTabCount + kTabCount) % kTabCount;
    const Page next_page = sidebar_pages[next_idx];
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
    if (reader_open_ && dx != 0 && dy == 0) {
        reader_turn_page(dx);
        audio_.play(SoundCue::PageTurn);
        return;
    }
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
        const float scale_step = (active_game_ == GameId::Koudelka) ? (1.0f / 7.0f) : (1.0f / 11.0f);
        const float step = (cur->id == "set_scale") ? scale_step
                         : (cur->id == "set_mvol" && state_.settings.volume_boost) ? 0.025f
                         : 0.05f;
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
        if (credit_proof_open_) {
            credit_proof_scroll_ = std::clamp(credit_proof_scroll_ + step, 0.0f, credit_proof_max_scroll_);
        } else if (page_ == Page::Settings) {
            settings_scroll_ = std::clamp(settings_scroll_ + step, 0.0f, settings_max_scroll_);
        } else if (page_ == Page::Trophies) {
            if (archives_subtab_ == 1) media_scroll_ = std::clamp(media_scroll_ + step, 0.0f, media_max_scroll_);
            else trophy_scroll_ = std::max(0, trophy_scroll_ + (dy > 0 ? 2 : -2));
        } else if (page_ == Page::SavesMedia) {
            media_scroll_ = std::clamp(media_scroll_ + step, 0.0f, media_max_scroll_);
        } else if (page_ == Page::Tools && tools_subtab_ == 1) {
            tools_mods_scroll_ = std::clamp(tools_mods_scroll_ + step, 0.0f, tools_mods_max_scroll_);
        } else if (page_ == Page::Library) {
            library_scroll_ = std::clamp(library_scroll_ + step, 0.0f, library_max_scroll_);
        } else if (page_ == Page::Links && links_subtab_ == 1) {
            credits_scroll_ = std::clamp(credits_scroll_ + step, 0.0f, credits_max_scroll_);
        } else if (page_ == Page::Links) {
            links_scroll_ = std::clamp(links_scroll_ + step, 0.0f, links_max_scroll_);
        } else if (page_ == Page::CardAlbum && card_inspect_id_.empty()) {
            if (card_view_mode_ == 0) {
                card_binder_spread_ = std::clamp(card_binder_spread_ + (dy > 0 ? 1 : -1), 0, card_binder_max_spread_);
            } else if (card_view_mode_ == 1) {
                card_deck_scroll_ = std::clamp(card_deck_scroll_ + step, 0.0f, card_deck_max_scroll_);
            }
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
    const bool silent_click = (LauncherApp::is_non_interactive_hit_id(matched.id) ||
                               matched.id == "home_play" || matched.id == "home_continue" ||
                               matched.id.rfind("play_slot_", 0) == 0 || matched.id.rfind("nav_", 0) == 0 ||
                               matched.id.rfind("trilogy_card_", 0) == 0);
    const std::uint64_t seq_before = audio_.play_seq();
    matched.on_click();
    if (!silent_click && audio_.play_seq() == seq_before) audio_.play(SoundCue::Click);
    return true;
}

void LauncherApp::gamepad_back() {
    gamepad_nav_active_ = true;
    if (reader_open_) {
        close_library_reader();
        audio_.play(SoundCue::Back);
        return;
    }
    if (kdl_subs_modal_open_) {
        kdl_subs_modal_open_ = false;
        audio_.play(SoundCue::Back);
        return;
    }
    if (mc_place_step_ != 0) {
        memcard_placement_back();
        audio_.play(SoundCue::Back);
        return;
    }
    if (mc_xfer_mode_ != 0) {
        if (!mc_xfer_dup_.empty()) mc_xfer_dup_.clear();  // back to the card list
        else mc_xfer_mode_ = 0;
        audio_.play(SoundCue::Back);
        return;
    }
    if (card_packs_modal_open_) {
        card_packs_modal_open_ = false;
        card_packs_edit_field_ = 0;
        audio_.play(SoundCue::Back);
        return;
    }
    if (card_rules_open_) {
        card_rules_open_ = false;
        if (!card_collection_.duel_rules_seen) {
            card_collection_.duel_rules_seen = true;
            card_collection_.save();
        }
        audio_.play(SoundCue::Back);
        return;
    }
    if (!card_inspect_id_.empty()) {
        card_inspect_id_.clear();
        audio_.play(SoundCue::Back);
        return;
    }
    if (!lightbox_image_.empty()) {
        lightbox_image_.clear();
        audio_.play(SoundCue::Back);
        return;
    }
    if (lang_popup_open_) {
        lang_popup_open_ = false;
        audio_.play(SoundCue::Back);
        return;
    }
    if (credit_proof_open_) {
        credit_proof_open_ = false;
        audio_.play(SoundCue::Back);
        return;
    }
    if (credits_rules_open_) {
        credits_rules_open_ = false;
        audio_.play(SoundCue::Back);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(bug_mu_);
        if (bug_modal_open_) {
            if (!bug_running_) {
                bug_modal_open_ = false;
                audio_.play(SoundCue::Back);
            }
            return;
        }
    }
    {
        std::lock_guard<std::mutex> lk(quick_upd_mu_);
        if (quick_upd_open_) {
            if (!quick_upd_running_) {
                quick_upd_open_ = false;
                audio_.play(SoundCue::Back);
            }
            return;
        }
    }
    if (dev_branch_modal_step_ > 0) {
        dev_branch_modal_step_ = 0;
        dev_branch_pending_.clear();
        audio_.play(SoundCue::Back);
        return;
    }
    if (launcher_settings_open_) {
        launcher_settings_open_ = false;
        audio_.play(SoundCue::Back);
        return;
    }
    if (updates_page_active_) {
        updates_page_active_ = false;
        audio_.play(SoundCue::Back);
        return;
    }
    if (mc_armed_delete_idx_ >= 0) {
        mc_armed_delete_idx_ = -1;
        audio_.play(SoundCue::Back);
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
        audio_.play(SoundCue::Back);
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

    // 1. Rules Grimoire Modal / Card Packs Modal open -> let standard modal nav handle Card Packs; A / B / Start closes Rules!
    if (card_packs_modal_open_) {
        return false;
    }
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
        if (pressed & GP_B) {
            audio_.stop_sfx();
            if (npc_duel_mode_) {
                if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            } else {
                card_view_mode_ = 0;
                sync_card_music(false);
            }
            audio_.play(SoundCue::Back);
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
                    card_last_reward_msg_ = nocturne::i18n::tr_fmt("launcher.duel.claimed", "Card claimed: [{0}] {1}", {card_text::rarity(drop.rarity), dd ? dd->name : drop.card_id});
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
                        show_toast(nocturne::i18n::tr("launcher.toast.card_channeled", "Card channeled: +1 Soul Energy and +1 Sanity"));
                        return true;
                    }
                }
            }
            if (pressed & GP_B) {
                audio_.stop_sfx();
                if (npc_duel_mode_) {
                    if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                } else {
                    card_view_mode_ = 0;
                    sync_card_music(false);
                }
                audio_.play(SoundCue::Back);
                return true;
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
                        show_toast(nocturne::i18n::tr_fmt("launcher.toast.card_no_energy", "Not enough Soul Energy, or no valid target, for Pillar {0}", {std::to_string(duel_gp_pillar_idx_ + 1)}));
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
    // Button Icons on Auto: the launcher's prompts follow the controller once a button is pressed.
    if (pressed != 0u && nocturne::prompts::used_controller(sample.family) && hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);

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
            gamepad_back();
            gp_action_cooldown_until_ = time_sec_ + 0.20f;
            dirty = true;
        } else if (pressed & GP_START) {
            if (any_modal_open()) return;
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
            if (any_modal_open() && !lang_popup_open_) return;
            gamepad_nav_active_ = true;
            if (page_ == Page::Trilogy || lang_popup_open_) {
                nocturne::i18n::reload();
                launcher_settings_open_ = false;
                lang_popup_open_ = !lang_popup_open_;
                focused_id_.clear();
                audio_.play(SoundCue::TabSwitch);
                dirty = true;
            } else if (page_ == Page::SavesMedia && global_cfg_.experimental_beta) {
                saves_subtab_ = 1 - saves_subtab_;
                media_scroll_ = 0.0f;
                armed_delete_slot_ = -1;
                focused_id_.clear();
                audio_.play(SoundCue::TabSwitch);
                dirty = true;
            } else if (page_ == Page::Tools) {
                tools_subtab_ = global_cfg_.experimental_beta ? (1 - tools_subtab_) : 0;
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
            if (any_modal_open()) return;
            gamepad_nav_active_ = true;
            if (page_ == Page::Tools && tools_subtab_ == 1) {
                packs_view_mode_ = (packs_view_mode_ + 1) % 5;
                tools_mods_scroll_ = 0.0f;
                config_mod_index_ = -1;
                focused_id_.clear();
                audio_.play(SoundCue::TabSwitch);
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


}  // namespace launcher
