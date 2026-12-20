// Written by NFG.
// Button Icons (host/button_prompts.hpp, host/button_glyphs.hpp): what each prompt says for each device, that an icon
// measures, fits and draws like the text around it, and that every menu page draws with icons in all languages.
//
// nocturne_button_prompts_test <folder> also writes the menu pages, the save prompt and the item description panels as
// .ppm pictures, to look at.

#include "button_prompts.hpp"
#include "kdl_item_desc.hpp"
#include "kdl_equip_swap.hpp"
#include "kdl_examine_hint.hpp"
#include "kdl_quick_map.hpp"
#include "kdl_save_hint.hpp"
#include "quickmenu.hpp"
#include "screenshot.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// The trophy page looks for screenshots on disk; this test has none.
std::filesystem::path screenshot::find_achievement_screenshot(const std::string &) { return {}; }

namespace pr = nocturne::prompts;
using pr::Act;
using pr::Family;
using pr::Mode;
using ui_draw::glyph::Button;

static int g_failed = 0;
static void check(bool ok, const char *what) {
    std::printf("[%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++g_failed;
}

static std::string one(Family f, Button b) { return ui_draw::glyph::text(f, b); }

static void write_ppm(const std::string &path, const quickmenu::Picture &p) {
    std::ofstream o(path, std::ios::binary);
    o << "P6\n" << p.width << ' ' << p.height << "\n255\n";
    for (std::uint32_t px : p.rgba) {
        const char c[3] = {static_cast<char>(px & 255u), static_cast<char>((px >> 8) & 255u), static_cast<char>((px >> 16) & 255u)};
        o.write(c, 3);
    }
}

int main(int argc, char **argv) {
    nocturne::i18n::init(std::filesystem::current_path(), "en");

    // Off, and Beta off, keep the menus' old wording.
    check(pr::act(Act::Ok) == "Enter / Cross", "default: both names");
    pr::configure(static_cast<int>(Mode::Auto), false);
    pr::used_controller(Family::Xbox);
    check(pr::act(Act::Ok) == "Enter / Cross", "Beta off: both names, whatever is saved");
    pr::configure(static_cast<int>(Mode::Off), true);
    check(pr::act(Act::Back) == "Esc / Circle", "Off: both names");

    // Auto follows the last device.
    pr::configure(static_cast<int>(Mode::Auto), true);
    check(pr::act(Act::Ok) == one(Family::Xbox, Button::A), "Auto: the controller in use");
    check(pr::used_keyboard() && pr::act(Act::Ok) == "Enter", "Auto: the keyboard after a key press");
    check(!pr::used_keyboard(), "no redraw when nothing changed");
    check(pr::used_controller(Family::PS5) && pr::act(Act::Back) == one(Family::PS5, Button::B), "Auto: back to a controller");
    check(pr::used_controller(Family::Nintendo), "a different controller asks for a redraw");
    check(pr::hint({{Act::Save, "save", "Save"}, {Act::Jump, "jump", "Jump"}, {Act::Back, "back", "Back"}}) ==
              one(Family::Nintendo, Button::X) + " Save   \xE2\x80\xA2   " + one(Family::Nintendo, Button::B) + " Back",
          "a hint skips what a controller cannot do");

    // Picked by hand: the device in use no longer matters.
    pr::configure(static_cast<int>(Mode::PlayStation), true);
    check(pr::act(Act::Ok) == one(Family::PS4, Button::A), "PlayStation picked while another pad is in use");
    pr::used_controller(Family::PS3);
    check(pr::act(Act::Live) == one(Family::PS3, Button::Start), "PlayStation picked: Start is named after the pad in use");
    pr::configure(static_cast<int>(Mode::Keyboard), true);
    check(pr::act(Act::Ok) == "Enter", "Keyboard picked");

    // Nintendo: SDL goes by the printed letter, unless it is told to go by position.
    pr::configure(static_cast<int>(Mode::Nintendo), true);
    check(pr::act(Act::Ok) == one(Family::Nintendo, Button::A), "Nintendo: confirm is the button printed A");
    pr::detail::g_nintendo_by_position = true;
    check(pr::act(Act::Ok) == one(Family::Nintendo, Button::B), "Nintendo by position: confirm is the button printed B");
    pr::detail::g_nintendo_by_position = false;

    // Shortcuts follow the player's own setting.
    nocturne::hotkeys::HotkeyConfig hk;
    hk.ffw_hold_pad = nocturne::hotkeys::kL1 | nocturne::hotkeys::kR1;
    hk.ffw_toggle_pad = 0u;
    pr::set_bindings(hk);
    pr::configure(static_cast<int>(Mode::Xbox), true);
    check(pr::turbo_hold() == one(Family::Xbox, Button::L1) + "+" + one(Family::Xbox, Button::R1), "a changed shortcut shows as set");
    check(pr::turbo_toggle() == "F3", "a shortcut with no controller button keeps its key");
    check(pr::keycap("Esc") == one(Family::Xbox, Button::B) && pr::keycap("Insert") == "Insert", "key caps: only keys a controller has a button for");

    // The main page's shortcuts show the player's controller buttons, and nothing when none are set.
    hk = {};
    hk.quicksave_pad = nocturne::hotkeys::kSelect | nocturne::hotkeys::kL1;
    hk.photo_pad = nocturne::hotkeys::kSelect | nocturne::hotkeys::kR2;
    pr::set_bindings(hk);
    check(pr::keycap("Ctrl+Num") == one(Family::Xbox, Button::L1) + "+" + one(Family::Xbox, Button::Select), "key cap: quicksave buttons");
    check(pr::keycap("F4") == one(Family::Xbox, Button::R2) + "+" + one(Family::Xbox, Button::Select), "key cap: photo mode buttons");
    check(pr::keycap("Shift+Num").empty() && pr::keycap("F12").empty(), "key cap: nothing for a shortcut with no buttons");
    check(pr::keycap("F1") == one(Family::Xbox, Button::Select) + "+" + one(Family::Xbox, Button::Start), "key cap: the menu chord");
    pr::set_bindings({});
    hk = {};
    hk.menu_pad = 0u;
    pr::set_bindings(hk);
    check(pr::keycap("F1") == "F1", "key cap: F1 stays when the menu has no buttons");
    pr::set_bindings({});
    pr::configure(static_cast<int>(Mode::Keyboard), true);
    check(pr::keycap("Ctrl+Num") == "Ctrl+Num" && pr::keycap("F12") == "F12", "key caps: keyboard keeps every key");

    // The game's own buttons: keys.ini key, PlayStation name, or the icon.
    pr::configure(static_cast<int>(Mode::Off), true);
    check(pr::game_button(Button::X, "S") == "S / Square", "game button: key and name");
    check(pr::game_button(Button::X, "") == "Square", "game button: name when no key is set");
    pr::configure(static_cast<int>(Mode::Keyboard), true);
    check(pr::game_button(Button::X, "S") == "S", "game button: keyboard shows the key");
    pr::configure(static_cast<int>(Mode::Nintendo), true);
    check(pr::game_button(Button::X, "S") == one(Family::Nintendo, Button::X), "game button: controller shows the icon");

    // Labels with their keys, and icons as plain letters.
    check(pr::tagged("Start Duel", pr::act(Act::Ok)) == "Start Duel  " + one(Family::Nintendo, Button::A), "tagged: icon after the label");
    check(pr::tagged("Decline", "") == "Decline", "tagged: no keys, just the label");
    pr::configure(static_cast<int>(Mode::Off), true);
    check(pr::tagged("Start Duel", pr::act(Act::Ok)) == "Start Duel  [Enter / Cross]", "tagged: keys in brackets");
    check(pr::plain("Press " + one(Family::Xbox, Button::A) + " now") == "Press A now", "plain: Xbox A");
    check(pr::plain(one(Family::PS4, Button::A)) == ui_draw::glyph::label(Family::PS4, Button::A), "plain: PlayStation cross");
    check(pr::plain("no icons") == "no icons", "plain: ordinary text unchanged");
    check(std::string(ui_draw::glyph::label(Family::Xbox, Button::DPad)) == "\xE2\x86\x90\xE2\x86\x91\xE2\x86\x92\xE2\x86\x93", "plain: the D-pad as arrows");

    // USB ids for the launcher and the duel window.
    check(pr::family_for_usb(0x045E, 0x02FF) == Family::Xbox, "usb: Microsoft is Xbox");
    check(pr::family_for_usb(0x057E, 0x2009) == Family::Nintendo, "usb: Nintendo");
    check(pr::family_for_usb(0x054C, 0x0CE6) == Family::PS5 && pr::family_for_usb(0x054C, 0x0DF2) == Family::PS5, "usb: DualSense");
    check(pr::family_for_usb(0x054C, 0x0268) == Family::PS3, "usb: DualShock 3");
    check(pr::family_for_usb(0x054C, 0x09CC) == Family::PS4, "usb: DualShock 4");
    check(pr::family_for_usb(0x1234, 0x0001) == Family::Generic, "usb: anything else");

    // The duel prompts: keyboard-only ones show nothing for a controller-free look, pad-only ones nothing on keys.
    pr::configure(static_cast<int>(Mode::Keyboard), true);
    check(pr::act(Act::Bet250).empty() && pr::act(Act::MaxBet).empty() && pr::act(Act::PadOk).empty(), "keyboard: no pad-only prompts");
    check(pr::act(Act::Strike) == "Space / Click" && pr::act(Act::DuelNext) == "Space", "keyboard: duel keys");
    pr::configure(static_cast<int>(Mode::Xbox), true);
    check(pr::act(Act::Strike) == one(Family::Xbox, Button::A) && pr::act(Act::DuelNext) == one(Family::Xbox, Button::Start),
          "Xbox: duel buttons");
    check(pr::act(Act::Bet250) == one(Family::Xbox, Button::L1) + one(Family::Xbox, Button::R1), "Xbox: bet with the bumpers");
    pr::configure(static_cast<int>(Mode::Off), true);
    check(pr::act(Act::MaxBet) == "Triangle" && pr::act(Act::Navigate) == "Arrows / D-Pad", "Off: duel names");
    pr::configure(static_cast<int>(Mode::Xbox), true);

    for (int i = 0; i < pr::kModeCount; ++i) check(pr::parse_mode(pr::mode_word(i)) == i, pr::mode_word(i));
    check(pr::parse_mode("nonsense") == 0, "an unknown word means Off");

    // Icons in text: they take room, never split, and leave their mark in the picture.
    const auto width = [](const std::string &t) { return ui_draw::measure_text(ui_draw::FontStyle::Sans, 12, false, t).width; };
    bool sizes = true, drawn = true, cut = true;
    for (int f = 0; f < static_cast<int>(Family::Count); ++f) {
        for (int b = 0; b < static_cast<int>(Button::Count); ++b) {
            const std::string t = one(static_cast<Family>(f), static_cast<Button>(b));
            Family bf;
            Button bb;
            if (!ui_draw::glyph::at(t, 0, bf, bb) || static_cast<int>(bf) != f || static_cast<int>(bb) != b) sizes = false;
            if (width("Go " + t + " now") <= width("Go  now")) sizes = false;
            std::vector<std::uint32_t> px(96 * 40, 0u);
            ui_draw::Surface s(px.data(), 96, 40);
            ui_draw::draw_text(s, 10, 10, ui_draw::FontStyle::Sans, 14, false, t, 0xFFFFFFFFu, false);
            int lit = 0;
            for (std::uint32_t p : px) lit += (p >> 24) != 0u;
            if (lit < 40) drawn = false;
            const std::string fit = ui_draw::fit_text_px(ui_draw::FontStyle::Sans, 12, false, t + t + t + t + t + t, width(t + t + t));
            for (std::size_t i = 0; i < fit.size(); ++i)
                if (fit[i] == '\xEE' && !ui_draw::glyph::at(fit, i, bf, bb)) cut = false;
        }
    }
    check(sizes, "every icon reads back and takes room in the line");
    check(drawn, "every icon draws");
    check(cut, "shortening text never cuts an icon in half");
    check(!ui_draw::glyph::any("Plain \xE2\x80\xA2 text"), "ordinary text has no icons");

    // Every page, device and language draws.
    const std::string out = argc > 1 ? argv[1] : "";
    quickmenu::Values v;
    v.experimental_beta = true;
    v.key_rows = {{"Cross", "X"}, {"Circle", "C"}};
    bool pages = true;
    for (const char *lang : {"en", "de", "es", "fr", "it", "pt-BR", "ja", "ko", "ru", "zh-CN"}) {
        nocturne::i18n::set_language(lang);
        for (int m = 0; m < pr::kModeCount; ++m) {
            pr::configure(m, true);
            v.button_icons = m;
            const std::string base = out + "/" + lang + "_" + pr::mode_word(m);
            const bool save = !out.empty() && (std::string(lang) == "en" || std::string(lang) == "ru" || std::string(lang) == "ja");
            quickmenu::Picture pic;
            quickmenu::Menu menu;
            menu.open();
            menu.draw(1280, 720, v, pic);
            pages = pages && pic.width > 0 && !pic.rgba.empty();
            if (save) write_ppm(base + "_main.ppm", pic);
            quickmenu::Menu picker;
            picker.open_save_picker(quickmenu::SavePickerMode::browse, 0);
            picker.draw(1280, 720, v, pic);
            if (save) write_ppm(base + "_saves.ppm", pic);
            quickmenu::Menu settings;
            settings.open();
            settings.draw(1280, 720, v, pic);  // tells the menu that Beta is on
            settings.move(8);                   // Settings
            pages = pages && settings.choose() == quickmenu::Command::none && settings.on_settings_page();
            settings.set_tab(quickmenu::SettingsTab::controls);
            settings.draw(1280, 720, v, pic);
            settings.move(7);
            settings.draw(1280, 720, v, pic);
            if (save) write_ppm(base + "_controls.ppm", pic);
            // Compact view: a slim bar at the bottom with the same row, which steps, clicks and goes back like the menu.
            const int full_h = pic.height;
            settings.toggle_compact();
            settings.draw(1280, 720, v, pic);
            const quickmenu::Command before = settings.side();
            pages = pages && settings.compact() && pic.height * 4 < full_h && pic.y + pic.height <= 720 && pic.y > 720 / 2;
            if (save) write_ppm(base + "_compact.ppm", pic);
            settings.move(1);
            settings.draw(1280, 720, v, pic);
            pages = pages && settings.compact() && settings.side() != before;
            quickmenu::Command hit = quickmenu::Command::none;
            pages = pages && !settings.click_at(pic.x + pic.width / 2, pic.y - 40, hit);  // above the bar is the game
            const int grab_x = pic.x + 60, grab_y = pic.y + 6;
            pages = pages && settings.begin_drag_at(grab_x, grab_y) && settings.update_drag(grab_x, 6) && settings.end_drag();
            settings.draw(1280, 720, v, pic);
            pages = pages && pic.y == 0 && !settings.has_custom_position();  // the full menu keeps its own place
            pages = pages && settings.back() && settings.on_settings_page() && !settings.compact();
            settings.draw(1280, 720, v, pic);
            pages = pages && pic.height == full_h;
            quickmenu::Menu::draw_photo_mode_bar(1280, 720, 1.0f, 0.0f, 0.0f, 0.0f, true, false, pic);
            if (save) write_ppm(base + "_photo.ppm", pic);
        }
    }
    check(pages, "every page draws for every device and language");
    nocturne::i18n::set_language("en");
    pr::configure(static_cast<int>(pr::Mode::Keyboard), true);
    check(pr::act(Act::PickRow) == "Up / Down" && pr::act(Act::View) == "V", "keyboard: compact view keys");
    pr::configure(static_cast<int>(pr::Mode::Xbox), true);
    check(pr::act(Act::PickRow) == one(Family::Xbox, Button::UpDown) && pr::act(Act::View) == one(Family::Xbox, Button::Y), "Xbox: compact view buttons");

    // Save Point Hint (host/kdl_save_hint.hpp): Show once when the banner byte turns 1 with a save point's window up,
    // Hide when it leaves 1 (2 and 3 are the save screen opening), and Show again after reset() if the banner is still up.
    {
        using SH = kdl_save_hint::Event;
        std::vector<std::uint8_t> ram(0x200000u, 0u);
        const std::size_t n = ram.size();
        std::uint8_t &banner = ram[kdl_save_hint::kStateOffset];
        std::uint8_t &size = ram[kdl_save_hint::kBannerSizeOffset];
        const auto w32 = [&](std::uint32_t o, std::uint32_t v) {
            for (int i = 0; i < 4; ++i) ram[o + i] = static_cast<std::uint8_t>(v >> (8 * i));
        };
        // A name banner window as measured (disc 4): tag, position, text pointer, length. Save points' text starts
        // with the circled S, character 0x0F ("4F 40"); plain banners' with the name ("Chapel": 'C' is "43 44").
        const std::uint32_t win = 0x0017E8B0u, save_text = 0x0019B998u, plain_text = 0x001BB624u;
        ram[save_text] = 0x4F, ram[save_text + 1] = 0x40;
        ram[plain_text] = 0x43, ram[plain_text + 1] = 0x44;
        const auto window = [&](std::uint32_t text) {
            w32(win + 4u, kdl_save_hint::kWindowTag);
            w32(win + 8u, kdl_save_hint::kWindowPos);
            w32(win + 0x0Cu, 0x80000000u | text);
            w32(win + 0x10u, 42u);
        };
        window(save_text);
        kdl_save_hint::Tracker t;
        bool ok = t.update(ram.data(), n) == SH::None && !t.banner_up();
        // The main menu opened with Circle also sets the state byte to 1, with the size at 0x08: no hint.
        banner = 1;
        size = 0x08;
        ok = ok && t.update(ram.data(), n) == SH::None && !t.banner_up();
        size = 0x10;
        banner = 0;
        ok = ok && t.update(ram.data(), n) == SH::None;
        banner = 1;
        ok = ok && t.update(ram.data(), n) == SH::Show && t.update(ram.data(), n) == SH::None && t.banner_up();
        banner = 2;
        ok = ok && t.update(ram.data(), n) == SH::Hide;
        banner = 3;
        ok = ok && t.update(ram.data(), n) == SH::None;
        banner = 1;
        ok = ok && t.update(ram.data(), n) == SH::Show;
        t.reset();
        ok = ok && t.update(ram.data(), n) == SH::Show && t.update(nullptr, 0) == SH::Hide;
        check(ok, "save point hint follows the game's banner, not the main menu");

        // Same two bytes under a plain room name ("Chapel", issue #20), or with no banner window at all: no hint.
        kdl_save_hint::Tracker p;
        window(plain_text);
        bool plain = p.update(ram.data(), n) == SH::None && !p.banner_up();
        w32(win + 4u, 0u);
        plain = plain && p.update(ram.data(), n) == SH::None && !p.banner_up();
        // A save banner that closes while the bytes stay up hides the hint; the next save window shows it again.
        window(save_text);
        plain = plain && p.update(ram.data(), n) == SH::Show;
        w32(win + 4u, 0u);
        plain = plain && p.update(ram.data(), n) == SH::Hide;
        window(save_text);
        plain = plain && p.update(ram.data(), n) == SH::Show;
        check(plain, "save point hint stays off under a plain room name and when the save window is gone");
    }

    // The game's menu button from its Config table, kept twice: a remap table where entry i is the physical Triangle,
    // Circle, Cross, Square and holds the default button it stands for (Triangle 0x4000, Circle 0x1000, Cross 0x2000,
    // Square 0x8000). Anything that isn't a clean, matching table reads as Circle.
    {
        using Face = kdl_save_hint::Face;
        std::vector<std::uint8_t> ram(0x200000u, 0u);
        const auto put = [&](std::uint32_t at, std::initializer_list<std::uint16_t> v) {
            std::uint32_t o = at;
            for (std::uint16_t x : v) ram[o++] = static_cast<std::uint8_t>(x), ram[o++] = static_cast<std::uint8_t>(x >> 8);
        };
        const auto both = [&](std::initializer_list<std::uint16_t> v) {
            put(kdl_save_hint::kButtonTableOffset, v);
            put(kdl_save_hint::kButtonTableCopyOffset, v);
        };
        bool ok = kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Circle;  // all zero
        both({0x4000, 0x1000, 0x2000, 0x8000});  // default
        ok = ok && kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Circle;
        both({0x4000, 0x8000, 0x2000, 0x1000});  // Menu on Square, as measured
        ok = ok && kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Square;
        both({0x1000, 0x4000, 0x2000, 0x8000});  // Menu on Triangle, as measured
        ok = ok && kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Triangle;
        both({0x4000, 0x2000, 0x1000, 0x8000});
        ok = ok && kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Cross;
        put(kdl_save_hint::kButtonTableCopyOffset, {0x4000, 0x1000, 0x2000, 0x8000});  // the copies disagree
        ok = ok && kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Circle;
        both({0x4000, 0x4000, 0x2000, 0x8000});  // a button twice
        ok = ok && kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Circle;
        ok = ok && kdl_save_hint::menu_button(nullptr, 0) == Face::Circle;
        check(ok, "save point hint names the menu button set in the game's Config");

        // Three actions moved at once (issue #20, 2026-12-15): Menu on Triangle, Look/Open on Circle, Run/Close on
        // Cross. Physical Triangle now means the default Circle (Menu), Circle means Cross (Look/Open), Cross means
        // Triangle (Run/Close). A single swap reads the same whichever way the table goes; this layout does not.
        both({0x1000, 0x2000, 0x4000, 0x8000});
        bool cyc = kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Triangle;
        cyc = cyc && kdl_save_hint::config_button(ram.data(), ram.size(), 2, Face::Cross) == Face::Circle;
        cyc = cyc && kdl_save_hint::config_button(ram.data(), ram.size(), 0, Face::Triangle) == Face::Cross;
        cyc = cyc && kdl_save_hint::config_button(ram.data(), ram.size(), 3, Face::Square) == Face::Square;
        // The other direction round: Menu on Cross, Look/Open on Triangle, Run/Close on Circle.
        both({0x2000, 0x4000, 0x1000, 0x8000});
        cyc = cyc && kdl_save_hint::menu_button(ram.data(), ram.size()) == Face::Cross;
        cyc = cyc && kdl_save_hint::config_button(ram.data(), ram.size(), 2, Face::Cross) == Face::Triangle;
        cyc = cyc && kdl_save_hint::config_button(ram.data(), ram.size(), 0, Face::Triangle) == Face::Circle;
        // Default: every action on its own button.
        both({0x4000, 0x1000, 0x2000, 0x8000});
        cyc = cyc && kdl_save_hint::config_button(ram.data(), ram.size(), 0, Face::Cross) == Face::Triangle;
        cyc = cyc && kdl_save_hint::config_button(ram.data(), ram.size(), 2, Face::Circle) == Face::Cross;
        check(cyc, "Config with three actions moved names each action's own button (Menu, Look/Open, Run/Close)");
    }

    // Save Point Hint prompt: draws something for a key cap and for each pad family; with a folder it is also saved as
    // save_prompt_<n>.ppm on a dark grey picture, to look at.
    {
        const std::string out_dir = argc > 1 ? argv[1] : "";
        kdl_save_hint::Prompt kp;
        kp.key = "C";
        kp.word = "Circle";
        kp.text = "Press {0} to make a temporary save";
        bool drew = true;
        const Family fams[3] = {Family::Xbox, Family::PS5, Family::Nintendo};
        for (int n = 0; n < 4; ++n) {
            kdl_save_hint::Prompt p = kp;
            if (n > 0) {
                p.pad = true;
                p.family = fams[n - 1];
                p.button = Button::B;
            }
            quickmenu::Picture pic;
            pic.width = 1280;
            pic.height = 720;
            pic.rgba.assign(1280u * 720u, ui_draw::rgba(40, 36, 44, 255));
            ui_draw::Surface s(pic.rgba.data(), pic.width, pic.height);
            kdl_save_hint::draw_prompt(s, p);
            std::size_t changed = 0;
            for (std::uint32_t c : pic.rgba) changed += (c != ui_draw::rgba(40, 36, 44, 255)) ? 1u : 0u;
            drew = drew && changed > 2000u;
            if (!out_dir.empty()) write_ppm(out_dir + "/save_prompt_" + std::to_string(n) + ".ppm", pic);
        }
        check(drew, "save point prompt draws for a key and for each pad family");
    }

    // Item Descriptions (host/kdl_item_desc.hpp): a made-up TX4 record in the measured layout (name block, then lines
    // every 14 rows, words 5 columns apart, letters 2 apart, stray pixels of other colours on the last row).
    {
        const std::string out_dir_any = argc > 1 ? argv[1] : "";
        std::vector<std::uint8_t> rec(0x30u + 256u * 128u / 2u, 0u);
        std::memcpy(rec.data(), "TX41", 4);
        rec[4] = 0x30; rec[5] = 0x40;          // 0x4030 bytes
        rec[8] = 0x00; rec[9] = 0x01;          // 256 wide
        rec[10] = 0x80; rec[11] = 0x00;        // 128 high
        rec[12] = 4;
        rec[0x12] = 0x00; rec[0x13] = 0x80;    // index 1: black
        rec[0x14] = 0x33; rec[0x15] = 0xB6;    // index 2: light brown
        auto put = [&](int x, int y, int v) {
            std::uint8_t &b = rec[0x30u + static_cast<std::size_t>(y * 128 + x / 2)];
            b = (x & 1) ? static_cast<std::uint8_t>((b & 0x0F) | (v << 4)) : static_cast<std::uint8_t>((b & 0xF0) | v);
        };
        auto block = [&](int x0, int x1, int y0, int y1) {
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) put(x, y, (x + y) % 3 == 0 ? 2 : 1);
        };
        block(2, 40, 4, 14);                                       // the name
        block(2, 10, 32, 42); block(16, 60, 32, 42); block(66, 140, 32, 42);  // line 0: three words
        block(2, 30, 46, 56);                                      // line 1: one short word, then a new sentence
        block(2, 20, 60, 70); block(23, 50, 60, 70);               // line 2: one word with a 2-column letter gap
        for (int x = 160; x < 250; x += 3) put(x, 127, 7);         // stray last-row pixels
        const kdl_item_desc::Description d = kdl_item_desc::parse(rec.data(), rec.size());
        check(d.words.size() == 5u, "item description: name dropped, five words cut out");
        check(d.line_of == std::vector<int>({0, 0, 0, 1, 2}), "item description: words keep their source lines");
        check(d.hard_break.size() == 3u && !d.hard_break[0] && d.hard_break[1], "item description: a short line keeps its break");
        check(d.words.size() == 5u && d.words[4].w == 49, "item description: letters 2 apart stay one word");
        const kdl_item_desc::Layout wide = kdl_item_desc::lay_out(d, 212), narrow = kdl_item_desc::lay_out(d, 76);
        check(wide.h == 2 * 14 && narrow.w <= 76 && narrow.h == 4 * 14, "item description: rewraps to a narrow column");
        check(kdl_item_desc::parse(rec.data(), 0x30u).empty() && kdl_item_desc::parse(nullptr, 0u).empty(),
              "item description: short or missing data gives nothing");

        // Which TX4 record a picture index reads: the index itself up to 114, then lined up with TX8's last record
        // (230 and 136 records on the NTSC-U disc: the Mask, 135, reads record 229). A fake disc puts the made-up
        // record only at the one TX4 record that should be read.
        {
            struct FakeCd {
                const std::vector<std::uint8_t> *rec;
                std::uint32_t tx4_records, tx8_records, want;  // `want`: the 1-based TX4 record holding `rec`
                int active_disc() const { return 0; }
                bool find_file(int, const char *name, std::uint32_t &lba, std::uint32_t &size) const {
                    const bool tx4 = std::strcmp(name, kdl_item_desc::kPictureFile) == 0;
                    lba = tx4 ? 1000u : 50000u;
                    size = (tx4 ? tx4_records : tx8_records) * 9u * 2048u;
                    return true;
                }
                bool read_sector_user2048(int, std::uint32_t lba, std::uint8_t *out) const {
                    const std::uint32_t first = 1000u + (want - 1u) * 9u;
                    std::memset(out, 0, 2048);
                    if (lba >= first && lba < first + 9u) {
                        const std::size_t off = static_cast<std::size_t>(lba - first) * 2048u;
                        if (off < rec->size()) std::memcpy(out, rec->data() + off, std::min<std::size_t>(2048u, rec->size() - off));
                    }
                    return true;
                }
            };
            const auto reads = [&](int picture, std::uint32_t want) {
                return !kdl_item_desc::read(FakeCd{&rec, 230u, 136u, want}, picture).empty();
            };
            check(reads(8, 8u) && reads(114, 114u) && reads(135, 229u) && reads(115, 209u) && reads(136, 230u) && !reads(135, 135u),
                  "item description: key items read the record lined up with the picture file's end");
        }

        // The highlighted item, from a made-up RAM: the item list controller, its label and the bag record.
        std::vector<std::uint8_t> ram(0x00200000u, 0u);
        auto w32 = [&](std::uint32_t va, std::uint32_t v) { std::memcpy(&ram[va & 0x1FFFFFu], &v, 4); };
        const std::uint32_t ctrl = 0x80150000u, list = 0x80150100u, entry = 0x80150200u, label = 0x80150300u;
        const std::uint32_t inv = 0x80160000u;
        w32(ctrl + 0x1Cu, ctrl + 0x28u); w32(ctrl + 0x24u, ctrl + 0x28u);
        w32(ctrl + 0x30u, 0x31u); w32(ctrl + 0x08u, 1u); w32(ctrl + 0x3Cu, 0x80150400u);
        w32(ctrl + 0x0Cu, (82u << 16) | 8u); w32(ctrl + 0x20u, 0u); w32(ctrl + 0x28u, list);
        w32(list, entry); w32(entry + 0x10u, label);
        const char *name = "High_Listel";
        for (int i = 0; name[i]; ++i) {
            ram[(label & 0x1FFFFFu) + 2u + i * 2u] = static_cast<std::uint8_t>(0x40 + (name[i] & 15));
            ram[(label & 0x1FFFFFu) + 3u + i * 2u] = static_cast<std::uint8_t>(0x40 + (name[i] >> 4));
        }
        w32(0x800B4DD0u, inv);
        const std::uint32_t r3 = (inv + 0x238u + 3u * 0x94u) & 0x1FFFFFu;
        std::memcpy(&ram[r3 + 0x0Au], name, std::strlen(name));
        ram[r3 + 0x07u] = 8;
        ram[kdl_item_desc::kMenuStateOffset] = kdl_item_desc::kItemListFocused;
        kdl_item_desc::Finder f;
        const kdl_item_desc::Selection s1 = f.update(ram.data(), ram.size());
        ram[kdl_item_desc::kMenuStateOffset] = 4;  // Use/Discard/Examine list up
        const kdl_item_desc::Selection s2 = f.update(ram.data(), ram.size());
        ram[kdl_item_desc::kMenuStateOffset] = kdl_item_desc::kItemListFocused;
        w32(ctrl + 0x0Cu, (77u << 16) | 8u);
        const kdl_item_desc::Selection s3 = f.update(ram.data(), ram.size());
        check(s1.where == kdl_item_desc::Where::Field && s1.picture == 8 && s2.where == kdl_item_desc::Where::None &&
                  s3.where == kdl_item_desc::Where::Battle && s3.picture == 8,
              "item description: follows the item list, not the command list, field and battle");

        // Draws inside its box; with a folder, item_desc_<field|battle>.ppm on a 4:3 picture. NFG_ITEM_DESC_TX4 can name a
        // real record (a local file, never committed) to draw instead.
        kdl_item_desc::Description shown = d;
        if (const char *path = std::getenv("NFG_ITEM_DESC_TX4"); path && *path) {
            std::ifstream in(path, std::ios::binary);
            std::vector<std::uint8_t> real((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!kdl_item_desc::parse(real.data(), real.size()).empty()) shown = kdl_item_desc::parse(real.data(), real.size());
        }
        bool inside = true;
        for (int k = 0; k < 2; ++k) {
            const kdl_item_desc::Where where = k ? kdl_item_desc::Where::Battle : kdl_item_desc::Where::Field;
            quickmenu::Picture pic;
            pic.width = 960;
            pic.height = 720;
            const std::uint32_t bg = ui_draw::rgba(40, 36, 44, 255);
            pic.rgba.assign(960u * 720u, bg);
            ui_draw::Surface s(pic.rgba.data(), pic.width, pic.height);
            kdl_item_desc::draw(s, shown, where, 0, 0, 960, 720);
            const kdl_item_desc::Box b = kdl_item_desc::box_for(where);
            std::size_t in_box = 0, out_box = 0;
            for (int y = 0; y < 720; ++y)
                for (int x = 0; x < 960; ++x) {
                    if (pic.rgba[static_cast<std::size_t>(y * 960 + x)] == bg) continue;
                    const bool inb = x >= b.x * 3 - 1 && x <= (b.x + b.w) * 3 + 1 && y >= b.y * 3 - 1 && y <= (b.y + b.h) * 3 + 1;
                    (inb ? in_box : out_box) += 1u;
                }
            inside = inside && in_box > 1000u && out_box == 0u;
            if (!out_dir_any.empty()) write_ppm(out_dir_any + (k ? "/item_desc_battle.ppm" : "/item_desc_field.ppm"), pic);
        }
        check(inside, "item description: draws in the field column and the battle band, nothing outside");
    }

    // Quick Map (host/kdl_quick_map.hpp): a made-up RAM with the state byte, the Config table and a main menu laid out
    // as measured. The macro's presses are "played" by moving the state and cursor the way the game would.
    {
        namespace qm = kdl_quick_map;
        std::vector<std::uint8_t> ram(0x00200000u, 0u);
        auto w32 = [&](std::uint32_t va, std::uint32_t v) { std::memcpy(&ram[va & 0x001FFFFFu], &v, 4); };
        auto w16 = [&](std::uint32_t o, std::uint16_t v) { std::memcpy(&ram[o], &v, 2); };
        const std::uint16_t layout[4] = {0x4000u, 0x1000u, 0x2000u, 0x8000u};  // the default layout
        for (int i = 0; i < 4; ++i) { w16(0x001D94B8u + 2u * i, layout[i]); w16(0x001FF9A0u + 2u * i, layout[i]); }
        const std::uint32_t c = 0x801A98B0u, list = 0x801FE2B4u;
        w32(c + 0x1Cu, c + 0x28u); w32(c + 0x24u, c + 0x28u); w32(c + 0x28u, list); w32(c + 0x30u, 8u); w32(c + 0x0Cu, 0x001E00E0u);
        const char *names[8] = {"Heal", "Status", "Equip", "Items", "Map", "Formation", "Read", "Config."};
        for (std::uint32_t i = 0; i < 8u; ++i) {
            const std::uint32_t e = 0x801B0000u + i * 0x40u, l = 0x801BD000u + i * 0x40u;
            w32(list + 4u * i, e); w32(e + 0x10u, l);
            for (std::uint32_t k = 0; names[i][k]; ++k) {
                ram[(l & 0x001FFFFFu) + 2u * k] = static_cast<std::uint8_t>(0x40u + (names[i][k] & 0x0F));
                ram[(l & 0x001FFFFFu) + 2u * k + 1u] = static_cast<std::uint8_t>(0x40u + (names[i][k] >> 4));
            }
        }
        std::uint8_t &state = ram[qm::kStateOffset];
        auto cursor = [&]() { std::uint32_t v; std::memcpy(&v, &ram[(c + 0x20u) & 0x001FFFFFu], 4); return v; };
        auto set_cursor = [&](std::uint32_t v) { w32(c + 0x20u, v); };

        qm::Macro m;
        state = qm::kWalking;
        check(m.update(ram.data(), ram.size(), true, false) == 0u && m.step() == qm::Macro::Step::Idle,
              "quick map: a tap while not walking (event, banner) does nothing");
        std::uint16_t first = m.update(ram.data(), ram.size(), true, true);
        bool flow = first == qm::kPadCircle && m.step() == qm::Macro::Step::Opening;
        state = qm::kMainMenu;                          // the menu came up
        int downs = 0, frames = 0;
        std::uint16_t prev = 0;
        while (m.step() != qm::Macro::Step::Shown && frames++ < 2000) {
            const std::uint16_t p = m.update(ram.data(), ram.size(), false, true);
            if ((p & qm::kPadDown) && !(prev & qm::kPadDown)) { ++downs; set_cursor(cursor() + 1u); }
            if ((p & qm::kPadCross) && !(prev & qm::kPadCross)) state = qm::kMap;
            prev = p;
        }
        flow = flow && m.step() == qm::Macro::Step::Shown && downs == 4 && cursor() == 4u;
        check(flow, "quick map: opens the menu, steps Down to Map and confirms with the default layout");

        std::uint16_t close = m.update(ram.data(), ram.size(), true, false);
        check(close == qm::kPadTriangle && m.step() == qm::Macro::Step::Closing, "quick map: a second tap backs out with Run/Close");
        state = qm::kWalking;
        m.update(ram.data(), ram.size(), false, true);
        check(m.step() == qm::Macro::Step::Idle, "quick map: done once the game is back in the field");

        // Menu on Square, Run/Close on Circle (Unassigned on Triangle): the macro uses the player's buttons. The table
        // is a remap by physical button (Triangle, Circle, Cross, Square), each holding its action's default button.
        const std::uint16_t moved[4] = {0x8000u, 0x4000u, 0x2000u, 0x1000u};
        for (int i = 0; i < 4; ++i) { w16(0x001D94B8u + 2u * i, moved[i]); w16(0x001FF9A0u + 2u * i, moved[i]); }
        qm::Macro m2;
        const bool opens_sq = m2.update(ram.data(), ram.size(), true, true) == qm::kPadSquare;
        state = qm::kMap;
        qm::Macro m3;
        const bool closes_ci = m3.update(ram.data(), ram.size(), true, true) == qm::kPadCircle;  // the map opened by hand
        check(opens_sq && closes_ci, "quick map: follows the game's Config layout, and closes a map opened by hand");

        // Cursor below Map steps Up; a menu that never answers gives up.
        state = qm::kMainMenu;
        set_cursor(6u);
        qm::Macro m4;
        m4.update(ram.data(), ram.size(), false, true);
        state = qm::kWalking;
        m4.update(ram.data(), ram.size(), true, true);
        state = qm::kMainMenu;
        std::uint16_t up = 0;
        for (int i = 0; i < 40; ++i) up |= m4.update(ram.data(), ram.size(), false, true);
        qm::Macro m5;
        state = qm::kWalking;
        m5.update(ram.data(), ram.size(), true, true);
        for (int i = 0; i < qm::Macro::kGiveUp + 2; ++i) m5.update(ram.data(), ram.size(), false, true);
        check((up & qm::kPadUp) && !(up & qm::kPadDown) && m5.step() == qm::Macro::Step::Idle,
              "quick map: steps Up from below Map, gives up when the menu never opens");

        // Default: R3 is only the Quick Map, so the press toggles at once, however long it is held or the frame took.
        qm::Tap press;
        const bool p1 = press.update(true, 0.0);
        const bool p2 = press.update(true, 1.3) || press.update(false, 1.5);  // the issue #20 case: 1.26 s stall
        const bool p3 = press.update(true, 2.0);
        check(p1 && !p2 && p3, "quick map: by default each R3 press toggles once, on the press");
        check(!qm::Tap::ffw_uses_r3(nocturne::hotkeys::HotkeyConfig{}.ffw_hold_pad,
                                    nocturne::hotkeys::HotkeyConfig{}.ffw_toggle_pad),
              "quick map: no default Fast Forward chord uses R3");

        // R3 put in a Fast Forward chord by the player: a short tap toggles on the release, holding it does not.
        const bool r3_ffw = qm::Tap::ffw_uses_r3(nocturne::hotkeys::kR3, nocturne::hotkeys::kL3);
        qm::Tap tap;
        bool t1 = tap.update(true, 0.0, r3_ffw) || !tap.update(false, 0.1, r3_ffw);
        bool t2 = tap.update(true, 1.0, r3_ffw) || tap.update(false, 1.8, r3_ffw);
        check(r3_ffw && !t1 && !t2, "quick map: with R3 on Fast Forward, a short tap toggles, holding it does not");
    }

    // Take From Party (host/kdl_equip_swap.hpp): a made-up Equip screen laid out as measured, and a small stand-in for
    // the game that answers the macro's presses the way the menus do (close, R1, cursor moves, confirm equips).
    {
        namespace es = kdl_equip_swap;
        namespace qm = kdl_quick_map;
        std::vector<std::uint8_t> ram(0x00200000u, 0u);
        auto w32 = [&](std::uint32_t va, std::uint32_t v) { std::memcpy(&ram[va & 0x001FFFFFu], &v, 4); };
        auto r32 = [&](std::uint32_t va) { std::uint32_t v; std::memcpy(&v, &ram[va & 0x001FFFFFu], 4); return v; };
        auto w16 = [&](std::uint32_t o, std::uint16_t v) { std::memcpy(&ram[o], &v, 2); };
        const std::uint16_t layout[4] = {0x4000u, 0x1000u, 0x2000u, 0x8000u};
        for (int i = 0; i < 4; ++i) { w16(0x001D94B8u + 2u * i, layout[i]); w16(0x001FF9A0u + 2u * i, layout[i]); }
        auto put_label = [&](std::uint32_t va, const std::string &t) {  // 2-byte icon, then 2 bytes a character
            std::memset(&ram[va & 0x001FFFFFu], 0, 0x40);
            for (std::size_t k = 0; k < t.size(); ++k) {
                ram[(va & 0x001FFFFFu) + 2u + 2u * k] = static_cast<std::uint8_t>(0x40u + (t[k] & 0x0F));
                ram[(va & 0x001FFFFFu) + 3u + 2u * k] = static_cast<std::uint8_t>(0x40u + (static_cast<unsigned char>(t[k]) >> 4));
            }
        };
        // Bag: weapons Rifle (nobody), Mace (James), Evil_Horn (Koudelka); a potion between them; one armour per person.
        const std::uint32_t bag = 0x801D9000u;
        w32(es::kBagPointer, bag);
        struct Rec { const char *name; std::uint8_t kind, owner; };
        std::vector<Rec> recs = {{"Rifle", 1, 0}, {"Potion", 4, 0}, {"Mace", 1, 3}, {"Evil_Horn", 1, 1},
                                 {"Earth Frock", 2, 1}, {"Water L_Mail", 2, 2}, {"Air L_Mail", 2, 3}};
        auto rec_at = [&](std::size_t i) { return (bag + es::kBagFirst + static_cast<std::uint32_t>(i) * es::kBagStride) & 0x001FFFFFu; };
        for (std::size_t i = 0; i < recs.size(); ++i) {
            const std::uint32_t r = rec_at(i);
            ram[r] = recs[i].kind == 1 || recs[i].kind == 4 ? 3u : 0u;
            ram[r + 4u] = recs[i].kind;
            ram[r + 5u] = recs[i].kind == 1 ? 0u : 2u;
            ram[r + 6u] = recs[i].owner;
            std::memcpy(&ram[r + 0x0Au], recs[i].name, std::strlen(recs[i].name));
        }
        auto owner = [&](const char *n) { for (std::size_t i = 0; i < recs.size(); ++i) if (!std::strcmp(recs[i].name, n)) return ram[rec_at(i) + 6u]; return std::uint8_t{0xFF}; };
        auto set_owner = [&](std::size_t i, std::uint8_t o) { ram[rec_at(i) + 6u] = o; };

        const std::uint32_t ov = 0x801AD5C8u, ol = 0x801FE000u, li = 0x801ADBFCu, ll = 0x801FE100u;
        w32(ov + 0x1Cu, ov + 0x28u); w32(ov + 0x24u, ov + 0x28u); w32(ov + 0x28u, ol); w32(ov + 0x30u, es::kOverviewTag);
        w32(li + 0x1Cu, li + 0x28u); w32(li + 0x24u, li + 0x28u); w32(li + 0x28u, ll); w32(li + 0x30u, es::kListTag); w32(li + 0x08u, 1u);
        for (std::uint32_t i = 0; i < 4u; ++i) { w32(ol + 4u * i, 0x801B0000u + i * 0x40u); w32(0x801B0010u + i * 0x40u, 0x801BD000u + i * 0x40u); }
        std::uint8_t &state = ram[es::kStateOffset];
        std::uint8_t &who = ram[es::kCharacterOffset];
        auto worn = [&](int ch, int kind) -> std::string {
            for (const auto &r : recs) if (r.kind == kind && owner(r.name) == ch + 1) return r.name;
            return kind == 1 ? "Bare-Handed" : "None";
        };
        int list_kind = 0;
        std::vector<std::size_t> list_recs;  // bag index per list row; the last row is None
        auto draw_overview = [&]() {
            for (int i = 0; i < 4; ++i) put_label(0x801BD000u + i * 0x40u, i < 2 ? worn(who, i + 1) : "None");
        };
        auto draw_list = [&]() {
            list_recs.clear();
            for (std::size_t i = 0; i < recs.size(); ++i) if (recs[i].kind == list_kind) list_recs.push_back(i);
            for (std::size_t r = 0; r <= list_recs.size(); ++r) {
                const std::uint32_t e = 0x801B1000u + static_cast<std::uint32_t>(r) * 0x40u;
                w32(ll + 4u * static_cast<std::uint32_t>(r), e);
                w32(e + 0x10u, 0x801BE000u + static_cast<std::uint32_t>(r) * 0x40u);
                const bool none = r == list_recs.size();
                w32(e, none ? 0u : (ram[rec_at(list_recs[r]) + 6u] != 0u ? 1u : 0u));
                put_label(0x801BE000u + static_cast<std::uint32_t>(r) * 0x40u, none ? (list_kind == 1 ? "Bare-Handed" : "None") : recs[list_recs[r]].name);
            }
        };
        // One frame of the game: react to fresh presses.
        std::uint16_t held = 0;
        auto game = [&](std::uint16_t p) {
            const std::uint16_t fresh = p & ~held;
            held = p;
            if (state == es::kList) {
                const std::uint32_t n = static_cast<std::uint32_t>(list_recs.size()) + 1u, c = r32(li + 0x20u);
                if (fresh & qm::kPadTriangle) state = es::kOverview;
                else if (fresh & qm::kPadDown) w32(li + 0x20u, (c + 1u) % n);
                else if (fresh & qm::kPadUp) w32(li + 0x20u, (c + n - 1u) % n);
                else if ((fresh & qm::kPadCross) && r32(r32(ll + 4u * c)) == 0u) {
                    for (std::size_t i = 0; i < recs.size(); ++i)
                        if (recs[i].kind == list_kind && ram[rec_at(i) + 6u] == who + 1) set_owner(i, 0);
                    if (c < list_recs.size()) set_owner(list_recs[c], static_cast<std::uint8_t>(who + 1));
                    state = es::kOverview;
                    draw_overview();
                }
            } else if (state == es::kOverview) {
                const std::uint32_t c = r32(ov + 0x20u);
                if (fresh & es::kPadR1) { who = static_cast<std::uint8_t>((who + 1) % 3); draw_overview(); }
                else if (fresh & qm::kPadDown) w32(ov + 0x20u, (c + 1u) % 4u);
                else if (fresh & qm::kPadUp) w32(ov + 0x20u, (c + 3u) % 4u);
                else if (fresh & qm::kPadCross) { list_kind = c == 0 ? 1 : c == 1 ? 2 : 3; w32(li + 0x20u, 0u); state = es::kList; draw_list(); }
            }
        };
        auto run = [&](es::Macro &m, bool press, int max_frames) {
            std::uint16_t p = m.update(ram.data(), ram.size(), press);
            for (int f = 0; f < max_frames && m.busy(); ++f) { game(p); p = m.update(ram.data(), ram.size(), false); }
            game(p);
        };

        // Koudelka's weapon list, cursor on the Mace James has on.
        who = 0; state = es::kList; w32(ov + 0x20u, 0u); list_kind = 1; draw_overview(); draw_list(); w32(li + 0x20u, 1u);
        es::Finder fd;
        const es::Screen sc = fd.read(ram.data(), ram.size());
        check(sc.character == 0 && sc.slot == 0 && sc.cursor == 1 && sc.rows.size() == 4 && sc.rows[1].label == "Mace" &&
                  sc.rows[1].disabled && sc.rows.back().label == "Bare-Handed" && es::taken_by_other(ram.data(), ram.size(), sc) == 3,
              "take from party: reads the Equip list and sees James has the Mace on");
        w32(li + 0x20u, 2u);
        check(es::taken_by_other(ram.data(), ram.size(), fd.read(ram.data(), ram.size())) == 0,
              "take from party: her own Evil Horn is greyed too but is not someone else's");
        w32(li + 0x20u, 0u);
        check(es::taken_by_other(ram.data(), ram.size(), fd.read(ram.data(), ram.size())) == 0, "take from party: a free Rifle is not");
        w32(li + 0x20u, 1u);
        es::Macro m;
        check(m.update(ram.data(), ram.size(), false) == 0u && !m.busy(), "take from party: nothing without a confirm press");
        run(m, true, 4000);
        check(!m.busy() && m.take_done() && m.item() == "Mace" && m.from() == 2 && owner("Mace") == 1 && owner("Evil_Horn") == 0 &&
                  who == 0 && state == es::kOverview && r32(ov + 0x20u) == 0u,
              "take from party: James ends Bare-Handed, Koudelka has the Mace, back on her overview");

        // Armour from Edward, starting on James's page: the macro walks R1 round to Edward and back.
        who = 2; state = es::kList; w32(ov + 0x20u, 1u); list_kind = 2; draw_overview(); draw_list(); w32(li + 0x20u, 1u);  // Water L_Mail
        es::Macro m2;
        run(m2, true, 4000);
        check(m2.take_done() && owner("Water L_Mail") == 3 && owner("Air L_Mail") == 0 && who == 2,
              "take from party: armour from Edward onto James, cycling characters with R1");

        // A list that never closes (something else has the screen): the macro gives up and lets go.
        who = 0; state = es::kList; w32(ov + 0x20u, 1u); list_kind = 2; draw_overview(); draw_list(); w32(li + 0x20u, 1u);
        es::Macro m3;
        m3.update(ram.data(), ram.size(), true);
        for (int i = 0; i < es::Macro::kGiveUp + 2 && m3.busy(); ++i) m3.update(ram.data(), ram.size(), false);
        check(!m3.busy() && !m3.take_done() && owner("Water L_Mail") == 3, "take from party: gives up when the game does not answer");
    }

    // Examine Hint (host/kdl_examine_hint.hpp): a made-up room laid out as measured. One floor triangle tagged area 4
    // and a room script list whose Look/Open entry for area 4 allows directions 3 to 5, like the slot 3 door.
    {
        namespace ex = kdl_examine_hint;
        std::vector<std::uint8_t> ram(0x00200000u, 0u);
        auto w32 = [&](std::uint32_t va, std::uint32_t v) { std::memcpy(&ram[va & 0x001FFFFFu], &v, 4); };
        auto w16 = [&](std::uint32_t va, std::int16_t v) { std::memcpy(&ram[va & 0x001FFFFFu], &v, 2); };
        const std::uint32_t gm = 0x80100000u, script = 0x80101000u, player = 0x80102000u, model = 0x80103000u;
        const std::uint32_t field = 0x80104000u, floor = 0x80105000u, vt = 0x80106000u, entry = 0x80107000u, other = 0x80107100u;
        w32(ex::kGameManagerPtr, gm); w32(ex::kOverlayWord, 4u);
        w32(gm + 0x378u, 1u); w32(gm + 0x370u, 1u); w32(gm + 0x328u, script);
        w32(script + 0xC0u, player); w32(player + 0x1B8u, model);
        w32(model + 0x34u, 0u); w32(model + 0x38u, 0u); w32(model + 0x3Cu, 3300u);
        w32(ex::kFieldPtr, field); w32(field + 0x498u, floor);
        w32(floor + 8u, vt); w32(vt + 0x3Cu, ex::kTriangleTest); w16(vt + 0x38u, -8);  // as in the game: the triangle data starts at the node
        w16(floor + 14u, 1); w16(floor + 0x16u, -40); w32(floor + 0x44u, 0x00400004u);  // normals all 0: inside
        // List: an unrelated walk-in entry first, then the Look/Open entry; head +4 is the last node.
        w32(script + 0xA8u, other); w32(other + 4u, entry); w32(other, entry); w32(entry, other);
        w32(other + 0x10u, 4u); w32(other + 0x14u, 5u); w32(other + 0x18u, 0xFFFFFFFFu); w32(other + 0x1Cu, 0xFFu);
        w32(entry + 0x10u, 4u); w32(entry + 0x14u, 7u); w32(entry + 0x18u, 0xFFFFFFFFu); w32(entry + 0x1Cu, 0x38u); w32(entry + 0x20u, 2u);
        w16(model + 0x2Eu, 2048);  // facing the door: direction 4
        check(ex::area_at(ram.data(), ram.size(), 0, 0, 3300) == 4, "examine hint: the floor triangle gives area 4");
        check(ex::examinable(ram.data(), ram.size()), "examine hint: on, facing the door");
        w16(model + 0x2Eu, 0);  // direction 0, not in 0x38
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: off, facing away (the game ignores that press)");
        w16(model + 0x2Eu, 2048);
        ram[ex::kScreenState & 0x1FFFFFu] = 1u;
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: off while a menu or the save banner is up");
        ram[ex::kScreenState & 0x1FFFFFu] = 0u;
        w32(script + 0x1A4u, 2u);
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: off while a press is being acted on");
        w32(script + 0x1A4u, 0u);
        w32(entry + 0x18u, 10u);  // the entry now needs room state 10; the room is in state 0
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: off when the entry wants another room state");
        w32(script + 0x150u, 10u);
        check(ex::examinable(ram.data(), ram.size()), "examine hint: on once the room is in that state");
        w16(floor + 44u, 1); w16(floor + 24u, 0);  // first edge now rejects points with z > 0
        check(!ex::examinable(ram.data(), ram.size()) && ex::area_at(ram.data(), ram.size(), 0, 0, 3300) == 0,
              "examine hint: off when standing outside the triangle");
        w16(floor + 44u, 0);  // back inside

        // Item pickup, as in the attic: area 0x61 has no list entry; the room program hands it to the pickup routine
        // with flag 310 (the Monastery Map). A stale copy of another room's program sits outside the live span.
        const std::uint32_t ctx = 0x80108000u, prog = 0x80109000u, stale = 0x8010A000u, flags = 0x8010B000u;
        const std::uint8_t pickup[] = {0x1C, 0x17, 0x61, 0, 0, 0, 0x52, 0x05, 0xF2, 0x07, 0x16, 0x80, 0x17, 0x36, 0x01, 0, 0,
                                       0x17, 0x61, 0, 0, 0, 0x17, 0xC8, 0, 0, 0, 0x23, 0x10, 0x00, 0x13};
        std::memcpy(&ram[(prog + 0x40u) & 0x1FFFFFu], pickup, sizeof(pickup));
        std::uint8_t old_room[sizeof(pickup)];
        std::memcpy(old_room, pickup, sizeof(pickup));
        old_room[13] = 0x20; old_room[14] = 0x00;  // flag 32, never set
        std::memcpy(&ram[stale & 0x1FFFFFu], old_room, sizeof(old_room));
        w32(ex::kRoomProgramCtx, ctx); w32(ctx + 0x14u, prog); w32(ctx + 0x24u, prog + 0x100u);
        w32(gm + 0x498u, flags); w32(gm + 0x49Cu, 1024u);
        w32(floor + 0x44u, 0x00400061u);
        w32(script + 0x150u, 0u);
        w16(model + 0x2Eu, 0);
        check(ex::examinable(ram.data(), ram.size()), "examine hint: on over an item still lying there (no list entry)");
        w16(model + 0x2Eu, 2048);
        check(ex::examinable(ram.data(), ram.size()), "examine hint: an item is picked up facing any way");
        ram[(flags + (310u >> 3)) & 0x1FFFFFu] |= static_cast<std::uint8_t>(1u << (310u & 7u));
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: off once the item is taken (its flag is set)");
        ram[(flags + (310u >> 3)) & 0x1FFFFFu] = 0u;
        w32(ctx + 0x24u, prog + 0x50u);  // the live program ends before the pickup; only the stale copy is left
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: a stale program of an earlier room is not read");
        w32(ctx + 0x24u, prog + 0x100u);
        w32(floor + 0x44u, 0x00400062u);
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: off over an area the room program does not pick up from");
        w32(floor + 0x44u, 0x00400061u);
        ram[ex::kScreenState & 0x1FFFFFu] = 1u;
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: item prompt off while a menu is up");
        ram[ex::kScreenState & 0x1FFFFFu] = 0u;
        w32(ex::kRoomProgramCtx, 0u);
        check(!ex::examinable(ram.data(), ram.size()), "examine hint: off with no room program");
        check(!ex::examinable(nullptr, 0) && !ex::examinable(ram.data(), 0x1000u), "examine hint: safe on missing or short RAM");
    }

    std::printf("%s\n", g_failed ? "FAILED" : "all button prompt checks passed");
    return g_failed ? 1 : 0;
}
