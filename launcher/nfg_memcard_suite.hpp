// Written by NFG.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace nfg::memcard {

using ProgressFn = std::function<void(float progress, const std::string &step)>;

inline constexpr std::size_t kPs1CardBytes = 131072u;     // 128 KiB (16 x 8 KiB blocks)
inline constexpr std::size_t kPs1BlockBytes = 8192u;
inline constexpr std::size_t kPs1GmeHeaderBytes = 3904u;  // DexDrive .gme header
inline constexpr std::size_t kPs2CardBytes = 8650752u;    // 8 MiB (16384 x 528 bytes w/ ECC)

struct Ps1SlotInfo {
    int start_block = 0;   // 1..15
    int block_count = 0;   // 1..15
    std::string filename;  // e.g. BASLUS-01051KDL00001
    std::string title;     // decoded ASCII/Shift-JIS title from icon header
    bool valid = false;
};

struct Ps1CardSummary {
    bool exists = false;
    bool valid = false;
    int used_blocks = 0;
    int free_blocks = 15;
    std::vector<Ps1SlotInfo> slots;
    std::string error;
};

struct Ps2SaveInfo {
    std::string dir_name;       // e.g. BASLUS-21041...
    std::uint32_t file_count = 0;
    std::uint64_t total_bytes = 0;
    std::uint32_t total_clusters = 0;
    std::string modified_str;   // YYYY-MM-DD HH:MM
};

struct Ps2CardSummary {
    bool exists = false;
    bool valid = false;
    std::uint32_t used_kb = 0;
    std::uint32_t free_kb = 0;
    std::uint32_t total_kb = 0;
    std::vector<Ps2SaveInfo> saves;
    std::string error;
};

// ---- PS1 Memory Card Codec (.mcr / .mcd / .srm / .gme / .mcs) ----

void format_ps1_card(std::vector<std::uint8_t> &out);
Ps1CardSummary inspect_ps1_card(const std::filesystem::path &card_path);

bool import_ps1_full_card(const std::filesystem::path &src_path,
                          const std::filesystem::path &dst_card,
                          const std::filesystem::path &backups_dir,
                          const ProgressFn &progress = nullptr,
                          std::string *msg_out = nullptr);

bool export_ps1_full_card(const std::filesystem::path &src_card,
                          const std::filesystem::path &dst_path,
                          const ProgressFn &progress = nullptr,
                          std::string *msg_out = nullptr);

bool import_ps1_mcs(const std::filesystem::path &mcs_path,
                    const std::filesystem::path &dst_card,
                    const std::filesystem::path &backups_dir,
                    const ProgressFn &progress = nullptr,
                    std::string *msg_out = nullptr);

bool export_ps1_mcs(const std::filesystem::path &src_card,
                    int start_block,
                    const std::filesystem::path &dst_mcs,
                    const ProgressFn &progress = nullptr,
                    std::string *msg_out = nullptr);

bool delete_ps1_slot(const std::filesystem::path &card_path,
                     int start_block,
                     const std::filesystem::path &backups_dir,
                     std::string *msg_out = nullptr);

// ---- PS2 Memory Card Codec (.ps2 / .psu / PCSX2 Folder Memory Cards) ----

void ps2_chunk_ecc(const std::uint8_t *chunk128, std::uint8_t *ecc3) noexcept;
void ps2_page_ecc(const std::uint8_t *page512, std::uint8_t *spare16) noexcept;
bool verify_ps2_card_ecc(const std::uint8_t *data, std::size_t size, std::string *err_out = nullptr);

void format_ps2_card(std::vector<std::uint8_t> &out);
Ps2CardSummary inspect_ps2_card(const std::filesystem::path &card_path);

bool import_ps2_full_card(const std::filesystem::path &src_ps2,
                          const std::filesystem::path &dst_card,
                          const std::filesystem::path &backups_dir,
                          const ProgressFn &progress = nullptr,
                          std::string *msg_out = nullptr);

bool export_ps2_full_card(const std::filesystem::path &src_card,
                          const std::filesystem::path &dst_ps2,
                          const ProgressFn &progress = nullptr,
                          std::string *msg_out = nullptr);

bool export_ps2_psu(const std::filesystem::path &src_card,
                    const std::string &dir_name,
                    const std::filesystem::path &dst_psu,
                    const ProgressFn &progress = nullptr,
                    std::string *msg_out = nullptr);

bool import_ps2_psu(const std::filesystem::path &src_psu,
                    const std::filesystem::path &dst_card,
                    const std::filesystem::path &backups_dir,
                    const ProgressFn &progress = nullptr,
                    std::string *msg_out = nullptr);

bool export_ps2_folder(const std::filesystem::path &src_card,
                       const std::string &dir_name,
                       const std::filesystem::path &dst_parent_dir,
                       const ProgressFn &progress = nullptr,
                       std::string *msg_out = nullptr);

bool import_ps2_folder(const std::filesystem::path &src_folder,
                       const std::filesystem::path &dst_card,
                       const std::filesystem::path &backups_dir,
                       const ProgressFn &progress = nullptr,
                       std::string *msg_out = nullptr);

bool delete_ps2_save(const std::filesystem::path &card_path,
                     const std::string &dir_name,
                     const std::filesystem::path &backups_dir,
                     std::string *msg_out = nullptr);

}  // namespace nfg::memcard
