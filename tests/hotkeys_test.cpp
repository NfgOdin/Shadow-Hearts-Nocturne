// Written by NFG.
#include "../host/hotkeys.hpp"

#include <cstdio>
#include <cstdlib>

#define CHECK(cond)                                                                                   \
    do {                                                                                              \
        if (!(cond)) {                                                                                \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                      \
            std::exit(1);                                                                             \
        }                                                                                             \
    } while (0)

int main() {
    using namespace nocturne::hotkeys;

    // 1. Defaults (L3 = FFW Toggle, FFW Hold unbound on the pad so R3 is free for the Quick Map, Start+Select = Menu,
    //    QuickSave/Load = Unbound)
    HotkeyConfig cfg;
    CHECK(cfg.menu_pad == (kStart | kSelect));
    CHECK(cfg.ffw_toggle_pad == kL3);
    CHECK(cfg.ffw_hold_pad == 0u);  // R3 used to hold Fast Forward and swallowed the Quick Map tap (issue #20)
    CHECK((cfg.ffw_hold_pad & kR3) == 0u && (cfg.ffw_toggle_pad & kR3) == 0u);
    CHECK(cfg.quicksave_pad == 0u);
    CHECK(cfg.quickload_pad == 0u);
    CHECK(cfg.quicksave_kb.empty());
    CHECK(cfg.quickload_kb.empty());
    CHECK(cfg.rewind_pad == 0u);  // Koudelka rewind: unbound until the player sets it
    CHECK(cfg.rewind_kb.empty());
    CHECK(format_pad_chord(cfg.menu_pad) == "Start+Select");
    CHECK(format_pad_chord(cfg.ffw_toggle_pad) == "L3");
    CHECK(format_pad_chord(cfg.ffw_hold_pad) == "None");
    CHECK(cfg.ffw_hold_kb == "Tab");  // the keyboard hold stays

    // 1b. Keyboard chord matcher (empty = unbound never matches; modifiers must match strictly)
    CHECK(!kb_chord_matches("", "F5", false, false, false));
    CHECK(kb_chord_matches("F5", "F5", false, false, false));
    CHECK(!kb_chord_matches("F5", "F5", true, false, false));
    CHECK(kb_chord_matches("Ctrl+S", "S", true, false, false));
    CHECK(!kb_chord_matches("Ctrl+S", "S", false, false, false));
    CHECK(kb_chord_matches("Ctrl+Shift+F8", "f8", true, true, false));

    // 2. Arbitrary multi-button chord parsing & formatting (2, 3, and 6 buttons!)
    const std::uint16_t c2 = parse_pad_chord("L2+R2");
    CHECK(c2 == (kL2 | kR2));
    CHECK(format_pad_chord(c2) == "L2+R2");

    const std::uint16_t c3 = parse_pad_chord("LB+LT+X");
    CHECK(c3 == (kL1 | kL2 | kCross));
    CHECK(format_pad_chord(c3) == "L1+L2+Cross");

    const std::uint16_t c6 = parse_pad_chord("L1+L2+R1+R2+Start+Select");
    CHECK(c6 == (kL1 | kL2 | kR1 | kR2 | kStart | kSelect));
    CHECK(format_pad_chord(c6) == "L1+L2+R1+R2+Start+Select");
    CHECK(pad_chord_active(c6, c6));
    CHECK(!pad_chord_active(static_cast<std::uint16_t>(c6 & ~kR2), c6));

    // 3. Peak-chord capture state machine (press LB, add LT, add Cross, release Cross -> commits LB+LT+Cross)
    PadChordCapture cap;
    cap.begin();
    std::uint16_t committed = 0u;
    CHECK(!cap.step(kL1, committed));
    CHECK(!cap.step(kL1 | kL2, committed));
    CHECK(!cap.step(kL1 | kL2 | kCross, committed));
    CHECK(cap.step(kL1 | kL2, committed));
    CHECK(committed == (kL1 | kL2 | kCross));
    CHECK(!cap.active);

    // 3b. Wait-for-release arming (trigger button held on launch must not immediately commit)
    cap.begin_wait_release(kCross);
    committed = 0u;
    CHECK(!cap.step(kCross, committed));
    CHECK(!cap.step(0u, committed));
    CHECK(!cap.step(kL2, committed));
    CHECK(!cap.step(kL2 | kR2, committed));
    CHECK(cap.step(kL2, committed));
    CHECK(committed == (kL2 | kR2));
    CHECK(!cap.active);

    // 4. INI parsing including "None" unbind
    apply_ini_setting(cfg, "hotkey_menu_pad", "L2+R2");
    apply_ini_setting(cfg, "hotkey_ffw_hold_pad", "None");
    apply_ini_setting(cfg, "hotkey_ffw_toggle_kb", "Ctrl+Shift+A");
    CHECK(cfg.menu_pad == (kL2 | kR2));
    CHECK(cfg.ffw_hold_pad == 0u);
    CHECK(cfg.ffw_toggle_kb == "Ctrl+Shift+A");

    // 5. Full keys.ini text parsing
    HotkeyConfig from_ini;
    parse_ini_text("# comment\nhotkey_menu_pad = L1+L2+R1+R2+Start+Select\nhotkey_ffw_toggle_pad = R3\nhotkey_ffw_hold_pad = L3\n", from_ini);
    CHECK(from_ini.menu_pad == (kL1 | kL2 | kR1 | kR2 | kStart | kSelect));
    CHECK(from_ini.ffw_toggle_pad == kR3);
    CHECK(from_ini.ffw_hold_pad == kL3);
    HotkeyConfig rewind_ini;
    parse_ini_text("hotkey_rewind_kb = Backspace\nhotkey_rewind_pad = L2+Select\n", rewind_ini);
    CHECK(rewind_ini.rewind_kb == "Backspace");
    CHECK(rewind_ini.rewind_pad == (kL2 | kSelect));
    parse_ini_text("hotkey_rewind_kb = none\nhotkey_rewind_pad = none\n", rewind_ini);
    CHECK(rewind_ini.rewind_kb.empty());
    CHECK(rewind_ini.rewind_pad == 0u);

    // 6. Keyboard chord formatting & reservation helpers
    CHECK(is_modifier_key_name("Left Ctrl"));
    CHECK(is_modifier_key_name("Right Shift"));
    CHECK(is_modifier_key_name("Left Alt"));
    CHECK(!is_modifier_key_name("F5"));
    CHECK(format_kb_chord("Left Ctrl", true, false, false).empty());
    CHECK(format_kb_chord("F5", false, false, false) == "F5");
    CHECK(format_kb_chord("S", true, false, false) == "Ctrl+S");
    CHECK(format_kb_chord("F8", true, true, true) == "Ctrl+Shift+Alt+F8");
    CHECK(kb_chord_is_hard_reserved("F1"));
    CHECK(kb_chord_is_hard_reserved("Escape"));
    CHECK(!kb_chord_is_hard_reserved("Ctrl+F1"));
    CHECK(kb_chord_overlaps_mod_key("F5"));
    CHECK(kb_chord_overlaps_mod_key("f8"));
    CHECK(!kb_chord_overlaps_mod_key("Alt+F5"));

    std::printf("hotkeys_test: ALL PASSED\n");
    return 0;
}
