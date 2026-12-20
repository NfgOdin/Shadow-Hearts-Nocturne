// Written by NFG.
#include "psx/gpu_thread.hpp"

#include "psx/pgxp.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
#include <immintrin.h>
#define NFG_GPU_THREAD_PAUSE() _mm_pause()
#else
#define NFG_GPU_THREAD_PAUSE() std::this_thread::yield()
#endif

namespace psx {

namespace {

void clear_packet(Gpu::StreamState &s) noexcept {
    s.args_have = 0;
    s.head[0] = s.head[1] = s.head[2] = 0u;
}

void to_command(Gpu::StreamState &s) noexcept {
    s.phase = GpuStreamTracker::kCommand;
    s.xfer_halfwords_left = 0;
    clear_packet(s);
}

void keep_word(Gpu::StreamState &s, std::uint32_t w) noexcept {
    if (s.args_have < 3) s.head[s.args_have] = w;
    ++s.args_have;
}

// Width and height of an A0h / C0h transfer, as Gpu::execute_gp0_packet reads them (psx-spx: 0 means the maximum).
int xfer_w(std::uint32_t size_word) noexcept { return static_cast<int>(((size_word - 1u) & 0x3FFu) + 1u); }
int xfer_h(std::uint32_t size_word) noexcept { return static_cast<int>((((size_word >> 16) - 1u) & 0x1FFu) + 1u); }

std::uint32_t float_bits(float f) noexcept {
    std::uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

float bits_float(std::uint32_t u) noexcept {
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

}  // namespace

// ---- GpuStreamTracker: mirrors Gpu::write_gp0 / execute_gp0_packet / write_gp1 / on_vblank, nothing else ----

bool GpuStreamTracker::gp0(std::uint32_t w) noexcept {
    switch (s_.phase) {
    case kCpuToVram:
        s_.xfer_halfwords_left -= 2;  // a word is two pixels; a lone pixel left over at the end is dropped
        if (s_.xfer_halfwords_left <= 0) to_command(s_);
        return false;
    case kPolyLine: {
        const bool can_term = s_.polyline_shaded ? s_.polyline_expect_color : !s_.polyline_expect_color;
        if ((w & 0xF000F000u) == 0x50005000u && can_term) {
            to_command(s_);
            return false;
        }
        const bool kept = s_.args_have < 4096;
        if (kept) keep_word(s_, w);
        if (s_.polyline_shaded) s_.polyline_expect_color = !s_.polyline_expect_color;
        return kept;
    }
    case kCommand:
        clear_packet(s_);
        s_.cur_cmd = static_cast<std::uint8_t>(w >> 24);
        keep_word(s_, w);
        s_.args_needed = Gpu::command_arg_count(s_.cur_cmd);
        if (s_.args_needed < 0) {
            s_.phase = kPolyLine;
            s_.polyline_shaded = (s_.cur_cmd & 0x10u) != 0;
            s_.polyline_expect_color = false;
            return true;
        }
        if (s_.args_needed <= 1) {
            execute();
            clear_packet(s_);
            return true;
        }
        s_.phase = kArgs;
        return true;
    default:  // kArgs
        keep_word(s_, w);
        if (s_.args_have >= s_.args_needed) {
            execute();
            if (s_.phase != kCpuToVram) to_command(s_);
        }
        return true;
    }
}

void GpuStreamTracker::gp0_transfer(std::uint32_t words) noexcept {
    s_.xfer_halfwords_left -= static_cast<int>(words * 2u);
    if (s_.xfer_halfwords_left <= 0) to_command(s_);
}

void GpuStreamTracker::execute() noexcept {
    const std::uint8_t cmd = s_.cur_cmd;
    const std::uint32_t w0 = s_.head[0];
    if (cmd == 0x1Fu) {
        s_.gpustat |= (1u << 24);
    } else if (cmd >= 0xA0u && cmd <= 0xBFu) {
        s_.xfer_halfwords_left = xfer_w(s_.head[2]) * xfer_h(s_.head[2]);
        s_.phase = kCpuToVram;
    } else if (cmd >= 0xC0u && cmd <= 0xDFu) {
        std::size_t size = static_cast<std::size_t>(xfer_w(s_.head[2])) * static_cast<std::size_t>(xfer_h(s_.head[2]));
        if (size & 1u) ++size;
        s_.read_fifo_size = size;
        s_.read_fifo_pos = 0;
    } else if (cmd == 0xE1u) {
        s_.gpustat = (s_.gpustat & ~0x87FFu) | (w0 & 0x7FFu) | ((w0 & 0x800u) << 4);
    } else if (cmd == 0xE6u) {
        s_.gpustat = (s_.gpustat & ~(3u << 11)) | ((w0 & 3u) << 11);
    }
}

void GpuStreamTracker::gp1(std::uint32_t w) noexcept {
    switch ((w >> 24) & 0x3Fu) {
    case 0x00u:
        s_.gpustat = 0x14802000u;
        to_command(s_);
        break;
    case 0x01u:
        to_command(s_);
        break;
    case 0x02u:
        s_.gpustat &= ~(1u << 24);
        break;
    case 0x03u:
        s_.gpustat = (s_.gpustat & ~(1u << 23)) | ((w & 1u) << 23);
        break;
    case 0x04u:
        s_.gpustat = (s_.gpustat & ~(3u << 29)) | ((w & 3u) << 29);
        break;
    case 0x08u:
        s_.gpustat = (s_.gpustat & ~0x007F4000u) | ((w & 0x3Fu) << 17) | (((w >> 6) & 1u) << 16) |
                     (((w >> 7) & 1u) << 14);
        break;
    default:
        break;
    }
}

// ---- GpuThread ----

GpuThread::GpuThread(Gpu &gpu) : gpu_(gpu) {
    tracker_.load(gpu_.stream_state());
}

GpuThread::~GpuThread() {
    if (thread_.joinable()) {
        sync();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_.store(true);
        }
        wake_.notify_one();
        thread_.join();
    }
}

void GpuThread::set_threaded(bool on) {
    sync();
    if (on && !thread_.joinable()) {
        ring_ = std::make_unique<std::uint32_t[]>(kRingSlots);
        thread_ = std::thread([this] { worker(); });
    }
    threaded_ = on;
    swap_xforms_ = on && (gpu_.model_swap_active() || gpu_.hats_active());
    if (swap_xforms_) {
        if (!worker_xforms_) worker_xforms_ = std::make_unique<Gpu::GteRing>();
        const pgxp::State &ps = pgxp::state();
        *worker_xforms_ = ps.gte_xforms;  // the worker is idle here
        xform_seq_sent_ = ps.gte_xform_seq;
        gpu_.set_gte_xform_ring(worker_xforms_.get());
    } else {
        gpu_.set_gte_xform_ring(nullptr);
    }
    glow_strength_ = gpu_.item_glow_strength;
    glow_rgb_ = gpu_.item_glow_rgb;
    glow_speed_ = gpu_.item_glow_pulse_speed;
}

void GpuThread::sync() {
    if (thread_.joinable()) {
        publish();
        if (tail_.load(std::memory_order_acquire) != head_local_) {
            ++sync_waits_;
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; tail_.load(std::memory_order_acquire) != head_local_; ++i) {
                if (i < 4096) NFG_GPU_THREAD_PAUSE();
                else std::this_thread::yield();
            }
            sync_wait_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
    }
    tracker_.load(gpu_.stream_state());
}

void GpuThread::set_item_glow(float strength, std::uint32_t rgb, float pulse_speed) {
    glow_strength_ = strength;
    glow_rgb_ = rgb;
    glow_speed_ = pulse_speed;
    if (!threaded_) {
        gpu_.item_glow_strength = strength;
        gpu_.item_glow_rgb = rgb;
        gpu_.item_glow_pulse_speed = pulse_speed;
        return;
    }
    reserve(4);
    put(kGlow);
    put(float_bits(strength));
    put(rgb);
    put(float_bits(pulse_speed));
}

template <typename T, std::uint32_t Slots>
void GpuThread::put_raw(const T &v) {
    std::uint32_t raw[Slots] = {};
    std::memcpy(raw, &v, sizeof(T));
    for (std::uint32_t i = 0; i < Slots; ++i) put(raw[i]);
}

void GpuThread::set_model_swap_live(const Gpu::SwapLive &live) {
    if (!threaded_) {
        gpu_.apply_model_swap_live(live);
        return;
    }
    reserve(1u + kSwapSlots);
    put(kSwap);
    put_raw<Gpu::SwapLive, kSwapSlots>(live);
}

// GTE transforms recorded since the last GP0 word go ahead of it. Only the newest kMaxGteXforms still exist in the
// live ring, which is all the swap code could have read without the thread too.
void GpuThread::send_new_xforms() {
    const pgxp::State &ps = pgxp::state();
    const std::uint32_t cur = ps.gte_xform_seq;
    if (cur == xform_seq_sent_) return;
    constexpr std::uint32_t kRing = static_cast<std::uint32_t>(pgxp::kMaxGteXforms);
    std::uint32_t from = xform_seq_sent_;
    if (cur < from || cur - from > kRing) from = (cur > kRing) ? cur - kRing : 0u;  // state load or a big jump
    for (std::uint32_t seq = from; seq < cur; ++seq) {
        reserve(1u + kXformSlots);
        put(kXform);
        put_raw<pgxp::GteTransform, kXformSlots>(ps.gte_xforms[seq & (kRing - 1u)]);
    }
    xform_seq_sent_ = cur;
}

void GpuThread::reset() {
    sync();
    gpu_.reset();
    tracker_.load(gpu_.stream_state());
}

void GpuThread::write_gp0(std::uint32_t word) {
    if (!threaded_) {
        gpu_.write_gp0(word);
        return;
    }
    if (swap_xforms_) send_new_xforms();
    const bool kept = tracker_.gp0(word);
    pgxp::VertexData pv{};
    bool has_pv = false;
    if (kept && gpu_.pgxp_enabled) {
        pgxp::lookup_gp0_word(word, pv);
        static const pgxp::VertexData kNone{};
        has_pv = std::memcmp(&pv, &kNone, sizeof(pv)) != 0;
    }
    reserve(2u + (has_pv ? kPvSlots : 0u));
    put(has_pv ? kGp0Pv : kGp0);
    put(word);
    if (has_pv) {
        std::uint32_t raw[kPvSlots] = {};
        std::memcpy(raw, &pv, sizeof(pv));
        for (std::uint32_t i = 0; i < kPvSlots; ++i) put(raw[i]);
    }
    if (head_local_ - head_published_ >= kPublishEvery) publish();
}

bool GpuThread::in_cpu_to_vram() const noexcept {
    return threaded_ ? tracker_.in_cpu_to_vram() : gpu_.in_cpu_to_vram();
}

void GpuThread::write_gp0_words(const std::uint32_t *words, std::uint32_t count) {
    if (!threaded_) {
        gpu_.write_gp0_words(words, count);
        return;
    }
    if (!words) return;
    while (count > 0) {
        if (!tracker_.in_cpu_to_vram()) {
            write_gp0(*words++);
            --count;
            continue;
        }
        // Only the words the transfer still takes go as one block: the GPU must not look up PGXP data for the
        // commands after it (Gpu::write_gp0_words would), that happens here instead.
        const std::uint32_t n = std::min({count, tracker_.cpu_to_vram_words_left(), 65536u});
        reserve(1u + n);
        put(kGp0Bulk | (n << 8));
        for (std::uint32_t i = 0; i < n; ++i) put(words[i]);
        tracker_.gp0_transfer(n);
        words += n;
        count -= n;
        if (head_local_ - head_published_ >= kPublishEvery) publish();
    }
}

void GpuThread::write_gp1(std::uint32_t word) {
    if (!threaded_) {
        gpu_.write_gp1(word);
        return;
    }
    tracker_.gp1(word);
    reserve(2);
    put(kGp1);
    put(word);
}

std::uint32_t GpuThread::read_data() {
    if (!threaded_) return gpu_.read_data();
    sync();
    const std::uint32_t v = gpu_.read_data();
    tracker_.load(gpu_.stream_state());
    return v;
}

std::uint32_t GpuThread::read_stat() const {
    if (!threaded_) return gpu_.read_stat();
    publish();  // games read GPUSTAT right after sending a draw list: a good moment to hand it over
    return tracker_.read_stat();
}

void GpuThread::on_vblank() {
    if (!threaded_) {
        gpu_.on_vblank();
        return;
    }
    tracker_.vblank();
    reserve(1);
    put(kVblank);
    publish();
}

void GpuThread::reserve(std::uint32_t slots) {
    for (int i = 0; head_local_ + slots - tail_.load(std::memory_order_acquire) > kRingSlots; ++i) {
        publish();
        if (i < 4096) NFG_GPU_THREAD_PAUSE();
        else std::this_thread::yield();
    }
}

void GpuThread::publish() const {
    if (head_published_ == head_local_) return;
    head_published_ = head_local_;
    head_.store(head_local_, std::memory_order_seq_cst);
    if (sleeping_.load(std::memory_order_seq_cst)) {
        std::lock_guard<std::mutex> lock(mutex_);
        wake_.notify_one();
    }
}

void GpuThread::worker() {
    std::uint64_t tail = 0;
    for (;;) {
        std::uint64_t head = head_.load(std::memory_order_acquire);
        if (head == tail) {
            for (int i = 0; i < 2000 && head == tail; ++i) {
                NFG_GPU_THREAD_PAUSE();
                head = head_.load(std::memory_order_acquire);
            }
            if (head == tail) {
                std::unique_lock<std::mutex> lock(mutex_);
                sleeping_.store(true, std::memory_order_seq_cst);
                wake_.wait(lock, [&] { return stop_.load() || head_.load(std::memory_order_seq_cst) != tail; });
                sleeping_.store(false, std::memory_order_seq_cst);
                if (stop_.load() && head_.load() == tail) return;
                continue;
            }
        }
        while (tail != head) {
            run_record(tail);
            tail_.store(tail, std::memory_order_release);
        }
    }
}

void GpuThread::run_record(std::uint64_t &tail) {
    const std::uint32_t h = ring_[tail++ & kRingMask];
    switch (h & 0xFFu) {
    case kGp0: {
        static const pgxp::VertexData kNone{};
        gpu_.write_gp0_prelooked(ring_[tail++ & kRingMask], kNone);
        break;
    }
    case kGp0Pv: {
        const std::uint32_t word = ring_[tail++ & kRingMask];
        std::uint32_t raw[kPvSlots] = {};
        for (std::uint32_t i = 0; i < kPvSlots; ++i) raw[i] = ring_[tail++ & kRingMask];
        pgxp::VertexData pv{};
        std::memcpy(&pv, raw, sizeof(pv));
        gpu_.write_gp0_prelooked(word, pv);
        break;
    }
    case kGp0Bulk: {
        const std::uint32_t n = h >> 8;
        const std::uint32_t first = static_cast<std::uint32_t>(tail & kRingMask);
        const std::uint32_t part = std::min(n, kRingSlots - first);
        gpu_.write_gp0_words(&ring_[first], part);
        if (n > part) gpu_.write_gp0_words(&ring_[0], n - part);
        tail += n;
        break;
    }
    case kGp1:
        gpu_.write_gp1(ring_[tail++ & kRingMask]);
        break;
    case kVblank:
        gpu_.on_vblank();
        break;
    case kXform: {
        std::uint32_t raw[kXformSlots] = {};
        for (std::uint32_t i = 0; i < kXformSlots; ++i) raw[i] = ring_[tail++ & kRingMask];
        pgxp::GteTransform xf;
        std::memcpy(&xf, raw, sizeof(xf));
        if (worker_xforms_ && xf.seq > 0u) (*worker_xforms_)[(xf.seq - 1u) & (pgxp::kMaxGteXforms - 1u)] = xf;
        break;
    }
    case kSwap: {
        std::uint32_t raw[kSwapSlots] = {};
        for (std::uint32_t i = 0; i < kSwapSlots; ++i) raw[i] = ring_[tail++ & kRingMask];
        Gpu::SwapLive live;
        std::memcpy(&live, raw, sizeof(live));
        gpu_.apply_model_swap_live(live);
        break;
    }
    case kGlow:
        gpu_.item_glow_strength = bits_float(ring_[tail++ & kRingMask]);
        gpu_.item_glow_rgb = ring_[tail++ & kRingMask];
        gpu_.item_glow_pulse_speed = bits_float(ring_[tail++ & kRingMask]);
        break;
    default:
        break;
    }
}

}  // namespace psx
