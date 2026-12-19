// Written by NFG.
#include "psx/cdrom.hpp"
#include "psx/system.hpp"

#include <algorithm>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

namespace psx {

namespace {

constexpr std::uint8_t kSyncPattern[12] = {
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00
};

// Cycles between sectors: 1x = 75 sectors/sec (451,584 cyc), 2x = 150 sectors/sec (225,792 cyc).
constexpr std::uint32_t kCmdAckDelay = 12000u;
constexpr std::uint32_t kFastCmdAckDelay = 2000u;
constexpr std::uint32_t kSeekCompleteDelay = 30000u;
constexpr std::uint32_t kSectorCycles1x = 451584u;
constexpr std::uint32_t kSectorCycles2x = 225792u;
constexpr std::uint32_t kShellOpenDuration = 1200000u;  // ~2 frames of shell-open during disc swap

// Drive head travel for a long seek. psx-spx "CDROM - Response Timings" says seek
// time grows with distance and can pass a second, but gives no table, so this is a
// plain linear model: 80 cycles per sector puts a full 74 minute stroke near 0.8 s.
// Seeks inside one file stay free. Koudelka's Charlotte battle needs at least two
// frames here: its loader streams BATTLE.BIN over a coroutine that has to finish first.
constexpr std::uint32_t kSeekFreeSectors = 256u;
constexpr std::uint32_t kSeekCyclesPerSector = 80u;
constexpr std::uint32_t kSeekMaxCycles = 33868800u;      // 1 s
constexpr std::uint32_t kFastSeekFloorCycles = 1693440u; // 3 frames, the floor Fast Disc keeps

std::vector<std::string> split_tab(const std::string &line) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= line.size()) {
        const std::size_t pos = line.find('\t', start);
        if (pos == std::string::npos) {
            out.push_back(line.substr(start));
            break;
        }
        out.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

bool ends_with_ci(const std::string &s, const char *suf) noexcept {
    const std::size_t n = std::strlen(suf);
    if (s.size() < n) return false;
    const std::size_t off = s.size() - n;
    for (std::size_t i = 0; i < n; ++i) {
        unsigned char a = static_cast<unsigned char>(s[off + i]);
        unsigned char b = static_cast<unsigned char>(suf[i]);
        if (a >= 'a' && a <= 'z') a = static_cast<unsigned char>(a - ('a' - 'A'));
        if (b >= 'a' && b <= 'z') b = static_cast<unsigned char>(b - ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

std::string join_path(const std::string &a, const std::string &b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    // Absolute override path (e.g., Layer 1a mod file under games/koudelka/mods/<mod>/files/...)
    if (b[0] == '/' || b[0] == '\\' || (b.size() >= 2 && b[1] == ':')) return b;
    if (a.back() == '/' || a.back() == '\\') return a + b;
    return a + "/" + b;
}

std::vector<std::filesystem::path> discover_psx_mod_file_roots(const std::string &disc_files_root) {
    std::vector<std::filesystem::path> roots;
    std::error_code ec;
    const std::filesystem::path base_dir(disc_files_root);
    const std::filesystem::path game_dir = base_dir.parent_path();
    const std::filesystem::path mods_parent = game_dir / "mods";
    if (!std::filesystem::is_directory(mods_parent, ec)) return roots;

    std::string spec;
    if (const char *env_mods = std::getenv("PS2_ACTIVE_MODS"); env_mods && *env_mods) {
        spec = env_mods;
    } else {
        std::ifstream kf(game_dir / "keys.ini");
        std::string line;
        while (std::getline(kf, line)) {
            const std::size_t hash = line.find('#');
            if (hash != std::string::npos) line.resize(hash);
            const std::size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            while (!k.empty() && std::isspace(static_cast<unsigned char>(k.front()))) k.erase(k.begin());
            while (!k.empty() && std::isspace(static_cast<unsigned char>(k.back()))) k.pop_back();
            for (char &ch : k) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (k == "active_mods") {
                while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front()))) v.erase(v.begin());
                while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
                spec = std::move(v);
                break;
            }
        }
    }

    std::vector<std::string> ordered, disabled;
    std::size_t pos = 0;
    while (pos < spec.size()) {
        const std::size_t c = spec.find(',', pos);
        std::string tok = (c == std::string::npos) ? spec.substr(pos) : spec.substr(pos, c - pos);
        while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front()))) tok.erase(tok.begin());
        while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back()))) tok.pop_back();
        if (!tok.empty()) {
            if (tok[0] == '!' && tok.size() > 1) disabled.push_back(tok.substr(1));
            else ordered.push_back(tok);
        }
        if (c == std::string::npos) break;
        pos = c + 1;
    }
    std::vector<std::string> discovered;
    for (const auto &ment : std::filesystem::directory_iterator(mods_parent, ec)) {
        if (!ment.is_directory(ec)) continue;
        const std::string nm = ment.path().filename().string();
        if (nm == "textures" || nm == "fmv") continue;
        discovered.push_back(nm);
    }
    std::sort(discovered.begin(), discovered.end());
    for (const auto &d : discovered) {
        if (std::find(ordered.begin(), ordered.end(), d) == ordered.end() &&
            std::find(disabled.begin(), disabled.end(), d) == disabled.end()) {
            ordered.push_back(d);
        }
    }
    for (const auto &nm : ordered) {
        if (std::find(disabled.begin(), disabled.end(), nm) != disabled.end()) continue;
        const std::filesystem::path fdir = mods_parent / nm / "files";
        if (std::filesystem::is_directory(fdir, ec)) roots.push_back(fdir);
    }
    return roots;
}

std::string resolve_psx_mod_file_override(const std::vector<std::filesystem::path> &roots,
                                          const std::string &iso_path,
                                          const std::string &rel_path) {
    if (roots.empty()) return {};
    std::string clean_iso = iso_path;
    while (!clean_iso.empty() && (clean_iso.front() == '/' || clean_iso.front() == '\\')) clean_iso.erase(clean_iso.begin());
    const std::size_t semi = clean_iso.find(';');
    if (semi != std::string::npos) clean_iso.resize(semi);
    std::error_code ec;
    for (const auto &root : roots) {
        if (!clean_iso.empty()) {
            const std::filesystem::path cand = root / clean_iso;
            if (std::filesystem::is_regular_file(cand, ec)) return cand.string();
        }
        if (!rel_path.empty()) {
            const std::filesystem::path cand = root / rel_path;
            if (std::filesystem::is_regular_file(cand, ec)) return cand.string();
        }
    }
    return {};
}

}  // namespace

struct Cdrom::PrefetchWorker {
    static constexpr std::size_t kWindowBytes = 256u * 1024u;

    std::mutex mtx;
    std::condition_variable cv;
    bool stop = false;
    bool has_req = false;
    std::string req_path;
    std::uint64_t req_offset = 0;

    bool ready = false;
    std::string ready_path;
    std::uint64_t ready_offset = 0;
    std::size_t ready_len = 0;
    std::vector<std::uint8_t> ready_buf;
    std::thread worker;

    ~PrefetchWorker() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            stop = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
    }

    void run() {
        std::string open_path;
        std::FILE *fp = nullptr;
        std::vector<std::uint8_t> local_buf(kWindowBytes);
        for (;;) {
            std::string path;
            std::uint64_t offset = 0;
            {
                std::unique_lock<std::mutex> lk(mtx);
                cv.wait(lk, [this] { return stop || has_req; });
                if (stop) break;
                path = req_path;
                offset = req_offset;
                has_req = false;
            }
            if (open_path != path) {
                if (fp) { std::fclose(fp); fp = nullptr; }
                fp = std::fopen(path.c_str(), "rb");
                open_path = fp ? path : std::string{};
            }
            if (!fp) continue;
#if defined(_WIN32)
            if (_fseeki64(fp, static_cast<long long>(offset), SEEK_SET) != 0) continue;
#else
            if (fseeko(fp, static_cast<off_t>(offset), SEEK_SET) != 0) continue;
#endif
            const std::size_t got = std::fread(local_buf.data(), 1, kWindowBytes, fp);
            if (got == 0) continue;
            {
                std::lock_guard<std::mutex> lk(mtx);
                if (stop) break;
                ready_buf.swap(local_buf);
                if (local_buf.size() < kWindowBytes) local_buf.resize(kWindowBytes);
                ready_path = std::move(path);
                ready_offset = offset;
                ready_len = got;
                ready = true;
            }
        }
        if (fp) std::fclose(fp);
    }

    void schedule(const std::string &path, std::uint64_t next_offset) {
        std::lock_guard<std::mutex> lk(mtx);
        if (!worker.joinable() && !stop) {
            worker = std::thread([this] { run(); });
        }
        req_path = path;
        req_offset = next_offset;
        has_req = true;
        cv.notify_one();
    }

    bool try_take(const std::string &path, std::uint64_t byte_off, std::uint32_t count,
                  std::vector<std::uint8_t> &dst_buf, std::uint64_t &out_offset, std::size_t &out_len) {
        std::lock_guard<std::mutex> lk(mtx);
        if (!ready || ready_path != path || byte_off < ready_offset ||
            byte_off + count > ready_offset + ready_len) {
            return false;
        }
        dst_buf.swap(ready_buf);
        out_offset = ready_offset;
        out_len = ready_len;
        ready = false;
        if (out_len == kWindowBytes) {
            req_path = path;
            req_offset = out_offset + out_len;
            has_req = true;
            cv.notify_one();
        }
        return true;
    }
};

Cdrom::Cdrom() = default;
Cdrom::~Cdrom() {
    prefetch_.reset();
    for (auto &slot : large_cache_) {
        if (slot.fp) {
            std::fclose(slot.fp);
            slot.fp = nullptr;
        }
    }
}

std::uint8_t Cdrom::to_bcd(std::uint32_t v) noexcept {
    return static_cast<std::uint8_t>(((v / 10u) << 4) | (v % 10u));
}

std::uint32_t Cdrom::from_bcd(std::uint8_t bcd) noexcept {
    return static_cast<std::uint32_t>((bcd >> 4) * 10u + (bcd & 0x0Fu));
}

void Cdrom::lba_to_msf(std::uint32_t lba, std::uint8_t &m, std::uint8_t &s, std::uint8_t &f) noexcept {
    const std::uint32_t total = lba + 150u;
    const std::uint32_t mins = total / (60u * 75u);
    const std::uint32_t rem = total % (60u * 75u);
    const std::uint32_t secs = rem / 75u;
    const std::uint32_t frms = rem % 75u;
    m = to_bcd(mins);
    s = to_bcd(secs);
    f = to_bcd(frms);
}

std::uint32_t Cdrom::msf_to_lba(std::uint8_t m_bcd, std::uint8_t s_bcd, std::uint8_t f_bcd) noexcept {
    const std::uint32_t m = from_bcd(m_bcd);
    const std::uint32_t s = from_bcd(s_bcd);
    const std::uint32_t f = from_bcd(f_bcd);
    const std::uint32_t total = (m * 60u + s) * 75u + f;
    return (total >= 150u) ? (total - 150u) : 0u;
}

void Cdrom::reset() {
    index_ = 0;
    irq_enable_ = 0x1Fu;
    irq_flag_ = 0;
    mode_ = 0;
    filter_file_ = 0;
    filter_channel_ = 0;
    muted_ = false;
    motor_on_ = true;
    reading_ = false;
    seeking_ = false;
    playing_cdda_ = false;
    shell_was_opened_ = false;
    pending_swap_disc_ = 0;
    shell_open_cycles_ = 0;
    setloc_lba_ = 0;
    cur_lba_ = 0;
    read_start_lba_ = 0;
    setloc_pending_ = false;
    read_timer_ = 0;
    param_fifo_.clear();
    resp_fifo_.clear();
    irq_queue_.clear();
    data_buf_.clear();
    data_pos_ = 0;
    bfrd_enabled_ = false;
    last_raw_sector_.fill(0);
    last_loc_l_.fill(0);
    vol_ll_ = 0x80;
    vol_lr_ = 0x00;
    vol_rl_ = 0x00;
    vol_rr_ = 0x80;
    realtime_av_reading_ = false;
    form1_sectors_delivered_ = 0;
    active_str_ = {};
}

void Cdrom::clear_file_caches() {
    prefetch_.reset();
    hot_cache_.clear();
    hot_cache_lru_.clear();
    hot_cache_bytes_ = 0;
    hot_cache_hits_ = 0;
    hot_cache_misses_ = 0;
    large_win_hits_ = 0;
    large_win_misses_ = 0;
    prefetch_hits_ = 0;
    for (auto &slot : large_cache_) {
        if (slot.fp) {
            std::fclose(slot.fp);
            slot.fp = nullptr;
        }
        slot.cache_id = 0;
        slot.win_offset = 0;
        slot.win_len = 0;
    }
}

void Cdrom::clear_discs() {
    discs_.clear();
    active_disc_ = 1;
    realtime_av_reading_ = false;
    active_str_ = {};
    clear_file_caches();
}

void Cdrom::set_disc_root(const std::string &root) {
    root_dir_ = root;
    finalize_disc_entries();
    clear_file_caches();
}

void Cdrom::finalize_disc_entries() {
    std::unordered_map<std::string, std::uint32_t> path_ids;
    std::uint32_t next_id = 1u;
    for (auto &d : discs_) {
        std::sort(d.entries.begin(), d.entries.end(),
                  [](const Entry &a, const Entry &b) { return a.start_lba < b.start_lba; });
        for (auto &e : d.entries) {
            e.is_realtime_av = ends_with_ci(e.iso_path, ".MCF") ||
                               ends_with_ci(e.iso_path, ".STR") ||
                               ends_with_ci(e.iso_path, ".XA");
            if (e.kind == StorageKind::Fill || e.rel_path.empty()) {
                e.resolved_path.clear();
                e.cache_id = 0;
                continue;
            }
            e.resolved_path = join_path(root_dir_, e.rel_path);
            auto [it, inserted] = path_ids.emplace(e.resolved_path, next_id);
            if (inserted) ++next_id;
            e.cache_id = it->second;
        }
    }
}

void Cdrom::add_disc(DiscImage disc) {
    std::sort(disc.entries.begin(), disc.entries.end(),
              [](const Entry &a, const Entry &b) { return a.start_lba < b.start_lba; });
    bool replaced = false;
    for (auto &existing : discs_) {
        if (existing.disc_num == disc.disc_num) {
            existing = std::move(disc);
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        discs_.push_back(std::move(disc));
        std::sort(discs_.begin(), discs_.end(),
                  [](const DiscImage &a, const DiscImage &b) { return a.disc_num < b.disc_num; });
    }
    finalize_disc_entries();
    clear_file_caches();
}

bool Cdrom::load_manifest(const std::string &disc_files_root, std::string *err_out) {
    const std::string manifest_path = join_path(disc_files_root, "disc_manifest.tsv");
    std::ifstream ifs(manifest_path);
    if (!ifs.is_open()) {
        if (err_out) *err_out = "Cannot open disc_manifest.tsv at " + manifest_path;
        return false;
    }

    clear_discs();
    root_dir_ = disc_files_root;
    const std::vector<std::filesystem::path> mod_file_roots = discover_psx_mod_file_roots(disc_files_root);
    std::size_t mod_overridden_files = 0;
    struct GrownOverride {
        int disc_num = 0;
        Entry slot;
        std::uint32_t sectors = 0;
    };
    std::vector<GrownOverride> grown_overrides;

    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto cols = split_tab(line);
        if (cols.empty()) continue;

        if (cols[0] == "DISC" && cols.size() >= 4) {
            DiscImage img;
            img.disc_num = std::atoi(cols[1].c_str());
            img.disc_id = cols[2];
            if (cols.size() >= 7) {
                // koudelka_prepare.py format: DISC  disc_num  disc_id  boot_exe  total_sectors  meta_sectors  meta_rel_path
                img.boot_exe = cols[3];
                img.total_sectors = static_cast<std::uint32_t>(std::strtoul(cols[4].c_str(), nullptr, 10));
                const std::uint32_t meta_secs = static_cast<std::uint32_t>(std::strtoul(cols[5].c_str(), nullptr, 10));
                if (meta_secs > 0 && !cols[6].empty()) {
                    Entry me;
                    me.start_lba = 0;
                    me.end_lba = meta_secs;
                    me.size_bytes = meta_secs * 2352u;
                    me.kind = StorageKind::Meta;
                    me.iso_path = "@ISO_META";
                    me.rel_path = cols[6];
                    img.entries.push_back(std::move(me));
                }
            } else {
                img.total_sectors = static_cast<std::uint32_t>(std::strtoul(cols[3].c_str(), nullptr, 10));
            }
            add_disc(std::move(img));
            continue;
        }

        if (cols[0] == "FILE" && cols.size() >= 8) {
            // koudelka_prepare.py format: FILE  disc  lba  sectors  size_bytes  storage_mode  iso_path  rel_path  [sha256]
            const int dnum = std::atoi(cols[1].c_str());
            if (dnum <= 0) continue;
            DiscImage *img = nullptr;
            for (auto &d : discs_) {
                if (d.disc_num == dnum) { img = &d; break; }
            }
            if (!img) {
                DiscImage created;
                created.disc_num = dnum;
                add_disc(std::move(created));
                for (auto &d : discs_) {
                    if (d.disc_num == dnum) { img = &d; break; }
                }
            }
            Entry e;
            e.start_lba = static_cast<std::uint32_t>(std::strtoul(cols[2].c_str(), nullptr, 10));
            const std::uint32_t secs = static_cast<std::uint32_t>(std::strtoul(cols[3].c_str(), nullptr, 10));
            e.end_lba = e.start_lba + secs;
            e.size_bytes = static_cast<std::uint32_t>(std::strtoul(cols[4].c_str(), nullptr, 10));
            const std::string &sm = cols[5];
            if (sm == "F1" || sm == "FORM1") {
                e.kind = StorageKind::Form1;
            } else if (sm == "RAW2352") {
                e.kind = StorageKind::Raw2352;
            } else if (sm == "META") {
                e.kind = StorageKind::Meta;
            } else if (sm.rfind("FILL:", 0) == 0) {
                e.kind = StorageKind::Fill;
                e.fill_byte = static_cast<std::uint8_t>(std::strtoul(sm.c_str() + 5, nullptr, 16));
            } else {
                continue;
            }
            e.iso_path = cols[6];
            e.rel_path = cols[7];
            if (e.kind == StorageKind::Form1 || e.kind == StorageKind::Raw2352) {
                const std::string ov = resolve_psx_mod_file_override(mod_file_roots, e.iso_path, e.rel_path);
                if (!ov.empty()) {
                    e.rel_path = ov;
                    e.is_mod_override = true;
                    ++mod_overridden_files;
                    if (e.kind == StorageKind::Raw2352) {
                        std::error_code fec;
                        const std::uintmax_t ov_bytes = std::filesystem::file_size(ov, fec);
                        const std::uintmax_t ov_secs = fec ? 0u : ov_bytes / 2352u;
                        if (ov_secs > secs && ov_secs < 0x100000u) {
                            grown_overrides.push_back({dnum, e, static_cast<std::uint32_t>(ov_secs)});
                        }
                    }
                }
            }
            if (e.end_lba > img->total_sectors) img->total_sectors = e.end_lba;
            img->entries.push_back(std::move(e));
            continue;
        }

        // koudelka_prepare.py FILL format: FILL  disc  start_lba  sectors  size_bytes  F1  iso_path  fill_hex
        if (cols[0] == "FILL" && cols.size() >= 8) {
            const int dnum = std::atoi(cols[1].c_str());
            if (dnum <= 0) continue;
            DiscImage *img = nullptr;
            for (auto &d : discs_) {
                if (d.disc_num == dnum) { img = &d; break; }
            }
            if (!img) {
                DiscImage created;
                created.disc_num = dnum;
                add_disc(std::move(created));
                for (auto &d : discs_) {
                    if (d.disc_num == dnum) { img = &d; break; }
                }
            }
            Entry e;
            e.start_lba = static_cast<std::uint32_t>(std::strtoul(cols[2].c_str(), nullptr, 10));
            const std::uint32_t sectors = static_cast<std::uint32_t>(std::strtoul(cols[3].c_str(), nullptr, 10));
            e.end_lba = e.start_lba + sectors;
            e.size_bytes = static_cast<std::uint32_t>(std::strtoul(cols[4].c_str(), nullptr, 10));
            e.kind = StorageKind::Fill;
            e.iso_path = cols[6];
            e.fill_byte = static_cast<std::uint8_t>(std::strtoul(cols[7].c_str(), nullptr, 16));
            if (e.end_lba > img->total_sectors) img->total_sectors = e.end_lba;
            img->entries.push_back(std::move(e));
            continue;
        }

        // Synthetic 7-column format: disc  start_lba  end_lba  size_bytes  kind  iso_path  rel_path_or_fill
        if (cols.size() >= 7) {
            const int dnum = std::atoi(cols[0].c_str());
            if (dnum <= 0) continue;
            DiscImage *img = nullptr;
            for (auto &d : discs_) {
                if (d.disc_num == dnum) { img = &d; break; }
            }
            if (!img) {
                DiscImage created;
                created.disc_num = dnum;
                add_disc(std::move(created));
                for (auto &d : discs_) {
                    if (d.disc_num == dnum) { img = &d; break; }
                }
            }
            Entry e;
            e.start_lba = static_cast<std::uint32_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
            e.end_lba = static_cast<std::uint32_t>(std::strtoul(cols[2].c_str(), nullptr, 10));
            e.size_bytes = static_cast<std::uint32_t>(std::strtoul(cols[3].c_str(), nullptr, 10));
            if (cols[4] == "META") {
                e.kind = StorageKind::Meta;
            } else if (cols[4] == "FORM1") {
                e.kind = StorageKind::Form1;
            } else if (cols[4] == "RAW2352") {
                e.kind = StorageKind::Raw2352;
            } else if (cols[4] == "FILL") {
                e.kind = StorageKind::Fill;
            } else {
                continue;
            }
            e.iso_path = cols[5];
            if (e.kind == StorageKind::Fill) {
                e.fill_byte = static_cast<std::uint8_t>(std::strtoul(cols[6].c_str(), nullptr, 16));
            } else {
                e.rel_path = cols[6];
            }
            if (e.end_lba > img->total_sectors) {
                img->total_sectors = e.end_lba;
            }
            img->entries.push_back(std::move(e));
        }
    }

    // Longer replacement streams (a prototype cut of a movie, say) can't fit their old slot
    // without running into the next file, so each gets its own space past the disc end.
    for (const GrownOverride &g : grown_overrides) {
        DiscImage *img = nullptr;
        for (auto &d : discs_) {
            if (d.disc_num == g.disc_num) { img = &d; break; }
        }
        if (!img) continue;
        constexpr std::uint32_t kGapSectors = 150u;
        Entry moved = g.slot;
        moved.start_lba = img->total_sectors + kGapSectors;
        moved.end_lba = moved.start_lba + g.sectors;
        moved.size_bytes = g.sectors * 2352u;
        img->redirects.push_back({g.slot.start_lba, g.slot.end_lba, moved.start_lba});
        img->total_sectors = moved.end_lba;
        std::fprintf(stderr, "[psx-cdrom] disc %d: %s override is %u sectors (slot holds %u), placed at LBA %u\n",
                     g.disc_num, g.slot.iso_path.c_str(), g.sectors, g.slot.end_lba - g.slot.start_lba, moved.start_lba);
        img->entries.push_back(std::move(moved));
    }

    finalize_disc_entries();

    if (discs_.empty()) {
        if (err_out) *err_out = "disc_manifest.tsv contained zero discs";
        return false;
    }
    active_disc_ = discs_.front().disc_num;
    if (mod_overridden_files > 0) {
        std::fprintf(stderr, "[psx-cdrom] Layer 1a mods overrode %zu disc file(s)\n", mod_overridden_files);
    }
    return true;
}

const Cdrom::DiscImage *Cdrom::find_disc(int disc_num) const noexcept {
    for (const auto &d : discs_) {
        if (d.disc_num == disc_num) return &d;
    }
    return nullptr;
}

std::uint32_t Cdrom::redirect_lba(std::uint32_t lba) const noexcept {
    const DiscImage *disc = find_disc(active_disc_);
    if (!disc) return lba;
    for (const auto &r : disc->redirects) {
        if (lba >= r.from_start && lba < r.from_end) return r.to_start + (lba - r.from_start);
    }
    return lba;
}

std::string Cdrom::active_boot_exe() const {
    const DiscImage *disc = find_disc(active_disc_);
    return disc ? disc->boot_exe : std::string{};
}

char Cdrom::active_region_letter() const noexcept {
    const DiscImage *disc = find_disc(active_disc_);
    if (!disc || disc->boot_exe.size() < 4) return 'A';
    auto up = [](char c) noexcept -> char {
        return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
    };
    const char c0 = up(disc->boot_exe[0]);
    const char c1 = up(disc->boot_exe[1]);
    const char c2 = up(disc->boot_exe[2]);
    const char c3 = up(disc->boot_exe[3]);
    if (c0 == 'S' && (c1 == 'L' || c1 == 'C')) {
        if (c2 == 'E' && c3 == 'S') return 'E';  // PAL (SCEE)
        if (c2 == 'P' && (c3 == 'S' || c3 == 'M')) return 'I';  // NTSC-J (SCEI)
        if (c2 == 'U' && c3 == 'S') return 'A';  // NTSC-U (SCEA)
    }
    return 'A';
}

bool Cdrom::is_fast_data_lba(std::uint32_t lba) const noexcept {
    if (!fast_loading_) return false;
    // Never accelerate XA-ADPCM real-time audio (mode bit 6) or 2340-byte raw STR FMV reads (mode bit 5)
    if ((mode_ & 0x60u) != 0u) return false;
    const DiscImage *disc = find_disc(active_disc_);
    if (!disc) return false;
    auto it = std::upper_bound(disc->entries.begin(), disc->entries.end(), lba,
                               [](std::uint32_t target, const Entry &e) { return target < e.start_lba; });
    if (it != disc->entries.begin()) {
        --it;
        if (lba >= it->start_lba && lba < it->end_lba) {
            // Never accelerate real-time streamed motion-capture/voice cutscenes (.MCF) or AV streams (.STR/.XA).
            if (it->is_realtime_av) return false;
            return it->kind == StorageKind::Form1 || it->kind == StorageKind::Meta || it->kind == StorageKind::Fill;
        }
    }
    return false;
}

std::uint32_t Cdrom::sector_period_cycles(std::uint32_t lba) const noexcept {
    const std::uint32_t base = (mode_ & 0x80u) ? kSectorCycles2x : kSectorCycles1x;
    return is_fast_data_lba(lba) ? std::max<std::uint32_t>(1u, base / fast_load_divisor_) : base;
}

std::uint32_t Cdrom::seek_delay_cycles() const noexcept {
    return is_fast_data_lba(cur_lba_) ? std::max<std::uint32_t>(1u, kSeekCompleteDelay / fast_load_divisor_) : kSeekCompleteDelay;
}

std::uint32_t Cdrom::head_travel_cycles(std::uint32_t from_lba, std::uint32_t to_lba) const noexcept {
    const std::uint32_t dist = (to_lba > from_lba) ? to_lba - from_lba : from_lba - to_lba;
    if (dist <= kSeekFreeSectors) return 0u;
    const std::uint64_t raw = static_cast<std::uint64_t>(dist) * kSeekCyclesPerSector;
    const std::uint32_t travel = static_cast<std::uint32_t>(std::min<std::uint64_t>(raw, kSeekMaxCycles));
    if (!is_fast_data_lba(to_lba)) return travel;
    // Fast Disc shortens the seek too, but never below the floor games can rely on.
    return std::max(travel / fast_load_divisor_, std::min(travel, kFastSeekFloorCycles));
}

std::uint32_t Cdrom::cmd_ack_delay() const noexcept {
    const std::uint32_t target_lba = setloc_pending_ ? setloc_lba_ : cur_lba_;
    if (fast_loading_ && !playing_cdda_ && !active_str_.active && !realtime_av_reading_ &&
        (mode_ & 0x60u) == 0u && is_fast_data_lba(target_lba)) {
        return kFastCmdAckDelay;
    }
    return kCmdAckDelay;
}

bool Cdrom::is_fast_data_reading() const noexcept {
    return reading_ && !playing_cdda_ && !is_realtime_stream_active() && is_fast_data_lba(cur_lba_);
}

std::uint32_t Cdrom::disc_total_sectors(int disc_num) const {
    const DiscImage *d = find_disc(disc_num);
    return d ? d->total_sectors : 0u;
}

bool Cdrom::find_file(int disc_num, const std::string &iso_path, std::uint32_t &start_lba, std::uint32_t &size_bytes) const {
    const auto norm = [](const std::string &p) {
        std::string s = p;
        if (const std::size_t semi = s.find(';'); semi != std::string::npos) s.resize(semi);
        while (!s.empty() && (s.front() == '/' || s.front() == '\\')) s.erase(s.begin());
        for (char &c : s) {
            if (c == '\\') c = '/';
            else if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        return s;
    };
    const DiscImage *d = find_disc(disc_num);
    if (!d) return false;
    const std::string want = norm(iso_path);
    for (const auto &e : d->entries) {
        if (e.kind == StorageKind::Meta || e.kind == StorageKind::Fill) continue;
        if (norm(e.iso_path) != want) continue;
        start_lba = e.start_lba;
        size_bytes = e.size_bytes ? e.size_bytes : (e.end_lba - e.start_lba) * 2048u;
        return true;
    }
    return false;
}

bool Cdrom::set_active_disc_immediate(int disc_num) {
    if (!find_disc(disc_num)) return false;
    active_disc_ = disc_num;
    pending_swap_disc_ = 0;
    shell_open_cycles_ = 0;
    return true;
}

bool Cdrom::swap_disc(int disc_num) {
    if (!find_disc(disc_num)) return false;
    pending_swap_disc_ = disc_num;
    shell_open_cycles_ = kShellOpenDuration;
    shell_was_opened_ = true;
    reading_ = false;
    seeking_ = false;
    playing_cdda_ = false;
    active_str_ = {};
    return true;
}

bool Cdrom::read_sector_raw2352(int disc_num, std::uint32_t lba, std::uint8_t out[2352]) const {
    std::memset(out, 0, 2352);
    const DiscImage *disc = find_disc(disc_num);
    if (!disc || lba >= disc->total_sectors) return false;

    // Synthesize standard Mode 2 header (sync + MSF + mode=2)
    std::memcpy(out, kSyncPattern, 12);
    lba_to_msf(lba, out[12], out[13], out[14]);
    out[15] = 0x02u;  // Mode 2

    // Binary search for matching entry where start_lba <= lba < end_lba
    auto it = std::upper_bound(disc->entries.begin(), disc->entries.end(), lba,
                               [](std::uint32_t target, const Entry &e) { return target < e.start_lba; });
    if (it != disc->entries.begin()) {
        --it;
        if (lba >= it->start_lba && lba < it->end_lba) {
            const std::uint32_t rel_sec = lba - it->start_lba;
            if (it->kind == StorageKind::Fill) {
                // Default Mode 2 Form 1 subheader: 00 00 08 00 (data)
                out[16] = 0x00; out[17] = 0x00; out[18] = 0x08; out[19] = 0x00;
                std::memcpy(out + 20, out + 16, 4);
                std::memset(out + 24, it->fill_byte, 2048);
                return true;
            }

            // Wave 4: Zero-alloc pre-resolved path + 64 MiB byte-budgeted O(1) hot-file LRU RAM cache (<= 16 MiB)
            // + 4-slot 256 KiB sliding read-ahead window (> 16 MiB) with async background PrefetchWorker.
            const std::string fallback_path = it->resolved_path.empty() ? join_path(root_dir_, it->rel_path) : std::string{};
            const std::string &full_path = it->resolved_path.empty() ? fallback_path : it->resolved_path;
            const std::uint32_t stride = (it->kind == StorageKind::Form1) ? 2048u : 2352u;
            const std::uint64_t byte_off = static_cast<std::uint64_t>(rel_sec) * stride;

            auto read_slice = [&](std::uint8_t *dst, std::uint32_t count) -> bool {
                ++cache_tick_;
                if (it->cache_id != 0u && it->size_bytes <= kHotFileMaxBytes) {
                    auto hit = hot_cache_.find(it->cache_id);
                    if (hit == hot_cache_.end()) {
                        ++hot_cache_misses_;
                        std::ifstream ifs(full_path, std::ios::binary | std::ios::ate);
                        if (!ifs.is_open()) return false;
                        const std::streamsize fsz = ifs.tellg();
                        if (fsz < 0) return false;
                        const std::size_t need = static_cast<std::size_t>(fsz);
                        if (need <= kHotFileMaxBytes) {
                            while (!hot_cache_lru_.empty() &&
                                   (hot_cache_bytes_ + need > kHotCacheMaxBytes || hot_cache_.size() >= 256u)) {
                                const std::uint32_t vic_id = hot_cache_lru_.back();
                                hot_cache_lru_.pop_back();
                                auto vit = hot_cache_.find(vic_id);
                                if (vit != hot_cache_.end()) {
                                    hot_cache_bytes_ -= vit->second.bytes.size();
                                    hot_cache_.erase(vit);
                                }
                            }
                            HotCacheSlot slot;
                            slot.last_tick = cache_tick_;
                            slot.bytes.resize(need);
                            ifs.seekg(0, std::ios::beg);
                            if (need > 0u) ifs.read(reinterpret_cast<char *>(slot.bytes.data()), static_cast<std::streamsize>(need));
                            hot_cache_lru_.push_front(it->cache_id);
                            slot.lru_it = hot_cache_lru_.begin();
                            hot_cache_bytes_ += need;
                            hit = hot_cache_.emplace(it->cache_id, std::move(slot)).first;
                        }
                    } else {
                        ++hot_cache_hits_;
                        if (hit->second.lru_it != hot_cache_lru_.begin()) {
                            hot_cache_lru_.splice(hot_cache_lru_.begin(), hot_cache_lru_, hit->second.lru_it);
                        }
                        hit->second.last_tick = cache_tick_;
                    }
                    if (hit != hot_cache_.end()) {
                        if (byte_off >= hit->second.bytes.size()) return false;
                        const std::size_t avail = std::min<std::size_t>(
                            count, hit->second.bytes.size() - static_cast<std::size_t>(byte_off));
                        std::memcpy(dst, hit->second.bytes.data() + byte_off, avail);
                        return true;
                    }
                }
                constexpr std::size_t kLargeWindowBytes = 256u * 1024u;
                LargeWindowSlot *wslot = nullptr;
                std::size_t victim = 0;
                for (std::size_t s = 0; s < large_cache_.size(); ++s) {
                    if (it->cache_id != 0u && large_cache_[s].cache_id == it->cache_id) {
                        wslot = &large_cache_[s];
                        break;
                    }
                    if (large_cache_[s].cache_id == 0u) {
                        victim = s;
                    } else if (large_cache_[victim].cache_id != 0u &&
                               large_cache_[s].last_tick < large_cache_[victim].last_tick) {
                        victim = s;
                    }
                }
                if (!wslot) {
                    wslot = &large_cache_[victim];
                    if (wslot->fp) {
                        std::fclose(wslot->fp);
                        wslot->fp = nullptr;
                    }
                    wslot->cache_id = it->cache_id;
                    wslot->win_offset = 0;
                    wslot->win_len = 0;
                }
                wslot->last_tick = cache_tick_;
                if (wslot->win_len == 0 || byte_off < wslot->win_offset ||
                    byte_off + count > wslot->win_offset + wslot->win_len) {
                    if (!prefetch_) prefetch_ = std::make_unique<PrefetchWorker>();
                    if (!prefetch_->try_take(full_path, byte_off, count, wslot->win_bytes, wslot->win_offset, wslot->win_len)) {
                        ++large_win_misses_;
                        if (!wslot->fp) {
                            wslot->fp = std::fopen(full_path.c_str(), "rb");
                            if (!wslot->fp) return false;
                        }
#if defined(_WIN32)
                        if (_fseeki64(wslot->fp, static_cast<long long>(byte_off), SEEK_SET) != 0) return false;
#else
                        if (fseeko(wslot->fp, static_cast<off_t>(byte_off), SEEK_SET) != 0) return false;
#endif
                        if (wslot->win_bytes.size() < kLargeWindowBytes) wslot->win_bytes.resize(kLargeWindowBytes);
                        const std::size_t got = std::fread(wslot->win_bytes.data(), 1, kLargeWindowBytes, wslot->fp);
                        if (got == 0) return false;
                        wslot->win_offset = byte_off;
                        wslot->win_len = got;
                        if (got == kLargeWindowBytes) {
                            prefetch_->schedule(full_path, byte_off + kLargeWindowBytes);
                        }
                    } else {
                        ++prefetch_hits_;
                    }
                } else {
                    ++large_win_hits_;
                }
                if (byte_off < wslot->win_offset || byte_off >= wslot->win_offset + wslot->win_len) return false;
                const std::size_t rel = static_cast<std::size_t>(byte_off - wslot->win_offset);
                const std::size_t avail = std::min<std::size_t>(count, wslot->win_len - rel);
                std::memcpy(dst, wslot->win_bytes.data() + rel, avail);
                return avail > 0;
            };

            if (it->kind == StorageKind::Meta) {
                return read_slice(out, 2352u);
            }
            if (it->kind == StorageKind::Raw2352) {
                if (!read_slice(out, 2352u)) return false;
                if (it->is_mod_override) {
                    lba_to_msf(lba, out[12], out[13], out[14]);
                }
                return true;
            }

            if (it->kind == StorageKind::Form1) {
                // Mode 2 Form 1: 8-byte XA subheader + 2048 bytes user data
                const bool is_last = (lba + 1u == it->end_lba);
                const std::uint8_t submode = is_last ? 0x89u : 0x08u;  // Data (+ EOR/EOF on final sector)
                out[16] = 0x00; out[17] = 0x00; out[18] = submode; out[19] = 0x00;
                std::memcpy(out + 20, out + 16, 4);
                return read_slice(out + 24, 2048u);
            }
        }
    }

    // Gap / unreferenced padding sector: zero-filled Mode 2 Form 1
    out[16] = 0x00; out[17] = 0x00; out[18] = 0x08; out[19] = 0x00;
    std::memcpy(out + 20, out + 16, 4);
    return true;
}

bool Cdrom::read_sector_user2048(int disc_num, std::uint32_t lba, std::uint8_t out[2048]) const {
    std::uint8_t raw[2352];
    if (!read_sector_raw2352(disc_num, lba, raw)) return false;
    std::memcpy(out, raw + 24, 2048);
    return true;
}

std::uint8_t Cdrom::status_byte() const noexcept {
    std::uint8_t st = 0;
    if (motor_on_ && shell_open_cycles_ == 0) st |= 0x02u;  // Motor On
    if (shell_open_cycles_ > 0 || shell_was_opened_) st |= 0x10u;  // Shell Open
    if (reading_) st |= 0x20u;                              // Reading
    if (seeking_) st |= 0x40u;                              // Seeking
    if (playing_cdda_) st |= 0x80u;                         // Playing CD-DA
    return st;
}

void Cdrom::queue_irq(std::uint8_t type, std::initializer_list<std::uint8_t> resp, std::uint32_t delay_cycles) {
    PendingIrq p;
    p.type = type;
    p.resp.assign(resp.begin(), resp.end());
    p.delay_cycles = delay_cycles;
    irq_queue_.push_back(std::move(p));
}

void Cdrom::update_irq_line(System &sys) {
    if ((irq_flag_ & irq_enable_ & 0x1Fu) != 0) {
        sys.hw.raise_irq(sys, kIrqCdrom);
    }
}

std::uint8_t Cdrom::read_reg(std::uint32_t offset) {
    switch (offset & 3u) {
    case 0: {  // Status register (all indices)
        std::uint8_t st = index_ & 3u;
        if (param_fifo_.empty()) st |= (1u << 3);             // PRMEMPT
        if (param_fifo_.size() < 16u) st |= (1u << 4);        // PRMWRDY
        if (!resp_fifo_.empty()) st |= (1u << 5);             // RSLRRDY
        if (bfrd_enabled_ && data_pos_ < data_buf_.size()) st |= (1u << 6);  // DRQSTS
        return st;
    }
    case 1: {  // Response FIFO (all indices)
        if (resp_fifo_.empty()) return 0;
        const std::uint8_t v = resp_fifo_.front();
        resp_fifo_.pop_front();
        return v;
    }
    case 2: {  // Data FIFO (all indices)
        if (bfrd_enabled_ && data_pos_ < data_buf_.size()) {
            return data_buf_[data_pos_++];
        }
        return 0;
    }
    case 3: {
        if ((index_ & 1u) == 0) {
            return static_cast<std::uint8_t>(irq_enable_ | 0xE0u);  // Index 0/2: Interrupt Enable
        }
        return static_cast<std::uint8_t>(irq_flag_ | 0xE0u);        // Index 1/3: Interrupt Flag
    }
    default:
        return 0;
    }
}

std::uint32_t Cdrom::read_dma32() {
    std::uint32_t w = 0;
    for (int i = 0; i < 4; ++i) {
        std::uint8_t b = 0;
        if (data_pos_ < data_buf_.size()) {
            b = data_buf_[data_pos_++];
        }
        w |= static_cast<std::uint32_t>(b) << (i * 8);
    }
    return w;
}

void Cdrom::write_reg(System &sys, std::uint32_t offset, std::uint8_t val) {
    const std::uint32_t reg = offset & 3u;
    if (reg == 0) {
        index_ = val & 3u;
        return;
    }

    switch (index_) {
    case 0:
        if (reg == 1) {
            execute_command(sys, val);
        } else if (reg == 2) {
            if (param_fifo_.size() < 16u) param_fifo_.push_back(val);
        } else if (reg == 3) {
            // Request register: bit 7 = BFRD (want data)
            const bool want_data = (val & 0x80u) != 0;
            if (want_data && !bfrd_enabled_) {
                bfrd_enabled_ = true;
                data_pos_ = 0;
            } else if (!want_data) {
                bfrd_enabled_ = false;
                data_pos_ = data_buf_.size();
            }
        }
        break;

    case 1:
        if (reg == 2) {
            irq_enable_ = val & 0x1Fu;
            update_irq_line(sys);
        } else if (reg == 3) {
            if (val & 0x40u) param_fifo_.clear();
            irq_flag_ &= static_cast<std::uint8_t>(~(val & 0x1Fu));
            // If another IRQ is waiting and current flag cleared, dispatch promptly on next tick.
        }
        break;

    case 2:
        if (reg == 2) vol_ll_ = val;
        else if (reg == 3) vol_lr_ = val;
        break;

    case 3:
        if (reg == 1) vol_rr_ = val;
        else if (reg == 2) vol_rl_ = val;
        break;
    }
}

void Cdrom::execute_command(System &sys, std::uint8_t cmd) {
    auto pop_param = [&]() -> std::uint8_t {
        if (param_fifo_.empty()) return 0;
        const std::uint8_t v = param_fifo_.front();
        param_fifo_.pop_front();
        return v;
    };

    const std::uint8_t st = status_byte();

    switch (cmd) {
    case 0x01:  // Getstat
        shell_was_opened_ = false;
        queue_irq(3, {st}, kCmdAckDelay);
        break;

    case 0x02: {  // Setloc (amm, ass, asect)
        const std::uint8_t m = pop_param();
        const std::uint8_t s = pop_param();
        const std::uint8_t f = pop_param();
        setloc_lba_ = redirect_lba(msf_to_lba(m, s, f));
        setloc_pending_ = true;
        pending_swap_disc_ = 0;
        queue_irq(3, {st}, cmd_ack_delay());
        break;
    }

    case 0x03:  // Play (CD-DA)
        if (!param_fifo_.empty()) pop_param();
        if (setloc_pending_) { cur_lba_ = setloc_lba_; setloc_pending_ = false; }
        playing_cdda_ = true;
        reading_ = false;
        seeking_ = false;
        queue_irq(3, {status_byte()}, kCmdAckDelay);
        break;

    case 0x04:  // Forward
    case 0x05:  // Backward
        queue_irq(3, {st}, kCmdAckDelay);
        break;

    case 0x06:  // ReadN
    case 0x1B:  // ReadS
    {
        const std::uint32_t seek_from = cur_lba_;
        if (setloc_pending_) { cur_lba_ = setloc_lba_; setloc_pending_ = false; }
        read_start_lba_ = cur_lba_;
        // Debug only: NFG_CD_LOG=1 prints every read start (research, e.g. which file a menu loads).
        static const bool s_cd_log = [] { const char *v = std::getenv("NFG_CD_LOG"); return v && *v && *v != '0'; }();
        if (s_cd_log) {
            const char *file = "?";
            std::uint32_t at = 0;
            if (const DiscImage *d = find_disc(active_disc_)) {
                for (const auto &e : d->entries)
                    if (cur_lba_ >= e.start_lba && cur_lba_ < e.end_lba) { file = e.iso_path.c_str(); at = cur_lba_ - e.start_lba; break; }
            }
            std::fprintf(stderr, "[cd] read lba=%u mode=%02X file=%s +%u\n", static_cast<unsigned>(cur_lba_),
                         static_cast<unsigned>(mode_), file, static_cast<unsigned>(at));
        }
        pending_swap_disc_ = 0;
        realtime_av_reading_ = ((mode_ & 0x60u) != 0u);
        motor_on_ = true;
        reading_ = true;
        seeking_ = false;
        playing_cdda_ = false;
        read_timer_ = sector_period_cycles(cur_lba_) + head_travel_cycles(seek_from, cur_lba_);
        queue_irq(3, {status_byte()}, cmd_ack_delay());
        break;
    }

    case 0x07:  // MotorOn
        motor_on_ = true;
        queue_irq(3, {st}, kCmdAckDelay);
        queue_irq(2, {status_byte()}, kSeekCompleteDelay);
        break;

    case 0x08:  // Stop
        reading_ = false;
        seeking_ = false;
        playing_cdda_ = false;
        realtime_av_reading_ = false;
        active_str_ = {};
        queue_irq(3, {st}, kCmdAckDelay);
        motor_on_ = false;
        queue_irq(2, {status_byte()}, kSeekCompleteDelay);
        // Koudelka (NTSC-U) ends the DISK/DISK<N>.TX8 read with Setmode + Stop, not Pause, then polls Getstat on its
        // insert-disc screen until the lid opens and closes (measured 2026-12-08 at the disc 1 to 2 break). So the
        // queued swap has to fire here too, or the player is left to swap by hand.
        if (pending_swap_disc_ > 0 && pending_swap_disc_ != active_disc_ && shell_open_cycles_ == 0) {
            swap_disc(pending_swap_disc_);
        }
        break;

    case 0x09: { // Pause
        const std::uint32_t pause_ack = cmd_ack_delay();
        queue_irq(3, {st}, pause_ack);
        reading_ = false;
        seeking_ = false;
        playing_cdda_ = false;
        realtime_av_reading_ = false;
        active_str_ = {};
        queue_irq(2, {status_byte()}, kSeekCompleteDelay);
        // If an automatic Koudelka disc swap was queued on completion of DISK/DISK<N>.TX8, execute it now!
        if (pending_swap_disc_ > 0 && pending_swap_disc_ != active_disc_ && shell_open_cycles_ == 0) {
            swap_disc(pending_swap_disc_);
        }
        break;
    }

    case 0x0A:  // Init
        reading_ = false;
        seeking_ = false;
        playing_cdda_ = false;
        realtime_av_reading_ = false;
        active_str_ = {};
        // psx-spx, cdromdrive.md "Init - Command 0Ah": Sets mode=20h. Koudelka's battle load retry sends no
        // Setmode and only recovers with the 20h bit set; left in mode 0 it re-reads the same files forever.
        mode_ = 0x20u;
        motor_on_ = true;
        queue_irq(3, {st}, kCmdAckDelay);
        queue_irq(2, {status_byte()}, kSeekCompleteDelay);
        break;

    case 0x0B:  // Mute
        muted_ = true;
        queue_irq(3, {st}, kCmdAckDelay);
        break;

    case 0x0C:  // Demute
        muted_ = false;
        queue_irq(3, {st}, kCmdAckDelay);
        break;

    case 0x0D:  // Setfilter (file, channel)
        filter_file_ = pop_param();
        filter_channel_ = pop_param();
        queue_irq(3, {st}, kCmdAckDelay);
        break;

    case 0x0E:  // Setmode (mode)
        mode_ = pop_param();
        queue_irq(3, {st}, kCmdAckDelay);
        break;

    case 0x0F:  // Getparam
        queue_irq(3, {st, mode_, 0x00u, filter_file_, filter_channel_}, kCmdAckDelay);
        break;

    case 0x10:  // GetlocL (amm, ass, asect, mode, file, channel, sm, ci)
        queue_irq(3, {last_loc_l_[0], last_loc_l_[1], last_loc_l_[2], last_loc_l_[3],
                      last_loc_l_[4], last_loc_l_[5], last_loc_l_[6], last_loc_l_[7]}, kCmdAckDelay);
        break;

    case 0x11: {  // GetlocP (track, index, mm, ss, ff, amm, ass, aff)
        std::uint8_t am = 0, as = 0, af = 0;
        lba_to_msf(cur_lba_, am, as, af);
        std::uint8_t rm = 0, rs = 0, rf = 0;
        const std::uint32_t rel = cur_lba_;
        rm = to_bcd(rel / (60u * 75u));
        rs = to_bcd((rel % (60u * 75u)) / 75u);
        rf = to_bcd(rel % 75u);
        queue_irq(3, {0x01u, 0x01u, rm, rs, rf, am, as, af}, kCmdAckDelay);
        break;
    }

    case 0x12:  // SetSession
        pop_param();
        queue_irq(3, {st}, kCmdAckDelay);
        queue_irq(2, {status_byte()}, kSeekCompleteDelay);
        break;

    case 0x13:  // GetTN (stat, first_track=1, last_track=1)
        queue_irq(3, {st, 0x01u, 0x01u}, kCmdAckDelay);
        break;

    case 0x14: {  // GetTD (track: 0=end of disc, 1=track 1 start 00:02:00)
        const std::uint8_t track = pop_param();
        if (track == 0) {
            std::uint8_t m = 0, s = 0, f = 0;
            lba_to_msf(disc_total_sectors(active_disc_), m, s, f);
            queue_irq(3, {st, m, s}, kCmdAckDelay);
        } else {
            queue_irq(3, {st, 0x00u, 0x02u}, kCmdAckDelay);
        }
        break;
    }

    case 0x15:  // SeekL
    case 0x16:  // SeekP
    {
        const std::uint32_t seek_from = cur_lba_;
        if (setloc_pending_) { cur_lba_ = setloc_lba_; setloc_pending_ = false; }
        reading_ = false;
        playing_cdda_ = false;
        seeking_ = true;
        queue_irq(3, {status_byte()}, cmd_ack_delay());
        seeking_ = false;
        queue_irq(2, {status_byte()}, seek_delay_cycles() + head_travel_cycles(seek_from, cur_lba_));
        break;
    }

    case 0x19: {  // Test
        const std::uint8_t sub = pop_param();
        if (sub == 0x20u) {
            // Standard NTSC-U SCPH-1001/5501 CD-ROM BIOS version: 95/05/16, C1
            queue_irq(3, {0x95u, 0x05u, 0x16u, 0xC1u}, kCmdAckDelay);
        } else {
            queue_irq(3, {st}, kCmdAckDelay);
        }
        break;
    }

    case 0x1A:  // GetID
        queue_irq(3, {st}, kCmdAckDelay);
        if (shell_open_cycles_ > 0 || !find_disc(active_disc_)) {
            queue_irq(5, {0x11u, 0x80u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u}, kSeekCompleteDelay);
        } else {
            // Licensed Mode 2 Data disc: "SCEA" (NTSC-U), "SCEE" (PAL), or "SCEI" (NTSC-J)
            const std::uint8_t region_ch = static_cast<std::uint8_t>(active_region_letter());
            queue_irq(2, {0x02u, 0x00u, 0x20u, 0x00u, 'S', 'C', 'E', region_ch}, kSeekCompleteDelay);
        }
        break;

    case 0x1C:  // Init / Reset
    case 0x1E:  // ReadTOC
        queue_irq(3, {st}, kCmdAckDelay);
        queue_irq(2, {status_byte()}, kSeekCompleteDelay);
        break;

    default:
        queue_irq(5, {static_cast<std::uint8_t>(st | 0x01u), 0x40u}, kCmdAckDelay);
        break;
    }

    param_fifo_.clear();
    update_irq_line(sys);
}

void Cdrom::deliver_sector(System &sys, std::uint32_t lba) {
    if (!read_sector_raw2352(active_disc_, lba, last_raw_sector_.data())) {
        reading_ = false;
        queue_irq(5, {static_cast<std::uint8_t>(status_byte() | 0x01u), 0x80u}, 1000u);
        return;
    }

    // Automatic Koudelka 4-disc swap detection:
    // When the game finishes reading DISK/DISK<1..4>.TX8 ("Insert Disc N" prompt texture),
    // automatically queue a seamless swap to Disc N!
    if (const DiscImage *disc = find_disc(active_disc_)) {
        auto it = std::upper_bound(disc->entries.begin(), disc->entries.end(), lba,
                                   [](std::uint32_t target, const Entry &e) { return target < e.start_lba; });
        if (it != disc->entries.begin()) {
            --it;
            if (lba >= it->start_lba && lba < it->end_lba) {
                realtime_av_reading_ = it->is_realtime_av;
                if (read_start_lba_ == it->start_lba && lba + 1u == it->end_lba && it->iso_path.size() == 14 &&
                    it->iso_path.rfind("DISK/DISK", 0) == 0 && it->iso_path.substr(10) == ".TX8") {
                    const int target_disc = it->iso_path[9] - '0';
                    if (target_disc >= 1 && target_disc <= 4 && target_disc != active_disc_) {
                        pending_swap_disc_ = target_disc;
                    }
                }
                if (ends_with_ci(it->iso_path, ".STR")) {
                    const double sectors_per_sec = (mode_ & 0x80u) ? 150.0 : 75.0;
                    active_str_.active = true;
                    active_str_.disc_num = active_disc_;
                    active_str_.iso_path = it->iso_path;
                    active_str_.start_lba = it->start_lba;
                    active_str_.cur_lba = lba;
                    active_str_.total_sectors = (it->end_lba > it->start_lba) ? (it->end_lba - it->start_lba) : 0u;
                    active_str_.elapsed_sec = static_cast<double>(lba - it->start_lba) / sectors_per_sec;
                } else {
                    active_str_ = {};
                }
            }
        }
    }

    // Populate GetlocL (header bytes 12..15 + subheader bytes 16..19)
    for (int i = 0; i < 8; ++i) last_loc_l_[i] = last_raw_sector_[12 + i];

    const std::uint8_t file = last_raw_sector_[16];
    const std::uint8_t channel = last_raw_sector_[17];
    const std::uint8_t submode = last_raw_sector_[18];
    const bool is_audio_rt = (submode & 0x44u) == 0x44u;  // Bit 6 RealTime + Bit 2 Audio

    // XA-ADPCM audio routing: if Setmode bit 6 is set and sector is RealTime Audio
    if ((mode_ & 0x40u) && is_audio_rt) {
        const bool filter_ok = !(mode_ & 0x08u) || (file == filter_file_ && channel == filter_channel_);
        if (filter_ok && !muted_ && xa_cb_) {
            xa_cb_(last_raw_sector_.data(), file, channel);
        }
        return;  // XA audio sectors are consumed by the XA decoder and do NOT trigger INT1 data IRQ!
    }

    // If XA filter is enabled on non-audio sectors, skip mismatched file/channel
    if ((mode_ & 0x08u) && (submode & 0x40u)) {
        if (file != filter_file_ || channel != filter_channel_) {
            return;
        }
    }

    // Copy either 2340 bytes (whole sector minus sync, mode bit 5) or 2048 user bytes (default)
    std::vector<std::uint8_t> sec_payload;
    if (mode_ & 0x20u) {
        sec_payload.assign(last_raw_sector_.begin() + 12, last_raw_sector_.begin() + 2352);
    } else {
        sec_payload.assign(last_raw_sector_.begin() + 24, last_raw_sector_.begin() + 24 + 2048);
        if (!is_audio_rt && !active_str_.active && !realtime_av_reading_) {
            ++form1_sectors_delivered_;
        }
    }

    // Fire INT1 (Data Ready). If another CD IRQ is still unacknowledged, defer both INT1
    // and swapping data_buf_ so an in-flight CPU/DMA3 sector read is never overwritten.
    if (irq_flag_ == 0 && irq_queue_.empty()) {
        data_buf_ = std::move(sec_payload);
        data_pos_ = 0;
        resp_fifo_.clear();
        resp_fifo_.push_back(status_byte());
        irq_flag_ = 1u;
        update_irq_line(sys);
    } else {
        PendingIrq p;
        p.type = 1u;
        p.resp = {status_byte()};
        p.delay_cycles = 0;
        p.is_sector = true;
        p.sector_lba = lba;
        p.sector_data = std::move(sec_payload);
        irq_queue_.push_back(std::move(p));
    }
}

void Cdrom::tick(System &sys, std::uint32_t cycles) {
    // Handle disc-swap lid open timer
    if (shell_open_cycles_ > 0) {
        if (cycles >= shell_open_cycles_) {
            shell_open_cycles_ = 0;
            if (pending_swap_disc_ > 0) {
                active_disc_ = pending_swap_disc_;
                pending_swap_disc_ = 0;
                std::fprintf(stderr, "[psx-cdrom] lid closed with disc %d in\n", active_disc_);
            }
            motor_on_ = true;
        } else {
            shell_open_cycles_ -= cycles;
        }
    }

    // Advance pending command IRQs (only pop when previous irq_flag_ has been acknowledged)
    if (!irq_queue_.empty()) {
        auto &front = irq_queue_.front();
        if (front.delay_cycles > cycles) {
            front.delay_cycles -= cycles;
        } else {
            front.delay_cycles = 0;
            if (irq_flag_ == 0) {
                if (front.is_sector && !front.sector_data.empty()) {
                    data_buf_ = std::move(front.sector_data);
                    data_pos_ = 0;
                }
                resp_fifo_.clear();
                for (std::uint8_t b : front.resp) resp_fifo_.push_back(b);
                irq_flag_ = front.type;
                irq_queue_.pop_front();
                update_irq_line(sys);
            }
        }
    }

    // Advance active ReadN / ReadS streaming (preserve cycle remainder for exact 150.000 sec/s cadence)
    if (reading_ && shell_open_cycles_ == 0) {
        if (read_timer_ > cycles) {
            read_timer_ -= cycles;
        } else {
            const std::uint32_t lba = cur_lba_++;
            const std::uint32_t period = sector_period_cycles(cur_lba_);
            const std::uint32_t overshoot = cycles - read_timer_;
            read_timer_ = (overshoot < period) ? (period - overshoot) : period;
            deliver_sector(sys, lba);
        }
    }
}

Cdrom::StreamPosition Cdrom::stream_position() const noexcept {
    StreamPosition pos;
    const DiscImage *disc = find_disc(active_disc_);
    if (!disc || cur_lba_ == 0u) return pos;
    const std::uint32_t lba = cur_lba_ - 1u;  // cur_lba_ is the next sector
    auto it = std::upper_bound(disc->entries.begin(), disc->entries.end(), lba,
                               [](std::uint32_t target, const Entry &e) { return target < e.start_lba; });
    if (it == disc->entries.begin()) return pos;
    --it;
    if (lba >= it->end_lba || !it->is_realtime_av) return pos;
    pos.iso_path = &it->iso_path;
    pos.sector = lba - it->start_lba;
    pos.total_sectors = it->end_lba - it->start_lba;
    pos.reading = reading_;
    return pos;
}

void Cdrom::serialize_state(std::ostream &os) const {
    auto wr = [&](const void *p, std::size_t n) {
        os.write(reinterpret_cast<const char *>(p), static_cast<std::streamsize>(n));
    };
    wr(&index_, sizeof(index_));
    wr(&irq_enable_, sizeof(irq_enable_));
    wr(&irq_flag_, sizeof(irq_flag_));
    wr(&mode_, sizeof(mode_));
    wr(&filter_file_, sizeof(filter_file_));
    wr(&filter_channel_, sizeof(filter_channel_));
    wr(&muted_, sizeof(muted_));
    wr(&motor_on_, sizeof(motor_on_));
    wr(&reading_, sizeof(reading_));
    wr(&seeking_, sizeof(seeking_));
    wr(&playing_cdda_, sizeof(playing_cdda_));
    wr(&setloc_lba_, sizeof(setloc_lba_));
    wr(&cur_lba_, sizeof(cur_lba_));
    wr(&read_start_lba_, sizeof(read_start_lba_));
    wr(&setloc_pending_, sizeof(setloc_pending_));
    wr(&read_timer_, sizeof(read_timer_));
    wr(last_loc_l_.data(), last_loc_l_.size());
    wr(&vol_ll_, sizeof(vol_ll_));
    wr(&vol_lr_, sizeof(vol_lr_));
    wr(&vol_rl_, sizeof(vol_rl_));
    wr(&vol_rr_, sizeof(vol_rr_));
}

bool Cdrom::deserialize_state(std::istream &is) {
    auto rd = [&](void *p, std::size_t n) -> bool {
        is.read(reinterpret_cast<char *>(p), static_cast<std::streamsize>(n));
        return is.gcount() == static_cast<std::streamsize>(n);
    };
    if (!rd(&index_, sizeof(index_))) return false;
    if (!rd(&irq_enable_, sizeof(irq_enable_))) return false;
    if (!rd(&irq_flag_, sizeof(irq_flag_))) return false;
    if (!rd(&mode_, sizeof(mode_))) return false;
    if (!rd(&filter_file_, sizeof(filter_file_))) return false;
    if (!rd(&filter_channel_, sizeof(filter_channel_))) return false;
    if (!rd(&muted_, sizeof(muted_))) return false;
    if (!rd(&motor_on_, sizeof(motor_on_))) return false;
    if (!rd(&reading_, sizeof(reading_))) return false;
    if (!rd(&seeking_, sizeof(seeking_))) return false;
    if (!rd(&playing_cdda_, sizeof(playing_cdda_))) return false;
    if (!rd(&setloc_lba_, sizeof(setloc_lba_))) return false;
    if (!rd(&cur_lba_, sizeof(cur_lba_))) return false;
    if (!rd(&read_start_lba_, sizeof(read_start_lba_))) return false;
    if (!rd(&setloc_pending_, sizeof(setloc_pending_))) return false;
    if (!rd(&read_timer_, sizeof(read_timer_))) return false;
    if (!rd(last_loc_l_.data(), last_loc_l_.size())) return false;
    if (!rd(&vol_ll_, sizeof(vol_ll_))) return false;
    if (!rd(&vol_lr_, sizeof(vol_lr_))) return false;
    if (!rd(&vol_rl_, sizeof(vol_rl_))) return false;
    if (!rd(&vol_rr_, sizeof(vol_rr_))) return false;
    param_fifo_.clear();
    resp_fifo_.clear();
    irq_queue_.clear();
    data_buf_.clear();
    data_pos_ = 0;
    bfrd_enabled_ = false;
    return true;
}

}  // namespace psx
