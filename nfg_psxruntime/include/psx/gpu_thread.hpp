// Written by NFG.
#pragma once

// GPU thread for the PS1 runtime: the game's GPU commands run on a worker thread while the CPU goes on.
//
// Measured 2026-12-12 (Koudelka, .knowledge/Nfg_Research/systems/fast-forward-speed.md): GPU command work is about
// 37% of a frame on the emulation thread, and every draw list is followed by a GPUSTAT read within about 10 us. So
// the CPU side can't wait for the GPU at GPUSTAT: GpuStreamTracker keeps an exact copy of the GP0 framing and of
// every GPUSTAT bit (psx-spx GPU: GP0 E1h/E6h, 1Fh, A0h/C0h transfers, GP1 00h-08h, the interlace field at vblank),
// and GpuThread answers GPUSTAT from it. The CPU waits for the GPU only where it really needs the GPU's own state:
// GPUREAD, reset, and sync() before host code touches the Gpu (presenting, save states, settings, pictures).
//
// PGXP data for each GP0 word is looked up on the CPU side, in stream order, because the PGXP state moves on with
// the CPU (Gpu::write_gp0_prelooked). Model swaps also read the GTE transform ring while drawing: while one is
// loaded, every new ring entry goes into the queue ahead of the next GP0 word and the worker keeps its own copy of
// the ring (Gpu::set_gte_xform_ring), so the swap code sees the ring exactly as it stood at that word.

#include "psx/gpu.hpp"
#include "psx/system.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace psx {

// The GP0 word stream as the GPU will see it, one word ahead of the GPU. Pure, no threads: tests run it word by word
// against a real Gpu and compare stream_state() and read_stat().
class GpuStreamTracker {
public:
    void load(const Gpu::StreamState &s) noexcept { s_ = s; }
    const Gpu::StreamState &state() const noexcept { return s_; }

    // Returns true when the GPU keeps this word in a packet (its PGXP data must be looked up).
    bool gp0(std::uint32_t w) noexcept;
    // `words` words of a CPU-to-VRAM transfer (never more than cpu_to_vram_words_left()).
    void gp0_transfer(std::uint32_t words) noexcept;
    void gp1(std::uint32_t w) noexcept;
    void vblank() noexcept { s_.gpustat ^= (1u << 31); }

    bool in_cpu_to_vram() const noexcept { return s_.phase == kCpuToVram; }
    std::uint32_t cpu_to_vram_words_left() const noexcept {
        return in_cpu_to_vram() ? static_cast<std::uint32_t>((s_.xfer_halfwords_left + 1) / 2) : 0u;
    }
    std::uint32_t read_stat() const noexcept {
        std::uint32_t st = s_.gpustat | (1u << 26) | (1u << 28) | (1u << 25);
        if (s_.read_fifo_pos < s_.read_fifo_size) st |= (1u << 27);
        return st;
    }

    static constexpr std::uint8_t kCommand = 0, kArgs = 1, kPolyLine = 2, kCpuToVram = 3;

private:
    void execute() noexcept;
    Gpu::StreamState s_{};
};

class GpuThread final : public GpuSink {
public:
    explicit GpuThread(Gpu &gpu);
    ~GpuThread() override;
    GpuThread(const GpuThread &) = delete;
    GpuThread &operator=(const GpuThread &) = delete;

    // Waits for the GPU, then runs on the worker (true) or straight on the caller (false).
    void set_threaded(bool on);
    bool threaded() const noexcept { return threaded_; }
    // Waits until the GPU has run every queued command, then takes its stream state again. Afterwards the Gpu can be
    // read and changed freely until the next GPU command arrives.
    void sync();
    // Mod item glow settings, applied in stream order (they are read while drawing).
    void set_item_glow(float strength, std::uint32_t rgb, float pulse_speed);
    void set_item_glow_strength(float strength) { set_item_glow(strength, glow_rgb_, glow_speed_); }
    // Model swap inputs for the coming frame (host psx_model_swap.hpp), applied in stream order.
    void set_model_swap_live(const Gpu::SwapLive &live);

    std::uint64_t sync_waits() const noexcept { return sync_waits_; }  // syncs that found work still queued
    double sync_wait_ms() const noexcept { return sync_wait_ms_; }

    void reset() override;
    void write_gp0(std::uint32_t word) override;
    bool in_cpu_to_vram() const noexcept override;
    void write_gp0_words(const std::uint32_t *words, std::uint32_t count) override;
    void write_gp1(std::uint32_t word) override;
    std::uint32_t read_data() override;
    std::uint32_t read_stat() const override;
    void on_vblank() override;

private:
    static constexpr std::uint32_t kRingSlots = 1u << 20;  // 4 MiB of words
    static constexpr std::uint32_t kRingMask = kRingSlots - 1u;
    static constexpr std::uint32_t kPublishEvery = 512u;
    static constexpr std::uint32_t kPvSlots = (sizeof(pgxp::VertexData) + 3u) / 4u;

    static constexpr std::uint32_t kXformSlots = (sizeof(pgxp::GteTransform) + 3u) / 4u;
    static constexpr std::uint32_t kSwapSlots = (sizeof(Gpu::SwapLive) + 3u) / 4u;

    enum Kind : std::uint32_t { kGp0 = 1, kGp0Pv = 2, kGp0Bulk = 3, kGp1 = 4, kVblank = 5, kGlow = 6, kXform = 7, kSwap = 8 };

    void reserve(std::uint32_t slots);
    void put(std::uint32_t v) noexcept { ring_[head_local_++ & kRingMask] = v; }
    void publish() const;
    void send_new_xforms();
    template <typename T, std::uint32_t Slots> void put_raw(const T &v);
    void worker();
    void run_record(std::uint64_t &tail);

    Gpu &gpu_;
    GpuStreamTracker tracker_;
    bool threaded_ = false;
    float glow_strength_ = 0.0f;
    std::uint32_t glow_rgb_ = 0xFFCC44u;
    float glow_speed_ = 1.0f;

    bool swap_xforms_ = false;                     // a model swap or a hat is on: forward GTE transforms
    std::uint32_t xform_seq_sent_ = 0u;
    std::unique_ptr<Gpu::GteRing> worker_xforms_;  // the worker's copy of the GTE transform ring

    std::unique_ptr<std::uint32_t[]> ring_;
    std::uint64_t head_local_ = 0;                 // producer's own write position
    mutable std::uint64_t head_published_ = 0;
    mutable std::atomic<std::uint64_t> head_{0};   // what the worker may read up to
    std::atomic<std::uint64_t> tail_{0};           // what the worker has finished
    mutable std::atomic<bool> sleeping_{false};
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    mutable std::condition_variable wake_;
    std::thread thread_;
    std::uint64_t sync_waits_ = 0;
    double sync_wait_ms_ = 0.0;
};

}  // namespace psx
