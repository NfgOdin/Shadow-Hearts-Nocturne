// Written by NFG.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher {

enum class CreditCategory : int {
    All = 0,
    Supporters = 1,
    Testers = 2,
    FeatureArchitects = 3,
    Modders = 4,
    Translators = 5,
    CommunityHelpers = 6,
    SpecialThanks = 7,
};

enum class CreditSort : int {
    Featured = 0,
    AlphaAZ = 1,
    Newest = 2,
};

struct CreditEvidence {
    std::string ref;    // e.g. "Issue #20", "Comment on #9", "PR #14"
    std::string url;    // Direct HTTPS link to the verified issue/comment/PR
    std::string quote;  // 1-2 sentence quote showing proof for the medal
};

struct CreditEntry {
    std::string name;
    std::string role;
    std::string note;
    std::string url;
    std::string avatar_url;  // Optional explicit HTTPS avatar image URL (e.g. Reddit CDN)
    std::string added;  // YYYY-MM-DD (used for Newest sort)
    int count = 0;      // Optional verified issue/PR count
    int tier = 1;       // 1..4 (3+ renders double-ring seal)
    bool stargazer = false;  // Bonus gold ★ flair if contributor also starred the repo
    bool manual = false;
    CreditCategory category = CreditCategory::SpecialThanks;
    std::vector<CreditEvidence> evidence;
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
    std::vector<CreditEntry> feature_architects;
    std::vector<CreditEntry> modders;
    std::vector<CreditEntry> translators;
    std::vector<CreditEntry> community_helpers;
    std::vector<CreditEntry> special_thanks;

    std::size_t total_count() const noexcept {
        return supporters.size() + testers.size() + feature_architects.size() + modders.size() +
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
    std::vector<CreditEvidence> evidence;
};

struct MergedCreditPerson {
    std::string name;
    std::string url;
    std::string github_handle;  // Extracted from https://github.com/<handle> if personal profile
    std::string avatar_url;     // Optional explicit HTTPS avatar image URL (overrides GitHub avatar)
    std::string newest_added;
    bool is_supporter = false;
    bool stargazer = false;
    bool all_merit_categories = false;  // True when earned badges in all 5 merit categories (Émigré Sovereign)
    int highest_tier = 1;
    int merit_category_count = 0;       // Distinct non-supporter categories earned (0..5)
    int total_contributions = 0;        // Sum of verified counts (min 1 per earned badge)
    int rank = 0;                       // 1 = Gold, 2 = Silver, 3 = Copper, 0 = unranked
    std::vector<MergedCreditBadge> badges;

    int total_medals() const noexcept {
        return static_cast<int>(badges.size()) + (stargazer ? 1 : 0) + (all_merit_categories ? 1 : 0);
    }
};

// Extract GitHub username from a personal profile URL (returns empty for repo/non-GitHub URLs).
std::string extract_github_handle(const std::string &url);

// Resolve the remote HTTPS avatar URL (explicit avatar_url or GitHub avatar) and portable cache filename.
std::string credit_avatar_download_url(const MergedCreditPerson &person);
std::string credit_avatar_cache_filename(const MergedCreditPerson &person);

// True for the two pinned collective bottom cards ("GitHub Stargazers" & "Shadow Hearts Community").
bool is_collective_credit_entry(const std::string &name);

// Build a deduplicated per-person list combining all badges across sections (excluding pinned collective cards).
std::vector<MergedCreditPerson> build_merged_credit_people(const CreditsRoster &roster,
                                                           CreditCategory filter,
                                                           CreditSort sort_mode);

// Build ranked people for a specific category (assigns rank 1..3 for merit categories; Supporters stay unranked).
std::vector<MergedCreditPerson> build_category_credit_people(const CreditsRoster &roster,
                                                             CreditCategory category,
                                                             CreditSort sort_mode);

// Build Multi-Category Legends (people with badges in 2+ merit categories, ranked 1..3 Gold/Silver/Copper).
std::vector<MergedCreditPerson> build_multicategory_legends(const CreditsRoster &roster,
                                                            CreditSort sort_mode);

// Sort a copy of a section's entries according to the active CreditSort mode.
std::vector<CreditEntry> sort_credit_entries(const std::vector<CreditEntry> &entries, CreditSort mode);

// Fetch latest assets/credits.json from GitHub for the active channel ("main" or "nightly").
// Returns true and populates out_roster on valid JSON; fails silently offline.
bool fetch_github_credits(const std::string &channel, CreditsRoster &out_roster);

}  // namespace launcher
