#include "disc_folder.hpp"

#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ps2::disc {

namespace {

struct Span {
    std::uint64_t disk_offset;  // start byte offset on the virtual ISO (sector * 2048)
    std::uint64_t length;       // valid byte length of this span
    std::uint64_t file_offset;  // byte offset inside the target host file
    std::uint32_t file_id;      // index into VirtualDisc::files
};

struct VirtualDisc {
    static constexpr std::size_t kCacheSlots = 32;
    static constexpr std::size_t kReadAheadBytes = 256u * 1024u;     // 256 KiB per-slot read-ahead window (128 sectors)
    static constexpr std::size_t kHotCacheMaxBytes = 128u * 1024u * 1024u; // 128 MiB hot-file LRU RAM cache
    static constexpr std::size_t kHotFileMaxBytes = 16u * 1024u * 1024u;   // Files <= 16 MiB cached whole in RAM
    static constexpr std::size_t kMaxMmapViews = 8;                        // Active zero-copy mmap views for >16 MiB archives
    static constexpr std::uint64_t kMaxMmapFileBytes = 8ull << 30;

    struct HotEntry {
        std::list<std::uint32_t>::iterator lru_it;
        std::vector<std::uint8_t> bytes;
    };

    struct CacheSlot {
        std::uint32_t file_id = UINT32_MAX;
        std::uint64_t last_tick = 0;
        std::FILE *fp = nullptr;
        std::uint64_t buf_offset = 0;
        std::size_t buf_len = 0;
        std::vector<std::uint8_t> buf;
    };

    std::vector<std::string> files;
    std::vector<std::uint8_t> file_not_hot;
    std::vector<Span> spans;
    std::uint64_t total_sectors = 0;
    std::uint32_t layer1_sector = 0;

    std::mutex lock;
    std::array<CacheSlot, kCacheSlots> cache{};
    std::size_t hot_bytes = 0;
    std::unordered_map<std::uint32_t, HotEntry> hot_cache;
    std::list<std::uint32_t> hot_lru;
#if defined(_WIN32)
    struct MmapEntry {
        HANDLE hfile = INVALID_HANDLE_VALUE;
        HANDLE hmap = nullptr;
        const std::uint8_t *view = nullptr;
        std::uint64_t size = 0;
        std::uint64_t last_tick = 0;
        bool failed = false;
    };
    std::unordered_map<std::uint32_t, MmapEntry> mmap_cache;
    std::size_t mmap_active_views = 0;
#endif
    std::uint64_t tick = 0;
    std::uint32_t short_read_logs = 0;

    // Async 256 KiB double-buffered read-ahead worker (lazy-started on first sequential window fill).
    std::mutex pf_mtx;
    std::condition_variable pf_cv;
    bool pf_stop = false;
    bool pf_has_req = false;
    std::uint32_t pf_req_file = UINT32_MAX;
    std::uint64_t pf_req_offset = 0;
    bool pf_ready = false;
    std::uint32_t pf_ready_file = UINT32_MAX;
    std::uint64_t pf_ready_offset = 0;
    std::size_t pf_ready_len = 0;
    std::vector<std::uint8_t> pf_ready_buf;
    std::thread pf_thread;

#if defined(_WIN32)
    void close_mmap_entry(MmapEntry &e) {
        if (e.view) {
            UnmapViewOfFile(e.view);
            e.view = nullptr;
        }
        if (e.hmap) {
            CloseHandle(e.hmap);
            e.hmap = nullptr;
        }
        if (e.hfile != INVALID_HANDLE_VALUE) {
            CloseHandle(e.hfile);
            e.hfile = INVALID_HANDLE_VALUE;
        }
        e.size = 0;
    }

    const MmapEntry *try_mmap(std::uint32_t file_id) {
        if (file_id >= files.size()) return nullptr;
        if (auto it = mmap_cache.find(file_id); it != mmap_cache.end()) {
            if (it->second.failed || !it->second.view) return nullptr;
            it->second.last_tick = ++tick;
            return &it->second;
        }
        while (mmap_active_views >= kMaxMmapViews) {
            std::uint32_t vic_id = UINT32_MAX;
            std::uint64_t vic_tick = UINT64_MAX;
            for (const auto &kv : mmap_cache) {
                if (kv.second.view && kv.second.last_tick < vic_tick) {
                    vic_tick = kv.second.last_tick;
                    vic_id = kv.first;
                }
            }
            if (vic_id == UINT32_MAX) break;
            auto vit = mmap_cache.find(vic_id);
            close_mmap_entry(vit->second);
            mmap_cache.erase(vit);
            if (mmap_active_views > 0) --mmap_active_views;
        }

        const std::wstring wpath = os::path(files[file_id]).wstring();
        HANDLE hfile = CreateFileW(
            wpath.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (hfile == INVALID_HANDLE_VALUE) {
            MmapEntry fail{};
            fail.failed = true;
            mmap_cache.emplace(file_id, fail);
            return nullptr;
        }
        LARGE_INTEGER fsz{};
        if (!GetFileSizeEx(hfile, &fsz) || fsz.QuadPart <= 0 ||
            static_cast<std::uint64_t>(fsz.QuadPart) > kMaxMmapFileBytes) {
            CloseHandle(hfile);
            MmapEntry fail{};
            fail.failed = true;
            mmap_cache.emplace(file_id, fail);
            return nullptr;
        }
        HANDLE hmap = CreateFileMappingW(hfile, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!hmap) {
            CloseHandle(hfile);
            MmapEntry fail{};
            fail.failed = true;
            mmap_cache.emplace(file_id, fail);
            return nullptr;
        }
        const void *view = MapViewOfFile(hmap, FILE_MAP_READ, 0, 0, 0);
        if (!view) {
            CloseHandle(hmap);
            CloseHandle(hfile);
            MmapEntry fail{};
            fail.failed = true;
            mmap_cache.emplace(file_id, fail);
            return nullptr;
        }
        MmapEntry entry{};
        entry.hfile = hfile;
        entry.hmap = hmap;
        entry.view = static_cast<const std::uint8_t *>(view);
        entry.size = static_cast<std::uint64_t>(fsz.QuadPart);
        entry.last_tick = ++tick;
        ++mmap_active_views;
        return &mmap_cache.emplace(file_id, entry).first->second;
    }
#endif

    ~VirtualDisc() {
        {
            std::lock_guard<std::mutex> lk(pf_mtx);
            pf_stop = true;
        }
        pf_cv.notify_all();
        if (pf_thread.joinable()) pf_thread.join();
#if defined(_WIN32)
        for (auto &kv : mmap_cache) {
            close_mmap_entry(kv.second);
        }
        mmap_cache.clear();
        mmap_active_views = 0;
#endif
        for (CacheSlot &slot : cache) {
            if (slot.fp) {
                std::fclose(slot.fp);
                slot.fp = nullptr;
            }
        }
    }

    void prefetch_worker() {
        std::uint32_t open_file = UINT32_MAX;
        std::FILE *fp = nullptr;
        std::vector<std::uint8_t> local_buf(kReadAheadBytes);
        for (;;) {
            std::uint32_t req_file = UINT32_MAX;
            std::uint64_t req_offset = 0;
            {
                std::unique_lock<std::mutex> lk(pf_mtx);
                pf_cv.wait(lk, [this] { return pf_stop || pf_has_req; });
                if (pf_stop) break;
                req_file = pf_req_file;
                req_offset = pf_req_offset;
                pf_has_req = false;
            }
            if (req_file >= files.size()) continue;
            if (open_file != req_file) {
                if (fp) { std::fclose(fp); fp = nullptr; }
                fp = os::open(files[req_file], "rb");
                open_file = fp ? req_file : UINT32_MAX;
            }
            if (!fp) continue;
#if defined(_WIN32)
            if (_fseeki64(fp, static_cast<long long>(req_offset), SEEK_SET) != 0) continue;
#else
            if (fseeko(fp, static_cast<off_t>(req_offset), SEEK_SET) != 0) continue;
#endif
            const std::size_t got = std::fread(local_buf.data(), 1, kReadAheadBytes, fp);
            if (got == 0) continue;
            {
                std::lock_guard<std::mutex> lk(pf_mtx);
                if (pf_stop) break;
                pf_ready_buf.swap(local_buf);
                if (local_buf.size() < kReadAheadBytes) local_buf.resize(kReadAheadBytes);
                pf_ready_file = req_file;
                pf_ready_offset = req_offset;
                pf_ready_len = got;
                pf_ready = true;
            }
        }
        if (fp) std::fclose(fp);
    }

    void schedule_prefetch(std::uint32_t file_id, std::uint64_t next_offset) {
        std::lock_guard<std::mutex> lk(pf_mtx);
        if (!pf_thread.joinable() && !pf_stop) {
            pf_thread = std::thread([this] { prefetch_worker(); });
        }
        pf_req_file = file_id;
        pf_req_offset = next_offset;
        pf_has_req = true;
        pf_cv.notify_one();
    }

    CacheSlot *acquire_slot(std::uint32_t file_id) {
        if (file_id >= files.size()) return nullptr;
        ++tick;
        for (CacheSlot &slot : cache) {
            if (slot.file_id == file_id && slot.fp) {
                slot.last_tick = tick;
                return &slot;
            }
        }
        std::size_t victim = 0;
        for (std::size_t i = 0; i < kCacheSlots; ++i) {
            if (!cache[i].fp) {
                victim = i;
                break;
            }
            if (cache[i].last_tick < cache[victim].last_tick) victim = i;
        }
        if (cache[victim].fp) {
            std::fclose(cache[victim].fp);
            cache[victim].fp = nullptr;
            cache[victim].file_id = UINT32_MAX;
            cache[victim].buf_len = 0;
        }
        std::FILE *fp = os::open(files[file_id], "rb");
        if (!fp) {
            std::fprintf(stderr, "[disc-folder] cannot open extracted file %s\n", files[file_id].c_str());
            return nullptr;
        }
        cache[victim].file_id = file_id;
        cache[victim].last_tick = tick;
        cache[victim].fp = fp;
        cache[victim].buf_offset = 0;
        cache[victim].buf_len = 0;
        return &cache[victim];
    }

    std::size_t read_from_slot(CacheSlot &slot, std::uint64_t file_pos, std::uint8_t *dst, std::size_t chunk_len) {
        if (slot.buf_len > 0 && file_pos >= slot.buf_offset &&
            file_pos + chunk_len <= slot.buf_offset + slot.buf_len) {
            std::memcpy(dst, slot.buf.data() + static_cast<std::size_t>(file_pos - slot.buf_offset), chunk_len);
            return chunk_len;
        }
        if (chunk_len >= kReadAheadBytes) {
#if defined(_WIN32)
            if (_fseeki64(slot.fp, static_cast<long long>(file_pos), SEEK_SET) != 0) return 0;
#else
            if (fseeko(slot.fp, static_cast<off_t>(file_pos), SEEK_SET) != 0) return 0;
#endif
            return std::fread(dst, 1, chunk_len, slot.fp);
        }
        // Check if the async background worker already prefetched this exact 256 KiB window.
        {
            std::lock_guard<std::mutex> lk(pf_mtx);
            if (pf_ready && pf_ready_file == slot.file_id &&
                file_pos >= pf_ready_offset && file_pos + chunk_len <= pf_ready_offset + pf_ready_len) {
                slot.buf.swap(pf_ready_buf);
                slot.buf_offset = pf_ready_offset;
                slot.buf_len = pf_ready_len;
                pf_ready = false;
                const std::uint64_t next_off = slot.buf_offset + slot.buf_len;
                const std::size_t rel = static_cast<std::size_t>(file_pos - slot.buf_offset);
                std::memcpy(dst, slot.buf.data() + rel, chunk_len);
                // Kick off next sequential 256 KiB chunk in background.
                if (slot.buf_len == kReadAheadBytes) {
                    pf_req_file = slot.file_id;
                    pf_req_offset = next_off;
                    pf_has_req = true;
                    pf_cv.notify_one();
                }
                return chunk_len;
            }
        }
        if (slot.buf.size() < kReadAheadBytes) slot.buf.resize(kReadAheadBytes);
#if defined(_WIN32)
        if (_fseeki64(slot.fp, static_cast<long long>(file_pos), SEEK_SET) != 0) return 0;
#else
        if (fseeko(slot.fp, static_cast<off_t>(file_pos), SEEK_SET) != 0) return 0;
#endif
        slot.buf_offset = file_pos;
        slot.buf_len = std::fread(slot.buf.data(), 1, kReadAheadBytes, slot.fp);
        if (slot.buf_len == kReadAheadBytes) {
            schedule_prefetch(slot.file_id, file_pos + kReadAheadBytes);
        }
        const std::size_t avail = std::min(chunk_len, slot.buf_len);
        if (avail > 0) std::memcpy(dst, slot.buf.data(), avail);
        return avail;
    }

    const HotEntry *try_hot_cache(std::uint32_t file_id, CacheSlot *opened_slot = nullptr) {
        if (file_id >= files.size()) return nullptr;
        if (auto it = hot_cache.find(file_id); it != hot_cache.end()) {
            if (it->second.lru_it != hot_lru.begin()) {
                hot_lru.splice(hot_lru.begin(), hot_lru, it->second.lru_it);
            }
            return &it->second;
        }
        if (file_id < file_not_hot.size() && file_not_hot[file_id]) return nullptr;
        if (file_not_hot.size() < files.size()) file_not_hot.resize(files.size(), 0);

        std::FILE *fp = opened_slot ? opened_slot->fp : nullptr;
        bool close_local = false;
        if (!fp) {
            fp = os::open(files[file_id], "rb");
            if (!fp) return nullptr;
            close_local = true;
        }
#if defined(_WIN32)
        if (_fseeki64(fp, 0, SEEK_END) != 0) { if (close_local) std::fclose(fp); return nullptr; }
        const long long raw_sz = _ftelli64(fp);
#else
        if (fseeko(fp, 0, SEEK_END) != 0) { if (close_local) std::fclose(fp); return nullptr; }
        const long long raw_sz = ftello(fp);
#endif
        if (raw_sz <= 0 || static_cast<std::size_t>(raw_sz) > kHotFileMaxBytes) {
            file_not_hot[file_id] = 1;
            if (close_local) std::fclose(fp);
            return nullptr;
        }
        const std::size_t fsz = static_cast<std::size_t>(raw_sz);
        while (!hot_lru.empty() && (hot_bytes + fsz > kHotCacheMaxBytes || hot_cache.size() >= 512u)) {
            const std::uint32_t vic = hot_lru.back();
            hot_lru.pop_back();
            auto vit = hot_cache.find(vic);
            if (vit != hot_cache.end()) {
                hot_bytes -= vit->second.bytes.size();
                hot_cache.erase(vit);
            }
        }
        HotEntry entry;
        entry.bytes.resize(fsz);
#if defined(_WIN32)
        _fseeki64(fp, 0, SEEK_SET);
#else
        fseeko(fp, 0, SEEK_SET);
#endif
        const std::size_t got = std::fread(entry.bytes.data(), 1, fsz, fp);
        if (close_local) std::fclose(fp);
        if (got == 0) return nullptr;
        entry.bytes.resize(got);
        hot_lru.push_front(file_id);
        entry.lru_it = hot_lru.begin();
        hot_bytes += entry.bytes.size();
        return &hot_cache.emplace(file_id, std::move(entry)).first->second;
    }

    std::size_t read_bytes(std::uint64_t offset, void *out, std::size_t bytes) {
        const std::uint64_t total_bytes = total_sectors * kSector;
        if (offset >= total_bytes || bytes == 0) return 0;
        const std::size_t clamped = static_cast<std::size_t>(std::min<std::uint64_t>(bytes, total_bytes - offset));
        std::uint8_t *dst = static_cast<std::uint8_t *>(out);

        const std::uint64_t req_start = offset;
        const std::uint64_t req_end = offset + clamped;
        std::uint64_t covered = req_start;

        // Binary search for the first span whose end (disk_offset + length) > req_start.
        auto it = std::upper_bound(spans.begin(), spans.end(), req_start, [](std::uint64_t pos, const Span &s) {
            return pos < s.disk_offset + s.length;
        });

        std::lock_guard<std::mutex> guard(lock);
        for (; it != spans.end() && it->disk_offset < req_end; ++it) {
            const std::uint64_t ov_start = std::max(req_start, it->disk_offset);
            const std::uint64_t ov_end = std::min(req_end, it->disk_offset + it->length);
            if (ov_end <= ov_start) continue;

            if (ov_start > covered) {
                std::memset(dst + (covered - req_start), 0, static_cast<std::size_t>(ov_start - covered));
            }
            covered = std::max(covered, ov_end);

            const std::uint64_t file_pos = it->file_offset + (ov_start - it->disk_offset);
            const std::size_t chunk_len = static_cast<std::size_t>(ov_end - ov_start);
            std::uint8_t *chunk_dst = dst + (ov_start - req_start);

            std::size_t got = 0;
            if (const HotEntry *hot = try_hot_cache(it->file_id)) {
                if (file_pos < hot->bytes.size()) {
                    got = std::min<std::size_t>(chunk_len, hot->bytes.size() - static_cast<std::size_t>(file_pos));
                    std::memcpy(chunk_dst, hot->bytes.data() + file_pos, got);
                }
#if defined(_WIN32)
            } else if (const MmapEntry *mm = try_mmap(it->file_id)) {
                if (file_pos < mm->size) {
                    got = std::min<std::size_t>(chunk_len, static_cast<std::size_t>(mm->size - file_pos));
                    std::memcpy(chunk_dst, mm->view + file_pos, got);
                }
#endif
            } else {
                CacheSlot *slot = acquire_slot(it->file_id);
                if (slot) {
                    got = read_from_slot(*slot, file_pos, chunk_dst, chunk_len);
                }
            }
            if (got < chunk_len) {
                std::memset(chunk_dst + got, 0, chunk_len - got);
                if (short_read_logs++ < 20) {
                    std::fprintf(stderr, "[disc-folder] short read in %s at +%llu (%zu of %zu bytes)\n",
                                 files[it->file_id].c_str(), static_cast<unsigned long long>(file_pos), got, chunk_len);
                }
            }
        }
        if (covered < req_end) {
            std::memset(dst + (covered - req_start), 0, static_cast<std::size_t>(req_end - covered));
        }
        return clamped;
    }
};

std::vector<std::string> split_tabs(const std::string &line) {
    std::vector<std::string> cols;
    std::size_t start = 0;
    while (start <= line.size()) {
        const std::size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            cols.push_back(line.substr(start));
            break;
        }
        cols.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return cols;
}

bool safe_relative_path(const std::string &rel) {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\' || rel.find(':') != std::string::npos) return false;
    std::size_t i = 0;
    while (i < rel.size()) {
        std::size_t j = rel.find_first_of("/\\", i);
        if (j == std::string::npos) j = rel.size();
        const std::size_t len = j - i;
        if (len == 2 && rel[i] == '.' && rel[i + 1] == '.') return false;
        i = j + 1;
    }
    return true;
}

bool parse_u64(const std::string &s, std::uint64_t &out) {
    if (s.empty()) return false;
    char *end = nullptr;
    out = std::strtoull(s.c_str(), &end, 10);
    return end && *end == '\0';
}

std::string json_find_str(const std::string &json, const char *key) {
    const std::string needle = std::string("\"") + key + "\"";
    std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return {};
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= json.size() || json[pos] != '"') return {};
    ++pos;
    std::string out;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) ++pos;
        out.push_back(json[pos++]);
    }
    return out;
}

bool json_has_false_installed(const std::string &json) {
    const std::size_t pos = json.find("\"installed\"");
    if (pos == std::string::npos) return false;
    const std::size_t col = json.find(':', pos + 11);
    if (col == std::string::npos) return false;
    std::size_t p = col + 1;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
    return json.compare(p, 5, "false") == 0;
}

}  // namespace

bool open_folder(const std::string &path) {
    std::error_code ec;
    const std::filesystem::path fs_path = os::path(path);
    std::filesystem::path base_dir;
    std::filesystem::path manifest_path;

    if (std::filesystem::is_directory(fs_path, ec)) {
        base_dir = fs_path;
        manifest_path = base_dir / "disc_manifest.tsv";
    } else if (fs_path.filename() == "disc_manifest.tsv" && std::filesystem::is_regular_file(fs_path, ec)) {
        manifest_path = fs_path;
        base_dir = fs_path.parent_path();
    } else {
        return false;
    }

    if (!std::filesystem::is_regular_file(manifest_path, ec)) return false;

    // Optional non-destructive dc_pack_v2 overlay mount (<game_dir>/dc_pack/<edition>/<disc_tag>_{manifest.tsv,meta.bin})
    bool dc_pack_active = false;
    std::string dc_pack_edition;
    std::filesystem::path dc_pack_root;
    std::filesystem::path meta_path = base_dir / "disc_meta.bin";
    {
        const std::filesystem::path game_dir = base_dir.parent_path();
        const std::filesystem::path dc_json = game_dir / "dc_upgrade.json";
        if (std::filesystem::is_regular_file(dc_json, ec)) {
            if (std::FILE *jf = os::open(os::utf8(dc_json), "rb")) {
                std::string jtxt;
                char jbuf[4096];
                for (std::size_t n; (n = std::fread(jbuf, 1, sizeof jbuf, jf)) > 0;) jtxt.append(jbuf, n);
                std::fclose(jf);
                const std::string fmt = json_find_str(jtxt, "pack_format");
                std::string ed = json_find_str(jtxt, "edition");
                for (char &ch : ed) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (fmt == "dc_pack_v2" && !json_has_false_installed(jtxt) &&
                    (ed == "regular" || ed == "undub")) {
                    std::string dir_low = base_dir.filename().string();
                    for (char &ch : dir_low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    const std::string disc_tag = (dir_low.find("disc2") != std::string::npos) ? "disc2" : "disc1";
                    const std::filesystem::path cand_root = game_dir / "dc_pack";
                    const std::filesystem::path cand_man = cand_root / ed / (disc_tag + "_manifest.tsv");
                    const std::filesystem::path cand_meta = cand_root / ed / (disc_tag + "_meta.bin");
                    if (std::filesystem::is_regular_file(cand_man, ec) &&
                        std::filesystem::is_regular_file(cand_meta, ec)) {
                        dc_pack_active = true;
                        dc_pack_edition = ed;
                        dc_pack_root = cand_root;
                        manifest_path = cand_man;
                        meta_path = cand_meta;
                    }
                }
            }
        }
    }

    const std::string manifest_utf8 = os::utf8(manifest_path);
    std::FILE *mf = os::open(manifest_utf8, "rb");
    if (!mf) return false;
    std::string manifest_text;
    char buf[8192];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, mf)) > 0;) manifest_text.append(buf, n);
    std::fclose(mf);

    auto vdisc = std::make_shared<VirtualDisc>();
    // File ID 0 is always disc_meta.bin (or dc_pack/<edition>/<disc>_meta.bin when dc_pack_v2 is active).
    vdisc->files.push_back(os::utf8(meta_path));

    // Discover active Layer 1 mod file-override roots under <game_dir>/mods/<mod>/files/
    // Honors PS2_ACTIVE_MODS priority & "!DisabledMod" exclusions identically to mod_engine::Engine.
    std::vector<std::filesystem::path> mod_file_roots;
    const std::filesystem::path mods_parent = base_dir.parent_path() / "mods";
    if (std::filesystem::is_directory(mods_parent, ec)) {
        std::vector<std::string> ordered, disabled;
        std::string spec = os::env("PS2_ACTIVE_MODS");
        if (spec.empty()) {
            // Fall back to active_mods = ... in <game_dir>/keys.ini so F1/Launcher toggles apply on direct relaunch
            const std::filesystem::path kini = base_dir.parent_path() / "keys.ini";
            if (std::FILE *kf = os::open(os::utf8(kini), "rb")) {
                std::string ktext;
                char kbuf[4096];
                for (std::size_t n; (n = std::fread(kbuf, 1, sizeof kbuf, kf)) > 0;) ktext.append(kbuf, n);
                std::fclose(kf);
                std::istringstream kss(ktext);
                std::string kline;
                while (std::getline(kss, kline)) {
                    const std::size_t hash = kline.find('#');
                    if (hash != std::string::npos) kline.resize(hash);
                    const std::size_t eq = kline.find('=');
                    if (eq == std::string::npos) continue;
                    std::string k = kline.substr(0, eq);
                    std::string v = kline.substr(eq + 1);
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
        }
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
            if (std::filesystem::is_directory(fdir, ec)) {
                mod_file_roots.push_back(fdir);
            }
        }
    }

    std::istringstream in(manifest_text);
    std::string line;
    std::size_t extracted_files = 0;
    std::size_t mod_overridden_files = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        const std::vector<std::string> cols = split_tabs(line);
        if (cols.empty()) continue;
        const std::string &kind = cols[0];

        if (kind == "TOTAL_SECTORS") {
            if (cols.size() >= 2) parse_u64(cols[1], vdisc->total_sectors);
            if (cols.size() >= 4) {
                std::uint64_t l1 = 0;
                if (parse_u64(cols[3], l1)) vdisc->layer1_sector = static_cast<std::uint32_t>(l1);
            }
        } else if (kind == "META" && cols.size() >= 4) {
            std::uint64_t start_sector = 0, sector_count = 0, meta_offset = 0;
            if (parse_u64(cols[1], start_sector) && parse_u64(cols[2], sector_count) && parse_u64(cols[3], meta_offset)) {
                vdisc->spans.push_back(Span{
                    start_sector * kSector,
                    sector_count * kSector,
                    meta_offset,
                    0u
                });
            }
        } else if (kind == "FILE" && cols.size() >= 6) {
            std::uint64_t start_sector = 0, size_bytes = 0;
            const std::string &iso_rel = cols[4];
            const std::string &local_rel = cols[5];
            if (parse_u64(cols[2], start_sector) && parse_u64(cols[3], size_bytes)) {
                std::filesystem::path resolved_file;
                static constexpr const char kDcPrefix[] = "@dc_pack/";
                const bool is_dc_rel = dc_pack_active && local_rel.rfind(kDcPrefix, 0) == 0;
                if (is_dc_rel) {
                    const std::string sub_rel = local_rel.substr(sizeof(kDcPrefix) - 1);
                    if (!safe_relative_path(sub_rel)) {
                        std::fprintf(stderr, "[disc-folder] skipping unsafe dc_pack path in manifest: %s\n", local_rel.c_str());
                        continue;
                    }
                    resolved_file = dc_pack_root / os::path(sub_rel);
                } else {
                    if (!safe_relative_path(local_rel)) {
                        std::fprintf(stderr, "[disc-folder] skipping unsafe path in manifest: %s\n", local_rel.c_str());
                        continue;
                    }
                    resolved_file = base_dir / os::path(local_rel);
                }
                if (!mod_file_roots.empty()) {
                    std::string stripped_rel = is_dc_rel ? iso_rel : local_rel;
                    if (stripped_rel.rfind("layer0/", 0) == 0 || stripped_rel.rfind("layer0\\", 0) == 0) {
                        stripped_rel = stripped_rel.substr(7);
                    }
                    for (const auto &mroot : mod_file_roots) {
                        if (!is_dc_rel) {
                            const std::filesystem::path cand1 = mroot / os::path(local_rel);
                            if (std::filesystem::is_regular_file(cand1, ec)) {
                                resolved_file = cand1;
                                ++mod_overridden_files;
                                break;
                            }
                        }
                        const std::filesystem::path cand2 = mroot / os::path(stripped_rel);
                        if (std::filesystem::is_regular_file(cand2, ec)) {
                            resolved_file = cand2;
                            ++mod_overridden_files;
                            break;
                        }
                    }
                }
                const std::uint32_t file_id = static_cast<std::uint32_t>(vdisc->files.size());
                vdisc->files.push_back(os::utf8(resolved_file));
                if (size_bytes > 0) {
                    vdisc->spans.push_back(Span{
                        start_sector * kSector,
                        size_bytes,
                        0u,
                        file_id
                    });
                }
                ++extracted_files;
            }
        }
    }

    if (vdisc->total_sectors == 0 || vdisc->spans.empty()) {
        std::fprintf(stderr, "[disc-folder] %s: invalid or empty disc_manifest.tsv\n", manifest_utf8.c_str());
        return false;
    }

    std::sort(vdisc->spans.begin(), vdisc->spans.end(), [](const Span &a, const Span &b) {
        if (a.disk_offset != b.disk_offset) return a.disk_offset < b.disk_offset;
        return a.length > b.length;
    });

    // Deduplicate any aliased ISO file extents that start at the exact same sector.
    std::vector<Span> unique_spans;
    unique_spans.reserve(vdisc->spans.size());
    for (const Span &s : vdisc->spans) {
        if (!unique_spans.empty()) {
            const Span &prev = unique_spans.back();
            if (s.disk_offset < prev.disk_offset + prev.length) continue;
        }
        unique_spans.push_back(s);
    }
    vdisc->spans = std::move(unique_spans);

    const std::uint64_t total_bytes = vdisc->total_sectors * kSector;
    if (dc_pack_active) {
        std::fprintf(stderr, "[disc-folder] mounting non-destructive Director's Cut pack (%s) over %s\n",
                     dc_pack_edition.c_str(), os::utf8(base_dir).c_str());
    }
    std::fprintf(stderr, "[disc-folder] mounted extracted disc directory %s (%zu extracted files, %zu mod override(s), %llu virtual sectors)\n",
                 os::utf8(base_dir).c_str(), extracted_files, mod_overridden_files, static_cast<unsigned long long>(vdisc->total_sectors));

    return open(path, total_bytes, [vdisc](std::uint64_t offset, void *out, std::size_t bytes) -> std::size_t {
        return vdisc->read_bytes(offset, out, bytes);
    });
}

}
