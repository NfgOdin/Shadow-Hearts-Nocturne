#pragma once

// In-game RetroAchievements toast card renderer (Royal Blue & Gold RA theme with cached PNG badge).
// Header-only and only included by game hosts (host/window.cpp and host/psx_main.cpp) that link ui_draw.cpp.

#include "retroachievements.hpp"
#include "ui_draw.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>
#include <vector>

namespace ra {

struct ToastCard {
    bool active = false;
    std::vector<std::uint32_t> rgba;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::uint64_t serial = 0;
};

class ToastOverlay {
public:
    void push(ToastEvent ev) {
        queue_.push_back(std::move(ev));
    }

    void push_all(std::vector<ToastEvent> &&evs) {
        for (auto &e : evs) queue_.push_back(std::move(e));
    }

    bool has_active_or_queued() const {
        return active_ || !queue_.empty();
    }

    // Advances animation and updates `out` if pixels or position changed. Returns true if `out` changed.
    bool tick(const Client &client, int window_w, int window_h, ToastCard &out) {
        const auto now = std::chrono::steady_clock::now();
        if (!active_) {
            if (queue_.empty()) {
                if (out.active) {
                    out.active = false;
                    out.rgba.clear();
                    return true;
                }
                return false;
            }
            cur_ = std::move(queue_.front());
            queue_.pop_front();
            active_ = true;
            started_ = now;
            ++serial_;
            pixels_dirty_ = true;
        }

        constexpr double kSlideIn = 0.35;
        constexpr double kHold = 4.20;
        constexpr double kSlideOut = 0.40;
        constexpr double kTotal = kSlideIn + kHold + kSlideOut;

        const double elapsed = std::chrono::duration<double>(now - started_).count();
        if (elapsed >= kTotal) {
            active_ = false;
            if (!queue_.empty()) {
                return tick(client, window_w, window_h, out);
            }
            out.active = false;
            out.rgba.clear();
            return true;
        }

        float slide_t = 1.0f;
        if (elapsed < kSlideIn) {
            const float u = static_cast<float>(elapsed / kSlideIn);
            slide_t = 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u);
        } else if (elapsed > kSlideIn + kHold) {
            const float u = static_cast<float>((elapsed - (kSlideIn + kHold)) / kSlideOut);
            slide_t = 1.0f - u * u;
        }

        const int card_w = std::clamp(window_w / 3, 340, 460);
        const int card_h = 84;
        if (pixels_dirty_ || last_w_ != card_w || last_h_ != card_h || out.rgba.empty()) {
            render_card(client, card_w, card_h, out);
            last_w_ = card_w;
            last_h_ = card_h;
            pixels_dirty_ = false;
            last_x_ = -99999;
        }

        const int margin_x = 20;
        const int target_x = std::max(margin_x, window_w - card_w - margin_x);
        const int off_x = window_w + 16;
        const int cur_x = static_cast<int>(static_cast<float>(off_x) +
                                           (static_cast<float>(target_x - off_x) * slide_t));
        const int cur_y = 20;

        const bool changed = (!out.active || out.serial != serial_ || last_x_ != cur_x || out.y != cur_y);
        out.active = true;
        out.x = cur_x;
        out.y = cur_y;
        out.serial = serial_;
        last_x_ = cur_x;
        return changed;
    }

private:
    void render_card(const Client &client, int w, int h, ToastCard &out) {
        using namespace ui_draw;
        out.width = static_cast<std::uint32_t>(w);
        out.height = static_cast<std::uint32_t>(h);
        out.rgba.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0u);
        Surface s(out.rgba.data(), w, h);

        // Distinct RetroAchievements Royal Blue & Gold palette (contrasts with Nocturne's Crimson/Violet)
        const std::uint32_t grad_l = cur_.is_completion ? rgba(30, 48, 86, 245) : rgba(16, 26, 52, 244);
        const std::uint32_t grad_r = cur_.is_completion ? rgba(62, 44, 18, 245) : rgba(24, 42, 78, 244);
        const std::uint32_t border = cur_.is_completion ? rgba(250, 208, 92, 255) : rgba(88, 166, 255, 255);
        const std::uint32_t accent = rgba(250, 204, 72, 255);

        s.fill_gradient_rounded_rect(0, 0, w, h, 10.0f, grad_l, grad_r, 0.22f, true);
        s.stroke_rounded_rect(0, 0, w, h, 10.0f, 2.0f, border);

        // Badge icon box (56x56)
        const int icon_x = 14;
        const int icon_y = (h - 56) / 2;
        s.fill_rounded_rect(icon_x, icon_y, 56, 56, 7.0f, rgba(10, 16, 32, 235));
        s.stroke_rounded_rect(icon_x, icon_y, 56, 56, 7.0f, 1.5f, accent);

        bool drew_badge = false;
        if (!cur_.badge_name.empty()) {
            const std::filesystem::path p = client.badge_cache_path(cur_.badge_name, false);
            std::vector<std::uint32_t> png;
            int pw = 0, ph = 0;
            if (!p.empty() && load_png_thumbnail(p, 52, 52, png, pw, ph)) {
                s.blit_rgba_fit(icon_x + 2, icon_y + 2, 52, 52, png.data(), pw, ph, 5.0f);
                drew_badge = true;
            }
        }
        if (!drew_badge) {
            // Crisp RA Gold Emblem fallback
            const float cx = static_cast<float>(icon_x) + 28.0f;
            const float cy = static_cast<float>(icon_y) + 28.0f;
            s.fill_radial_glow(cx, cy, 24.0f, rgba(88, 166, 255, 110), rgba(10, 16, 32, 0));
            s.fill_diamond(cx, cy, 18.0f, 18.0f, rgba(250, 204, 72, 220));
            draw_text(s, icon_x + 17, icon_y + 18, FontStyle::Serif, 16, true, "RA", rgba(16, 24, 48, 255), false);
        }

        const int tx = icon_x + 56 + 14;
        const int text_w = w - tx - 14;

        // Header + optional points pill
        std::string hdr = cur_.header.empty() ? "RETROACHIEVEMENTS" : cur_.header;
        if (cur_.points > 0) {
            const std::string pts = "+" + std::to_string(cur_.points) + " pts";
            const auto pm = measure_text(FontStyle::Sans, 11, true, pts);
            const int pw = pm.width + 14;
            draw_pill(s, w - pw - 12, 10, 20, FontStyle::Sans, 11, true, pts,
                      rgba(46, 36, 12, 235), accent, accent);
            hdr = fit_text_px(FontStyle::Sans, 11, true, hdr, std::max(60, text_w - pw - 10));
        } else {
            hdr = fit_text_px(FontStyle::Sans, 11, true, hdr, text_w);
        }
        draw_text(s, tx, 12, FontStyle::Sans, 11, true, hdr, accent, true);

        const std::string title = fit_text_px(FontStyle::Serif, 16, true, cur_.title, text_w);
        draw_text(s, tx, 30, FontStyle::Serif, 16, true, title, rgba(246, 248, 255, 255), true);

        const std::string desc = fit_text_px(FontStyle::Sans, 12, false, cur_.description, text_w);
        draw_text(s, tx, 54, FontStyle::Sans, 12, false, desc, rgba(186, 204, 236, 255), true);
    }

    std::deque<ToastEvent> queue_;
    ToastEvent cur_;
    bool active_ = false;
    std::chrono::steady_clock::time_point started_{};
    std::uint64_t serial_ = 0;
    bool pixels_dirty_ = false;
    int last_w_ = 0;
    int last_h_ = 0;
    int last_x_ = -99999;
};

} // namespace ra
