#include "launcher_credits.hpp"
#include "launcher_internal.hpp"

#include <algorithm>
#include <cctype>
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
        if (key == "name" || key == "role" || key == "note" || key == "url" || key == "added") {
            std::string val;
            if (!parse_json_string(s, i, val)) return false;
            if (key == "name") out.name = std::move(val);
            else if (key == "role") out.role = std::move(val);
            else if (key == "note") out.note = std::move(val);
            else if (key == "url") out.url = std::move(val);
            else if (key == "added") out.added = std::move(val);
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

std::vector<MergedCreditPerson> build_merged_credit_people(const CreditsRoster &roster,
                                                           CreditCategory filter,
                                                           CreditSort sort_mode) {
    std::vector<MergedCreditPerson> people;
    std::unordered_map<std::string, std::size_t> by_handle;

    auto ingest = [&](const std::vector<CreditEntry> &list, CreditCategory cat) {
        for (const auto &e : list) {
            const std::string key = to_lower_ascii(e.name);
            if (key.empty()) continue;
            auto it = by_handle.find(key);
            if (it == by_handle.end()) {
                by_handle[key] = people.size();
                MergedCreditPerson p;
                p.name = e.name;
                p.url = e.url;
                p.newest_added = e.added;
                people.push_back(std::move(p));
                it = by_handle.find(key);
            }
            MergedCreditPerson &p = people[it->second];
            if (p.url.empty() && !e.url.empty()) p.url = e.url;
            if (e.added > p.newest_added) p.newest_added = e.added;
            if (cat == CreditCategory::Supporters) p.is_supporter = true;
            if (e.stargazer) p.stargazer = true;
            const int eff_tier = (cat == CreditCategory::Testers && e.count >= 15) ? std::max(e.tier, 4)
                               : ((cat == CreditCategory::Testers && e.count >= 5) ? std::max(e.tier, 3) : e.tier);
            if (eff_tier > p.highest_tier) p.highest_tier = eff_tier;
            p.badges.push_back({cat, e.role, e.note, e.count, eff_tier});
        }
    };

    // Strict priority order: Supporters -> Testers -> Modders -> Translators -> Community -> Special Thanks
    ingest(roster.supporters, CreditCategory::Supporters);
    ingest(roster.testers, CreditCategory::Testers);
    ingest(roster.modders, CreditCategory::Modders);
    ingest(roster.translators, CreditCategory::Translators);
    ingest(roster.community_helpers, CreditCategory::CommunityHelpers);
    ingest(roster.special_thanks, CreditCategory::SpecialThanks);

    if (filter != CreditCategory::All) {
        std::vector<MergedCreditPerson> filtered;
        for (auto &p : people) {
            bool match = false;
            for (const auto &b : p.badges) {
                if (b.category == filter) { match = true; break; }
            }
            if (match) filtered.push_back(std::move(p));
        }
        people = std::move(filtered);
    }

    if (sort_mode == CreditSort::AlphaAZ) {
        std::stable_sort(people.begin(), people.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    } else if (sort_mode == CreditSort::Newest) {
        std::stable_sort(people.begin(), people.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
            if (a.newest_added != b.newest_added) return a.newest_added > b.newest_added;
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    } else {
        // Featured: Supporters always first, then highest tier / multi-badge count, then A-Z
        std::stable_sort(people.begin(), people.end(), [](const MergedCreditPerson &a, const MergedCreditPerson &b) {
            if (a.is_supporter != b.is_supporter) return a.is_supporter > b.is_supporter;
            if (a.highest_tier != b.highest_tier) return a.highest_tier > b.highest_tier;
            if (a.badges.size() != b.badges.size()) return a.badges.size() > b.badges.size();
            return to_lower_ascii(a.name) < to_lower_ascii(b.name);
        });
    }
    return people;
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
    const std::wstring branch = (channel == "nightly") ? L"nightly" : L"main";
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
    {
        std::lock_guard<std::mutex> lk(credits_mtx_);
        if (credits_has_pending_) {
            credits_roster_ = std::move(credits_pending_roster_);
            credits_has_pending_ = false;
        }
    }
}

void LauncherApp::render_credits_view(ID2D1RenderTarget *rt, D2D1_RECT_F view, const Palette &pal) {
    ensure_credits_loaded(false);

    const float x0 = view.left;
    const float x1 = view.right;
    const float w = x1 - x0;

    // Helper: draw bespoke procedural gothic crest medallion for each section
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

    // 1. Controls Bar: Live status + Request Credit + Rules/How to Join + Sort + Refresh
    float cy = view.top;
    const D2D1_RECT_F r_ref{x1 - 98.0f, cy, x1, cy + 28.0f};
    const D2D1_RECT_F r_sort{r_ref.left - 126.0f, cy, r_ref.left - 6.0f, cy + 28.0f};
    const D2D1_RECT_F r_rules{r_sort.left - 166.0f, cy, r_sort.left - 6.0f, cy + 28.0f};
    const D2D1_RECT_F r_pet{r_rules.left - 166.0f, cy, r_rules.left - 6.0f, cy + 28.0f};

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
                   : nocturne::i18n::tr("launcher.credits.sort_featured", "Sort: Featured"));
    draw_button(rt, "cred_sort_btn", r_sort, sort_lbl, pal.card_bg, pal.border, pal.accent, false, [this]() {
        audio_.play(SoundCue::TabSwitch);
        credits_sort_ = static_cast<CreditSort>((static_cast<int>(credits_sort_) + 1) % 3);
        credits_scroll_ = 0.0f;
    });
    register_tooltip(r_sort, nocturne::i18n::tr("launcher.tooltip.credits_sort",
        "Cycle sort order within each section: Featured Order, Alphabetical (A–Z), or Newest First."));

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
    cy += 36.0f;

    // Row B: 7 Section Index / Filter Pills (wrapped neatly)
    struct CatTab {
        CreditCategory cat;
        const char *id;
        std::string label;
        std::size_t count;
    };
    const CatTab cats[7] = {
        {CreditCategory::All, "cred_cat_all",
         nocturne::i18n::tr("launcher.credits.cat_all", "All"), credits_roster_.total_count()},
        {CreditCategory::Supporters, "cred_cat_sup",
         nocturne::i18n::tr("launcher.credits.cat_supporters", "Supporters"), credits_roster_.supporters.size()},
        {CreditCategory::Testers, "cred_cat_tst",
         nocturne::i18n::tr("launcher.credits.cat_testers", "Testers & Bug Hunters"), credits_roster_.testers.size()},
        {CreditCategory::Modders, "cred_cat_mod",
         nocturne::i18n::tr("launcher.credits.cat_modders", "Mod & Pack Makers"), credits_roster_.modders.size()},
        {CreditCategory::Translators, "cred_cat_trn",
         nocturne::i18n::tr("launcher.credits.cat_translators", "Translators & Artists"), credits_roster_.translators.size()},
        {CreditCategory::CommunityHelpers, "cred_cat_com",
         nocturne::i18n::tr("launcher.credits.cat_community", "Reddit & Community"), credits_roster_.community_helpers.size()},
        {CreditCategory::SpecialThanks, "cred_cat_thx",
         nocturne::i18n::tr("launcher.credits.cat_thanks", "Special Thanks"), credits_roster_.special_thanks.size()},
    };

    float px = x0;
    const float pill_h = 26.0f;
    for (int i = 0; i < 7; ++i) {
        const std::string lbl = cats[i].label + " (" + std::to_string(cats[i].count) + ")";
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 7.1f + 22.0f, 72.0f, 198.0f);
        if (px + pw > x1 && px > x0) {
            px = x0;
            cy += pill_h + 6.0f;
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
        px += pw + 8.0f;
    }
    cy += pill_h + 12.0f;

    // 2. Scrollable Credits Viewport
    const D2D1_RECT_F scroll_view{x0, cy, x1, view.bottom};
    const float view_h = std::max(60.0f, scroll_view.bottom - scroll_view.top);
    rt->PushAxisAlignedClip(scroll_view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    has_clip_rect_ = true;
    active_clip_rect_ = scroll_view;

    float y = scroll_view.top - credits_scroll_;
    const float content_top = y;

    // 2a. HARDCODED UNMOVABLE CREATORS HONOR CARD (Always pinned at the very top!)
    {
        draw_text(rt, nocturne::i18n::tr("launcher.credits.sec_creators", "CREATORS  •  PROJECT FOUNDERS"),
                  fmt_pill_, D2D1::RectF(x0 + 2.0f, y, x1, y + 18.0f), pal.accent);
        y += 22.0f;
        const D2D1_RECT_F cr{x0, y, x1, y + 80.0f};
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(cr, 10.0f, 10.0f);
        fill_hgrad_rounded(rt, crr, with_a(pal.accent_crimson, 0.38f), with_a(pal.accent, 0.16f));
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, pal.border_hi)) {
            rt->DrawRoundedRectangle(crr, bd, 1.6f);
        }
        draw_crest_medallion(D2D1::RectF(cr.left + 14.0f, cr.top + 16.0f, cr.left + 62.0f, cr.top + 64.0f),
                             pal.accent, "★", true);
        draw_text(rt, "The NfgBro's — NfgOdin & NfgAnarchy", fmt_card_title_,
                  D2D1::RectF(cr.left + 74.0f, cr.top + 10.0f, cr.right - 16.0f, cr.top + 32.0f),
                  col_rgba(255, 250, 236));
        draw_text(rt, nocturne::i18n::tr("launcher.credits.creators_role", "Creators & Lead Engineers  •  Shadow Hearts: Nocturne"),
                  fmt_body_, D2D1::RectF(cr.left + 74.0f, cr.top + 33.0f, cr.right - 16.0f, cr.top + 51.0f), pal.accent);
        draw_text(rt, nocturne::i18n::tr("launcher.credits.creators_note",
                  "Native C++20 static recompilation, PS1/PS2 runtimes, Gothic Launcher, Director's Cut Upgrader, Co-op & Mod Engine."),
                  fmt_small_, D2D1::RectF(cr.left + 74.0f, cr.top + 53.0f, cr.right - 16.0f, cr.bottom - 6.0f), pal.text_dim);
        y += 94.0f;
    }

    // 2b. Compact Multi-Column Community Grid (deduplicated per person with all earned badge icons underneath!)
    auto category_color = [](CreditCategory cat) -> D2D1_COLOR_F {
        switch (cat) {
        case CreditCategory::Supporters: return col_rgba(226, 92, 118);
        case CreditCategory::Testers: return col_rgba(236, 190, 82);
        case CreditCategory::Modders: return col_rgba(164, 134, 244);
        case CreditCategory::Translators: return col_rgba(88, 202, 180);
        case CreditCategory::CommunityHelpers: return col_rgba(244, 146, 72);
        default: return col_rgba(166, 188, 218);
        }
    };
    auto badge_glyph = [](const MergedCreditBadge &b) -> const char * {
        switch (b.category) {
        case CreditCategory::Supporters: return "♥";
        case CreditCategory::Testers: return (b.tier >= 4 || b.count >= 15) ? "★" : ((b.tier >= 3 || b.count >= 5) ? "⚔" : "◈");
        case CreditCategory::Modders: return "⚙";
        case CreditCategory::Translators: return "✦";
        case CreditCategory::CommunityHelpers: return "✧";
        default: return "❖";
        }
    };

    const auto people = build_merged_credit_people(credits_roster_, credits_filter_, credits_sort_);
    if (people.empty()) {
        draw_text(rt, nocturne::i18n::tr("launcher.credits.empty_section",
                  "No entries in this category yet — contributors, verified testers, and opt-in supporters appear here as the community grows!"),
                  fmt_body_, D2D1::RectF(x0 + 6.0f, y, x1 - 6.0f, y + 40.0f), pal.text_dim);
        y += 48.0f;
    } else {
        const int cols = (w >= 780.0f) ? 4 : ((w >= 540.0f) ? 3 : 2);
        const float gap_x = 10.0f;
        const float gap_y = 10.0f;
        const float tile_w = (w - gap_x * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float tile_h = 74.0f;

        for (std::size_t idx = 0; idx < people.size(); ++idx) {
            const auto &p = people[idx];
            const int col = static_cast<int>(idx) % cols;
            const int row = static_cast<int>(idx) / cols;
            const float tx = x0 + static_cast<float>(col) * (tile_w + gap_x);
            const float ty = y + static_cast<float>(row) * (tile_h + gap_y);
            const D2D1_RECT_F tr{tx, ty, tx + tile_w, ty + tile_h};

            if (tr.bottom >= scroll_view.top - 12.0f && tr.top <= scroll_view.bottom + 12.0f) {
                const D2D1_COLOR_F primary_col = p.badges.empty() ? pal.accent : category_color(p.badges[0].category);
                const std::string tid = "cred_tile_" + std::to_string(idx);
                const bool hov = (hovered_id_ == tid || (gamepad_nav_active_ && focused_id_ == tid));
                const bool has_url = is_safe_http_url(p.url);
                const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(tr, 9.0f, 9.0f);

                fill_hgrad_rounded(rt, trr, with_a(primary_col, hov ? 0.24f : 0.12f), pal.card_bg);
                if (ID2D1SolidColorBrush *bd = solid_brush(rt, hov ? pal.border_hi : with_a(primary_col, 0.52f))) {
                    rt->DrawRoundedRectangle(trr, bd, hov ? 1.5f : 1.0f);
                }

                // Top row: Name (centered or left-aligned cleanly)
                draw_text(rt, p.name, fmt_card_title_,
                          D2D1::RectF(tr.left + 10.0f, tr.top + 8.0f, tr.right - 10.0f, tr.top + 30.0f),
                          hov ? col_rgba(255, 252, 240) : col_rgba(244, 240, 230),
                          DWRITE_TEXT_ALIGNMENT_CENTER);

                // Bottom row: All earned badge crests centered horizontally under their name!
                const float icon_sz = 26.0f;
                const float icon_gap = 6.0f;
                const int n_badges = static_cast<int>(p.badges.size()) + (p.stargazer ? 1 : 0);
                const int max_vis = std::max(1, static_cast<int>((tile_w - 16.0f + icon_gap) / (icon_sz + icon_gap)));
                const int draw_n = std::min(n_badges, max_vis);
                const float strip_w = static_cast<float>(draw_n) * icon_sz + static_cast<float>(std::max(0, draw_n - 1)) * icon_gap;
                float bx = tr.left + (tile_w - strip_w) * 0.5f;
                const float by = tr.top + 38.0f;

                int drawn = 0;
                for (const auto &b : p.badges) {
                    if (drawn >= draw_n) break;
                    const bool dbl = (b.tier >= 3 || b.category == CreditCategory::Supporters);
                    draw_crest_medallion(D2D1::RectF(bx, by, bx + icon_sz, by + icon_sz),
                                         category_color(b.category), badge_glyph(b), dbl);
                    bx += icon_sz + icon_gap;
                    ++drawn;
                }
                if (p.stargazer && drawn < draw_n) {
                    draw_crest_medallion(D2D1::RectF(bx, by, bx + icon_sz, by + icon_sz),
                                         pal.accent, "★", false);
                }

                // Click whole tile to open profile URL (if present)
                if (has_url) {
                    const std::wstring wurl = utf8_to_wide(p.url);
                    hits_.push_back({tid, tr, [this, wurl]() {
                        audio_.play(SoundCue::TabSwitch);
                        ShellExecuteW(hwnd_, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    }, nullptr, false});
                } else {
                    hits_.push_back({tid, tr, []() {}, nullptr, false});
                }

                // Rich hover tooltip with full contribution breakdown across every earned badge!
                std::string tip = p.name;
                for (const auto &b : p.badges) {
                    tip += "\n";
                    tip += badge_glyph(b);
                    tip += " ";
                    tip += b.role.empty() ? "Contributor" : b.role;
                    if (b.count > 0) tip += " (" + std::to_string(b.count) + ")";
                    if (!b.note.empty()) tip += " — " + b.note;
                }
                if (p.stargazer) {
                    tip += "\n★ GitHub Stargazer";
                }
                if (has_url) {
                    tip += "\n" + p.url;
                }
                register_tooltip(tr, tip);
            }
        }
        const int total_rows = (static_cast<int>(people.size()) + cols - 1) / cols;
        y += static_cast<float>(total_rows) * (tile_h + gap_y) + 6.0f;
    }

    // Quiet community invite footer
    draw_text(rt, nocturne::i18n::tr("launcher.credits.footer_invite",
              "Want to earn a section badge? Click '★ How to Get Listed & Rules' above — help on r/ShadowHeartsNocturne or GitHub (multi-section badges supported)!"),
              fmt_small_, D2D1::RectF(x0 + 4.0f, y + 4.0f, x1 - 4.0f, y + 36.0f), pal.text_dim);
    y += 44.0f;

    const float total_h = y - content_top;
    credits_max_scroll_ = std::max(0.0f, total_h - view_h);
    credits_scroll_ = std::clamp(credits_scroll_, 0.0f, credits_max_scroll_);

    has_clip_rect_ = false;
    rt->PopAxisAlignedClip();
}

void LauncherApp::render_credits_rules_modal(ID2D1RenderTarget *rt, float w, float h, const Palette &pal) {
    if (!credits_rules_open_) return;

    if (ID2D1SolidColorBrush *dim = solid_brush(rt, col_rgba(4, 3, 10, 0.78f))) {
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), dim);
    }
    const float mw = std::min(780.0f, w - 72.0f);
    const float mh = std::min(622.0f, h - 52.0f);
    const D2D1_RECT_F box{(w - mw) * 0.5f, (h - mh) * 0.5f, (w + mw) * 0.5f, (h + mh) * 0.5f};
    const D2D1_ROUNDED_RECT brr = D2D1::RoundedRect(box, 12.0f, 12.0f);
    fill_hgrad_rounded(rt, brr, col_rgba(26, 20, 38, 0.98f), col_rgba(14, 12, 24, 0.98f));
    if (ID2D1SolidColorBrush *bd = solid_brush(rt, pal.border_hi)) {
        rt->DrawRoundedRectangle(brr, bd, 1.5f);
    }

    float y = box.top + 18.0f;
    const float x0 = box.left + 24.0f;
    const float x1 = box.right - 24.0f;

    draw_text(rt, nocturne::i18n::tr("launcher.credits.rules_title", "HOW TO GET FEATURED  •  BADGES, RULES & TERMS"),
              fmt_h2_, D2D1::RectF(x0, y, x1 - 80.0f, y + 28.0f), pal.accent);
    const D2D1_RECT_F r_close{x1 - 76.0f, y - 2.0f, x1, y + 26.0f};
    draw_button(rt, "cred_rules_close", r_close, nocturne::i18n::tr("launcher.common.close", "Close"),
                pal.card_bg, pal.border, pal.text, false, [this]() {
                    audio_.play(SoundCue::TabSwitch);
                    credits_rules_open_ = false;
                });
    y += 38.0f;

    struct RuleLine {
        const char *glyph;
        D2D1_COLOR_F col;
        std::string title;
        std::string desc;
    };
    const RuleLine lines[6] = {
        {"♥", col_rgba(226, 92, 118),
         nocturne::i18n::tr("launcher.credits.rule_supporters_t", "Supporters & Donators (Voluntary Opt-In)"),
         nocturne::i18n::tr("launcher.credits.rule_supporters_d", "Voluntary thank-you list for PayPal supporters who opt in with a chosen handle. Donations never buy perks, content, or priority.")},
        {"◈", col_rgba(236, 190, 82),
         nocturne::i18n::tr("launcher.credits.rule_testers_t", "Playtesters (1+) & Bug Hunters (5+ Verified Issues)"),
         nocturne::i18n::tr("launcher.credits.rule_testers_d", "Auto-tracked on GitHub Issues labeled 'confirmed', 'bug', or 'playtest'. 1+ = Playtester; 5+ = upgraded to double-ring Bug Hunter (⚔).")},
        {"⚙", col_rgba(164, 134, 244),
         nocturne::i18n::tr("launcher.credits.rule_modders_t", "Mod & HD Pack Makers"),
         nocturne::i18n::tr("launcher.credits.rule_modders_d", "Auto-added on merged GitHub PRs to assets/mods/ or tools/mod_studio/, or curated for standout community HD texture/FMV packs.")},
        {"✦", col_rgba(88, 202, 180),
         nocturne::i18n::tr("launcher.credits.rule_translators_t", "Translators & Artists"),
         nocturne::i18n::tr("launcher.credits.rule_translators_d", "Auto-added on merged PRs improving assets/lang/*.json translations or contributing original human-made covers, icons, or card art.")},
        {"✧", col_rgba(244, 146, 72),
         nocturne::i18n::tr("launcher.credits.rule_community_t", "Reddit & Community Helpers (r/ShadowHeartsNocturne)"),
         nocturne::i18n::tr("launcher.credits.rule_community_d", "Not on GitHub? Consistently helping players troubleshoot, writing guides, or testing on r/ShadowHeartsNocturne earns a Reddit Helper badge!")},
        {"★", pal.accent,
         nocturne::i18n::tr("launcher.credits.rule_terms_t", "Multi-Section Badges, Anti-Spam & Privacy Terms"),
         nocturne::i18n::tr("launcher.credits.rule_terms_d", "You can appear in multiple sections (★2x/★3x). Spam/duplicate/AI-slop issues are excluded, all updates are maintainer-reviewed, and you may request removal or rename anytime.")},
    };

    for (int i = 0; i < 6; ++i) {
        const D2D1_RECT_F rr{x0, y, x1, y + 62.0f};
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(lines[i].col, 0.10f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rr, 7.0f, 7.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(lines[i].col, 0.42f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rr, 7.0f, 7.0f), bd, 1.0f);
        }
        draw_text(rt, lines[i].glyph, fmt_h2_, D2D1::RectF(rr.left + 8.0f, rr.top + 8.0f, rr.left + 38.0f, rr.bottom - 8.0f),
                  lines[i].col, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        draw_text(rt, lines[i].title, fmt_body_, D2D1::RectF(rr.left + 44.0f, rr.top + 6.0f, rr.right - 12.0f, rr.top + 24.0f),
                  col_rgba(252, 246, 232));
        draw_text(rt, lines[i].desc, fmt_small_, D2D1::RectF(rr.left + 44.0f, rr.top + 25.0f, rr.right - 12.0f, rr.bottom - 4.0f),
                  pal.text_dim);
        y += 66.0f;
    }

    // Icon & Badge Legend (Quick Cheat Sheet)
    {
        const D2D1_RECT_F leg{x0, y + 2.0f, x1, y + 54.0f};
        if (ID2D1SolidColorBrush *bg = solid_brush(rt, with_a(pal.accent, 0.09f))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(leg, 7.0f, 7.0f), bg);
        }
        if (ID2D1SolidColorBrush *bd = solid_brush(rt, with_a(pal.accent, 0.45f))) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(leg, 7.0f, 7.0f), bd, 1.0f);
        }
        draw_text(rt, nocturne::i18n::tr("launcher.credits.legend_title", "ICON & SEAL LEGEND"),
                  fmt_pill_, D2D1::RectF(leg.left + 12.0f, leg.top + 5.0f, leg.right - 12.0f, leg.top + 21.0f), pal.accent);
        draw_text(rt, nocturne::i18n::tr("launcher.credits.legend_body",
                  "Single Ring = Tier 1–2  •  Double Ring = Tier 3+ / Creators / Supporters  •  ★2x/3x = Multi-Section  •  ★ Role = Stargazer  •  ♥ Supporter · ◈ Tester · ⚔ Bug Hunter (5+) · ⚙ Modder · ✦ Translator/Artist · ✧ Reddit · ❖ Code"),
                  fmt_small_, D2D1::RectF(leg.left + 12.0f, leg.top + 22.0f, leg.right - 12.0f, leg.bottom - 4.0f), pal.text_dim);
    }

    // Bottom quick links: Request Credit, Reddit & GitHub
    const D2D1_RECT_F r_req{x0, box.bottom - 44.0f, x0 + 216.0f, box.bottom - 14.0f};
    const D2D1_RECT_F r_red{r_req.right + 10.0f, box.bottom - 44.0f, r_req.right + 236.0f, box.bottom - 14.0f};
    const D2D1_RECT_F r_gh{r_red.right + 10.0f, box.bottom - 44.0f, r_red.right + 218.0f, box.bottom - 14.0f};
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

#endif  // _WIN32

}  // namespace launcher
