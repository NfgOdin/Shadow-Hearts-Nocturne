// Written by NFG.
// Koudelka .glb character swaps, host side: loads models/<name>.glb for each party member and feeds the room light.
#pragma once

#include "i18n.hpp"
#include "mod_engine.hpp"
#include "psx_game_state.hpp"
#include "psx/system.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <string>

namespace kdl_model_swap {

inline std::string missing_hint(const psx::Gpu &gpu) {
    if (!gpu.model_swap_active()) return {};
    const bool need_hw = !gpu.is_hw_renderer_active();
    const bool need_pgxp = !gpu.pgxp_enabled;
    if (!need_hw && !need_pgxp) return {};
    if (need_hw && need_pgxp) {
        return nocturne::i18n::tr_fmt("toast.swap_needs", "Model Swap is off. It needs {0} (F1, Settings, Graphics).", {"Direct3D 11 + PGXP"});
    }
    if (need_hw) {
        return nocturne::i18n::tr_fmt("toast.swap_needs", "Model Swap is off. It needs {0} (F1, Settings, Graphics).", {"Direct3D 11"});
    }
    return nocturne::i18n::tr_fmt("toast.swap_needs", "Model Swap is off. It needs {0} (F1, Settings, Graphics).", {"[BETA] PGXP"});
}

class Swapper {
public:
    void refresh(const mod_engine::Engine &mods, psx::Gpu &gpu, bool force) {
        bool loaded = false;
        for (std::size_t i = 0; i < models_.size(); ++i) {
            const auto path = mods.resolve_model_override(psx::model_swap::kSwapCharacters[i].stem);
            if (!force && path == paths_[i]) continue;
            paths_[i] = path;
            gpu.model_swap_models[i] = nullptr;
            models_[i] = psx::model_swap::GlbModel{};
            if (path.empty()) continue;
            std::string err;
            if (psx::model_swap::load_glb_file(path, models_[i], &err)) {
                gpu.model_swap_models[i] = &models_[i];
                loaded = true;
                std::fprintf(stderr, "[koudelka][model_swap] %s: %s\n", psx::model_swap::kSwapCharacters[i].name,
                             models_[i].diagnostic_summary.c_str());
            } else {
                std::fprintf(stderr, "[koudelka][model_swap] %s: ERROR: %s\n", psx::model_swap::kSwapCharacters[i].name, err.c_str());
            }
        }
        if (!loaded) return;
        const std::string hint = missing_hint(gpu);
        if (!hint.empty()) std::fprintf(stderr, "[koudelka][model_swap] NOTE: %s\n", hint.c_str());
    }

private:
    std::array<psx::model_swap::GlbModel, psx::model_swap::kSwapCharacterCount> models_{};
    std::array<std::filesystem::path, psx::model_swap::kSwapCharacterCount> paths_{};
};

// Once a frame: the room's ambient and directional light from the GTE, and what the player is doing.
// Goes to the GPU through psx::GpuThread::set_model_swap_live, in step with the GPU commands.
inline psx::Gpu::SwapLive live_params(const psx::System &sys) {
    psx::Gpu::SwapLive p;
    const auto &gte = sys.gte;
    auto light = [](auto v, float lo, float hi) { return std::clamp(static_cast<float>(v) / 4096.0f, lo, hi); };
    p.ambient_rgb[0] = light(gte.bk[0], 0.16f, 0.85f);
    p.ambient_rgb[1] = light(gte.bk[1], 0.14f, 0.85f);
    p.ambient_rgb[2] = light(gte.bk[2], 0.14f, 0.85f);
    p.light_rgb[0] = light(gte.lr[0][0], 0.35f, 1.25f);
    p.light_rgb[1] = light(gte.lr[1][0], 0.32f, 1.25f);
    p.light_rgb[2] = light(gte.lr[2][0], 0.30f, 1.25f);
    p.in_battle = psx_state::in_battle(sys.mem.ram);
    constexpr std::uint16_t kDpad = psx::kPadUp | psx::kPadDown | psx::kPadLeft | psx::kPadRight;
    p.pad_moving = ((~sys.hw.pads[0].buttons) & kDpad) != 0u;
    return p;
}

}  // namespace kdl_model_swap
