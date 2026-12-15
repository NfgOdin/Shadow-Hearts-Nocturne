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
#include <future>
#include <utility>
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
    // Takes the full-size picture; shrinking it runs on a worker thread so the game thread never pays for it.
    void deliver_picture(std::vector<std::uint32_t> &&rgba, std::uint32_t w, std::uint32_t h) {
        if (!w || !h || !want_w_ || rgba.size() < static_cast<std::size_t>(w) * h) return;
        // The game's picture is 4:3 on screen whatever its pixel size, so fit a 4:3 box.
        const std::uint32_t ow = std::min(want_w_, want_h_ * 4u / 3u);
        const std::uint32_t oh = std::max(1u, ow * 3u / 4u);
        const std::uint64_t frame = frame_index_;
        shrinking_ = std::async(std::launch::async, [src = std::move(rgba), w, h, ow, oh, frame] {
            return Picture{shrink(src.data(), w, h, ow, oh), ow, oh, frame};
        });
        want_w_ = want_h_ = 0;
        last_picture_ = std::chrono::steady_clock::now();
        have_picture_time_ = true;
    }
    void deliver_picture(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
        if (!rgba) return;
        deliver_picture(std::vector<std::uint32_t>(rgba, rgba + static_cast<std::size_t>(w) * h), w, h);
    }
    void reset() noexcept {
        ttl_ = 0;
        want_w_ = want_h_ = 0;
        shrinking_ = {};  // waits for a shrink in progress
        picture_ = {};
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
        if (shrinking_.valid() && shrinking_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) picture_ = shrinking_.get();
        const auto bytes = static_cast<std::uint32_t>(picture_.rgba.size());
        if (bytes == 0) return 0;
        if (w) *w = picture_.w;
        if (h) *h = picture_.h;
        if (frame) *frame = picture_.frame;
        if (rgba && capacity >= bytes) {
            std::memcpy(rgba, picture_.rgba.data(), bytes);
            picture_ = {};
        }
        return bytes;
    }

private:
    struct Picture {
        std::vector<std::uint8_t> rgba;
        std::uint32_t w = 0, h = 0;
        std::uint64_t frame = 0;
    };

    // Box average, so thin menu text stays readable after shrinking.
    static std::vector<std::uint8_t> shrink(const std::uint32_t *src, std::uint32_t w, std::uint32_t h, std::uint32_t out_w, std::uint32_t out_h) {
        std::vector<std::uint8_t> out(static_cast<std::size_t>(out_w) * out_h * 4u);
        for (std::uint32_t y = 0; y < out_h; ++y) {
            const std::uint32_t y0 = static_cast<std::uint32_t>(std::uint64_t{y} * h / out_h);
            const std::uint32_t y1 = std::max(y0 + 1, static_cast<std::uint32_t>(std::uint64_t{y + 1} * h / out_h));
            for (std::uint32_t x = 0; x < out_w; ++x) {
                const std::uint32_t x0 = static_cast<std::uint32_t>(std::uint64_t{x} * w / out_w);
                const std::uint32_t x1 = std::max(x0 + 1, static_cast<std::uint32_t>(std::uint64_t{x + 1} * w / out_w));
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
                std::uint8_t *d = &out[(static_cast<std::size_t>(y) * out_w + x) * 4u];
                d[0] = static_cast<std::uint8_t>(r / n);
                d[1] = static_cast<std::uint8_t>(g / n);
                d[2] = static_cast<std::uint8_t>(b / n);
                d[3] = 255;
            }
        }
        return out;
    }

    bool allowed_ = true;
    bool pictures_supported_ = false;
    bool have_picture_time_ = false;
    std::uint32_t ttl_ = 0;
    std::uint32_t want_w_ = 0, want_h_ = 0;
    std::uint64_t frame_index_ = 0;
    NocturnePadState override_{0, 128, 128, 128, 128};
    NocturnePadState player_{0, 128, 128, 128, 128};
    std::chrono::steady_clock::time_point last_picture_{};
    Picture picture_;
    std::future<Picture> shrinking_;
};

}  // namespace mod_engine
