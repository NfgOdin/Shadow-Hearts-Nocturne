// Written by NFG.
#pragma once

// Which depth belongs to the picture on screen, for SSAO and SSGI. No GPU code here, so nfg_hwgs_test can check it.
//
// The games draw into one frame buffer while the other is shown, and share one Z buffer between the two. So at the
// moment a picture is presented, the Z buffer holds the depth of the NEXT picture. 30 FPS games also draw only every
// other vblank, and a vblank without drawing has no new depth at all. So the depth is resolved once, when a scene has
// been drawn, and kept under the frame buffer it was drawn into until that buffer is shown.
//
// Covenant also clears the whole Z buffer after the scene and draws its overlay on the empty one (measured 2026-12-11,
// five of eight saves), so the depth has to be taken before such a clear. A full clear splits what is drawn for a
// picture into parts; the part with the most shapes is the scene.

#include <array>
#include <cstdint>

namespace ps2::gs::gpu {

struct SceneDepthSource {
    bool valid = false;
    bool hw = false;  // drawn by NFG-HWGS: the depth is in its depth texture, not in GS memory
    std::uint32_t fbp = 0, zbp = 0, zbw = 0, zpsm = 0;
};

class SceneDepth {
public:
    static constexpr std::uint32_t kSlots = 3;
    // A kept depth is dropped after this many vblanks (a 10 FPS scene), so it can't hang over a menu or a movie.
    static constexpr std::uint64_t kKeep = 6;

    // Fewer shapes than this before a clear are no scene (a fade, a background picture).
    static constexpr std::uint64_t kMinShapes = 64;

    struct Slot {
        bool used = false;
        std::uint32_t fbp = 0, width = 0, height = 0;
        std::uint64_t picture = 0;
    };

    // One batch that writes depth. Each renderer's widest batch names its Z buffer (the last one on a tie).
    void note_batch(bool hw, std::uint32_t fbp, std::uint32_t zbp, std::uint32_t zbw, std::uint32_t zpsm,
                    std::uint32_t area, std::uint32_t shapes) noexcept {
        Seen &s = seen_[hw ? 1 : 0];
        s.shapes += shapes;
        if (s.src.valid && area < s.area) return;
        s.area = area;
        s.src = {true, hw, fbp, zbp, zbw, zpsm};
    }

    // Before a batch that clears the whole Z buffer at zbp: the depth to resolve now, if a scene would be lost.
    SceneDepthSource before_clear(std::uint32_t zbp) noexcept {
        const Seen part = end_part();
        if (!part.src.valid || part.src.zbp != zbp || part.shapes < kMinShapes || part.shapes <= taken_) return {};
        taken_ = part.shapes;
        return part.src;
    }

    // At the present: the depth to resolve, unless a bigger part of this picture was already taken before a clear.
    SceneDepthSource take() noexcept {
        const Seen part = end_part();
        const bool newer = part.shapes > taken_;
        taken_ = 0;
        return newer ? part.src : SceneDepthSource{};
    }

    void next_picture() noexcept { ++picture_; }
    void forget() noexcept { slots_ = {}; }
    void drop(std::uint32_t i) noexcept { slots_[i] = {}; }  // the resolve could not be queued

    // The slot to resolve a new scene's depth into: the one its frame buffer had before, else an empty or the oldest one.
    std::uint32_t store(std::uint32_t fbp, std::uint32_t width, std::uint32_t height) noexcept {
        std::uint32_t at = kSlots;
        for (std::uint32_t i = 0; i < kSlots && at == kSlots; ++i)
            if (slots_[i].used && slots_[i].fbp == fbp) at = i;
        if (at == kSlots) {
            at = 0;
            for (std::uint32_t i = 1; i < kSlots; ++i)
                if (slots_[at].used && (!slots_[i].used || slots_[i].picture < slots_[at].picture)) at = i;
        }
        slots_[at] = {true, fbp, width, height, picture_};
        return at;
    }

    // The slot for the frame buffer on screen. A game that draws in one buffer and copies it to another to show it
    // (From the New World) has no slot for the shown one: the newest depth is the closest there is. kSlots when none.
    std::uint32_t find(std::uint32_t shown_fbp) const noexcept {
        std::uint32_t newest = kSlots;
        for (std::uint32_t i = 0; i < kSlots; ++i) {
            const Slot &s = slots_[i];
            if (!s.used || picture_ - s.picture > kKeep) continue;
            if (s.fbp == shown_fbp) return i;
            if (newest == kSlots || s.picture > slots_[newest].picture) newest = i;
        }
        return newest;
    }

    const Slot &slot(std::uint32_t i) const noexcept { return slots_[i]; }

private:
    struct Seen {
        SceneDepthSource src;
        std::uint32_t area = 0;
        std::uint64_t shapes = 0;
    };
    // With the Hardware GS on, a few sprites still go to the painter, so the renderer that drew more shapes has the scene.
    Seen end_part() noexcept {
        const bool hw = seen_[1].src.valid && (!seen_[0].src.valid || seen_[1].shapes >= seen_[0].shapes);
        const Seen out = seen_[hw ? 1 : 0];
        seen_ = {};
        return out;
    }

    std::array<Seen, 2> seen_{};  // 0 = the painter, 1 = NFG-HWGS
    std::uint64_t taken_ = 0;     // shapes of the biggest part already resolved for this picture
    std::array<Slot, kSlots> slots_{};
    std::uint64_t picture_ = 0;
};

}  // namespace ps2::gs::gpu
