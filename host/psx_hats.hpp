// Written by NFG.
// [BETA] Koudelka hats, host side: loads the hats the player picked (kdl_hat_list.hpp) and gives them to the GPU.
#pragma once

#include "i18n.hpp"
#include "kdl_hat_list.hpp"
#include "psx/system.hpp"

#include <cstdio>
#include <filesystem>
#include <map>
#include <string>

namespace kdl_hats {

static_assert(kCount == psx::model_swap::kSwapCharacterCount);

inline std::string missing_hint(const psx::Gpu &gpu) {
    if (!gpu.hats_active()) return {};
    const bool need_hw = !gpu.is_hw_renderer_active(), need_pgxp = !gpu.pgxp_enabled;
    if (!need_hw && !need_pgxp) return {};
    const char *what = (need_hw && need_pgxp) ? "Direct3D 11 + PGXP" : need_hw ? "Direct3D 11" : "[BETA] PGXP";
    return nocturne::i18n::tr_fmt("toast.hats_need", "Hats are off. They need {0} (F1, Settings, Graphics).", {what});
}

class Wardrobe {
public:
    // Call with the GPU thread idle: the GPU keeps pointers to the hats in here. force reads the files again.
    void refresh(const Choice &c, bool beta, const std::filesystem::path &dir, psx::Gpu &gpu, bool force = false) {
        for (auto &w : gpu.hats_worn) w = psx::hats::Worn{};
        if (force) hats_.clear();
        if (!beta || !c.on) return;
        for (std::size_t i = 0; i < kCount; ++i) {
            psx::hats::Worn worn;
            worn.player.size = static_cast<float>(c.size[i]) / 100.0f;
            worn.player.up = static_cast<float>(c.height[i]) / 100.0f;
            worn.hat = get(c.hat[i], dir);
            gpu.hats_worn[i] = worn;
        }
    }
    // A hat that was picked and could not be read.
    bool unreadable(const std::string &id) const {
        const auto it = hats_.find(id);
        return it != hats_.end() && !it->second.ok;
    }

private:
    struct Slot {
        psx::hats::Hat hat;
        bool ok = false;
    };

    const psx::hats::Hat *get(const std::string &id, const std::filesystem::path &dir) {
        if (id == "none") return nullptr;
        const auto [it, fresh] = hats_.try_emplace(id);
        Slot &s = it->second;
        if (fresh) {
            std::string err;
            // Only a plain file name: keys.ini must not point outside the hats folder.
            const std::filesystem::path file = from_utf8(id);
            s.ok = psx::hats::make_builtin(id, s.hat) || (file == file.filename() && psx::hats::load(dir / file, s.hat, &err));
            std::fprintf(stderr, "[koudelka][hats] %s: %s\n", id.c_str(),
                         s.ok ? s.hat.model.diagnostic_summary.c_str() : err.empty() ? "not a hat" : err.c_str());
        }
        return s.ok ? &s.hat : nullptr;
    }

    std::map<std::string, Slot> hats_;  // a map, so the pointers the GPU holds stay good
};

}  // namespace kdl_hats
