// Written by NFG.
// Special Builds: opt-in update channels for hardware-specific work that lives on its own branch and never merges
// into main, nightly or the dev branches. The only one today is NFG-RTX (branch NVIDIA-only). The updater compiles
// it on the player's PC like a dev branch and downloads NVIDIA Streamline only for this channel.
#include "launcher_internal.hpp"
#include "launcher_gpu_probe.hpp"
#include "../host/build_stamp.hpp"

#ifdef _WIN32

namespace launcher {

bool LauncherApp::special_builds_visible() const {
    if (!global_cfg_.experimental_beta) return false;
    // Someone already on a special build always sees the row, so they can switch back off it.
    if (nocturne::build_stamp::is_special_channel(global_cfg_.update_channel)) return true;
    return nocturne::gpu_probe::rtx_probe().has_nvidia_rtx;
}

float LauncherApp::draw_special_build_row(ID2D1RenderTarget *rt, float x, float y, float w, const Palette &pal) {
    if (!special_builds_visible()) return 0.0f;
    const std::string cur_ch = nocturne::build_stamp::canonical_channel(global_cfg_.update_channel);
    const int idx = (cur_ch == "NVIDIA-only") ? 1 : 0;
    draw_segmented_row(rt, "upd_special_chan", x, y, w,
                       nocturne::i18n::tr("launcher.updates.special_label", "[BETA] Special Builds (Local Build)"),
                       {nocturne::i18n::tr("launcher.updates.dev_off", "Off"),
                        nocturne::i18n::tr("launcher.updates.special_rtx", "NFG-RTX (NVIDIA RTX)")},
                       idx, pal, [this](int next) {
                           if (next == 0) {
                               if (nocturne::build_stamp::is_special_channel(global_cfg_.update_channel)) {
                                   apply_update_channel("nightly", true);
                               }
                           } else {
                               request_dev_branch_switch("NVIDIA-only");
                           }
                       });
    register_tooltip(D2D1::RectF(x, y, x + w, y + 44.0f),
                     nocturne::i18n::tr("launcher.updates.special_tip",
                         "[BETA] Builds made for specific hardware that live on their own branch. NFG-RTX adds NVIDIA DLSS, "
                         "Reflex and ray tracing for RTX cards. Compiles on your PC and downloads NVIDIA Streamline only "
                         "when you pick it. Choose Off to go back to Nightly."));
    return 58.0f;
}

}  // namespace launcher

#endif
