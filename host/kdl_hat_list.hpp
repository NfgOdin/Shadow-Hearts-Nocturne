// Written by NFG.
// [BETA] Koudelka hats: which hats there are and who wears what. The launcher, the F1 menu and the game all use this, so
// they show the same list in the same order. Built-in hats are made in code (psx::hats); the player's own are .glb files in
// games/koudelka/hats. keys.ini: kdl_hats, then kdl_hat_koudelka, kdl_hat_koudelka_size and kdl_hat_koudelka_height, and
// the same for edward and james.
#pragma once

#include "i18n.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace kdl_hats {

namespace fs = std::filesystem;

inline constexpr std::size_t kCount = 3;  // the order of psx::model_swap::kSwapCharacters
inline constexpr const char *kStems[kCount] = {"koudelka", "edward", "james"};
inline constexpr const char *kNames[kCount] = {"Koudelka", "Edward", "James"};

struct Builtin {
    const char *id, *label;
};
inline constexpr Builtin kBuiltins[] = {
    {"santa", "Santa Hat"}, {"elf", "Elf Hat"},   {"antlers", "Reindeer Antlers"},
    {"witch", "Witch Hat"}, {"tophat", "Top Hat"}, {"crown", "Crown"},
};

inline constexpr int kSizeMin = 50, kSizeMax = 200, kHeightMin = -50, kHeightMax = 50;

struct Choice {
    bool on = false;
    std::array<std::string, kCount> hat{"santa", "santa", "santa"};  // "none", a built-in id, or a file name in the hats folder
    std::array<int, kCount> size{100, 100, 100};  // percent
    std::array<int, kCount> height{};             // percent of a head's width
    bool operator==(const Choice &) const = default;
};

struct Item {
    std::string id, label;
};

inline std::string utf8(const fs::path &p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}
inline fs::path from_utf8(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }
inline fs::path folder(const fs::path &game_dir) { return game_dir / "hats"; }

inline bool is_model(const fs::path &p) {
    std::string e = utf8(p.extension());
    for (char &c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".glb" || e == ".gltf";
}

inline bool is_builtin(const std::string &id) {
    return std::any_of(std::begin(kBuiltins), std::end(kBuiltins), [&](const Builtin &b) { return id == b.id; });
}

// No hat, the built-in hats, then the player's own by name.
inline std::vector<Item> list(const fs::path &dir) {
    std::vector<Item> out{{"none", nocturne::i18n::tr("hats.none", "No Hat")}};
    for (const Builtin &b : kBuiltins) out.push_back({b.id, nocturne::i18n::tr(std::string("hats.") + b.id, b.label)});
    const std::size_t own = out.size();
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (!it->is_regular_file(fec) || !is_model(it->path())) continue;
        const std::string id = utf8(it->path().filename());
        if (id.find('#') != std::string::npos) continue;  // starts a comment in keys.ini
        out.push_back({id, utf8(it->path().stem())});
    }
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(own), out.end(), [](const Item &a, const Item &b) { return a.id < b.id; });
    return out;
}

inline std::string label(const std::vector<Item> &items, const std::string &id) {
    for (const Item &i : items)
        if (i.id == id) return i.label;
    return nocturne::i18n::tr_fmt("hats.missing", "{0} (missing)", {id});
}

// The hat before or after id, around the ends. A hat that is gone steps to the first one.
inline std::string step(const std::vector<Item> &items, const std::string &id, int dir) {
    if (items.empty()) return id;
    const auto it = std::find_if(items.begin(), items.end(), [&](const Item &i) { return i.id == id; });
    if (it == items.end()) return items.front().id;
    const int n = static_cast<int>(items.size());
    return items[static_cast<std::size_t>((static_cast<int>(it - items.begin()) + (dir < 0 ? n - 1 : 1)) % n)].id;
}

// One keys.ini line. False when the key is not about hats.
inline bool read_setting(Choice &c, const std::string &key, const std::string &value) {
    if (key == "kdl_hats") c.on = value == "1" || value == "on" || value == "true";
    else {
        for (std::size_t i = 0; i < kCount; ++i) {
            const std::string name = std::string("kdl_hat_") + kStems[i];
            if (key == name) c.hat[i] = value.empty() ? "santa" : value;
            else if (key == name + "_size") c.size[i] = std::clamp(std::atoi(value.c_str()), kSizeMin, kSizeMax);
            else if (key == name + "_height") c.height[i] = std::clamp(std::atoi(value.c_str()), kHeightMin, kHeightMax);
            else continue;
            return true;
        }
        return false;
    }
    return true;
}

template <typename Set>
void write_settings(const Choice &c, Set &&set) {
    set("kdl_hats", std::string(c.on ? "on" : "off"));
    for (std::size_t i = 0; i < kCount; ++i) {
        const std::string name = std::string("kdl_hat_") + kStems[i];
        set(name, c.hat[i]);
        set(name + "_size", std::to_string(c.size[i]));
        set(name + "_height", std::to_string(c.height[i]));
    }
}

enum class Added { ok, not_a_model, failed };

// A .glb, or a .gltf with all its data inside: one that points at other files would lose them when it is copied.
inline bool can_add(const fs::path &src) {
    std::ifstream in(src, std::ios::binary);
    std::string text(4, '\0');
    if (!in.read(text.data(), 4)) return false;
    if (text == "glTF") return true;
    std::string ext = utf8(src.extension());
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".gltf") return false;
    text.append(std::istreambuf_iterator<char>(in), {});
    if (text.find("\"asset\"") == std::string::npos) return false;
    for (std::size_t at = text.find("\"uri\""); at != std::string::npos; at = text.find("\"uri\"", at + 5)) {
        const std::size_t value = text.find('"', at + 5);
        if (value == std::string::npos || text.compare(value + 1, 5, "data:") != 0) return false;
    }
    return true;
}

// Copies a model into the hats folder, with the .ini beside it if there is one. Never replaces a hat that is already there:
// the new one gets a number. id is the name it got.
inline Added add(const fs::path &src, const fs::path &dir, std::string &id) {
    if (!can_add(src)) return Added::not_a_model;
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string stem = utf8(src.stem());
    std::replace(stem.begin(), stem.end(), '#', '_');
    const std::string ext = utf8(src.extension());
    fs::path to = dir / from_utf8(stem + ext);
    for (int n = 2; fs::exists(to, ec) && n < 1000; ++n) to = dir / from_utf8(stem + " " + std::to_string(n) + ext);
    if (!fs::copy_file(src, to, fs::copy_options::none, ec) || ec) return Added::failed;
    fs::path fit = src, fit_to = to;
    fit.replace_extension(".ini");
    fit_to.replace_extension(".ini");
    if (fs::is_regular_file(fit, ec)) fs::copy_file(fit, fit_to, fs::copy_options::skip_existing, ec);
    id = utf8(to.filename());
    return Added::ok;
}

}  // namespace kdl_hats
