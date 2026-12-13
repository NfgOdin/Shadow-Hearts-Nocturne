// Written by NFG.
// Button Icons (host/button_prompts.hpp, host/button_glyphs.hpp): what each prompt says for each device, that an icon
// measures, fits and draws like the text around it, and that every menu page draws with icons in all languages.
//
// nocturne_button_prompts_test <folder> also writes the menu pages as .ppm pictures, to look at.

#include "button_prompts.hpp"
#include "quickmenu.hpp"
#include "screenshot.hpp"

#include <cstdio>
#include <fstream>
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
    pr::set_bindings({});
    check(pr::keycap("Esc") == one(Family::Xbox, Button::B) && pr::keycap("F12") == "F12", "key caps: only keys a controller has a button for");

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
            quickmenu::Menu::draw_photo_mode_bar(1280, 720, 1.0f, 0.0f, 0.0f, 0.0f, true, false, pic);
            if (save) write_ppm(base + "_photo.ppm", pic);
        }
    }
    check(pages, "every page draws for every device and language");

    std::printf("%s\n", g_failed ? "FAILED" : "all button prompt checks passed");
    return g_failed ? 1 : 0;
}
