// Written by NFG.
#pragma once

// [BETA] Koudelka HDR output: when gpu_hw_d3d11.cpp re-checks the display and when it rebuilds the swapchain.
// Kept free of Windows types so tests/psx_gpu_spu_test.cpp can check it.
//
// Two things this fixes:
//   - On Auto, if the display reports HDR but the HDR swapchain could not be made (the FP16 format or the scRGB colour
//     space was refused), the old code fell back to SDR and tried again on the next frame, rebuilding the swapchain
//     every frame. Now a failed attempt is remembered until something changes (the setting, the monitor, or the display
//     setup), and only then tried once more.
//   - Turning Windows HDR on or off while the game runs was never noticed, because the display was only re-checked when
//     the setting or the monitor changed. The caller now reports display changes (DXGI factory no longer current), which
//     re-checks the display, so HDR output stops when Windows HDR is turned off and starts when it is turned on.
//
// hdr_req: 0 = Off, 1 = Auto, 2 = On. Auto and On both need Windows HDR on for that monitor (see gpu_hw_d3d11.cpp).

namespace psx::hdr {

struct SwapState {
    int last_req = 0;
    bool failed = false;  // the last HDR attempt under the current conditions did not give an HDR swapchain
};

// Once per present, before deciding anything. Returns true when the display's HDR support must be probed again.
inline bool begin_present(SwapState &s, int hdr_req, bool monitor_changed, bool display_changed) noexcept {
    const bool mode_changed = hdr_req != s.last_req;
    s.last_req = hdr_req;
    const bool probe = mode_changed || (hdr_req >= 1 && (monitor_changed || display_changed));
    if (probe) s.failed = false;  // new conditions: one fresh attempt
    return probe;
}

// Whether the swapchain should be HDR right now.
inline bool want_hdr(const SwapState &s, int hdr_req, bool display_supports_hdr) noexcept {
    return hdr_req >= 1 && display_supports_hdr && !s.failed;
}

// Whether the swapchain has to be rebuilt this present.
inline bool needs_recreate(bool want, bool hdr_active, bool low_latency_changed) noexcept {
    return want != hdr_active || low_latency_changed;
}

// After a rebuild: an HDR swapchain was wanted but did not come out HDR.
inline void after_create(SwapState &s, bool wanted_hdr, bool got_hdr) noexcept {
    if (wanted_hdr && !got_hdr) s.failed = true;
}

}  // namespace psx::hdr
