// Written by NFG.
// The launcher's copy of a game's RetroAchievements list: <root>/user/ra/<game>.json, written by the engine after a set
// loads and after each unlock, read by the launcher. No other dependencies, so the launcher can link it alone.
//
// RA's terms allow third parties to reuse "achievement titles, descriptions, and related metadata", and forbid
// reproducing trigger logic. So this file holds metadata only: never MemAddr, rich presence or progress.

#include "achievements.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace achievements {

namespace {

constexpr const char *kFormat = "nfg-ra-list-1";

std::string json_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

// A reader for exactly what build_cached_list writes: objects, arrays, strings, unsigned numbers, true/false/null.
struct Reader {
    const std::string &s;
    std::size_t p = 0;
    bool ok = true;

    void ws() {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\n' || s[p] == '\r' || s[p] == '\t')) ++p;
    }
    bool eat(char c) {
        ws();
        if (p < s.size() && s[p] == c) {
            ++p;
            return true;
        }
        return false;
    }
    void append_utf8(std::string &out, unsigned cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    std::string str() {
        std::string out;
        if (!eat('"')) {
            ok = false;
            return out;
        }
        while (p < s.size() && s[p] != '"') {
            char c = s[p++];
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (p >= s.size()) break;
            const char e = s[p++];
            switch (e) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u':
                if (p + 4 <= s.size()) {
                    append_utf8(out, static_cast<unsigned>(std::strtoul(s.substr(p, 4).c_str(), nullptr, 16)));
                    p += 4;
                }
                break;
            default: out.push_back(e); break;
            }
        }
        if (p >= s.size()) {
            ok = false;
            return out;
        }
        ++p;
        return out;
    }
    unsigned long num() {
        ws();
        const std::size_t start = p;
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') ++p;
        if (p == start) {
            ok = false;
            return 0;
        }
        return std::strtoul(s.substr(start, p - start).c_str(), nullptr, 10);
    }
    void skip_value() {
        ws();
        if (p >= s.size()) {
            ok = false;
            return;
        }
        if (s[p] == '"') {
            str();
        } else if (s[p] == '{' || s[p] == '[') {
            const char open = s[p], close = open == '{' ? '}' : ']';
            ++p;
            if (eat(close)) return;
            do {
                if (open == '{') {
                    str();
                    if (!eat(':')) ok = false;
                }
                skip_value();
            } while (ok && eat(','));
            if (!eat(close)) ok = false;
        } else {
            while (p < s.size() && s[p] != ',' && s[p] != '}' && s[p] != ']') ++p;
        }
    }
};

}  // namespace

bool write_file_atomic(const std::filesystem::path &target, const std::string &data, std::string *why) {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    std::filesystem::path tmp = target;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f || !f.write(data.data(), static_cast<std::streamsize>(data.size()))) {
            if (why) *why = "cannot write the temporary file";
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.wstring().c_str(), target.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (why) *why = "cannot replace the list file";
        std::filesystem::remove(tmp, ec);
        return false;
    }
#else
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        if (why) *why = ec.message();
        return false;
    }
#endif
    return true;
}

std::string build_cached_list(const std::string &game_title, const std::string &user, const std::vector<Entry> &entries) {
    std::string out = "{\n  \"format\": \"";
    out += kFormat;
    out += "\",\n  \"game_title\": \"" + json_escape(game_title) + "\",\n";
    out += "  \"user\": \"" + json_escape(user) + "\",\n";
    out += "  \"achievements\": [";
    bool first = true;
    for (const Entry &e : entries) {
        out += first ? "\n" : ",\n";
        first = false;
        out += "    {\"id\": \"" + json_escape(e.id) + "\", \"title\": \"" + json_escape(e.title) +
               "\", \"description\": \"" + json_escape(e.description) + "\", \"points\": " + std::to_string(e.points) +
               ", \"badge\": \"" + json_escape(e.badge_name) + "\", \"type\": " + std::to_string(static_cast<int>(e.tier)) +
               ", \"unlocked_at\": \"" + json_escape(e.unlocked ? e.unlocked_at : std::string()) + "\"}";
    }
    out += "\n  ]\n}\n";
    return out;
}

bool parse_cached_list(const std::string &json, CachedList &out) {
    out = CachedList{};
    Reader r{json};
    if (!r.eat('{')) return false;
    bool format_ok = false;
    if (!r.eat('}')) {
        do {
            const std::string key = r.str();
            if (!r.ok || !r.eat(':')) return false;
            if (key == "format") {
                format_ok = (r.str() == kFormat);
            } else if (key == "game_title") {
                out.game_title = r.str();
            } else if (key == "user") {
                out.user = r.str();
            } else if (key == "achievements") {
                if (!r.eat('[')) return false;
                if (r.eat(']')) continue;
                do {
                    if (!r.eat('{')) return false;
                    Entry e;
                    if (!r.eat('}')) {
                        do {
                            const std::string k = r.str();
                            if (!r.ok || !r.eat(':')) return false;
                            if (k == "id") e.id = r.str();
                            else if (k == "title") e.title = r.str();
                            else if (k == "description") e.description = r.str();
                            else if (k == "points") e.points = static_cast<unsigned>(r.num());
                            else if (k == "badge") e.badge_name = r.str();
                            else if (k == "type") {
                                const unsigned long t = r.num();
                                e.tier = t < static_cast<unsigned long>(Tier::Count) ? static_cast<Tier>(t) : Tier::Standard;
                            } else if (k == "unlocked_at") e.unlocked_at = r.str();
                            else r.skip_value();
                        } while (r.ok && r.eat(','));
                        if (!r.eat('}')) return false;
                    }
                    if (!r.ok || e.id.empty()) return false;
                    e.unlocked = !e.unlocked_at.empty();
                    e.missable = (e.tier == Tier::Missable);
                    e.progress_ratio = e.unlocked ? 1.0 : 0.0;
                    out.entries.push_back(std::move(e));
                } while (r.eat(','));
                if (!r.eat(']')) return false;
            } else {
                r.skip_value();
            }
        } while (r.ok && r.eat(','));
        if (!r.eat('}')) return false;
    }
    return r.ok && format_ok;
}

std::string cache_file_name(CatalogGame game) {
    switch (game) {
    case CatalogGame::ShadowHearts1: return "sh1.json";
    case CatalogGame::FromTheNewWorld: return "ftnw.json";
    case CatalogGame::Koudelka: return "koudelka.json";
    case CatalogGame::Covenant:
    default: return "covenant.json";
    }
}

}  // namespace achievements
