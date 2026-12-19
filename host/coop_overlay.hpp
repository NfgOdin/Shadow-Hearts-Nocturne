// Written by NFG.
#pragma once

// Shared in-game Co-op Chat (F8) and Emote Picker (F7) overlay rendered via ui_draw::Surface
// for both nfg_ps2 (host/window.cpp) and nfg_psx (host/psx_main.cpp).

#include "coop_session.hpp"
#include "i18n.hpp"
#include "ui_draw.hpp"

#include <SDL_events.h>
#include <SDL_keyboard.h>
#include <SDL_timer.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace coop {

struct CoopOverlayState {
    bool chat_open = false;
    std::string chat_input;
    bool emote_open = false;
    int emote_selected = 0;

    bool capturing_keyboard() const { return chat_open || emote_open; }

    void open_chat() {
        emote_open = false;
        chat_open = true;
        chat_input.clear();
        SDL_StartTextInput();
    }

    void close_chat() {
        if (chat_open) {
            chat_open = false;
            chat_input.clear();
            SDL_StopTextInput();
        }
    }

    void close_emote() {
        emote_open = false;
    }

    void close_all() {
        close_chat();
        close_emote();
    }

    bool has_visible_content(const CoopSession &session) const {
        if (!session.active()) return false;
        if (chat_open || emote_open) return true;
        if (!session.settings().show_chat) return false;
        return !session.recent_chat(5u, 8500u).empty();
    }

    // Returns true if the SDL event was consumed by the chat or emote overlay.
    bool handle_sdl_event(const SDL_Event &ev, CoopSession &session, bool menu_open, bool &out_dirty) {
        if (!session.active() || menu_open) {
            if (capturing_keyboard()) {
                close_all();
                out_dirty = true;
            }
            return false;
        }

        if (chat_open) {
            if (ev.type == SDL_TEXTINPUT) {
                for (const char *p = ev.text.text; *p != '\0'; ++p) {
                    const unsigned char c = static_cast<unsigned char>(*p);
                    if (c >= 0x20u && c != 0x7Fu && chat_input.size() < 140u) {
                        chat_input.push_back(static_cast<char>(c));
                        out_dirty = true;
                    }
                }
                return true;
            }
            if (ev.type == SDL_KEYDOWN) {
                const SDL_Scancode sc = ev.key.keysym.scancode;
                if (sc == SDL_SCANCODE_ESCAPE) {
                    close_chat();
                    out_dirty = true;
                    return true;
                }
                if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
                    if (!chat_input.empty()) {
                        session.send_chat(chat_input);
                    }
                    close_chat();
                    out_dirty = true;
                    return true;
                }
                if (sc == SDL_SCANCODE_BACKSPACE) {
                    if (!chat_input.empty()) {
                        // Pop one UTF-8 codepoint
                        while (!chat_input.empty() && (static_cast<unsigned char>(chat_input.back()) & 0xC0u) == 0x80u) {
                            chat_input.pop_back();
                        }
                        if (!chat_input.empty()) chat_input.pop_back();
                        out_dirty = true;
                    }
                    return true;
                }
                return true; // swallow all keyboard presses while typing
            }
            if (ev.type == SDL_KEYUP) {
                return true;
            }
            return false;
        }

        if (emote_open) {
            if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                const SDL_Scancode sc = ev.key.keysym.scancode;
                if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F7) {
                    close_emote();
                    out_dirty = true;
                    return true;
                }
                int pick = -1;
                if (sc == SDL_SCANCODE_1 || sc == SDL_SCANCODE_KP_1) pick = 0;
                else if (sc == SDL_SCANCODE_2 || sc == SDL_SCANCODE_KP_2) pick = 1;
                else if (sc == SDL_SCANCODE_3 || sc == SDL_SCANCODE_KP_3) pick = 2;
                else if (sc == SDL_SCANCODE_4 || sc == SDL_SCANCODE_KP_4) pick = 3;
                if (pick >= 0) {
                    session.send_emote(static_cast<EmoteKind>(pick));
                    close_emote();
                    out_dirty = true;
                    return true;
                }
                if (sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_LEFT) {
                    emote_selected = (emote_selected + 3) % 4;
                    out_dirty = true;
                    return true;
                }
                if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_RIGHT) {
                    emote_selected = (emote_selected + 1) % 4;
                    out_dirty = true;
                    return true;
                }
                if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE) {
                    session.send_emote(static_cast<EmoteKind>(emote_selected));
                    close_emote();
                    out_dirty = true;
                    return true;
                }
                return true;
            }
            if (ev.type == SDL_KEYUP) {
                return true;
            }
            return false;
        }

        // Neither overlay open: check F7 (Emote Picker) and F8 (Chat)
        if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
            const SDL_Scancode sc = ev.key.keysym.scancode;
            if (sc == SDL_SCANCODE_F7) {
                emote_open = true;
                emote_selected = 0;
                out_dirty = true;
                return true;
            }
            if (sc == SDL_SCANCODE_F8) {
                open_chat();
                out_dirty = true;
                return true;
            }
        }
        return false;
    }

    static std::uint32_t slot_color(std::uint8_t slot) {
        switch (slot & 3u) {
        case 0: return ui_draw::rgba(232, 198, 112, 255); // P1 Gothic Gold
        case 1: return ui_draw::rgba(134, 202, 255, 255); // P2 Ice Blue
        case 2: return ui_draw::rgba(240, 146, 178, 255); // P3 Rose
        default: return ui_draw::rgba(132, 224, 168, 255); // P4 Emerald
        }
    }

    void draw(ui_draw::Surface &s, const CoopSession &session) const {
        if (!session.active() || !s.pixels || s.width < 200 || s.height < 160) return;

        const float scale = std::clamp(static_cast<float>(s.height) / 720.0f, 0.75f, 1.8f);
        const int font_px = std::max(12, static_cast<int>(15.0f * scale));
        const int small_px = std::max(10, static_cast<int>(12.0f * scale));
        const int line_h = std::max(18, static_cast<int>(21.0f * scale));
        const int margin = std::max(14, static_cast<int>(20.0f * scale));

        // 1. Bottom-left Chat Feed + Input Box
        const std::vector<ChatLine> lines =
            chat_open ? session.recent_chat(5u, 0u)
                      : (session.settings().show_chat ? session.recent_chat(5u, 8500u) : std::vector<ChatLine>{});

        if (chat_open || !lines.empty()) {
            const int box_w = std::min(s.width - margin * 2, std::max(320, static_cast<int>(470.0f * scale)));
            const int pad = std::max(8, static_cast<int>(10.0f * scale));
            const int input_h = chat_open ? (line_h + small_px + 12) : 0;
            const int feed_h = lines.empty() ? 0 : (static_cast<int>(lines.size()) * line_h + pad);
            const int total_h = feed_h + input_h + pad + (chat_open && lines.empty() ? 4 : 0);
            const int x0 = margin;
            const int y0 = std::max(margin, s.height - margin - total_h);

            const std::uint32_t bg = chat_open ? ui_draw::rgba(14, 12, 20, 228) : ui_draw::rgba(14, 12, 20, 178);
            const std::uint32_t border = chat_open ? ui_draw::rgba(216, 180, 88, 220) : ui_draw::rgba(150, 126, 76, 130);
            s.fill_rounded_rect(x0, y0, box_w, total_h, 8.0f, bg);
            s.stroke_rounded_rect(x0, y0, box_w, total_h, 8.0f, 1.5f, border);

            int cy = y0 + pad / 2 + 2;
            const std::uint64_t now = steady_now_ms();
            for (const auto &ln : lines) {
                int alpha = 255;
                if (!chat_open && now > ln.received_ms + 6500u) {
                    const std::uint64_t over = now - (ln.received_ms + 6500u);
                    alpha = std::max(40, 255 - static_cast<int>((over * 215u) / 2000u));
                }
                const std::string prefix = ln.sender_name + ": ";
                const auto pm = ui_draw::measure_text(ui_draw::FontStyle::Sans, font_px, true, prefix);
                const int msg_max_w = std::max(60, box_w - pad * 2 - pm.width);
                const std::string fitted = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, font_px, false, ln.text, msg_max_w);
                ui_draw::draw_text(s, x0 + pad, cy, ui_draw::FontStyle::Sans, font_px, true,
                                   prefix, ui_draw::with_alpha(slot_color(ln.sender_slot), alpha), true);
                ui_draw::draw_text(s, x0 + pad + pm.width, cy, ui_draw::FontStyle::Sans, font_px, false,
                                   fitted, ui_draw::rgba(238, 234, 226, alpha), true);
                cy += line_h;
            }

            if (chat_open) {
                const int iy = y0 + total_h - input_h - pad / 2 + 2;
                const int ih = line_h + 6;
                s.fill_rounded_rect(x0 + pad - 2, iy, box_w - pad * 2 + 4, ih, 5.0f, ui_draw::rgba(28, 24, 38, 245));
                s.stroke_rounded_rect(x0 + pad - 2, iy, box_w - pad * 2 + 4, ih, 5.0f, 1.0f, ui_draw::rgba(216, 180, 88, 200));
                const bool blink = ((SDL_GetTicks() / 450u) & 1u) == 0u;
                std::string shown = "> " + chat_input + (blink ? "_" : "");
                const int max_iw = box_w - pad * 2 - 8;
                while (shown.size() > 6 && ui_draw::measure_text(ui_draw::FontStyle::Sans, font_px, false, shown).width > max_iw) {
                    shown.erase(2, 1);
                }
                ui_draw::draw_text(s, x0 + pad + 4, iy + 3, ui_draw::FontStyle::Sans, font_px, false,
                                   shown, ui_draw::rgba(255, 248, 224, 255), false);
                ui_draw::draw_text(s, x0 + pad, iy + ih + 3, ui_draw::FontStyle::Sans, small_px, false,
                                   nocturne::i18n::tr("coop.overlay.chat_keys", "Enter: Send   Esc: Cancel"), ui_draw::rgba(176, 168, 152, 220), false);
            }
        }

        // 2. Bottom-right Emote Picker Popup (F7)
        if (emote_open) {
            const std::string kLabels[4] = {
                "[1] " + nocturne::i18n::tr("coop.emote.nice", "NICE!"),
                "[2] " + nocturne::i18n::tr("coop.emote.heal", "HEAL UP!"),
                "[3] " + nocturne::i18n::tr("coop.emote.combo", "CHAIN COMBO!"),
                "[4] " + nocturne::i18n::tr("coop.emote.pass", "PASS THE STICK!"),
            };
            const int pad = std::max(10, static_cast<int>(12.0f * scale));
            const int row_h = std::max(24, static_cast<int>(28.0f * scale));
            const int pw = std::max(210, static_cast<int>(240.0f * scale));
            const int ph = pad * 2 + line_h + 4 * row_h + small_px + 12;
            const int px = std::max(margin, s.width - margin - pw);
            const int py = std::max(margin, s.height - margin - ph);

            s.fill_rounded_rect(px, py, pw, ph, 10.0f, ui_draw::rgba(16, 13, 24, 236));
            s.stroke_rounded_rect(px, py, pw, ph, 10.0f, 1.5f, ui_draw::rgba(152, 200, 255, 220));

            ui_draw::draw_text(s, px + pad, py + pad, ui_draw::FontStyle::Serif, font_px, true,
                               nocturne::i18n::tr("coop.overlay.title", "QUICK MESSAGE"), ui_draw::rgba(152, 200, 255, 255), true);

            int ry = py + pad + line_h + 4;
            for (int i = 0; i < 4; ++i) {
                const bool sel = (i == emote_selected);
                const std::uint32_t rbg = sel ? ui_draw::rgba(46, 62, 92, 235) : ui_draw::rgba(26, 22, 36, 180);
                const std::uint32_t rbd = sel ? ui_draw::rgba(216, 180, 88, 240) : ui_draw::rgba(82, 74, 102, 130);
                s.fill_rounded_rect(px + pad, ry, pw - pad * 2, row_h - 4, 6.0f, rbg);
                s.stroke_rounded_rect(px + pad, ry, pw - pad * 2, row_h - 4, 6.0f, sel ? 1.5f : 1.0f, rbd);
                ui_draw::draw_text(s, px + pad + 10, ry + 4, ui_draw::FontStyle::Sans, font_px, sel,
                                   kLabels[i], sel ? ui_draw::rgba(255, 244, 204, 255) : ui_draw::rgba(220, 216, 226, 235), false);
                ry += row_h;
            }
            ui_draw::draw_text(s, px + pad, ry + 2, ui_draw::FontStyle::Sans, small_px, false,
                               nocturne::i18n::tr("coop.overlay.keys", "1-4 / Enter: Send   Esc: Close"), ui_draw::rgba(166, 174, 192, 220), false);
        }
    }
};

} // namespace coop
