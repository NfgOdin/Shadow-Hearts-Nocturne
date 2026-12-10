// Written by NFG.
#pragma once

// Shadow Hearts: Nocturne — Shared Lightweight UTF-8 Localization Engine.
// Header-only, zero external dependencies; shared by nocturne_launcher (DirectWrite)
// and nfg_ps2 / nfg_psx (ui_draw TrueType).
//
// Language packs live in `<install_root>/assets/lang/<code>.json`:
//   {
//     "_meta": { "code": "es", "name": "Spanish", "native_name": "Español" },
//     "strings": { "launcher.home": "Inicio", ... }
//   }

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nocturne::i18n {

struct LanguageInfo {
    std::string code;         // e.g. "en", "es", "it"
    std::string name;         // e.g. "Spanish"
    std::string native_name;  // e.g. "Español"
    std::filesystem::path path;
};

namespace detail {

inline std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline void append_utf8(std::string &out, std::uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline bool parse_hex4(std::string_view s, std::size_t pos, std::uint32_t &out) {
    if (pos + 4 > s.size()) return false;
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const char c = s[pos + i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(10 + c - 'a');
        else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(10 + c - 'A');
        else return false;
    }
    out = v;
    return true;
}

inline void skip_ws(std::string_view s, std::size_t &pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
        ++pos;
    }
}

inline bool parse_json_string(std::string_view s, std::size_t &pos, std::string &out) {
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < s.size()) {
        const char c = s[pos++];
        if (c == '"') return true;
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (pos >= s.size()) return false;
        const char esc = s[pos++];
        switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            std::uint32_t cp = 0;
            if (!parse_hex4(s, pos, cp)) return false;
            pos += 4;
            if (cp >= 0xD800u && cp <= 0xDBFFu && pos + 6 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                std::uint32_t lo = 0;
                if (parse_hex4(s, pos + 2, lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
                    pos += 6;
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                }
            }
            if (cp >= 0xD800u && cp <= 0xDFFFu) cp = 0xFFFDu;
            append_utf8(out, cp);
            break;
        }
        default:
            out.push_back(esc);
            break;
        }
    }
    return false;
}

inline void skip_json_value(std::string_view s, std::size_t &pos);

inline void skip_json_object(std::string_view s, std::size_t &pos) {
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '{') return;
    ++pos;
    while (pos < s.size()) {
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '}') { ++pos; return; }
        std::string k;
        if (!parse_json_string(s, pos, k)) return;
        skip_ws(s, pos);
        if (pos >= s.size() || s[pos] != ':') return;
        ++pos;
        const std::size_t before = pos;
        skip_json_value(s, pos);
        if (pos == before) return;
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ',') ++pos;
        else if (pos < s.size() && s[pos] != '}') return;
    }
}

inline void skip_json_array(std::string_view s, std::size_t &pos) {
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '[') return;
    ++pos;
    while (pos < s.size()) {
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ']') { ++pos; return; }
        const std::size_t before = pos;
        skip_json_value(s, pos);
        if (pos == before) return;
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ',') ++pos;
        else if (pos < s.size() && s[pos] != ']') return;
    }
}

inline void skip_json_value(std::string_view s, std::size_t &pos) {
    skip_ws(s, pos);
    if (pos >= s.size()) return;
    if (s[pos] == '"') {
        std::string dummy;
        (void)parse_json_string(s, pos, dummy);
    } else if (s[pos] == '{') {
        skip_json_object(s, pos);
    } else if (s[pos] == '[') {
        skip_json_array(s, pos);
    } else {
        while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
               s[pos] != ' ' && s[pos] != '\t' && s[pos] != '\r' && s[pos] != '\n') {
            ++pos;
        }
    }
}

inline bool parse_string_map(std::string_view s, std::size_t &pos, std::unordered_map<std::string, std::string> &dst) {
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '{') return false;
    ++pos;
    while (pos < s.size()) {
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '}') { ++pos; return true; }
        std::string k;
        if (!parse_json_string(s, pos, k)) return false;
        skip_ws(s, pos);
        if (pos >= s.size() || s[pos] != ':') return false;
        ++pos;
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '"') {
            std::string v;
            if (!parse_json_string(s, pos, v)) return false;
            dst[std::move(k)] = std::move(v);
        } else {
            skip_json_value(s, pos);
        }
        skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ',') ++pos;
    }
    return false;
}

inline bool parse_lang_file(const std::filesystem::path &path,
                            std::unordered_map<std::string, std::string> &meta_out,
                            std::unordered_map<std::string, std::string> *strings_out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);  // strip UTF-8 BOM
    }
    std::string_view sv(text);
    std::size_t pos = 0;
    skip_ws(sv, pos);
    if (pos >= sv.size() || sv[pos] != '{') return false;
    ++pos;
    bool parsed_any = false;
    while (pos < sv.size()) {
        skip_ws(sv, pos);
        if (pos < sv.size() && sv[pos] == '}') { ++pos; break; }
        std::string k;
        if (!parse_json_string(sv, pos, k)) break;
        skip_ws(sv, pos);
        if (pos >= sv.size() || sv[pos] != ':') break;
        ++pos;
        skip_ws(sv, pos);
        if (k == "_meta" && pos < sv.size() && sv[pos] == '{') {
            if (parse_string_map(sv, pos, meta_out)) parsed_any = true;
        } else if (k == "strings" && pos < sv.size() && sv[pos] == '{') {
            if (strings_out) {
                if (parse_string_map(sv, pos, *strings_out)) parsed_any = true;
            } else {
                skip_json_object(sv, pos);
                parsed_any = true;
            }
        } else if (strings_out && pos < sv.size() && sv[pos] == '"') {
            std::string v;
            if (parse_json_string(sv, pos, v)) {
                (*strings_out)[std::move(k)] = std::move(v);
                parsed_any = true;
            }
        } else {
            skip_json_value(sv, pos);
        }
        skip_ws(sv, pos);
        if (pos < sv.size() && sv[pos] == ',') ++pos;
    }
    return parsed_any;
}

struct State {
    std::mutex mu;
    std::filesystem::path lang_dir;
    std::string active_code = "en";
    std::string active_native_name = "English";
    std::vector<LanguageInfo> languages;
    std::unordered_map<std::string, std::string> fallback_en;
    std::unordered_map<std::string, std::string> active;
};

inline State &state() {
    static State s;
    return s;
}

inline std::vector<LanguageInfo> scan_lang_dir_unlocked(const std::filesystem::path &dir) {
    std::vector<LanguageInfo> out;
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return out;
    for (const auto &ent : std::filesystem::directory_iterator(dir, ec)) {
        if (!ent.is_regular_file(ec)) continue;
        const auto ext = to_lower_ascii(ent.path().extension().string());
        if (ext != ".json") continue;
        std::unordered_map<std::string, std::string> meta;
        if (!parse_lang_file(ent.path(), meta, nullptr)) continue;
        LanguageInfo info;
        info.path = ent.path();
        info.code = meta.count("code") ? to_lower_ascii(meta["code"]) : to_lower_ascii(ent.path().stem().string());
        info.name = meta.count("name") ? meta["name"] : info.code;
        info.native_name = meta.count("native_name") ? meta["native_name"] : info.name;
        if (!info.code.empty()) out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const LanguageInfo &a, const LanguageInfo &b) {
        if (a.code == "en" && b.code != "en") return true;
        if (b.code == "en" && a.code != "en") return false;
        return a.code < b.code;
    });
    return out;
}

}  // namespace detail

inline std::filesystem::path resolve_lang_dir(const std::filesystem::path &root_or_exe_dir) {
    std::error_code ec;
    const std::filesystem::path candidates[] = {
        root_or_exe_dir / "assets" / "lang",
        root_or_exe_dir.parent_path() / "assets" / "lang",
        root_or_exe_dir.parent_path().parent_path() / "assets" / "lang",
    };
    for (const auto &c : candidates) {
        if (!c.empty() && std::filesystem::is_directory(c, ec)) return c;
    }
    return root_or_exe_dir / "assets" / "lang";
}

inline bool set_language(std::string_view code_raw) {
    auto &st = detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    const std::string code = detail::to_lower_ascii(code_raw.empty() ? "en" : code_raw);
    st.languages = detail::scan_lang_dir_unlocked(st.lang_dir);

    st.fallback_en.clear();
    st.active.clear();
    st.active_code = code;
    st.active_native_name = (code == "en") ? "English" : code;

    for (const auto &lang : st.languages) {
        if (lang.code == "en") {
            std::unordered_map<std::string, std::string> meta;
            (void)detail::parse_lang_file(lang.path, meta, &st.fallback_en);
            break;
        }
    }

    bool found = (code == "en");
    for (const auto &lang : st.languages) {
        if (lang.code == code) {
            std::unordered_map<std::string, std::string> meta;
            (void)detail::parse_lang_file(lang.path, meta, &st.active);
            st.active_native_name = lang.native_name;
            found = true;
            break;
        }
    }
    if (!found) {
        st.active_code = "en";
        st.active_native_name = "English";
        st.active = st.fallback_en;
    }
    return found;
}

inline void init(const std::filesystem::path &root_dir, std::string_view lang_code = "en") {
    {
        auto &st = detail::state();
        std::lock_guard<std::mutex> lk(st.mu);
        st.lang_dir = resolve_lang_dir(root_dir);
    }
    (void)set_language(lang_code);
}

inline void reload() {
    std::string cur;
    {
        auto &st = detail::state();
        std::lock_guard<std::mutex> lk(st.mu);
        cur = st.active_code;
    }
    (void)set_language(cur);
}

inline std::filesystem::path lang_dir() {
    auto &st = detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.lang_dir;
}

inline std::string active_code() {
    auto &st = detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.active_code;
}

inline std::string active_native_name() {
    auto &st = detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.active_native_name;
}

inline std::vector<LanguageInfo> available_languages() {
    auto &st = detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.languages.empty() && !st.lang_dir.empty()) {
        st.languages = detail::scan_lang_dir_unlocked(st.lang_dir);
    }
    return st.languages;
}

inline std::string tr(std::string_view key, std::string_view fallback) {
    auto &st = detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    const std::string k(key);
    if (const auto it = st.active.find(k); it != st.active.end() && !it->second.empty()) {
        return it->second;
    }
    if (const auto it = st.fallback_en.find(k); it != st.fallback_en.end() && !it->second.empty()) {
        return it->second;
    }
    return std::string(fallback);
}

inline std::string tr_fmt(std::string_view key, std::string_view fallback,
                          std::initializer_list<std::string_view> args) {
    const std::string tmpl = tr(key, fallback);
    std::vector<std::string_view> arg_vec(args.begin(), args.end());
    std::string out;
    out.reserve(tmpl.size() + 16);
    std::size_t i = 0;
    while (i < tmpl.size()) {
        if (tmpl[i] == '{') {
            std::size_t j = i + 1;
            std::size_t idx = 0;
            bool has_digit = false;
            while (j < tmpl.size() && tmpl[j] >= '0' && tmpl[j] <= '9') {
                has_digit = true;
                idx = idx * 10u + static_cast<std::size_t>(tmpl[j] - '0');
                ++j;
            }
            if (has_digit && j < tmpl.size() && tmpl[j] == '}' && idx < arg_vec.size()) {
                out.append(arg_vec[idx].data(), arg_vec[idx].size());
                i = j + 1;
                continue;
            }
        }
        out.push_back(tmpl[i++]);
    }
    return out;
}

inline std::string tr_ach_title(std::string_view ach_id, std::string_view fallback) {
    std::string key = "ach.";
    key.append(ach_id);
    key.append(".title");
    return tr(key, fallback);
}

inline std::string tr_ach_desc(std::string_view ach_id, std::string_view fallback) {
    std::string key = "ach.";
    key.append(ach_id);
    key.append(".desc");
    return tr(key, fallback);
}

}  // namespace nocturne::i18n
