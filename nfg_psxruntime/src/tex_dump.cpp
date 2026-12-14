// Written by NFG.
#include "psx/tex_dump.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace psx::texdump {

namespace {

constexpr std::uint64_t kFnvOffset = 0xCBF29CE484222325ull;
constexpr std::uint64_t kFnvPrime = 0x00000100000001B3ull;

inline std::uint64_t avalanche(std::uint64_t z) noexcept {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

inline std::uint64_t fnv_u16(std::uint64_t h, std::uint16_t v) noexcept {
    h = (h ^ (v & 0xFFu)) * kFnvPrime;
    h = (h ^ (v >> 8)) * kFnvPrime;
    return h;
}

inline std::uint16_t vram_at(const std::uint16_t *vram, int x, int y) noexcept {
    return vram[(y & (kVramH - 1)) * kVramW + (x & (kVramW - 1))];
}

// Does the half-open span [a, a + n) on a ring of size `ring` touch [s, s + len)?
inline bool ring_overlaps(int a, int n, int s, int len, int ring) noexcept {
    if (n <= 0) return false;
    if (n >= ring) return true;
    a &= (ring - 1);
    const int a_end = a + n;  // may exceed ring (wraps)
    if (s < a_end && s + len > a) return true;
    if (a_end > ring && s < a_end - ring) return true;
    return false;
}

struct SeenKey {
    std::uint64_t a = 0, b = 0;
    bool operator==(const SeenKey &o) const noexcept { return a == o.a && b == o.b; }
};
struct SeenKeyHash {
    std::size_t operator()(const SeenKey &k) const noexcept { return static_cast<std::size_t>(avalanche(k.a ^ avalanche(k.b))); }
};
struct TexKeyHash {
    std::size_t operator()(const TexKey &k) const noexcept { return static_cast<std::size_t>(avalanche(k.tex_hash ^ avalanche(k.clut_hash))); }
};

}  // namespace

std::uint64_t hash_vram_rect(const std::uint16_t *vram, int x, int y, int w, int h) noexcept {
    if (!vram || w <= 0 || h <= 0) return 0;
    std::uint64_t acc = kFnvOffset ^ (static_cast<std::uint64_t>(w) << 32) ^ static_cast<std::uint64_t>(h);
    for (int dy = 0; dy < h; ++dy) {
        const int vy = (y + dy) & (kVramH - 1);
        const std::uint16_t *row = vram + vy * kVramW;
        for (int dx = 0; dx < w; ++dx) {
            acc = fnv_u16(acc, row[(x + dx) & (kVramW - 1)]);
        }
    }
    const std::uint64_t out = avalanche(acc);
    return out ? out : 1u;  // 0 is reserved for "no CLUT"
}

std::uint64_t hash_clut(const std::uint16_t *vram, int clut_x, int clut_y, int depth) noexcept {
    if (!vram || depth < 0 || depth >= 2) return 0;
    const int n = (depth == 0) ? 16 : 256;
    std::uint64_t acc = kFnvOffset ^ (0x434C555400000000ull | static_cast<std::uint64_t>(depth + 1));
    for (int i = 0; i < n; ++i) {
        acc = fnv_u16(acc, vram_at(vram, clut_x + i, clut_y));
    }
    const std::uint64_t out = avalanche(acc);
    return out ? out : 1u;
}

std::uint32_t psx_color_to_rgba(std::uint16_t c) noexcept {
    if (c == 0) return 0u;
    const std::uint32_t r5 = c & 31u;
    const std::uint32_t g5 = (c >> 5) & 31u;
    const std::uint32_t b5 = (c >> 10) & 31u;
    const std::uint32_t r8 = (r5 << 3) | (r5 >> 2);
    const std::uint32_t g8 = (g5 << 3) | (g5 >> 2);
    const std::uint32_t b8 = (b5 << 3) | (b5 >> 2);
    return r8 | (g8 << 8) | (b8 << 16) | 0xFF000000u;
}

int block_texel_width(int depth) noexcept {
    if (depth == 0) return kBlockW * 4;
    if (depth == 1) return kBlockW * 2;
    return kBlockW;
}

void decode_block_rgba(const std::uint16_t *vram, int bx, int by, int depth, int clut_x, int clut_y,
                       std::vector<std::uint32_t> &out) {
    const int tw = block_texel_width(depth);
    out.assign(static_cast<std::size_t>(tw) * kBlockH, 0u);
    if (!vram) return;
    for (int y = 0; y < kBlockH; ++y) {
        std::uint32_t *dst = out.data() + static_cast<std::size_t>(y) * tw;
        for (int x = 0; x < tw; ++x) {
            std::uint16_t c;
            if (depth == 0) {
                const std::uint16_t hw = vram_at(vram, bx + (x >> 2), by + y);
                const int idx = (hw >> ((x & 3) * 4)) & 0xF;
                c = vram_at(vram, clut_x + idx, clut_y);
            } else if (depth == 1) {
                const std::uint16_t hw = vram_at(vram, bx + (x >> 1), by + y);
                const int idx = (hw >> ((x & 1) * 8)) & 0xFF;
                c = vram_at(vram, clut_x + idx, clut_y);
            } else {
                c = vram_at(vram, bx + x, by + y);
            }
            dst[x] = psx_color_to_rgba(c);
        }
    }
}

std::string format_filename(TexKey key, int w, int h) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "%016llx_%016llx_%dx%d.png",
                  static_cast<unsigned long long>(key.tex_hash), static_cast<unsigned long long>(key.clut_hash), w, h);
    return buf;
}

std::string format_sidecar_json(const DumpMeta &m) {
    char buf[640];
    const int bits = (m.depth == 0) ? 4 : (m.depth == 1) ? 8 : 15;
    char clut[128];
    if (m.depth < 2) {
        std::snprintf(clut, sizeof clut, "{\"x\": %d, \"y\": %d, \"entries\": %d}", m.clut_x, m.clut_y, m.depth == 0 ? 16 : 256);
    } else {
        std::snprintf(clut, sizeof clut, "null");
    }
    std::snprintf(buf, sizeof buf,
                  "{\n"
                  "  \"format\": \"nfg-psx-texdump-1\",\n"
                  "  \"tex_hash\": \"%016llx\",\n"
                  "  \"clut_hash\": \"%016llx\",\n"
                  "  \"width\": %d,\n"
                  "  \"height\": %d,\n"
                  "  \"depth_bits\": %d,\n"
                  "  \"vram\": {\"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d},\n"
                  "  \"clut\": %s,\n"
                  "  \"kind\": \"%s\"\n"
                  "}\n",
                  static_cast<unsigned long long>(m.key.tex_hash), static_cast<unsigned long long>(m.key.clut_hash),
                  m.width, m.height, bits, m.vram_x, m.vram_y, kBlockW, kBlockH, clut, m.ui_2d ? "ui_2d" : "world_3d");
    return buf;
}

struct Dumper::Impl {
    PngWriter writer;

    // Main (emulation) thread state.
    std::uint32_t gen[kBlockCount]{};
    bool rt[kBlockCount]{};
    std::uint64_t block_hash[kBlockCount]{};
    std::uint32_t block_hash_gen[kBlockCount]{};
    bool block_hash_valid[kBlockCount]{};
    std::unordered_set<SeenKey, SeenKeyHash> seen;
    std::unordered_set<TexKey, TexKeyHash> queued_keys;
    Stats st{};

    // Writer thread.
    struct Job {
        std::filesystem::path png, json;
        std::string json_text;
        int w = 0, h = 0;
        std::vector<std::uint32_t> rgba;
    };
    static constexpr std::size_t kMaxQueue = 128;
    std::mutex mu;
    std::condition_variable cv, idle_cv;
    std::deque<Job> jobs;
    std::size_t in_flight = 0;
    bool stop = false;
    std::atomic<std::uint64_t> written{0};
    std::thread worker;

    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [this] { return stop || !jobs.empty(); });
                if (jobs.empty()) return;
                job = std::move(jobs.front());
                jobs.pop_front();
                ++in_flight;
            }
            std::error_code ec;
            std::filesystem::create_directories(job.png.parent_path(), ec);
            if (!std::filesystem::is_regular_file(job.png, ec)) {
                if (writer && writer(job.png, static_cast<std::uint32_t>(job.w), static_cast<std::uint32_t>(job.h), job.rgba.data())) {
                    std::ofstream js(job.json, std::ios::binary | std::ios::trunc);
                    js << job.json_text;
                    written.fetch_add(1, std::memory_order_relaxed);
                }
            }
            {
                std::lock_guard<std::mutex> lk(mu);
                --in_flight;
                if (jobs.empty() && in_flight == 0) idle_cv.notify_all();
            }
        }
    }
};

Dumper::Dumper(std::filesystem::path dump_root, PngWriter writer)
    : root_(std::move(dump_root)), impl_(std::make_unique<Impl>()) {
    impl_->writer = std::move(writer);
    impl_->worker = std::thread([this] { impl_->run(); });
}

Dumper::~Dumper() {
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->stop = true;
    }
    impl_->cv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
}

void Dumper::on_vram_write(int x, int y, int w, int h) noexcept {
    for (int r = 0; r < kBlockRows; ++r) {
        if (!ring_overlaps(y, h, r * kBlockH, kBlockH, kVramH)) continue;
        for (int c = 0; c < kBlockCols; ++c) {
            if (!ring_overlaps(x, w, c * kBlockW, kBlockW, kVramW)) continue;
            const int b = r * kBlockCols + c;
            ++impl_->gen[b];
            impl_->rt[b] = false;
        }
    }
}

void Dumper::on_draw_area(int x1, int y1, int x2, int y2) noexcept {
    if (x2 < x1 || y2 < y1) return;
    for (int r = 0; r < kBlockRows; ++r) {
        if (!ring_overlaps(y1, y2 - y1 + 1, r * kBlockH, kBlockH, kVramH)) continue;
        for (int c = 0; c < kBlockCols; ++c) {
            if (ring_overlaps(x1, x2 - x1 + 1, c * kBlockW, kBlockW, kVramW)) impl_->rt[r * kBlockCols + c] = true;
        }
    }
}

void Dumper::on_draw(const std::uint16_t *vram, int texpage_x, int texpage_y, int depth, int clut_x, int clut_y,
                     int umin, int umax, int vmin, int vmax, std::uint32_t tex_window, bool ui_2d) {
    Impl &d = *impl_;
    ++d.st.draws;
    if (!vram) return;
    if (depth > 2) depth = 2;  // psx-spx: texture page colors 3 (reserved) behaves as 15-bit
    if (depth == 2) { clut_x = 0; clut_y = 0; }
    if (tex_window != 0) { umin = 0; umax = 255; vmin = 0; vmax = 255; }
    umin = std::clamp(umin, 0, 255); umax = std::clamp(umax, umin, 255);
    (void)vmin; (void)vmax;  // a page is exactly one block row tall
    const int shift = (depth == 0) ? 2 : (depth == 1) ? 1 : 0;
    const int x0 = texpage_x + (umin >> shift);
    const int x1 = texpage_x + (umax >> shift);
    const int c0 = x0 / kBlockW;
    const int c1 = x1 / kBlockW;
    if (c1 != c0) ++d.st.straddles;
    const int row = (texpage_y / kBlockH) & (kBlockRows - 1);

    // CLUT generation: sum of the generations of the blocks its row touches (monotonic, so any write changes it).
    std::uint32_t clut_gen = 0;
    if (depth < 2) {
        const int n = (depth == 0) ? 16 : 256;
        const int cr = (clut_y / kBlockH) & (kBlockRows - 1);
        for (int c = 0; c < kBlockCols; ++c) {
            if (ring_overlaps(clut_x, n, c * kBlockW, kBlockW, kVramW)) clut_gen += d.gen[cr * kBlockCols + c];
        }
    }

    for (int cc = c0; cc <= c1; ++cc) {
        const int col = cc & (kBlockCols - 1);
        const int b = row * kBlockCols + col;
        if (d.rt[b]) { ++d.st.skipped_rt; continue; }
        const SeenKey sk{static_cast<std::uint64_t>(b) | (static_cast<std::uint64_t>(depth) << 8) |
                             (static_cast<std::uint64_t>(clut_x & 1023) << 16) | (static_cast<std::uint64_t>(clut_y & 511) << 32),
                         static_cast<std::uint64_t>(d.gen[b]) | (static_cast<std::uint64_t>(clut_gen) << 32)};
        if (d.seen.count(sk)) continue;

        const int bx = col * kBlockW;
        const int by = row * kBlockH;
        if (!d.block_hash_valid[b] || d.block_hash_gen[b] != d.gen[b]) {
            d.block_hash[b] = hash_vram_rect(vram, bx, by, kBlockW, kBlockH);
            d.block_hash_gen[b] = d.gen[b];
            d.block_hash_valid[b] = true;
        }
        const TexKey key{d.block_hash[b], hash_clut(vram, clut_x, clut_y, depth)};
        if (d.queued_keys.count(key)) { d.seen.insert(sk); continue; }

        Impl::Job job;
        decode_block_rgba(vram, bx, by, depth, clut_x, clut_y, job.rgba);
        job.w = block_texel_width(depth);
        job.h = kBlockH;
        DumpMeta m{};
        m.key = key; m.width = job.w; m.height = job.h; m.depth = depth;
        m.vram_x = bx; m.vram_y = by; m.clut_x = clut_x; m.clut_y = clut_y; m.ui_2d = ui_2d;
        const std::filesystem::path dir = root_ / (ui_2d ? "ui_2d" : "world_3d");
        job.png = dir / format_filename(key, job.w, job.h);
        job.json = job.png;
        job.json.replace_extension(".json");
        job.json_text = format_sidecar_json(m);
        {
            std::lock_guard<std::mutex> lk(d.mu);
            if (d.jobs.size() >= Impl::kMaxQueue) { ++d.st.dropped; continue; }  // not marked seen: retried next time
            d.jobs.push_back(std::move(job));
        }
        d.cv.notify_one();
        d.queued_keys.insert(key);
        d.seen.insert(sk);
        ++d.st.queued;
    }
}

void Dumper::wait_idle() {
    std::unique_lock<std::mutex> lk(impl_->mu);
    impl_->idle_cv.wait(lk, [this] { return impl_->jobs.empty() && impl_->in_flight == 0; });
}

Stats Dumper::stats() const {
    Stats s = impl_->st;
    s.written = impl_->written.load(std::memory_order_relaxed);
    return s;
}

}  // namespace psx::texdump
