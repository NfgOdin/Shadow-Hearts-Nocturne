// Written by NFG.
#include "launcher_credits.hpp"
#include "launcher_internal.hpp"
#include "../host/build_stamp.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <unordered_map>

#ifdef _WIN32
#include <windows.h>
#endif

namespace launcher {
namespace {

std::string to_lower_ascii(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void skip_ws(const std::string &s, std::size_t &i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
}

bool parse_json_string(const std::string &s, std::size_t &i, std::string &out) {
    skip_ws(s, i);
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        const char c = s[i++];
        if (c == '"') return true;
        if (c == '\\' && i < s.size()) {
            const char e = s[i++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u':
                if (i + 4 <= s.size()) {
                    unsigned int cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        const char h = s[i + k];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                    }
                    i += 4;
                    if (cp < 0x80u) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800u) {
                        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    } else {
                        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    }
                }
                break;
            default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

void skip_json_value(const std::string &s, std::size_t &i) {
    skip_ws(s, i);
    if (i >= s.size()) return;
    if (s[i] == '"') {
        std::string dummy;
        parse_json_string(s, i, dummy);
        return;
    }
    if (s[i] == '{' || s[i] == '[') {
        const char open = s[i], close = (open == '{') ? '}' : ']';
        int depth = 0;
        bool in_str = false;
        while (i < s.size()) {
            const char c = s[i++];
            if (in_str) {
                if (c == '\\' && i < s.size()) ++i;
                else if (c == '"') in_str = false;
            } else {
                if (c == '"') in_str = true;
                else if (c == open) ++depth;
                else if (c == close) {
                    --depth;
                    if (depth == 0) return;
                }
            }
        }
        return;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' &&
           s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') {
        ++i;
    }
}

bool parse_credit_object(const std::string &s, std::size_t &i, CreditCategory cat, CreditEntry &out) {
    skip_ws(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    ++i;
    out = CreditEntry{};
    out.category = cat;
    while (i < s.size()) {
        skip_ws(s, i);
        if (i < s.size() && s[i] == '}') {
            ++i;
            return !out.name.empty();
        }
        std::string key;
        if (!parse_json_string(s, i, key)) return false;
        skip_ws(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        ++i;
        skip_ws(s, i);
        if (key == "name" || key == "role" || key == "note" || key == "url" || key == "avatar_url" || key == "added") {
            std::string val;
            if (!parse_json_string(s, i, val)) return false;
            if (key == "name") out.name = std::move(val);
            else if (key == "role") out.role = std::move(val);
            else if (key == "note") out.note = std::move(val);
            else if (key == "url") out.url = std::move(val);
            else if (key == "avatar_url") {
                if (val.rfind("https://", 0) == 0) out.avatar_url = std::move(val);
            } else if (key == "added") out.added = std::move(val);
        } else if (key == "manual") {
            if (s.compare(i, 4, "true") == 0) { out.manual = true; i += 4; }
            else if (s.compare(i, 5, "false") == 0) { out.manual = false; i += 5; }
            else skip_json_value(s, i);
        } else if (key == "stargazer") {
            if (s.compare(i, 4, "true") == 0) { out.stargazer = true; i += 4; }
            else if (s.compare(i, 5, "false") == 0) { out.stargazer = false; i += 5; }
            else skip_json_value(s, i);
        } else if (key == "count" || key == "tier") {
            int v = 0;
            bool neg = false;
            if (i < s.size() && s[i] == '-') { neg = true; ++i; }
            while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
                v = v * 10 + (s[i++] - '0');
            }
            if (key == "count") out.count = neg ? -v : v;
            else out.tier = std::clamp(neg ? -v : v, 1, 5);
        } else if (key == "evidence") {
            if (i < s.size() && s[i] == '[') {
                ++i;
                while (i < s.size()) {
                    skip_ws(s, i);
                    if (i < s.size() && s[i] == ']') { ++i; break; }
                    if (i < s.size() && s[i] == '{') {
                        ++i;
                        CreditEvidence ev{};
                        while (i < s.size()) {
                            skip_ws(s, i);
                            if (i < s.size() && s[i] == '}') { ++i; break; }
                            std::string ek;
                            if (!parse_json_string(s, i, ek)) break;
                            skip_ws(s, i);
                            if (i >= s.size() || s[i] != ':') break;
                            ++i;
                            skip_ws(s, i);
                            if (ek == "ref" || ek == "url" || ek == "quote") {
                                std::string evs;
                                if (!parse_json_string(s, i, evs)) break;
                                if (ek == "ref") ev.ref = std::move(evs);
                                else if (ek == "url") ev.url = std::move(evs);
                                else if (ek == "quote") ev.quote = std::move(evs);
                            } else {
                                skip_json_value(s, i);
                            }
                            skip_ws(s, i);
                            if (i < s.size() && s[i] == ',') ++i;
                        }
                        if (!ev.quote.empty() || !ev.ref.empty()) {
                            out.evidence.push_back(std::move(ev));
                        }
                    } else {
                        skip_json_value(s, i);
                    }
                    skip_ws(s, i);
                    if (i < s.size() && s[i] == ',') ++i;
                }
            } else {
                skip_json_value(s, i);
            }
        } else {
            skip_json_value(s, i);
        }
        skip_ws(s, i);
        if (i < s.size() && s[i] == ',') ++i;
    }
    return false;
}

bool parse_credit_array(const std::string &s, std::size_t &i, CreditCategory cat, std::vector<CreditEntry> &out) {
    skip_ws(s, i);
    if (i >= s.size() || s[i] != '[') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        skip_ws(s, i);
        if (i < s.size() && s[i] == ']') {
            ++i;
            return true;
        }
        CreditEntry entry;
        if (parse_credit_object(s, i, cat, entry)) {
            out.push_back(std::move(entry));
        } else {
            skip_json_value(s, i);
        }
        skip_ws(s, i);
        if (i < s.size() && s[i] == ',') ++i;
    }
    return false;
}

bool is_safe_http_url(const std::string &u) {
    return u.rfind("https://", 0) == 0 || u.rfind("http://", 0) == 0;
}

bool has_handle_in(const std::vector<CreditEntry> &v, const std::string &low) {
    for (const auto &e : v) {
        if (to_lower_ascii(e.name) == low) return true;
    }
    return false;
}

}  // namespace

int CreditsRoster::section_count_for(const std::string &handle) const {
    const std::string low = to_lower_ascii(handle);
    if (low.empty()) return 0;
    int n = 0;
    if (has_handle_in(supporters, low)) ++n;
    if (has_handle_in(testers, low)) ++n;
    if (has_handle_in(feature_architects, low)) ++n;
    if (has_handle_in(modders, low)) ++n;
    if (has_handle_in(translators, low)) ++n;
    if (has_handle_in(community_helpers, low)) ++n;
    if (has_handle_in(special_thanks, low)) ++n;
    return n;
}

bool parse_credits_json(const std::string &json_text, CreditsRoster &out_roster) {
    CreditsRoster parsed;
    std::size_t i = 0;
    skip_ws(json_text, i);
    if (i >= json_text.size() || json_text[i] != '{') return false;
    ++i;
    bool saw_known = false;
    while (i < json_text.size()) {
        skip_ws(json_text, i);
        if (i < json_text.size() && json_text[i] == '}') {
            ++i;
            if (!saw_known) return false;
            out_roster = std::move(parsed);
            return true;
        }
        std::string key;
        if (!parse_json_string(json_text, i, key)) return false;
        skip_ws(json_text, i);
        if (i >= json_text.size() || json_text[i] != ':') return false;
        ++i;
        skip_ws(json_text, i);
        if (key == "updated") {
            parse_json_string(json_text, i, parsed.updated);
            saw_known = true;
        } else if (key == "active_poll") {
            skip_ws(json_text, i);
            if (i < json_text.size() && json_text[i] == '{') {
                ++i;
                while (i < json_text.size()) {
                    skip_ws(json_text, i);
                    if (i < json_text.size() && json_text[i] == '}') { ++i; break; }
                    std::string pk;
                    if (!parse_json_string(json_text, i, pk)) break;
                    skip_ws(json_text, i);
                    if (i >= json_text.size() || json_text[i] != ':') break;
                    ++i;
                    skip_ws(json_text, i);
                    std::string pv;
                    if (pk == "title" || pk == "subtitle" || pk == "url") {
                        if (parse_json_string(json_text, i, pv)) {
                            if (pk == "title") parsed.active_poll.title = std::move(pv);
                            else if (pk == "subtitle") parsed.active_poll.subtitle = std::move(pv);
                            else if (pk == "url") parsed.active_poll.url = std::move(pv);
                        }
                    } else {
                        skip_json_value(json_text, i);
                    }
                    skip_ws(json_text, i);
                    if (i < json_text.size() && json_text[i] == ',') ++i;
                }
            } else {
                skip_json_value(json_text, i);
            }
            saw_known = true;
        } else if (key == "supporters") {
            parse_credit_array(json_text, i, CreditCategory::Supporters, parsed.supporters);
            saw_known = true;
        } else if (key == "testers") {
            parse_credit_array(json_text, i, CreditCategory::Testers, parsed.testers);
            saw_known = true;
        } else if (key == "feature_architects") {
            parse_credit_array(json_text, i, CreditCategory::FeatureArchitects, parsed.feature_architects);
            saw_known = true;
        } else if (key == "modders") {
            parse_credit_array(json_text, i, CreditCategory::Modders, parsed.modders);
            saw_known = true;
        } else if (key == "translators") {
            parse_credit_array(json_text, i, CreditCategory::Translators, parsed.translators);
            saw_known = true;
        } else if (key == "community_helpers") {
            parse_credit_array(json_text, i, CreditCategory::CommunityHelpers, parsed.community_helpers);
            saw_known = true;
        } else if (key == "special_thanks") {
            parse_credit_array(json_text, i, CreditCategory::SpecialThanks, parsed.special_thanks);
            saw_known = true;
        } else {
            skip_json_value(json_text, i);
        }
        skip_ws(json_text, i);
        if (i < json_text.size() && json_text[i] == ',') ++i;
    }
    return false;
}

CreditsRoster load_bundled_credits(const std::filesystem::path &root_dir) {
    CreditsRoster roster;
    roster.source_label = "bundled";
    const std::filesystem::path p = root_dir / "assets" / "credits.json";
    std::ifstream in(p, std::ios::binary);
    if (!in) return roster;
    std::ostringstream ss;
    ss << in.rdbuf();
    if (parse_credits_json(ss.str(), roster)) {
        roster.source_label = "bundled";
    }
    return roster;
}

std::vector<CreditEntry> sort_credit_entries(const std::vector<CreditEntry> &entries, CreditSort mode) {
    std::vector<CreditEntry> out = entries;
    if (mode == CreditSort::AlphaAZ) {
        std::stable_sort(out.begin(), out.end(), [](const CreditEntry &a, const CreditEntry &b) {
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    } else if (mode == CreditSort::Newest) {
        std::stable_sort(out.begin(), out.end(), [](const CreditEntry &a, const CreditEntry &b) {
            if (a.added != b.added) return a.added > b.added;
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    }
    return out;
}

std::string extract_github_handle(const std::string &url) {
    static constexpr const char *kP1 = "https://github.com/";
    static constexpr const char *kP2 = "http://github.com/";
    std::string rest;
    if (url.rfind(kP1, 0) == 0) rest = url.substr(std::char_traits<char>::length(kP1));
    else if (url.rfind(kP2, 0) == 0) rest = url.substr(std::char_traits<char>::length(kP2));
    else return {};
    // Trim trailing slash or query/fragment
    const std::size_t q = rest.find_first_of("?#");
    if (q != std::string::npos) rest.resize(q);
    while (!rest.empty() && rest.back() == '/') rest.pop_back();
    if (rest.empty() || rest.find('/') != std::string::npos) return {};
    for (char c : rest) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isalnum(uc) && c != '-' && c != '_') return {};
    }
    return rest;
}

std::string credit_avatar_download_url(const MergedCreditPerson &person) {
    if (person.avatar_url.rfind("https://", 0) == 0) {
        return person.avatar_url;
    }
    if (!person.github_handle.empty()) {
        return "https://github.com/" + person.github_handle + ".png?size=96";
    }
    return {};
}

std::string credit_avatar_cache_filename(const MergedCreditPerson &person) {
    if (person.avatar_url.rfind("https://", 0) == 0) {
        std::string safe_name;
        safe_name.reserve(std::min<std::size_t>(person.name.size(), 32));
        for (char c : person.name) {
            const unsigned char uc = static_cast<unsigned char>(c);
            if (std::isalnum(uc) || c == '-' || c == '_') {
                safe_name.push_back(static_cast<char>(std::tolower(uc)));
                if (safe_name.size() >= 32) break;
            }
        }
        if (safe_name.empty()) safe_name = "user";
        // FNV-1a 32-bit hash of avatar_url so updating the URL automatically refreshes the cache.
        std::uint32_t h = 2166136261u;
        for (unsigned char c : person.avatar_url) {
            h ^= c;
            h *= 16777619u;
        }
        static constexpr char kHex[] = "0123456789abcdef";
        char hex[9];
        for (int i = 7; i >= 0; --i) {
            hex[i] = kHex[h & 0xFu];
            h >>= 4;
        }
        hex[8] = '\0';
        return "custom_" + safe_name + "_" + std::string(hex) + ".img";
    }
    if (!person.github_handle.empty()) {
        return to_lower_ascii(person.github_handle) + ".png";
    }
    return {};
}

bool is_collective_credit_entry(const std::string &name) {
    const std::string low = to_lower_ascii(name);
    return low == "github stargazers" ||
           low == "shadow hearts community" ||
           low == "shadow hearts & koudelka community";
}

namespace {

bool is_merit_category(CreditCategory cat) noexcept {
    return cat == CreditCategory::Testers || cat == CreditCategory::FeatureArchitects ||
           cat == CreditCategory::Modders || cat == CreditCategory::Translators ||
           cat == CreditCategory::CommunityHelpers || cat == CreditCategory::SpecialThanks;
}

int merit_bit(CreditCategory cat) noexcept {
    switch (cat) {
    case CreditCategory::Testers: return 1 << 0;
    case CreditCategory::FeatureArchitects: return 1 << 1;
    case CreditCategory::Modders: return 1 << 2;
    case CreditCategory::Translators: return 1 << 3;
    case CreditCategory::CommunityHelpers: return 1 << 4;
    case CreditCategory::SpecialThanks: return 1 << 5;
    default: return 0;
    }
}

int count_bits6(int mask) noexcept {
    int n = 0;
    for (int i = 0; i < 6; ++i) if (mask & (1 << i)) ++n;
    return n;
}

std::vector<MergedCreditPerson> build_all_merged_people(const CreditsRoster &roster) {
    std::vector<MergedCreditPerson> people;
    std::vector<int> merit_masks;
    std::unordered_map<std::string, std::size_t> by_handle;

    auto ingest = [&](const std::vector<CreditEntry> &list, CreditCategory cat) {
        for (const auto &e : list) {
            if (is_collective_credit_entry(e.name)) continue;
            const std::string key = to_lower_ascii(e.name);
            if (key.empty()) continue;
            auto it = by_handle.find(key);
            if (it == by_handle.end()) {
                by_handle[key] = people.size();
                MergedCreditPerson p;
                p.name = e.name;
                p.url = e.url;
                p.github_handle = extract_github_handle(e.url);
                p.avatar_url = e.avatar_url;
                p.newest_added = e.added;
                people.push_back(std::move(p));
                merit_masks.push_back(0);
                it = by_handle.find(key);
            }
            const std::size_t idx = it->second;
            MergedCreditPerson &p = people[idx];
            if (p.url.empty() && !e.url.empty()) {
                p.url = e.url;
                p.github_handle = extract_github_handle(e.url);
            }
            if (p.avatar_url.empty() && !e.avatar_url.empty()) {
                p.avatar_url = e.avatar_url;
            }
            if (e.added > p.newest_added) p.newest_added = e.added;
            if (cat == CreditCategory::Supporters) p.is_supporter = true;
            if (e.stargazer) p.stargazer = true;
            int eff_tier = e.tier;
            if (cat == CreditCategory::Testers) {
                if (e.count >= 15) eff_tier = std::max(eff_tier, 4);
                else if (e.count >= 5) eff_tier = std::max(eff_tier, 3);
            } else if (cat == CreditCategory::CommunityHelpers) {
                if (e.count >= 15) eff_tier = std::max(eff_tier, 3);
                else if (e.count >= 5) eff_tier = std::max(eff_tier, 2);
            }
            if (cat != CreditCategory::Supporters) {
                if (eff_tier > p.highest_tier) p.highest_tier = eff_tier;
                p.total_contributions += std::max(1, e.count);
                merit_masks[idx] |= merit_bit(cat);
            }
            p.badges.push_back({cat, e.role, e.note, e.count, eff_tier, e.evidence});
        }
    };

    ingest(roster.supporters, CreditCategory::Supporters);
    ingest(roster.testers, CreditCategory::Testers);
    ingest(roster.feature_architects, CreditCategory::FeatureArchitects);
    ingest(roster.modders, CreditCategory::Modders);
    ingest(roster.translators, CreditCategory::Translators);
    ingest(roster.community_helpers, CreditCategory::CommunityHelpers);
    ingest(roster.special_thanks, CreditCategory::SpecialThanks);

    for (std::size_t i = 0; i < people.size(); ++i) {
        people[i].merit_category_count = count_bits6(merit_masks[i]);
        people[i].all_merit_categories = (people[i].merit_category_count == 6);
    }
    return people;
}

void apply_final_sort(std::vector<MergedCreditPerson> &people, CreditSort sort_mode) {
    if (sort_mode == CreditSort::AlphaAZ) {
        std::stable_sort(people.begin(), people.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    } else if (sort_mode == CreditSort::Newest) {
        std::stable_sort(people.begin(), people.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
            if (a.newest_added != b.newest_added) return a.newest_added > b.newest_added;
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    }
}

}  // namespace

std::vector<MergedCreditPerson> build_merged_credit_people(const CreditsRoster &roster,
                                                           CreditCategory filter,
                                                           CreditSort sort_mode) {
    if (filter != CreditCategory::All) {
        return build_category_credit_people(roster, filter, sort_mode);
    }
    auto people = build_all_merged_people(roster);
    std::stable_sort(people.begin(), people.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
        if (a.all_merit_categories != b.all_merit_categories) return a.all_merit_categories > b.all_merit_categories;
        if (a.total_medals() != b.total_medals()) return a.total_medals() > b.total_medals();
        if (a.total_contributions != b.total_contributions) return a.total_contributions > b.total_contributions;
        if (a.highest_tier != b.highest_tier) return a.highest_tier > b.highest_tier;
        return to_lower_ascii(a.name) < to_lower_ascii(b.name);
    });
    for (std::size_t i = 0; i < people.size() && i < 3; ++i) {
        if (people[i].merit_category_count > 0) people[i].rank = static_cast<int>(i) + 1;
    }
    apply_final_sort(people, sort_mode);
    return people;
}

std::vector<MergedCreditPerson> build_category_credit_people(const CreditsRoster &roster,
                                                             CreditCategory category,
                                                             CreditSort sort_mode) {
    auto all = build_all_merged_people(roster);
    std::vector<MergedCreditPerson> filtered;
    for (auto &p : all) {
        bool match = false;
        for (const auto &b : p.badges) {
            if (b.category == category) { match = true; break; }
        }
        if (match) filtered.push_back(std::move(p));
    }

    auto cat_score = [category](const MergedCreditPerson &p) -> std::pair<int, int> {
        int best_count = 0;
        int best_tier = 0;
        for (const auto &b : p.badges) {
            if (b.category == category) {
                best_count += std::max(1, b.count);
                if (b.tier > best_tier) best_tier = b.tier;
            }
        }
        return {best_count, best_tier};
    };

    if (is_merit_category(category)) {
        std::stable_sort(filtered.begin(), filtered.end(), [&](const MergedCreditPerson &a, const MergedCreditPerson &b) {
            const auto sa = cat_score(a);
            const auto sb = cat_score(b);
            if (sa.first != sb.first) return sa.first > sb.first;
            if (sa.second != sb.second) return sa.second > sb.second;
            if (a.total_medals() != b.total_medals()) return a.total_medals() > b.total_medals();
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
        for (std::size_t i = 0; i < filtered.size() && i < 3; ++i) {
            filtered[i].rank = static_cast<int>(i) + 1;
        }
    } else {
        // Supporters stay strictly unranked (alphabetical by default)
        std::stable_sort(filtered.begin(), filtered.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    }

    apply_final_sort(filtered, sort_mode);
    return filtered;
}

std::vector<MergedCreditPerson> build_multicategory_legends(const CreditsRoster &roster,
                                                            CreditSort sort_mode) {
    auto all = build_all_merged_people(roster);
    std::vector<MergedCreditPerson> legends;
    for (auto &p : all) {
        if (p.merit_category_count >= 2) legends.push_back(std::move(p));
    }
    std::stable_sort(legends.begin(), legends.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
        if (a.all_merit_categories != b.all_merit_categories) return a.all_merit_categories > b.all_merit_categories;
        if (a.merit_category_count != b.merit_category_count) return a.merit_category_count > b.merit_category_count;
        if (a.total_medals() != b.total_medals()) return a.total_medals() > b.total_medals();
        if (a.total_contributions != b.total_contributions) return a.total_contributions > b.total_contributions;
        return to_lower_ascii(a.name) < to_lower_ascii(b.name);
    });
    for (std::size_t i = 0; i < legends.size() && i < 3; ++i) {
        legends[i].rank = static_cast<int>(i) + 1;
    }
    apply_final_sort(legends, sort_mode);
    return legends;
}

bool fetch_github_credits(const std::string &channel, CreditsRoster &out_roster) {
#ifdef _WIN32
    using FnUrlDownloadToFileW = HRESULT(WINAPI *)(void *, LPCWSTR, LPCWSTR, DWORD, void *);
    HMODULE mod = LoadLibraryW(L"urlmon.dll");
    if (!mod) return false;
    auto fn = reinterpret_cast<FnUrlDownloadToFileW>(GetProcAddress(mod, "URLDownloadToFileW"));
    if (!fn) {
        FreeLibrary(mod);
        return false;
    }
    // Read the credits from the branch this install updates from, so dev channels
    // (NfgOdin, NfgAnarchy) see their own entries instead of main's.
    const std::string chan = nocturne::build_stamp::canonical_channel(channel);
    const std::wstring branch(chan.begin(), chan.end());
    const std::wstring url =
        L"https://raw.githubusercontent.com/NfgOdin/Shadow-Hearts-Nocturne/" + branch + L"/assets/credits.json";
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path(ec) / L"nocturne_credits_live.json";
    const HRESULT hr = fn(nullptr, url.c_str(), tmp.wstring().c_str(), 0, nullptr);
    FreeLibrary(mod);
    if (FAILED(hr)) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    std::ifstream in(tmp, std::ios::binary);
    std::ostringstream ss;
    if (in) ss << in.rdbuf();
    in.close();
    std::filesystem::remove(tmp, ec);
    CreditsRoster fetched;
    if (!parse_credits_json(ss.str(), fetched)) return false;
    fetched.source_label = "github";
    out_roster = std::move(fetched);
    return true;
#else
    (void)channel;
    (void)out_roster;
    return false;
#endif
}

#ifdef _WIN32

void LauncherApp::start_credits_avatar_fetch() {
    if (credits_avatars_fetching_.load(std::memory_order_acquire)) return;
    struct AvatarJob {
        std::string filename;
        std::string url;
    };
    std::vector<AvatarJob> jobs;
    std::unordered_map<std::string, bool> seen_files;
    auto all = build_merged_credit_people(credits_roster_, CreditCategory::All, CreditSort::AlphaAZ);
    // Always fetch pinned Creators' GitHub face avatars too
    for (const char *creator_handle : {"NfgOdin", "NfgAnarchy"}) {
        MergedCreditPerson cp{};
        cp.name = creator_handle;
        cp.github_handle = creator_handle;
        cp.url = std::string("https://github.com/") + creator_handle;
        all.push_back(std::move(cp));
    }
    const std::filesystem::path av_dir = state_.paths.root_dir / "cache" / "avatars";
    for (const auto &p : all) {
        const std::string fname = credit_avatar_cache_filename(p);
        const std::string dl_url = credit_avatar_download_url(p);
        if (fname.empty() || dl_url.empty()) continue;
        if (seen_files[fname]) continue;
        seen_files[fname] = true;
        std::error_code ec;
        const std::filesystem::path dst = av_dir / fname;
        if (!std::filesystem::exists(dst, ec) || std::filesystem::file_size(dst, ec) < 64) {
            jobs.push_back({fname, dl_url});
        }
    }
    if (jobs.empty()) return;

    credits_avatars_fetching_.store(true, std::memory_order_release);
    if (credits_avatar_thread_.joinable()) credits_avatar_thread_.join();
    HWND notify_hwnd = hwnd_;
    credits_avatar_thread_ = std::thread([this, jobs = std::move(jobs), av_dir, notify_hwnd]() {
        using FnUrlDownloadToFileW = HRESULT(WINAPI *)(void *, LPCWSTR, LPCWSTR, DWORD, void *);
        HMODULE mod = LoadLibraryW(L"urlmon.dll");
        if (!mod) {
            credits_avatars_fetching_.store(false, std::memory_order_release);
            return;
        }
        auto fn = reinterpret_cast<FnUrlDownloadToFileW>(GetProcAddress(mod, "URLDownloadToFileW"));
        if (!fn) {
            FreeLibrary(mod);
            credits_avatars_fetching_.store(false, std::memory_order_release);
            return;
        }
        std::error_code ec;
        std::filesystem::create_directories(av_dir, ec);
        bool any_ok = false;
        for (const auto &job : jobs) {
            if (credits_avatars_stop_.load(std::memory_order_acquire)) break;
            const std::filesystem::path dst = av_dir / job.filename;
            const std::filesystem::path tmp = av_dir / (job.filename + ".tmp");
            const std::wstring wurl = utf8_to_wide(job.url);
            const HRESULT hr = fn(nullptr, wurl.c_str(), tmp.wstring().c_str(), 0, nullptr);
            if (SUCCEEDED(hr) && std::filesystem::exists(tmp, ec) && std::filesystem::file_size(tmp, ec) >= 64) {
                std::filesystem::rename(tmp, dst, ec);
                if (ec) {
                    std::filesystem::copy_file(tmp, dst, std::filesystem::copy_options::overwrite_existing, ec);
                    std::filesystem::remove(tmp, ec);
                }
                any_ok = true;
            } else {
                std::filesystem::remove(tmp, ec);
            }
        }
        FreeLibrary(mod);
        credits_avatars_fetching_.store(false, std::memory_order_release);
        if (any_ok && notify_hwnd && IsWindow(notify_hwnd)) {
            InvalidateRect(notify_hwnd, nullptr, FALSE);
        }
    });
}

void LauncherApp::ensure_credits_loaded(bool force_github_refresh) {
    if (!credits_loaded_) {
        credits_roster_ = load_bundled_credits(state_.paths.root_dir);
        credits_loaded_ = true;
    }
    if ((force_github_refresh || !credits_remote_attempted_) && !credits_fetching_.load(std::memory_order_acquire)) {
        credits_remote_attempted_ = true;
        credits_fetching_.store(true, std::memory_order_release);
        const std::string chan = global_cfg_.update_channel;
        if (credits_fetch_thread_.joinable()) credits_fetch_thread_.join();
        credits_fetch_thread_ = std::thread([this, chan]() {
            CreditsRoster live;
            const bool ok = fetch_github_credits(chan, live);
            {
                std::lock_guard<std::mutex> lk(credits_mtx_);
                if (ok) {
                    credits_pending_roster_ = std::move(live);
                    credits_has_pending_ = true;
                }
            }
            credits_fetching_.store(false, std::memory_order_release);
        });
    }
    bool roster_updated = false;
    {
        std::lock_guard<std::mutex> lk(credits_mtx_);
        if (credits_has_pending_) {
            credits_roster_ = std::move(credits_pending_roster_);
            credits_has_pending_ = false;
            roster_updated = true;
        }
    }
    if (!credits_avatars_started_ || roster_updated) {
        credits_avatars_started_ = true;
        start_credits_avatar_fetch();
    }
}

namespace {

D2D1_COLOR_F credit_category_color(CreditCategory cat) {
    switch (cat) {
    case CreditCategory::Supporters: return col_rgba(226, 92, 118);
    case CreditCategory::Testers: return col_rgba(236, 190, 82);
    case CreditCategory::FeatureArchitects: return col_rgba(78, 206, 245);
    case CreditCategory::Modders: return col_rgba(164, 134, 244);
    case CreditCategory::Translators: return col_rgba(88, 202, 180);
    case CreditCategory::CommunityHelpers: return col_rgba(244, 146, 72);
    default: return col_rgba(166, 188, 218);
    }
}

const char *credit_badge_glyph(const MergedCreditBadge &b) {
    switch (b.category) {
    case CreditCategory::Supporters: return "♥";
    case CreditCategory::Testers:
        return (b.tier >= 4 || b.count >= 15) ? "★" : ((b.tier >= 3 || b.count >= 5) ? "⚔" : "◈");
    case CreditCategory::FeatureArchitects: return "💡";
    case CreditCategory::Modders: return "⚙";
    case CreditCategory::Translators: return "✦";
    case CreditCategory::CommunityHelpers: return "✧";
    default: return "❖";
    }
}

D2D1_COLOR_F podium_border_color(int rank, D2D1_COLOR_F fallback) {
    switch (rank) {
    case 1: return col_rgba(250, 208, 72);   // #1 Gold
    case 2: return col_rgba(206, 218, 232);  // #2 Silver
    case 3: return col_rgba(214, 134, 78);   // #3 Copper
    default: return fallback;
    }
}

std::string make_initials(const std::string &name) {
    std::string out;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
            if (out.size() >= 2) break;
        }
    }
    return out.empty() ? "?" : out;
}

}  // namespace

void LauncherApp::render_credits_view(ID2D1RenderTarget *rt, D2D1_RECT_F view, const Palette &pal) {
    ensure_credits_loaded(false);

    const float x0 = view.left;
    const float x1 = view.right;
    const float w = x1 - x0;

    // Helper: draw bespoke procedural gothic crest medallion
    auto draw_crest_medallion = [&](D2D1_RECT_F r, D2D1_COLOR_F accent, const char *glyph, bool double_ring) {
        const float cx = (r.left + r.right) * 0.5f;
        const float cy = (r.top + r.bottom) * 0.5f;
        const float rad = std::min(r.right - r.left, r.bottom - r.top) * 0.46f;
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(accent, 0.20f))) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), bg);
        }
        if (ID2D1SolidColorBrush *ring = solid_brush(rt, with_a(accent, 0.88f))) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), ring, 1.4f);
            if (double_ring) {
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad * 0.78f, rad * 0.78f), ring, 0.9f);
            }
        }
        draw_text(rt, glyph, fmt_card_title_, r, accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    };

    // Helper: draw circular avatar (custom avatar_url, GitHub avatar, or styled gothic monogram fallback)
    auto draw_circular_avatar = [&](D2D1_POINT_2F center, float radius, const MergedCreditPerson &p, D2D1_COLOR_F ring_col) {
        bool drew_bmp = false;
        const std::string av_fname = credit_avatar_cache_filename(p);
        if (!av_fname.empty()) {
            const std::filesystem::path av_path = state_.paths.root_dir / "cache" / "avatars" / av_fname;
            std::error_code ec;
            if (std::filesystem::exists(av_path, ec)) {
                if (ID2D1Bitmap *bmp = load_bitmap_cached(rt, av_path, 96, 96)) {
                    const D2D1_SIZE_F bsz = bmp->GetSize();
                    if (bsz.width > 1.0f && bsz.height > 1.0f) {
                        ID2D1BitmapBrush *bb = nullptr;
                        if (SUCCEEDED(rt->CreateBitmapBrush(bmp, &bb)) && bb) {
                            const float diam = radius * 2.0f;
                            const float sx = diam / bsz.width;
                            const float sy = diam / bsz.height;
                            const float sc = std::max(sx, sy);
                            const float ox = center.x - (bsz.width * sc) * 0.5f;
                            const float oy = center.y - (bsz.height * sc) * 0.5f;
                            bb->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));
                            rt->FillEllipse(D2D1::Ellipse(center, radius, radius), bb);
                            bb->Release();
                            drew_bmp = true;
                        }
                    }
                }
            }
        }
        if (!drew_bmp) {
            if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(ring_col, 0.18f))) {
                rt->FillEllipse(D2D1::Ellipse(center, radius, radius), bg);
            }
            const D2D1_RECT_F mr{center.x - radius, center.y - radius, center.x + radius, center.y + radius};
            draw_text(rt, make_initials(p.name), fmt_card_title_, mr, ring_col,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (ID2D1SolidColorBrush *ring = solid_brush(rt, with_a(ring_col, p.rank > 0 ? 0.96f : 0.72f))) {
            rt->DrawEllipse(D2D1::Ellipse(center, radius, radius), ring, p.rank > 0 ? 2.0f : 1.3f);
            if (p.all_merit_categories) {
                rt->DrawEllipse(D2D1::Ellipse(center, radius + 3.0f, radius + 3.0f), ring, 1.0f);
            }
        }
    };

    // 1. Controls Bar: Live status + Request Credit + Rules/How to Join + Sort + Refresh
    float cy = view.top;
    const D2D1_RECT_F r_ref{x1 - 96.0f, cy, x1, cy + 28.0f};
    const D2D1_RECT_F r_sort{r_ref.left - 122.0f, cy, r_ref.left - 6.0f, cy + 28.0f};
    const D2D1_RECT_F r_rules{r_sort.left - 196.0f, cy, r_sort.left - 6.0f, cy + 28.0f};
    const D2D1_RECT_F r_pet{r_rules.left - 156.0f, cy, r_rules.left - 6.0f, cy + 28.0f};

    const std::string src_note = credits_fetching_.load(std::memory_order_acquire)
        ? nocturne::i18n::tr("launcher.credits.syncing", "Syncing latest community roster from GitHub...")
        : ((credits_roster_.source_label == "github")
               ? nocturne::i18n::tr("launcher.credits.source_live", "Live roster synced from GitHub")
               : nocturne::i18n::tr("launcher.credits.source_bundled", "Bundled roster (offline-safe)"));
    draw_text(rt, src_note, fmt_small_, D2D1::RectF(x0 + 2.0f, cy + 5.0f, r_pet.left - 8.0f, cy + 24.0f), pal.text_dim);

    draw_button(rt, "cred_petition_btn", r_pet,
                nocturne::i18n::tr("launcher.credits.petition_btn", "✎ Request Credit ↗"),
                with_a(col_rgba(88, 202, 180), 0.16f), col_rgba(88, 202, 180), col_rgba(246, 252, 248), false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    ShellExecuteW(hwnd_, L"open",
                                  L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues/new?template=credit_request.yml",
                                  nullptr, nullptr, SW_SHOWNORMAL);
                });
    register_tooltip(r_pet, nocturne::i18n::tr("launcher.tooltip.credits_petition",
        "Missing a credit, earned an upgrade, helped on Reddit, or want to rename/remove your entry? Submit a 1-click Credit Request on GitHub."));

    draw_button(rt, "cred_rules_btn", r_rules,
                nocturne::i18n::tr("launcher.credits.rules_btn", "★ How to Get Listed & Rules"),
                with_a(pal.accent, 0.18f), pal.border_hi, col_rgba(255, 248, 224), false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    credits_rules_open_ = true;
                });
    register_tooltip(r_rules, nocturne::i18n::tr("launcher.tooltip.credits_rules",
        "View exact qualification rules, badges, Reddit & GitHub paths, multi-section eligibility, and fair-play terms."));

    const std::string sort_lbl =
        (credits_sort_ == CreditSort::AlphaAZ)
            ? nocturne::i18n::tr("launcher.credits.sort_az", "Sort: A–Z")
            : ((credits_sort_ == CreditSort::Newest)
                   ? nocturne::i18n::tr("launcher.credits.sort_newest", "Sort: Newest")
                   : nocturne::i18n::tr("launcher.credits.sort_featured", "Sort: Ranked"));
    draw_button(rt, "cred_sort_btn", r_sort, sort_lbl, pal.card_bg, pal.border, pal.accent, false, [this]() {
        audio_.play(SoundCue::TabSwitch);
        credits_sort_ = static_cast<CreditSort>((static_cast<int>(credits_sort_) + 1) % 3);
        credits_scroll_ = 0.0f;
    });
    register_tooltip(r_sort, nocturne::i18n::tr("launcher.tooltip.credits_sort",
        "Cycle sort order within each section: Ranked Podium, Alphabetical (A–Z), or Newest First."));

    draw_button(rt, "cred_refresh_btn", r_ref,
                credits_fetching_.load(std::memory_order_acquire)
                    ? nocturne::i18n::tr("launcher.credits.refreshing", "Syncing...")
                    : nocturne::i18n::tr("launcher.credits.refresh", "↻ Refresh"),
                pal.card_bg, pal.border, pal.text, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    ensure_credits_loaded(true);
                    show_toast(nocturne::i18n::tr("launcher.credits.syncing", "Syncing latest community roster from GitHub..."));
                });
    register_tooltip(r_ref, nocturne::i18n::tr("launcher.tooltip.credits_refresh",
        "Fetch the latest official Credits & Notable Mentions roster from GitHub."));
    cy += 34.0f;

    // Row B: 7 Section Index / Filter Pills (counts exclude the 2 pinned collective bottom cards)
    auto non_collective_count = [](const std::vector<CreditEntry> &list) -> std::size_t {
        std::size_t n = 0;
        for (const auto &e : list) if (!is_collective_credit_entry(e.name)) ++n;
        return n;
    };
    const std::size_t n_sup = non_collective_count(credits_roster_.supporters);
    const std::size_t n_tst = non_collective_count(credits_roster_.testers);
    const std::size_t n_fea = non_collective_count(credits_roster_.feature_architects);
    const std::size_t n_mod = non_collective_count(credits_roster_.modders);
    const std::size_t n_trn = non_collective_count(credits_roster_.translators);
    const std::size_t n_com = non_collective_count(credits_roster_.community_helpers);
    const std::size_t n_thx = non_collective_count(credits_roster_.special_thanks);
    const std::size_t n_all = build_merged_credit_people(credits_roster_, CreditCategory::All, CreditSort::AlphaAZ).size();

    struct CatTab {
        CreditCategory cat;
        const char *id;
        std::string label;
        std::size_t count;
    };
    const CatTab cats[8] = {
        {CreditCategory::All, "cred_cat_all",
         nocturne::i18n::tr("launcher.credits.cat_all", "All"), n_all},
        {CreditCategory::Testers, "cred_cat_tst",
         nocturne::i18n::tr("launcher.credits.cat_testers", "Testers & Bug Hunters"), n_tst},
        {CreditCategory::FeatureArchitects, "cred_cat_fea",
         nocturne::i18n::tr("launcher.credits.cat_features", "Feature & Idea Architects"), n_fea},
        {CreditCategory::Modders, "cred_cat_mod",
         nocturne::i18n::tr("launcher.credits.cat_modders", "Mod & Pack Makers"), n_mod},
        {CreditCategory::Translators, "cred_cat_trn",
         nocturne::i18n::tr("launcher.credits.cat_translators", "Translators & Artists"), n_trn},
        {CreditCategory::CommunityHelpers, "cred_cat_com",
         nocturne::i18n::tr("launcher.credits.cat_community", "Reddit & Community"), n_com},
        {CreditCategory::SpecialThanks, "cred_cat_thx",
         nocturne::i18n::tr("launcher.credits.cat_thanks", "Special Thanks"), n_thx},
        {CreditCategory::Supporters, "cred_cat_sup",
         nocturne::i18n::tr("launcher.credits.cat_supporters", "Supporters"), n_sup},
    };

    float px = x0;
    const float pill_h = 25.0f;
    for (int i = 0; i < 8; ++i) {
        const std::string lbl = cats[i].label + " (" + std::to_string(cats[i].count) + ")";
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 7.0f + 20.0f, 68.0f, 198.0f);
        if (px + pw > x1 && px > x0) {
            px = x0;
            cy += pill_h + 5.0f;
        }
        const bool act = (credits_filter_ == cats[i].cat);
        const D2D1_RECT_F pr{px, cy, px + pw, cy + pill_h};
        const CreditCategory cval = cats[i].cat;
        draw_button(rt, cats[i].id, pr, lbl,
                    act ? with_a(pal.accent_crimson, 0.72f) : pal.card_bg,
                    act ? pal.border_hi : pal.border,
                    act ? col_rgba(255, 248, 232) : pal.text_dim, false, [this, cval]() {
                        audio_.play(SoundCue::TabSwitch);
                        credits_filter_ = cval;
                        credits_scroll_ = 0.0f;
                    });
        register_tooltip(pr, nocturne::i18n::tr_fmt("launcher.tooltip.credits_filter",
            "Filter Credits & Notable Mentions to: {0}", {cats[i].label}));
        px += pw + 7.0f;
    }
    cy += pill_h + 10.0f;

    // 2. PINNED TOP: HARDCODED UNMOVABLE CREATORS HONOR CARD (Locked above scroll viewport!)
    credit_tile_hits_.clear();
    {
        const D2D1_RECT_F cr{x0, cy, x1, cy + 70.0f};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 10.0f, 10.0f);
        fill_hgrad_rounded(rt, crr, with_a(pal.accent_crimson, 0.38f), with_a(pal.accent, 0.16f));
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, pal.border_hi)) {
            rt->DrawRoundedRectangle(crr, bd, 1.6f);
        }
        // Creator GitHub face avatars: NfgOdin & NfgAnarchy
        MergedCreditPerson p_odin{};
        p_odin.name = "NfgOdin";
        p_odin.github_handle = "NfgOdin";
        p_odin.url = "https://github.com/NfgOdin";
        MergedCreditPerson p_anarchy{};
        p_anarchy.name = "NfgAnarchy";
        p_anarchy.github_handle = "NfgAnarchy";
        p_anarchy.url = "https://github.com/NfgAnarchy";

        const D2D1_POINT_2F c_odin{cr.left + 34.0f, cr.top + 35.0f};
        const D2D1_POINT_2F c_anarchy{cr.left + 84.0f, cr.top + 35.0f};
        draw_circular_avatar(c_odin, 22.0f, p_odin, pal.accent);
        draw_circular_avatar(c_anarchy, 22.0f, p_anarchy, col_rgba(220, 128, 138));

        const D2D1_RECT_F r_odin{c_odin.x - 23.0f, c_odin.y - 23.0f, c_odin.x + 23.0f, c_odin.y + 23.0f};
        const D2D1_RECT_F r_anarchy{c_anarchy.x - 23.0f, c_anarchy.y - 23.0f, c_anarchy.x + 23.0f, c_anarchy.y + 23.0f};
        push_hit({"cred_creator_odin", r_odin, [this]() {
            audio_.play(SoundCue::TabSwitch);
            ShellExecuteW(hwnd_, L"open", L"https://github.com/NfgOdin", nullptr, nullptr, SW_SHOWNORMAL);
        }, nullptr, false});
        register_tooltip(r_odin, "NfgOdin: " + nocturne::i18n::tr("launcher.credits.creator_tip", "Co-Creator & Lead Engineer (Click to open GitHub profile)"));
        push_hit({"cred_creator_anarchy", r_anarchy, [this]() {
            audio_.play(SoundCue::TabSwitch);
            ShellExecuteW(hwnd_, L"open", L"https://github.com/NfgAnarchy", nullptr, nullptr, SW_SHOWNORMAL);
        }, nullptr, false});
        register_tooltip(r_anarchy, "NfgAnarchy: " + nocturne::i18n::tr("launcher.credits.creator_tip", "Co-Creator & Lead Engineer (Click to open GitHub profile)"));

        draw_text(rt, "The NfgBro's — NfgOdin & NfgAnarchy", fmt_card_title_,
                  D2D1::RectF(cr.left + 118.0f, cr.top + 7.0f, cr.right - 14.0f, cr.top + 28.0f),
                  col_rgba(255, 250, 236));
        draw_text(rt, nocturne::i18n::tr("launcher.credits.creators_role", "Creators & Lead Engineers  •  Shadow Hearts: Nocturne"),
                  fmt_body_, D2D1::RectF(cr.left + 118.0f, cr.top + 28.0f, cr.right - 14.0f, cr.top + 45.0f), pal.accent);
        draw_text(rt, nocturne::i18n::tr("launcher.credits.creators_note",
                  "Native C++20 static recompilation, PS1/PS2 runtimes, Gothic Launcher, Director's Cut Upgrader, Co-op & Mod Engine."),
                  fmt_small_, D2D1::RectF(cr.left + 118.0f, cr.top + 46.0f, cr.right - 14.0f, cr.bottom - 5.0f), pal.text_dim);
        cy += 78.0f;
    }

    // 3. Reserve space for PINNED BOTTOM side-by-side collective cards (Stargazers left | Community right)
    const float footer_h = 64.0f;
    const float footer_top = view.bottom - footer_h;

    // 4. SCROLLABLE CENTER VIEWPORT (Only contributor cards scroll!)
    const D2D1_RECT_F scroll_view{x0, cy, x1, std::max(cy + 40.0f, footer_top - 8.0f)};
    const float view_h = std::max(40.0f, scroll_view.bottom - scroll_view.top);
    rt->PushAxisAlignedClip(scroll_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = scroll_view;

    float y = scroll_view.top - credits_scroll_;
    const float content_top = y;
    int tile_uid = 0;

    auto render_section_grid = [&](const std::string &heading, D2D1_COLOR_F accent_col,
                                   const std::vector<MergedCreditPerson> &people) {
        if (people.empty()) return;
        // Section header bar
        if (y + 22.0f >= scroll_view.top - 12.0f && y <= scroll_view.bottom + 12.0f) {
            draw_text(rt, heading, fmt_pill_, D2D1::RectF(x0 + 2.0f, y, x1, y + 18.0f), accent_col);
            if (ID2D1SolidColorBrush *ln = solid_brush(rt, with_a(accent_col, 0.28f))) {
                rt->DrawLine(D2D1::Point2F(x0, y + 19.0f), D2D1::Point2F(x1, y + 19.0f), ln, 1.0f);
            }
        }
        y += 25.0f;

        // Compact face-only avatar tiles (names & full medals appear on hover; right-click opens Proof & Quotes)
        const float gap_x = 10.0f;
        const float gap_y = 10.0f;
        const float target_tile = 74.0f;
        const int cols = std::max(4, static_cast<int>((w + gap_x) / (target_tile + gap_x)));
        const float tile_w = std::min(88.0f, (w - gap_x * static_cast<float>(cols - 1)) / static_cast<float>(cols));
        const float tile_h = 72.0f;

        for (std::size_t idx = 0; idx < people.size(); ++idx) {
            const auto &p = people[idx];
            const int col = static_cast<int>(idx) % cols;
            const int row = static_cast<int>(idx) / cols;
            const float tx = x0 + static_cast<float>(col) * (tile_w + gap_x);
            const float ty = y + static_cast<float>(row) * (tile_h + gap_y);
            const D2D1_RECT_F tr{tx, ty, tx + tile_w, ty + tile_h};
            const int uid = tile_uid++;

            if (tr.bottom >= scroll_view.top - 12.0f && tr.top <= scroll_view.bottom + 12.0f) {
                const std::string tid = "cred_tile_" + std::to_string(uid);
                const bool hov = (hovered_id_ == tid || (gamepad_nav_active_ && focused_id_ == tid));
                const bool has_url = is_safe_http_url(p.url);
                const D2D1_COLOR_F border_col = p.all_merit_categories
                    ? col_rgba(220, 174, 255)
                    : podium_border_color(p.rank, with_a(accent_col, 0.50f));
                const float border_w = (p.rank > 0 || p.all_merit_categories) ? (hov ? 2.4f : 1.9f) : (hov ? 1.6f : 1.0f);
                const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 10.0f, 10.0f);

                const float bg_alpha = (p.rank == 1) ? (hov ? 0.30f : 0.16f)
                                     : (p.rank > 0) ? (hov ? 0.24f : 0.12f)
                                     : (hov ? 0.22f : 0.09f);
                fill_hgrad_rounded(rt, trr, with_a(border_col, bg_alpha), pal.card_bg);
                if (ID2D1SolidColorBrush *bd = solid_brush(rt, hov ? pal.border_hi : border_col)) {
                    rt->DrawRoundedRectangle(trr, bd, border_w);
                }

                // Centered Circular GitHub Avatar (face-only card — name shown on hover)
                const D2D1_POINT_2F av_c{(tr.left + tr.right) * 0.5f, (tr.top + tr.bottom) * 0.5f};
                draw_circular_avatar(av_c, 24.0f, p, border_col);

                // Compact top-right metallic podium tag (#1 / #2 / #3)
                if (p.rank >= 1 && p.rank <= 3) {
                    const char *rtxt = (p.rank == 1) ? "#1" : ((p.rank == 2) ? "#2" : "#3");
                    const D2D1_RECT_F rp{tr.right - 26.0f, tr.top + 3.0f, tr.right - 3.0f, tr.top + 17.0f};
                    if (ID2D1SolidColorBrush *pbg = solid_brush(rt, col_rgba(12, 10, 20, 0.86f))) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(rp, 4.0f, 4.0f), pbg);
                    }
                    if (ID2D1SolidColorBrush *pbd = solid_brush(rt, with_a(border_col, 0.78f))) {
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(rp, 4.0f, 4.0f), pbd, 0.9f);
                    }
                    draw_text(rt, rtxt, fmt_pill_, rp, border_col,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
                if (p.all_merit_categories) {
                    const D2D1_RECT_F sp{tr.left + 3.0f, tr.top + 2.0f, tr.left + 20.0f, tr.top + 18.0f};
                    draw_text(rt, "♛", fmt_small_, sp, col_rgba(250, 212, 92),
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }

                // Click opens profile URL; Right-click opens Proof & Quotes modal (clipped to scroll_view)
                const D2D1_RECT_F clipped_tr{
                    std::max(tr.left, scroll_view.left),
                    std::max(tr.top, scroll_view.top),
                    std::min(tr.right, scroll_view.right),
                    std::min(tr.bottom, scroll_view.bottom),
                };
                if (clipped_tr.right > clipped_tr.left && clipped_tr.bottom > clipped_tr.top) {
                    credit_tile_hits_.push_back({clipped_tr, p});
                }
                if (has_url) {
                    const std::wstring wurl = utf8_to_wide(p.url);
                    push_hit({tid, tr, [this, wurl]() {
                        audio_.play(SoundCue::TabSwitch);
                        ShellExecuteW(hwnd_, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    }, nullptr, false});
                } else {
                    push_hit({tid, tr, []() {}, nullptr, false});
                }

                // Custom Visual Medal Hover Card (when mouse is inside both card & scroll viewport!)
                if (mouse_pt_.x >= tr.left && mouse_pt_.x <= tr.right &&
                    mouse_pt_.y >= tr.top && mouse_pt_.y <= tr.bottom &&
                    mouse_pt_.x >= scroll_view.left && mouse_pt_.x <= scroll_view.right &&
                    mouse_pt_.y >= scroll_view.top && mouse_pt_.y <= scroll_view.bottom) {
                    hover_credit_active_ = true;
                    hover_credit_person_ = p;
                }
            }
        }
        const int total_rows = (static_cast<int>(people.size()) + cols - 1) / cols;
        y += static_cast<float>(total_rows) * (tile_h + gap_y) + 10.0f;
    };

    bool drew_any_section = false;
    if (credits_filter_ == CreditCategory::All) {
        const auto legends = build_multicategory_legends(credits_roster_, credits_sort_);
        if (!legends.empty()) {
            render_section_grid(
                nocturne::i18n::tr("launcher.credits.sec_legends", "♛ MULTI-CATEGORY LEGENDS  •  ALL-ROUNDERS (2+ CATEGORIES)"),
                col_rgba(244, 202, 86), legends);
            drew_any_section = true;
        }
        struct SecDef {
            CreditCategory cat;
            const char *key;
            const char *fallback;
        };
        const SecDef secs[7] = {
            {CreditCategory::Testers, "launcher.credits.sec_testers", "◈ TESTERS & BUG HUNTERS"},
            {CreditCategory::FeatureArchitects, "launcher.credits.sec_features", "💡 FEATURE & IDEA ARCHITECTS"},
            {CreditCategory::Modders, "launcher.credits.sec_modders", "⚙ MOD & HD PACK MAKERS"},
            {CreditCategory::Translators, "launcher.credits.sec_translators", "✦ TRANSLATORS & ARTISTS"},
            {CreditCategory::CommunityHelpers, "launcher.credits.sec_community", "✧ REDDIT & COMMUNITY HELPERS"},
            {CreditCategory::SpecialThanks, "launcher.credits.sec_thanks", "❖ CODE & SPECIAL THANKS"},
            {CreditCategory::Supporters, "launcher.credits.sec_supporters", "♥ SUPPORTERS (VOLUNTARY OPT-IN • UNRANKED)"},
        };
        for (const auto &s : secs) {
            const auto grp = build_category_credit_people(credits_roster_, s.cat, credits_sort_);
            if (!grp.empty()) {
                render_section_grid(nocturne::i18n::tr(s.key, s.fallback), credit_category_color(s.cat), grp);
                drew_any_section = true;
            }
        }
    } else {
        const auto grp = build_category_credit_people(credits_roster_, credits_filter_, credits_sort_);
        if (!grp.empty()) {
            std::string hdr = nocturne::i18n::tr("launcher.credits.cat_all", "All");
            for (const auto &c : cats) {
                if (c.cat == credits_filter_) { hdr = c.label; break; }
            }
            render_section_grid(hdr, credit_category_color(credits_filter_), grp);
            drew_any_section = true;
        }
    }

    if (!drew_any_section) {
        draw_text(rt, nocturne::i18n::tr("launcher.credits.empty_section",
                  "No entries in this category yet — contributors, verified testers, and opt-in supporters appear here as the community grows!"),
                  fmt_body_, D2D1::RectF(x0 + 6.0f, y + 6.0f, x1 - 6.0f, y + 48.0f), pal.text_dim);
        y += 54.0f;
    }

    const float total_h = y - content_top;
    credits_max_scroll_ = std::max(0.0f, total_h - view_h);
    credits_scroll_ = std::clamp(credits_scroll_, 0.0f, credits_max_scroll_);

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // 5. PINNED BOTTOM SIDE-BY-SIDE CARDS: GitHub Stargazers (Left) | Shadow Hearts Community (Right)
    {
        std::string star_sub = nocturne::i18n::tr("launcher.credits.stargazers_sub",
            "Everyone who starred Shadow Hearts: Nocturne on GitHub — click to add your star!");
        std::string comm_sub = nocturne::i18n::tr("launcher.credits.community_sub",
            "r/ShadowHeartsNocturne & dedicated fans keeping Shadow Hearts & Koudelka alive!");
        for (const auto &e : credits_roster_.special_thanks) {
            const std::string low = to_lower_ascii(e.name);
            if (low == "github stargazers" && !e.note.empty()) star_sub = e.note;
            else if ((low == "shadow hearts community" || low == "shadow hearts & koudelka community") && !e.note.empty()) comm_sub = e.note;
        }

        const float gap_f = 10.0f;
        const float half_w = (w - gap_f) * 0.5f;
        const D2D1_RECT_F r_star{x0, footer_top, x0 + half_w, view.bottom};
        const D2D1_RECT_F r_comm{x0 + half_w + gap_f, footer_top, x1, view.bottom};

        // Left: GitHub Stargazers
        {
            const bool hov = (hovered_id_ == "cred_pin_stargazers");
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r_star, 9.0f, 9.0f);
            fill_hgrad_rounded(rt, rr, with_a(col_rgba(248, 206, 76), hov ? 0.26f : 0.15f), pal.card_bg);
            if (ID2D1SolidColorBrush *bd = solid_brush(rt, hov ? pal.border_hi : with_a(col_rgba(248, 206, 76), 0.65f))) {
                rt->DrawRoundedRectangle(rr, bd, 1.3f);
            }
            draw_crest_medallion(D2D1::RectF(r_star.left + 10.0f, r_star.top + 11.0f, r_star.left + 52.0f, r_star.top + 53.0f),
                                 col_rgba(248, 206, 76), "★", true);
            draw_text(rt, nocturne::i18n::tr("launcher.credits.stargazers_title", "GitHub Stargazers ↗"),
                      fmt_card_title_, D2D1::RectF(r_star.left + 60.0f, r_star.top + 8.0f, r_star.right - 10.0f, r_star.top + 28.0f),
                      col_rgba(255, 248, 224));
            draw_text(rt, star_sub, fmt_small_,
                      D2D1::RectF(r_star.left + 60.0f, r_star.top + 28.0f, r_star.right - 10.0f, r_star.bottom - 6.0f),
                      pal.text_dim);
            hits_.push_back({"cred_pin_stargazers", r_star, [this]() {
                audio_.play(SoundCue::TabSwitch);
                ShellExecuteW(hwnd_, L"open",
                              L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/stargazers",
                              nullptr, nullptr, SW_SHOWNORMAL);
            }, nullptr, false});
            register_tooltip(r_star, nocturne::i18n::tr("launcher.tooltip.credits_stargazers",
                "View all GitHub Stargazers and star the repo to earn the ★ Stargazer badge on your contributor profile!"));
        }

        // Right: Shadow Hearts Community
        {
            const bool hov = (hovered_id_ == "cred_pin_community");
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r_comm, 9.0f, 9.0f);
            fill_hgrad_rounded(rt, rr, with_a(col_rgba(244, 146, 72), hov ? 0.26f : 0.15f), pal.card_bg);
            if (ID2D1SolidColorBrush *bd = solid_brush(rt, hov ? pal.border_hi : with_a(col_rgba(244, 146, 72), 0.65f))) {
                rt->DrawRoundedRectangle(rr, bd, 1.3f);
            }
            draw_crest_medallion(D2D1::RectF(r_comm.left + 10.0f, r_comm.top + 11.0f, r_comm.left + 52.0f, r_comm.top + 53.0f),
                                 col_rgba(244, 146, 72), "♥", true);
            draw_text(rt, nocturne::i18n::tr("launcher.credits.community_title", "Shadow Hearts Community ↗"),
                      fmt_card_title_, D2D1::RectF(r_comm.left + 60.0f, r_comm.top + 8.0f, r_comm.right - 10.0f, r_comm.top + 28.0f),
                      col_rgba(255, 246, 234));
            draw_text(rt, comm_sub, fmt_small_,
                      D2D1::RectF(r_comm.left + 60.0f, r_comm.top + 28.0f, r_comm.right - 10.0f, r_comm.bottom - 6.0f),
                      pal.text_dim);
            hits_.push_back({"cred_pin_community", r_comm, [this]() {
                audio_.play(SoundCue::TabSwitch);
                ShellExecuteW(hwnd_, L"open",
                              L"https://www.reddit.com/r/ShadowHeartsNocturne/",
                              nullptr, nullptr, SW_SHOWNORMAL);
            }, nullptr, false});
            register_tooltip(r_comm, nocturne::i18n::tr("launcher.tooltip.credits_community",
                "Join r/ShadowHeartsNocturne on Reddit — post guides, showcases, and help players to earn tiered Reddit badges!"));
        }
    }
}

void LauncherApp::render_credit_hover_card(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!hover_credit_active_) return;
    const auto &p = hover_credit_person_;

    const float card_w = 328.0f;
    const int n_lines = static_cast<int>(p.badges.size()) + (p.stargazer ? 1 : 0) + (p.all_merit_categories ? 1 : 0);
    const float card_h = 108.0f + static_cast<float>(std::min(n_lines, 7)) * 18.0f + (is_safe_http_url(p.url) ? 18.0f : 0.0f);

    float bx = mouse_pt_.x + 16.0f;
    float by = mouse_pt_.y + 18.0f;
    if (bx + card_w > w - 12.0f) bx = std::max(12.0f, mouse_pt_.x - card_w - 14.0f);
    if (by + card_h > h - 12.0f) by = std::max(12.0f, mouse_pt_.y - card_h - 14.0f);

    const D2D1_RECT_F box{bx, by, bx + card_w, by + card_h};
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(box, 10.0f, 10.0f);
    const D2D1_COLOR_F accent = p.all_merit_categories
        ? col_rgba(220, 174, 255)
        : podium_border_color(p.rank, pal.border_hi);

    if (ID2D1SolidColorBrush *sh = solid_brush(rt, col_rgba(2, 2, 6, 0.60f))) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(box.left + 3.0f, box.top + 4.0f, box.right + 3.0f, box.bottom + 4.0f), 10.0f, 10.0f), sh);
    }
    fill_hgrad_rounded(rt, rr, col_rgba(22, 18, 34, 0.98f), col_rgba(12, 10, 20, 0.98f));
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, accent)) {
        rt->DrawRoundedRectangle(rr, bd, 1.5f);
    }

    float y = box.top + 10.0f;
    const float lx = box.left + 12.0f;
    const float rx = box.right - 12.0f;

    // Row 1: Name + Podium Rank Pill
    const std::string name_hdr = nocturne::i18n::tr_fmt("launcher.credits.tip_name", "Name: {0}", {p.name});
    draw_text(rt, name_hdr, fmt_card_title_, D2D1::RectF(lx, y, rx - 74.0f, y + 20.0f), col_rgba(255, 250, 238));
    if (p.rank >= 1 && p.rank <= 3) {
        const std::string rlabel = (p.rank == 1) ? "#1 " + nocturne::i18n::tr("launcher.credits.gold", "GOLD") : ((p.rank == 2) ? "#2 " + nocturne::i18n::tr("launcher.credits.silver", "SILVER") : "#3 " + nocturne::i18n::tr("launcher.credits.copper", "COPPER"));
        draw_text(rt, rlabel, fmt_pill_, D2D1::RectF(rx - 76.0f, y + 2.0f, rx, y + 18.0f),
                  accent, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    y += 24.0f;

    // Row 2: Visual Medal Icons Row ("Medals: [crest] [crest] ...")
    draw_text(rt, nocturne::i18n::tr("launcher.credits.tip_medals", "Medals:"), fmt_small_,
              D2D1::RectF(lx, y + 5.0f, lx + 56.0f, y + 22.0f), pal.text_dim);
    float mx = lx + 58.0f;
    const float msz = 24.0f;
    auto draw_mini_medal = [&](D2D1_COLOR_F col, const char *glyph, bool dbl) {
        if (mx + msz > rx) return;
        const D2D1_RECT_F mr{mx, y, mx + msz, y + msz};
        const float cx = mx + msz * 0.5f, cy_m = y + msz * 0.5f, rad = msz * 0.46f;
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(col, 0.22f))) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy_m), rad, rad), bg);
        }
        if (ID2D1SolidColorBrush *rg = solid_brush(rt, with_a(col, 0.92f))) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy_m), rad, rad), rg, 1.3f);
            if (dbl) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy_m), rad * 0.74f, rad * 0.74f), rg, 0.8f);
        }
        draw_text(rt, glyph, fmt_small_, mr, col, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        mx += msz + 5.0f;
    };
    if (p.all_merit_categories) draw_mini_medal(col_rgba(250, 212, 92), "♛", true);
    for (const auto &b : p.badges) {
        draw_mini_medal(credit_category_color(b.category), credit_badge_glyph(b),
                        b.tier >= 3 || b.category == CreditCategory::Supporters);
    }
    if (p.stargazer) draw_mini_medal(pal.accent, "★", false);
    y += 30.0f;

    // Row 3: Total Medals & Contributions summary
    const std::string tot_line = nocturne::i18n::tr_fmt("launcher.credits.tip_totals",
        "Total Medals: {0}  •  Contributions: {1}",
        {std::to_string(p.total_medals()), std::to_string(p.total_contributions)});
    draw_text(rt, tot_line, fmt_body_, D2D1::RectF(lx, y, rx, y + 18.0f), pal.accent);
    y += 22.0f;

    // Row 4: Per-badge detail lines
    int shown = 0;
    if (p.all_merit_categories && shown < 7) {
        draw_text(rt, nocturne::i18n::tr("launcher.credits.sovereign_badge",
                  "♛ Émigré Sovereign — Contributed across all 6 merit categories!"),
                  fmt_small_, D2D1::RectF(lx, y, rx, y + 17.0f), col_rgba(250, 212, 92));
        y += 18.0f;
        ++shown;
    }
    for (const auto &b : p.badges) {
        if (shown >= 7) break;
        std::string line = std::string(credit_badge_glyph(b)) + " " + (b.role.empty() ? nocturne::i18n::tr("launcher.credits.contributor", "Contributor") : b.role);
        if (b.count > 0) line += " (" + std::to_string(b.count) + ")";
        if (!b.note.empty()) line += " — " + b.note;
        draw_text(rt, line, fmt_small_, D2D1::RectF(lx, y, rx, y + 17.0f), pal.text);
        y += 18.0f;
        ++shown;
    }
    if (p.stargazer && shown < 7) {
        draw_text(rt, "★ " + nocturne::i18n::tr("launcher.credits.stargazer", "Starred the project on GitHub"), fmt_small_, D2D1::RectF(lx, y, rx, y + 17.0f), pal.accent);
        y += 18.0f;
    }
    const std::string foot_hint = is_safe_http_url(p.url)
        ? nocturne::i18n::tr("launcher.credits.tip_click_rclick", "Left-Click: Open Profile ↗   •   Right-Click: Proof & Quotes")
        : nocturne::i18n::tr("launcher.credits.tip_rclick_only", "Right-Click: Proof & Quotes");
    draw_text(rt, foot_hint, fmt_small_, D2D1::RectF(lx, box.bottom - 20.0f, rx, box.bottom - 4.0f), pal.text_dim);
}

void LauncherApp::render_credits_rules_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!credits_rules_open_) return;

    // Isolate modal completely so nothing behind the backdrop can be hovered or clicked
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;

    if (ID2D1SolidColorBrush *dim = solid_brush(rt, col_rgba(4, 3, 10, 0.80f))) {
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), dim);
    }
    const float mw = std::min(840.0f, w - 48.0f);
    const float mh = std::min(674.0f, h - 28.0f);
    const D2D1_RECT_F box{(w - mw) * 0.5f, (h - mh) * 0.5f, (w + mw) * 0.5f, (h + mh) * 0.5f};
    // Backdrop click outside modal closes it cleanly; modal body absorbs clicks inside
    hits_.push_back({"cred_rules_backdrop", D2D1::RectF(0.0f, 0.0f, w, h), [this]() {
        audio_.play(SoundCue::TabSwitch);
        credits_rules_open_ = false;
    }, nullptr, false});
    hits_.push_back({"cred_rules_body", box, []() {}, nullptr, false});

    const D2D1_ROUNDED_RECT brr = D2D1::RoundedRect(box, 12.0f, 12.0f);
    fill_hgrad_rounded(rt, brr, col_rgba(26, 20, 38, 0.98f), col_rgba(14, 12, 24, 0.98f));
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(brr, bd, 1.5f);
    }

    float y = box.top + 16.0f;
    const float x0 = box.left + 22.0f;
    const float x1 = box.right - 22.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.credits.rules_title", "HOW TO GET FEATURED  •  BADGES, RULES & TERMS"),
              fmt_h2_, D2D1::RectF(x0, y, x1 - 84.0f, y + 28.0f), pal.accent);
    const D2D1_RECT_F r_close{x1 - 76.0f, y - 2.0f, x1, y + 26.0f};
    draw_button(rt, "cred_rules_close", r_close, nocturne::i18n::tr("launcher.common.close", "Close"),
                pal.card_bg, pal.border, pal.text, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    credits_rules_open_ = false;
                });
    y += 36.0f;

    struct RuleLine {
        const char *glyph;
        D2D1_COLOR_F col;
        std::string title;
        std::string desc;
    };
    const RuleLine lines[7] = {
        {"♥", col_rgba(226, 92, 118),
         nocturne::i18n::tr("launcher.credits.rule_supporters_t", "Supporters & Donators (Voluntary Opt-In)"),
         nocturne::i18n::tr("launcher.credits.rule_supporters_d", "Voluntary thank-you list for PayPal supporters who opt in with a chosen handle. Donations never buy perks, content, or priority.")},
        {"◈", col_rgba(236, 190, 82),
         nocturne::i18n::tr("launcher.credits.rule_testers_t", "Playtesters (1+) & Bug Hunters (5+ Verified Issues)"),
         nocturne::i18n::tr("launcher.credits.rule_testers_d", "Auto-tracked on GitHub Issues labeled 'confirmed', 'bug', or 'playtest'. 1+ = Playtester; 5+ = upgraded to double-ring Bug Hunter (⚔).")},
        {"💡", col_rgba(78, 206, 245),
         nocturne::i18n::tr("launcher.credits.rule_features_t", "Feature & Idea Architects (Shipped Requests)"),
         nocturne::i18n::tr("launcher.credits.rule_features_d", "Auto-tracked on accepted & shipped feature/add-on requests. 1+ = Idea Architect · 3+ = Feature Visionary · 5+ = Grand Visionary (double-ring).")},
        {"⚙", col_rgba(164, 134, 244),
         nocturne::i18n::tr("launcher.credits.rule_modders_t", "Mod & HD Pack Makers"),
         nocturne::i18n::tr("launcher.credits.rule_modders_d", "Auto-added on merged GitHub PRs to assets/mods/ or tools/mod_studio/, or curated for standout community HD texture/FMV packs.")},
        {"✦", col_rgba(88, 202, 180),
         nocturne::i18n::tr("launcher.credits.rule_translators_t", "Translators & Artists"),
         nocturne::i18n::tr("launcher.credits.rule_translators_d", "Auto-added on merged PRs improving assets/lang/*.json translations or contributing original human-made covers, icons, or card art.")},
        {"✧", col_rgba(244, 146, 72),
         nocturne::i18n::tr("launcher.credits.rule_community_t", "Reddit & Community Helpers (r/ShadowHeartsNocturne)"),
         nocturne::i18n::tr("launcher.credits.rule_community_d", "1+ helpful post = Reddit Voice · 5+ = Reddit Regular · 15+ = Reddit Pillar (double-ring). Link your u/ handle via Request Credit to merge with GitHub!")},
        {"♛", pal.accent,
         nocturne::i18n::tr("launcher.credits.rule_terms_t", "Category Podiums, Multi-Category Legends & Émigré Sovereign"),
         nocturne::i18n::tr("launcher.credits.rule_terms_d", "Each merit category ranks #1 Gold / #2 Silver / #3 Copper. 2+ categories = Multi-Category Legend; all 6 merit categories = ♛ Émigré Sovereign (never paywalled).")},
    };

    const float avail_h = (box.bottom - 52.0f) - y;
    const float leg_h = 56.0f;
    const float row_gap = 4.0f;
    const float row_h = std::clamp((avail_h - leg_h - 8.0f - row_gap * 7.0f) / 7.0f, 38.0f, 64.0f);
    const D2D1_RECT_F rbody_clip{x0 - 4.0f, y - 2.0f, x1 + 4.0f, box.bottom - 50.0f};
    rt->PushAxisAlignedClip(rbody_clip, D2D1_ANTIALIAS_MODE_ALIASED);
    has_clip_rect_ = true;
    active_clip_rect_ = rbody_clip;

    for (int i = 0; i < 7; ++i) {
        const D2D1_RECT_F rr{x0, y, x1, y + row_h};
        const bool hov = (mouse_pt_.x >= rr.left && mouse_pt_.x <= rr.right &&
                          mouse_pt_.y >= rr.top && mouse_pt_.y <= rr.bottom);
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(lines[i].col, hov ? 0.18f : 0.10f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 7.0f, 7.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(lines[i].col, hov ? 0.80f : 0.42f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 7.0f, 7.0f), bd, hov ? 1.3f : 1.0f);
        }
        draw_text(rt, lines[i].glyph, fmt_h2_, D2D1::RectF(rr.left + 8.0f, rr.top + 6.0f, rr.left + 38.0f, rr.bottom - 6.0f),
                  lines[i].col, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        draw_text(rt, lines[i].title, fmt_body_, D2D1::RectF(rr.left + 44.0f, rr.top + 5.0f, rr.right - 12.0f, rr.top + 23.0f),
                  col_rgba(252, 246, 232));
        draw_text(rt, lines[i].desc, fmt_small_, D2D1::RectF(rr.left + 44.0f, rr.top + 24.0f, rr.right - 12.0f, rr.bottom - 4.0f),
                  pal.text_dim);
        register_tooltip(rr, lines[i].title + "\n" + lines[i].desc);
        y += row_h + row_gap;
    }

    // Icon & Badge Legend (Quick Cheat Sheet — full hover tooltip if ever clipped)
    {
        const D2D1_RECT_F leg{x0, y + 2.0f, x1, y + 2.0f + leg_h};
        const bool hov = (mouse_pt_.x >= leg.left && mouse_pt_.x <= leg.right &&
                          mouse_pt_.y >= leg.top && mouse_pt_.y <= leg.bottom);
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(pal.accent, hov ? 0.16f : 0.09f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(leg, 7.0f, 7.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.accent, hov ? 0.85f : 0.45f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(leg, 7.0f, 7.0f), bd, hov ? 1.3f : 1.0f);
        }
        const std::string leg_t = nocturne::i18n::tr("launcher.credits.legend_title", "ICON & SEAL LEGEND");
        const std::string leg_b = nocturne::i18n::tr("launcher.credits.legend_body",
            "#1 Gold · #2 Silver · #3 Copper Podiums  •  ♛ Émigré Sovereign (all 6 merit categories)  •  ♥ Supporter · ◈ Tester · ⚔ Bug Hunter (5+) · 💡 Ideas · ⚙ Modder · ✦ Translator · ✧ Reddit · ❖ Code · ★ Stargazer");
        draw_text(rt, leg_t, fmt_pill_, D2D1::RectF(leg.left + 12.0f, leg.top + 5.0f, leg.right - 12.0f, leg.top + 21.0f), pal.accent);
        draw_text(rt, leg_b, fmt_small_, D2D1::RectF(leg.left + 12.0f, leg.top + 22.0f, leg.right - 12.0f, leg.bottom - 4.0f), pal.text_dim);
        register_tooltip(leg, leg_t + "\n" + leg_b);
    }
    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();

    // Bottom quick links: Request Credit, Reddit & GitHub
    const float link_gap = 8.0f;
    const float link_w = (x1 - x0 - link_gap * 2.0f) / 3.0f;
    const D2D1_RECT_F r_req{x0, box.bottom - 44.0f, x0 + link_w, box.bottom - 14.0f};
    const D2D1_RECT_F r_red{r_req.right + link_gap, box.bottom - 44.0f, r_req.right + link_gap + link_w, box.bottom - 14.0f};
    const D2D1_RECT_F r_gh{r_red.right + link_gap, box.bottom - 44.0f, x1, box.bottom - 14.0f};
    draw_button(rt, "cred_rules_req", r_req,
                nocturne::i18n::tr("launcher.credits.petition_btn", "✎ Request Credit ↗"),
                with_a(col_rgba(88, 202, 180), 0.22f), col_rgba(88, 202, 180), col_rgba(246, 252, 248), false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    ShellExecuteW(hwnd_, L"open",
                                  L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues/new?template=credit_request.yml",
                                  nullptr, nullptr, SW_SHOWNORMAL);
                });
    draw_button(rt, "cred_rules_reddit", r_red, "r/ShadowHeartsNocturne ↗",
                with_a(col_rgba(244, 146, 72), 0.22f), col_rgba(244, 146, 72), col_rgba(255, 248, 234), false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    ShellExecuteW(hwnd_, L"open", L"https://www.reddit.com/r/ShadowHeartsNocturne/", nullptr, nullptr, SW_SHOWNORMAL);
                });
    draw_button(rt, "cred_rules_gh", r_gh, "GitHub Issues & PRs ↗",
                pal.card_bg, pal.border_hi, pal.accent, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    ShellExecuteW(hwnd_, L"open", L"https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues", nullptr, nullptr, SW_SHOWNORMAL);
                });
}

void LauncherApp::render_credit_proof_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!credit_proof_open_) return;

    // Strict modal isolation: clear background hits, tooltips, hover card, and clip state
    hits_.clear();
    hover_tooltip_text_.clear();
    hover_credit_active_ = false;
    has_clip_rect_ = false;

    const auto &p = credit_proof_person_;
    const D2D1_RECT_F full{0.0f, 0.0f, w, h};
    if (ID2D1SolidColorBrush *dim = solid_brush(rt, col_rgba(4, 3, 8, 0.78f))) {
        rt->FillRectangle(full, dim);
    }
    push_hit({"cred_proof_backdrop", full, [this]() {
        audio_.play(SoundCue::Click);
        credit_proof_open_ = false;
    }, nullptr, false});

    const float mw = std::min(760.0f, w - 48.0f);
    const float mh = std::min(580.0f, h - 48.0f);
    const D2D1_RECT_F box{(w - mw) * 0.5f, (h - mh) * 0.5f, (w + mw) * 0.5f, (h + mh) * 0.5f};
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(box, 12.0f, 12.0f);
    const D2D1_COLOR_F accent = p.all_merit_categories
        ? col_rgba(220, 174, 255)
        : podium_border_color(p.rank, pal.border_hi);

    fill_hgrad_rounded(rt, rr, col_rgba(20, 16, 30, 0.99f), col_rgba(11, 9, 18, 0.99f));
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, accent)) {
        rt->DrawRoundedRectangle(rr, bd, 1.8f);
    }
    push_hit({"cred_proof_body", box, []() {}, nullptr, false});

    const float x0 = box.left + 20.0f;
    const float x1 = box.right - 20.0f;
    float y = box.top + 16.0f;

    // Header: Contributor Name + Medal Totals + Open Profile + Close (X)
    const D2D1_RECT_F r_close{x1 - 30.0f, y, x1, y + 28.0f};
    draw_button(rt, "cred_proof_close", r_close, "✕", pal.card_bg, pal.border, pal.text_dim, false, [this]() {
        audio_.play(SoundCue::Click);
        credit_proof_open_ = false;
    });
    register_tooltip(r_close, nocturne::i18n::tr("launcher.common.close", "Close"));

    float title_right = r_close.left - 10.0f;
    if (is_safe_http_url(p.url)) {
        const D2D1_RECT_F r_prof{r_close.left - 142.0f, y, r_close.left - 8.0f, y + 28.0f};
        title_right = r_prof.left - 10.0f;
        const std::wstring wurl = utf8_to_wide(p.url);
        draw_button(rt, "cred_proof_profile", r_prof,
                    nocturne::i18n::tr("launcher.credits.proof_open_profile", "Open Profile ↗"),
                    with_a(pal.accent, 0.20f), pal.border_hi, pal.accent, false, [this, wurl]() {
                        audio_.play(SoundCue::TabSwitch);
                        ShellExecuteW(hwnd_, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    });
        register_tooltip(r_prof, p.url);
    }

    // Small circular monogram/avatar crest on the left of the header
    const D2D1_POINT_2F av_c{x0 + 20.0f, y + 20.0f};
    if (ID2D1SolidColorBrush *abg = solid_brush(rt, with_a(accent, 0.22f))) {
        rt->FillEllipse(D2D1::Ellipse(av_c, 20.0f, 20.0f), abg);
    }
    const std::string av_file = credit_avatar_cache_filename(p);
    bool drew_av_bmp = false;
    if (!av_file.empty()) {
        const std::filesystem::path av_path = state_.paths.root_dir / "cache" / "avatars" / av_file;
        std::error_code ec;
        if (std::filesystem::exists(av_path, ec)) {
            if (ID2D1Bitmap *av_bmp = load_bitmap_cached(rt, av_path, 96, 96)) {
                const D2D1_SIZE_F bsz = av_bmp->GetSize();
                if (bsz.width > 1.0f && bsz.height > 1.0f) {
                    ID2D1BitmapBrush *bb = nullptr;
                    if (SUCCEEDED(rt->CreateBitmapBrush(av_bmp, &bb)) && bb) {
                        const float rad = 19.0f;
                        const float diam = rad * 2.0f;
                        const float sc = std::max(diam / bsz.width, diam / bsz.height);
                        const float ox = av_c.x - (bsz.width * sc) * 0.5f;
                        const float oy = av_c.y - (bsz.height * sc) * 0.5f;
                        bb->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));
                        rt->FillEllipse(D2D1::Ellipse(av_c, rad, rad), bb);
                        bb->Release();
                        drew_av_bmp = true;
                    }
                }
            }
        }
    }
    if (!drew_av_bmp) {
        std::string mono = p.name.empty() ? "?" : std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(p.name[0]))));
        draw_text(rt, mono, fmt_card_title_, D2D1::RectF(av_c.x - 18.0f, av_c.y - 18.0f, av_c.x + 18.0f, av_c.y + 18.0f),
                  accent, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (ID2D1SolidColorBrush *abd = solid_brush(rt, accent)) {
        rt->DrawEllipse(D2D1::Ellipse(av_c, 20.0f, 20.0f), abd, 1.6f);
    }

    const std::string hdr_title = nocturne::i18n::tr_fmt("launcher.credits.proof_title", "{0} — Verified Proof & Quotes", {p.name});
    draw_text(rt, hdr_title, fmt_card_title_, D2D1::RectF(x0 + 48.0f, y, title_right, y + 22.0f), col_rgba(255, 250, 238));
    const std::string hdr_sub = nocturne::i18n::tr_fmt("launcher.credits.tip_totals",
        "Total Medals: {0}  •  Contributions: {1}",
        {std::to_string(p.total_medals()), std::to_string(p.total_contributions)});
    draw_text(rt, hdr_sub, fmt_small_, D2D1::RectF(x0 + 48.0f, y + 22.0f, title_right, y + 40.0f), pal.accent);
    y += 48.0f;

    if (ID2D1SolidColorBrush *div = solid_brush(rt, with_a(pal.border, 0.65f))) {
        rt->DrawLine(D2D1::Point2F(x0, y), D2D1::Point2F(x1, y), div, 1.0f);
    }
    y += 10.0f;

    // Scrollable Proof & Quotes Body
    const D2D1_RECT_F sview{x0, y, x1, box.bottom - 18.0f};
    const float sview_h = std::max(40.0f, sview.bottom - sview.top);
    rt->PushAxisAlignedClip(sview, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = sview;

    float cy = sview.top - credit_proof_scroll_;
    const float start_cy = cy;
    int ev_btn_uid = 0;

    for (const auto &b : p.badges) {
        const D2D1_COLOR_F bcol = credit_category_color(b.category);
        const std::string m_hdr = std::string(credit_badge_glyph(b)) + "  " +
                                  (b.role.empty() ? nocturne::i18n::tr("launcher.credits.contributor", "Contributor") : b.role) +
                                  (b.count > 0 ? ("  •  " + nocturne::i18n::tr_fmt("launcher.credits.n_verified", "{0} verified", {std::to_string(b.count)})) : "");
        const float note_h = b.note.empty() ? 0.0f : 34.0f;
        float ev_total_h = 0.0f;
        for (const auto &ev : b.evidence) {
            const float lines = std::max(2.0f, std::ceil(static_cast<float>(ev.quote.size()) / 84.0f));
            ev_total_h += 24.0f + std::min(4.0f, lines) * 16.0f + 10.0f;
        }
        const float card_h = 30.0f + note_h + ev_total_h + 12.0f;
        const D2D1_RECT_F cr{x0, cy, x1, cy + card_h};
        if (cr.bottom >= sview.top - 10.0f && cr.top <= sview.bottom + 10.0f) {
            const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 8.0f, 8.0f);
            fill_hgrad_rounded(rt, crr, with_a(bcol, 0.14f), col_rgba(14, 12, 22, 0.94f));
            if (ID2D1SolidColorBrush *cbd = solid_brush(rt, with_a(bcol, 0.55f))) {
                rt->DrawRoundedRectangle(crr, cbd, 1.2f);
            }
            float iy = cr.top + 8.0f;
            draw_text(rt, m_hdr, fmt_body_, D2D1::RectF(cr.left + 12.0f, iy, cr.right - 12.0f, iy + 20.0f), bcol);
            iy += 22.0f;
            if (!b.note.empty()) {
                draw_text(rt, b.note, fmt_small_, D2D1::RectF(cr.left + 12.0f, iy, cr.right - 12.0f, iy + 32.0f), pal.text);
                iy += 34.0f;
            }
            for (const auto &ev : b.evidence) {
                const float lines = std::max(2.0f, std::ceil(static_cast<float>(ev.quote.size()) / 84.0f));
                const float qh = 24.0f + std::min(4.0f, lines) * 16.0f;
                const D2D1_RECT_F qr{cr.left + 14.0f, iy, cr.right - 14.0f, iy + qh};
                if (ID2D1SolidColorBrush *qbg = solid_brush(rt, col_rgba(8, 7, 14, 0.85f))) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(qr, 6.0f, 6.0f), qbg);
                }
                if (ID2D1SolidColorBrush *qbar = solid_brush(rt, with_a(bcol, 0.85f))) {
                    rt->FillRectangle(D2D1::RectF(qr.left, qr.top + 4.0f, qr.left + 3.0f, qr.bottom - 4.0f), qbar);
                }
                const std::string ref_txt = ev.ref.empty() ? nocturne::i18n::tr("launcher.credits.reference", "Reference") : ev.ref;
                const D2D1_RECT_F ref_r{qr.right - 134.0f, qr.top + 4.0f, qr.right - 6.0f, qr.top + 22.0f};
                const int bid = ev_btn_uid++;
                if (is_safe_http_url(ev.url)) {
                    const std::wstring wurl = utf8_to_wide(ev.url);
                    draw_button(rt, "cred_ev_ref_" + std::to_string(bid), ref_r, ref_txt + " ↗",
                                with_a(bcol, 0.18f), with_a(bcol, 0.65f), bcol, false, [this, wurl]() {
                                    audio_.play(SoundCue::TabSwitch);
                                    ShellExecuteW(hwnd_, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                                });
                    register_tooltip(ref_r, ev.url);
                } else {
                    draw_text(rt, ref_txt, fmt_pill_, ref_r, pal.text_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
                const std::string quoted = ev.quote.empty() ? "" : ("\"" + ev.quote + "\"");
                draw_text(rt, quoted, fmt_small_, D2D1::RectF(qr.left + 10.0f, qr.top + 22.0f, qr.right - 10.0f, qr.bottom - 4.0f),
                          col_rgba(232, 226, 212));
                if (!quoted.empty()) {
                    register_tooltip(D2D1::RectF(qr.left + 6.0f, qr.top + 22.0f, qr.right - 6.0f, qr.bottom), quoted);
                }
                iy += qh + 10.0f;
            }
        }
        cy += card_h + 10.0f;
    }

    const float content_h = cy - start_cy;
    credit_proof_max_scroll_ = std::max(0.0f, content_h - sview_h);
    credit_proof_scroll_ = std::clamp(credit_proof_scroll_, 0.0f, credit_proof_max_scroll_);

    rt->PopAxisAlignedClip();
    has_clip_rect_ = false;
}

#endif  // _WIN32

}  // namespace launcher
