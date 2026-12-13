// Written by NFG.
// Native plugin API v2: lets a plugin hold controller port 1 for a set number of frames and ask for a small picture of
// the game. The engine owns one of these. The host tells it what the player presses, puts the override on the emulated
// pad and hands over pictures when one is wanted. The host already keeps its threads off the mod engine at the same time.
#pragma once

#include "../sdk/nocturne_mod_api.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mod_engine {

class Automation {
public:
    static constexpr std::uint32_t kMaxTtlFrames = 600;  // 10 seconds: a stuck plugin can't keep the controller
    static constexpr std::uint32_t kMinSide = 32, kMaxSide = 1024;
    static constexpr std::chrono::milliseconds kPictureGap{500};

    // --- host side ---
    void set_allowed(bool on) noexcept {
        allowed_ = on;
        if (!on) reset();
    }
    void set_pictures_supported(bool on) noexcept { pictures_supported_ = on; }
    void set_player_pad(const NocturnePadState &pad) noexcept { player_ = pad; }
    // Once per game frame, before the plugins run.
    void begin_frame(std::uint64_t frame_index) noexcept {
        frame_index_ = frame_index;
        if (ttl_ > 0) --ttl_;
    }
    const NocturnePadState *pad_override() const noexcept { return ttl_ > 0 ? &override_ : nullptr; }
    bool wants_picture() const noexcept {
        return want_w_ != 0 && (!have_picture_time_ || std::chrono::steady_clock::now() - last_picture_ >= kPictureGap);
    }
    void deliver_picture(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
        if (!rgba || !w || !h || !want_w_) return;
        // The game's picture is 4:3 on screen whatever its pixel size, so fit a 4:3 box.
        out_w_ = std::min(want_w_, want_h_ * 4u / 3u);
        out_h_ = std::max(1u, out_w_ * 3u / 4u);
        shrink(rgba, w, h);
        want_w_ = want_h_ = 0;
        picture_frame_ = frame_index_;
        last_picture_ = std::chrono::steady_clock::now();
        have_picture_time_ = true;
    }
    void reset() noexcept {
        ttl_ = 0;
        want_w_ = want_h_ = 0;
        picture_.clear();
    }

    // --- plugin side ---
    bool set_override(const NocturnePadState *pad, std::uint32_t ttl_frames) noexcept {
        if (!allowed_ || !pad || ttl_frames == 0) return false;
        override_ = *pad;
        ttl_ = std::min(ttl_frames, kMaxTtlFrames);
        return true;
    }
    void clear_override() noexcept { ttl_ = 0; }
    bool player_pad(NocturnePadState *out) const noexcept {
        if (!out) return false;
        *out = player_;
        return true;
    }
    bool request_picture(std::uint32_t max_w, std::uint32_t max_h) noexcept {
        if (!allowed_ || !pictures_supported_) return false;
        want_w_ = std::clamp(max_w, kMinSide, kMaxSide);
        want_h_ = std::clamp(max_h, kMinSide, kMaxSide);
        return true;
    }
    std::uint32_t take_picture(std::uint8_t *rgba, std::uint32_t capacity, std::uint32_t *w, std::uint32_t *h, std::uint64_t *frame) noexcept {
        const auto bytes = static_cast<std::uint32_t>(picture_.size());
        if (bytes == 0) return 0;
        if (w) *w = out_w_;
        if (h) *h = out_h_;
        if (frame) *frame = picture_frame_;
        if (rgba && capacity >= bytes) {
            std::memcpy(rgba, picture_.data(), bytes);
            picture_.clear();
        }
        return bytes;
    }

private:
    // Box average, so thin menu text stays readable after shrinking.
    void shrink(const std::uint32_t *src, std::uint32_t w, std::uint32_t h) {
        picture_.resize(static_cast<std::size_t>(out_w_) * out_h_ * 4u);
        for (std::uint32_t y = 0; y < out_h_; ++y) {
            const std::uint32_t y0 = static_cast<std::uint32_t>(std::uint64_t{y} * h / out_h_);
            const std::uint32_t y1 = std::max(y0 + 1, static_cast<std::uint32_t>(std::uint64_t{y + 1} * h / out_h_));
            for (std::uint32_t x = 0; x < out_w_; ++x) {
                const std::uint32_t x0 = static_cast<std::uint32_t>(std::uint64_t{x} * w / out_w_);
                const std::uint32_t x1 = std::max(x0 + 1, static_cast<std::uint32_t>(std::uint64_t{x + 1} * w / out_w_));
                std::uint32_t r = 0, g = 0, b = 0;
                for (std::uint32_t sy = y0; sy < y1; ++sy) {
                    for (std::uint32_t sx = x0; sx < x1; ++sx) {
                        const std::uint32_t p = src[static_cast<std::size_t>(sy) * w + sx];
                        r += p & 0xFFu;
                        g += (p >> 8) & 0xFFu;
                        b += (p >> 16) & 0xFFu;
                    }
                }
                const std::uint32_t n = (y1 - y0) * (x1 - x0);
                std::uint8_t *d = &picture_[(static_cast<std::size_t>(y) * out_w_ + x) * 4u];
                d[0] = static_cast<std::uint8_t>(r / n);
                d[1] = static_cast<std::uint8_t>(g / n);
                d[2] = static_cast<std::uint8_t>(b / n);
                d[3] = 255;
            }
        }
    }

    bool allowed_ = true;
    bool pictures_supported_ = false;
    bool have_picture_time_ = false;
    std::uint32_t ttl_ = 0;
    std::uint32_t want_w_ = 0, want_h_ = 0, out_w_ = 0, out_h_ = 0;
    std::uint64_t frame_index_ = 0, picture_frame_ = 0;
    NocturnePadState override_{0, 128, 128, 128, 128};
    NocturnePadState player_{0, 128, 128, 128, 128};
    std::chrono::steady_clock::time_point last_picture_{};
    std::vector<std::uint8_t> picture_;
};

}  // namespace mod_engine
