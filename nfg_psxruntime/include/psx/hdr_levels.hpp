// Written by NFG.
#pragma once

// [BETA] Koudelka HDR brightness levels: the HDR Peak Brightness and HDR Paper White settings, including Auto.
// One place for the ranges, the keys.ini text and how Auto is resolved, shared by the D3D11 presenter
// (nfg_psxruntime/src/gpu_hw_d3d11.cpp), the Koudelka host and F1 menu (host/), and the launcher (launcher/).
// Free of Windows types so tests/psx_gpu_spu_test.cpp can check it.
//
// Auto (stored as 0, written as "auto" in keys.ini):
//   - Peak follows the peak brightness the display reports to Windows (DXGI MaxLuminance). TVs on HDMI do not always
//     report a real number, so anything outside 100..10000 nits counts as unknown and the old 800 nit default is used.
//   - Paper White follows Windows' own "SDR content brightness" slider for that display, so menus, dialogue and the
//     HUD look as bright in HDR as the Windows desktop does. Unknown falls back to the old 200 nit default.
// A number picks that brightness by hand, as before. Older builds read "auto" as 0 and clamp it to their minimum.

#include <algorithm>
#include <string>

namespace psx::hdr {

inline constexpr int kAuto = 0;

inline constexpr int kPeakMin = 200;     // manual range; Auto can resolve outside it (whatever the display reports)
inline constexpr int kPeakMax = 1600;
inline constexpr int kPeakStep = 50;
inline constexpr int kPaperMin = 80;
inline constexpr int kPaperMax = 400;
inline constexpr int kPaperStep = 20;

inline constexpr float kFallbackPeakNits = 800.0f;   // the defaults before Auto existed
inline constexpr float kFallbackPaperNits = 200.0f;

// Settings as stored: 0 = Auto, otherwise clamped to the manual range.
inline int peak_setting(int v) noexcept { return v <= 0 ? kAuto : std::clamp(v, kPeakMin, kPeakMax); }
inline int paper_setting(int v) noexcept { return v <= 0 ? kAuto : std::clamp(v, kPaperMin, kPaperMax); }

// keys.ini text for a setting: "auto" or the number of nits.
inline std::string setting_text(int v) { return v <= 0 ? std::string("auto") : std::to_string(v); }

// One slider step. Auto sits below the lowest manual value: right from Auto goes to the minimum, left from the
// minimum goes back to Auto. The ends do not wrap.
inline int step_setting(int v, int dir, int lo, int hi, int step) noexcept {
    if (dir > 0) return v <= 0 ? lo : std::min(std::clamp(v, lo, hi) + step, hi);
    if (dir < 0) return (v <= 0 || v <= lo) ? kAuto : std::max(std::clamp(v, lo, hi) - step, lo);
    return v;
}
inline int step_peak(int v, int dir) noexcept { return step_setting(v, dir, kPeakMin, kPeakMax, kPeakStep); }
inline int step_paper(int v, int dir) noexcept { return step_setting(v, dir, kPaperMin, kPaperMax, kPaperStep); }

// Brightness the presenter actually uses, in nits.
//   display_peak_nits: what the display reports (0 when unknown).
inline float resolve_peak(float setting, float display_peak_nits) noexcept {
    if (setting > 0.0f) return std::clamp(setting, static_cast<float>(kPeakMin), static_cast<float>(kPeakMax));
    if (display_peak_nits >= 100.0f && display_peak_nits <= 10000.0f) return display_peak_nits;
    return kFallbackPeakNits;
}
//   windows_sdr_white_nits: Windows' SDR content brightness for that display (0 when unknown). Values from 80 to
//   600 nits are taken as they are (80 is Windows' base level; measured 240 on a TV over HDMI).
inline float resolve_paper(float setting, float windows_sdr_white_nits) noexcept {
    if (setting > 0.0f) return std::clamp(setting, static_cast<float>(kPaperMin), static_cast<float>(kPaperMax));
    if (windows_sdr_white_nits >= 80.0f && windows_sdr_white_nits <= 600.0f) return windows_sdr_white_nits;
    return kFallbackPaperNits;
}

}  // namespace psx::hdr
