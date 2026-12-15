// Written by NFG.
// Koudelka, host side of the mod engine's controller and picture features: Lua pad_press / pad_block, and the native
// plugin API v2's controller override and small pictures. Used by the game window and by headless runs.
#pragma once

#include "mod_engine.hpp"
#include "psx/system.hpp"

#include <cstdint>
#include <utility>
#include <vector>

namespace psx_mod_pad {

inline constexpr struct { std::uint32_t mod; std::uint16_t psx; } kButtons[] = {
    {NOCTURNE_PAD_CROSS, psx::kPadCross},   {NOCTURNE_PAD_CIRCLE, psx::kPadCircle}, {NOCTURNE_PAD_SQUARE, psx::kPadSquare},
    {NOCTURNE_PAD_TRIANGLE, psx::kPadTriangle}, {NOCTURNE_PAD_L1, psx::kPadL1},     {NOCTURNE_PAD_R1, psx::kPadR1},
    {NOCTURNE_PAD_L2, psx::kPadL2},         {NOCTURNE_PAD_R2, psx::kPadR2},         {NOCTURNE_PAD_SELECT, psx::kPadSelect},
    {NOCTURNE_PAD_START, psx::kPadStart},   {NOCTURNE_PAD_UP, psx::kPadUp},         {NOCTURNE_PAD_DOWN, psx::kPadDown},
    {NOCTURNE_PAD_LEFT, psx::kPadLeft},     {NOCTURNE_PAD_RIGHT, psx::kPadRight},
};

inline std::uint16_t to_psx(std::uint32_t mod) noexcept {
    std::uint16_t r = 0;
    for (const auto &b : kButtons) if (mod & b.mod) r |= b.psx;
    return r;
}

// The PS1 pad is active low: a cleared bit is a pressed button.
template <class Pad>
NocturnePadState read(const Pad &pad) noexcept {
    NocturnePadState s{0, pad.lx, pad.ly, pad.rx, pad.ry};
    for (const auto &b : kButtons) if (!(pad.buttons & b.psx)) s.buttons |= b.mod;
    return s;
}

// Call after the engine's on_frame, right before the game runs its frame.
template <class Pad>
void apply(mod_engine::Engine &mods, Pad &pad) noexcept {
    if (const NocturnePadState *o = mods.automation().pad_override()) {
        pad.buttons = static_cast<std::uint16_t>(~to_psx(o->buttons));
        pad.lx = o->lx;
        pad.ly = o->ly;
        pad.rx = o->rx;
        pad.ry = o->ry;
    }
    const std::uint32_t press = mods.pad_inject_mask(), block = mods.pad_block_mask();
    if (press || block) {
        pad.buttons |= to_psx(block);
        pad.buttons &= static_cast<std::uint16_t>(~to_psx(press));
    }
}

// True when serve_picture will touch the Gpu this frame, so a threaded GPU must be synced first.
inline bool picture_needs_gpu(mod_engine::Engine &mods, const psx::Gpu &gpu) noexcept {
    return mods.automation().wants_picture() || gpu.capture_pending();
}

// Call after the game ran a frame. Costs nothing unless a plugin asked for a picture. On the D3D11 renderer the copy
// starts on one frame and is collected a frame or two later, so the game never waits for the GPU; the shrinking runs on
// a worker thread. Measured 2026-12-14 at 4x before this: 14 to 23 ms to read plus 5 ms to shrink, on the game thread.
inline void serve_picture(mod_engine::Engine &mods, const psx::Gpu &gpu) {
    auto &automation = mods.automation();
    std::vector<std::uint32_t> rgba;
    int w = 0, h = 0;
    if (gpu.capture_pending()) {
        if (gpu.poll_capture_rgba8888(rgba, w, h) > 0) automation.deliver_picture(std::move(rgba), static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        return;
    }
    if (!automation.wants_picture() || gpu.begin_capture_rgba8888()) return;
    // Software renderer, 24-bit movies or a blank display: copy it now.
    gpu.present_rgba8888(rgba, w, h);
    if (w > 0 && h > 0 && rgba.size() >= static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {
        automation.deliver_picture(std::move(rgba), static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
    }
}

}  // namespace psx_mod_pad
