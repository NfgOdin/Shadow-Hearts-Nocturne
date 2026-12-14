// Written by NFG.
#pragma once

// Shadow Hearts: Nocturne — Modular .nctp Card Art Pack System (100% Original NFG)
// Supports standard PKZIP archives renamed to .nctp, .zip archives, and unzipped
// folders under assets/cards/packs/, with optional pack.json manifests,
// MTG-style per-pack and per-card artist credits, 5:8 Tarot resolution validation
// (1x: 320x512, 2x: 640x1024 recommended, 4x: 1280x2048 max cap), priority stacking,
// and a 1-click .nctp archive builder.

#include "../host/card_album.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace nfg::card_packs {

inline constexpr int kBaseW = 320;
inline constexpr int kBaseH = 512;
inline constexpr int kRecW = 640;
inline constexpr int kRecH = 1024;
inline constexpr int kMaxW = 1280;
inline constexpr int kMaxH = 2048;

enum class DimStatus {
    Exact1x,
    Exact2x,
    Exact4x,
    ValidRatio,
    ExceedsCap,
    AspectMismatch,
    Invalid
};

struct ImageValidation {
    bool ok = false;
    DimStatus status = DimStatus::Invalid;
    int width = 0;
    int height = 0;
    std::string message;
};

struct CardPackInfo {
    std::string id;
    std::string name;
    std::string artist;
    std::string version = "1.0";
    std::string description;
    std::filesystem::path source_path;
    bool is_archive = false;
    bool enabled = true;
    int card_count = 0;
    bool has_card_back = false;
    std::unordered_map<std::string, std::string> card_artists;
};

struct ResolvedCardArt {
    bool found = false;
    bool from_archive = false;
    std::filesystem::path disk_path;
    std::filesystem::path archive_path;
    std::string archive_entry;
    std::string pack_id;
    std::string artist;
    std::vector<std::uint8_t> bytes;
};

struct BuildScanEntry {
    std::filesystem::path src_path;
    std::string card_id;
    std::string target_entry;
    ImageValidation dim;
};

struct BuildScanSummary {
    int total_images = 0;
    int matched_count = 0;
    int skipped_count = 0;
    int warning_count = 0;
    bool has_card_back = false;
    std::string tier_summary;
    std::vector<BuildScanEntry> matched;
    std::vector<std::string> warnings;
};

struct BuildReport {
    bool ok = false;
    std::filesystem::path out_path;
    int matched_count = 0;
    int skipped_count = 0;
    int warning_count = 0;
    std::string tier_summary;
    std::vector<std::string> warnings;
    std::string error;
};

// Pure-C++ image header dimension probe (PNG / JPEG / WebP).
bool probe_image_dimensions(const std::uint8_t *data, std::size_t size, int &out_w, int &out_h);
bool probe_image_dimensions_file(const std::filesystem::path &path, int &out_w, int &out_h);

// Validate dimensions against the 5:8 Tarot ladder (320x512, 640x1024, 1280x2048 max).
ImageValidation validate_card_dimensions(int w, int h);

// Sanitize a pack display name into a filesystem-safe stem (without extension).
std::string sanitize_pack_filename(const std::string &name);

class PackManager {
public:
    void clear();
    void scan(const std::filesystem::path &root_dir);

    const std::vector<CardPackInfo> &packs() const noexcept { return packs_; }
    std::filesystem::path packs_dir() const { return root_dir_ / "assets" / "cards" / "packs"; }

    bool set_enabled(std::size_t index, bool enabled);
    bool move_pack(std::size_t index, int delta);
    bool save_order(const std::filesystem::path &root_dir) const;

    ResolvedCardArt resolve_card(const cards::CardDef &def, bool load_bytes = true) const;
    ResolvedCardArt resolve_card_back(bool load_bytes = true) const;

    static BuildScanSummary scan_source_folder(const std::filesystem::path &src_dir);
    static BuildReport build_nctp_pack(const std::filesystem::path &src_dir,
                                       const std::filesystem::path &out_nctp_path,
                                       const std::string &name,
                                       const std::string &artist,
                                       const std::string &version = "1.0",
                                       const std::string &description = "");

private:
    struct IndexedEntry {
        std::filesystem::path disk_path;
        std::string archive_entry;
    };
    struct PackIndex {
        CardPackInfo info;
        std::unordered_map<std::string, IndexedEntry> card_entries;
        IndexedEntry card_back_entry;
    };

    std::filesystem::path root_dir_;
    std::vector<CardPackInfo> packs_;
    std::vector<PackIndex> indexed_;
};

}  // namespace nfg::card_packs
