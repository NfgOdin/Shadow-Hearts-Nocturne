// Written by NFG.
#pragma once

// Wording shared by the on-screen notes of both game hosts (window.cpp for PS2, psx_main.cpp for Koudelka).
// A note about a setting is built from the same label and option keys the F1 menu uses, so the two can't drift apart.

#include "i18n.hpp"

#include <algorithm>
#include <string>

namespace nocturne::toast {

inline std::string on_off(bool on) {
    return on ? i18n::tr("qm.common.on", "ON") : i18n::tr("qm.common.off", "OFF");
}

// "Label: value", with the language's own colon.
inline std::string setting(const std::string &label, const std::string &value) {
    return i18n::tr_fmt("toast.kv", "{0}: {1}", {label, value});
}

inline std::string setting(const std::string &label, bool on) { return setting(label, on_off(on)); }
std::string setting(const std::string &, const char *) = delete;  // a char pointer would pick the bool version

inline std::string percent(int v) {
    return v <= 0 ? i18n::tr("launcher.common.off", "Off") : std::to_string(v) + "%";
}

// Adds "(next start)" to a setting that this run does not use yet.
inline std::string next_start(const std::string &text, bool pending = true) {
    return pending ? text + " (" + i18n::tr("qm.common.next_start", "next start") + ")" : text;
}

// Aspect ratio in keys.ini order (4:3, 16:9, stretch, auto, 16:10, 21:9, 32:9).
inline std::string aspect(int mode) {
    const std::string names[7] = {
        i18n::tr("launcher.aspect.0", "4:3 Classic"),    i18n::tr("launcher.aspect.1", "16:9 Wide"),
        i18n::tr("launcher.aspect.2", "Stretch"),        i18n::tr("launcher.aspect.3", "Auto Window"),
        i18n::tr("launcher.aspect.4", "16:10 Wide"),     i18n::tr("launcher.aspect.5", "21:9 Ultrawide"),
        i18n::tr("launcher.aspect.6", "32:9 Superwide")};
    return names[std::clamp(mode, 0, 6)];
}

// Koudelka's host counts Auto first.
inline std::string aspect_ps1(int mode) {
    static constexpr int kOrder[7] = {3, 0, 4, 1, 5, 6, 2};
    return aspect(kOrder[std::clamp(mode, 0, 6)]);
}

inline std::string picture_look(int look) {
    const std::string names[6] = {i18n::tr("qm.look.0", "Crisp"), i18n::tr("qm.look.1", "Crisp, smooth edges"),
                                  i18n::tr("qm.look.2", "Soft"),  i18n::tr("qm.look.3", "Soft, smooth edges"),
                                  i18n::tr("qm.look.4", "Sharp"), i18n::tr("qm.look.5", "Sharp, smooth edges")};
    return names[look >= 0 && look < 6 ? look : 0];
}

inline std::string sharp_2d(int v) {
    const std::string names[4] = {i18n::tr("opt.soft", "Soft"), i18n::tr("opt.sharp", "Sharp"),
                                  i18n::tr("opt.sharpest", "Sharpest"), "HD Crisp-AA"};
    return names[v >= 0 && v < 4 ? v : 1];
}

inline std::string ps2_preset(int idx) {
    const std::string names[5] = {i18n::tr("launcher.settings.preset_turbo", "Nocturne Turbo (4x + FSR)"),
                                  i18n::tr("launcher.settings.preset_balanced", "Balanced 1080p (3x)"),
                                  i18n::tr("launcher.settings.preset_authentic", "Authentic PS2 (4:3 1x)"),
                                  i18n::tr("launcher.settings.preset_ultra", "4K Ultra (6x + FXAA)"),
                                  i18n::tr("launcher.settings.preset_nfg", "NFG Hardware (4x)")};
    return names[std::clamp(idx, 0, 4)];
}

inline std::string ps1_preset(int idx) {
    const std::string names[5] = {i18n::tr("opt.raw_ps1", "Raw PS1"), i18n::tr("opt.noir", "Noir"),
                                  i18n::tr("opt.crisp", "Crisp"), i18n::tr("opt.vibrant", "Vibrant"),
                                  i18n::tr("opt.candle", "Candlelight")};
    return names[std::clamp(idx, 0, 4)];
}

inline std::string fmv_enhancer(int mode) {
    const std::string names[4] = {i18n::tr("launcher.common.off", "Off"),
                                  i18n::tr("launcher.settings.fmv_standard", "Standard"),
                                  i18n::tr("launcher.settings.fmv_strong", "Strong"),
                                  i18n::tr("launcher.settings.fmv_cinema", "Cinema (2-Pass)")};
    return names[std::clamp(mode, 0, 3)];
}

inline std::string debug_hud_mode(int mode) {
    return mode == 2   ? i18n::tr("qm.graphics.debug_hud_full", "Full")
           : mode == 1 ? i18n::tr("qm.graphics.debug_hud_compact", "Compact")
                       : i18n::tr("launcher.common.off", "Off");
}

inline std::string banner_theme(int theme) {
    const std::string names[4] = {i18n::tr("qm.toast_theme.0", "By Achievement Type"),
                                  i18n::tr("qm.toast_theme.1", "Soul Graveyard Eclipse"),
                                  i18n::tr("qm.toast_theme.2", "Judgment Ring Crimson"),
                                  i18n::tr("qm.toast_theme.3", "1915 Occult Grimoire")};
    return names[theme >= 0 && theme < 4 ? theme : 0];
}

// Present mode names come from the graphics API in mixed case ("Fifo", "mailbox").
inline std::string vsync_mode(const std::string &mode) {
    std::string m = mode;
    for (char &c : m)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (m == "mailbox") return i18n::tr("qm.graphics.vsync_fast", "Fast VSync (Mailbox)");
    if (m == "fifo") return i18n::tr("qm.graphics.vsync_on", "VSync On (Fifo)");
    if (m == "immediate") return i18n::tr("qm.graphics.vsync_off", "VSync Off (Immediate)");
    if (m == "fiforelaxed" || m == "relaxed") return i18n::tr("qm.graphics.vsync_relaxed", "Adaptive VSync (Relaxed)");
    return mode;
}

// keys.ini counts 1.5x as 15 and "max" as 0.
inline std::string turbo_speed(int speed) {
    return speed <= 0 ? i18n::tr("opt.max", "Max") : speed == 15 ? std::string("1.5x") : std::to_string(speed) + "x";
}

inline std::string fast_forward(bool on, int speed) {
    return setting(i18n::tr("toast.turbo", "Fast-Forward"), on ? on_off(true) + " (" + turbo_speed(speed) + ")" : on_off(false));
}

inline std::string env_locked(const std::string &label, const char *variable) {
    return i18n::tr_fmt("toast.env_set", "{0} is set by {1}. Remove it to choose here.", {label, variable});
}

inline std::string photo(const std::string &what) { return setting(i18n::tr("photo.active", "Photo Mode"), what); }

}  // namespace nocturne::toast
