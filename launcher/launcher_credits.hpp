#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher {

enum class CreditCategory : int {
    All = 0,
    Supporters = 1,
    Testers = 2,
    Modders = 3,
    Translators = 4,
    CommunityHelpers = 5,
    SpecialThanks = 6,
};

enum class CreditSort : int {
    Featured = 0,
    AlphaAZ = 1,
    Newest = 2,
};

struct CreditEntry {
    std::string name;
    std::string role;
    std::string note;
    std::string url;
    std::string added;  // YYYY-MM-DD (used for Newest sort)
    int count = 0;      // Optional verified issue/PR count
    int tier = 1;       // 1..4 (3+ renders double-ring seal)
    bool stargazer = false;  // Bonus gold ★ flair if contributor also starred the repo
    bool manual = false;
    CreditCategory category = CreditCategory::SpecialThanks;
};

struct CommunityPoll {
    std::string title;
    std::string subtitle;
    std::string url;

    bool active() const noexcept {
        return !title.empty() && (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0);
    }
};

struct CreditsRoster {
    std::string updated;
    std::string source_label;  // "bundled" or "github"
    CommunityPoll active_poll;
    std::vector<CreditEntry> supporters;
    std::vector<CreditEntry> testers;
    std::vector<CreditEntry> modders;
    std::vector<CreditEntry> translators;
    std::vector<CreditEntry> community_helpers;
    std::vector<CreditEntry> special_thanks;

    std::size_t total_count() const noexcept {
        return supporters.size() + testers.size() + modders.size() +
               translators.size() + community_helpers.size() + special_thanks.size();
    }

    // Returns how many distinct sections a person's handle appears in (case-insensitive).
    int section_count_for(const std::string &handle) const;
};

// Parse assets/credits.json text into a CreditsRoster (safe on malformed/empty input).
bool parse_credits_json(const std::string &json_text, CreditsRoster &out_roster);

// Load bundled assets/credits.json from the Nocturne root directory.
CreditsRoster load_bundled_credits(const std::filesystem::path &root_dir);

struct MergedCreditBadge {
    CreditCategory category = CreditCategory::SpecialThanks;
    std::string role;
    std::string note;
    int count = 0;
    int tier = 1;
};

struct MergedCreditPerson {
    std::string name;
    std::string url;
    std::string newest_added;
    bool is_supporter = false;
    bool stargazer = false;
    int highest_tier = 1;
    std::vector<MergedCreditBadge> badges;
};

// Build a deduplicated per-person list combining all badges across sections, filtered and sorted.
// Featured order pins Supporters first, then highest tier / badge count, then A-Z.
std::vector<MergedCreditPerson> build_merged_credit_people(const CreditsRoster &roster,
                                                           CreditCategory filter,
                                                           CreditSort sort_mode);

// Sort a copy of a section's entries according to the active CreditSort mode.
std::vector<CreditEntry> sort_credit_entries(const std::vector<CreditEntry> &entries, CreditSort mode);

// Fetch latest assets/credits.json from GitHub for the active channel ("main" or "nightly").
// Returns true and populates out_roster on valid JSON; fails silently offline.
bool fetch_github_credits(const std::string &channel, CreditsRoster &out_roster);

}  // namespace launcher
