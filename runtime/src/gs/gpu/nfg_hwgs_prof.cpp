// Written by NFG.
// NFG_HWGS_PROF: per-pass GPU timestamps for NFG-HWGS frames (see nfg_hwgs_prof.hpp).

#include "nfg_hwgs_prof.hpp"

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)

#include "ps2/os.hpp"

#include <webgpu/wgpu.h>  // wgpuDevicePoll (wgpu-native)

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace ps2::gs::gpu::nfg_hwgs::prof {

namespace {

// WebGPU caps a query set at 4096 queries: two per pass.
constexpr std::uint32_t kSlots = 2048;

const char *const kName[kKinds] = {"gs.wgsl compute", "hw draw passes", "msaa bg restore", "msaa resolve",
                                   "sync load", "sync store", "sync display", "self copy", "scene depth"};

struct Slot {
    Kind kind = kGsCompute;
    std::uint64_t pixels = 0;
    std::uint32_t draws = 0;
};

struct Totals {
    std::uint64_t ns = 0, passes = 0, pixels = 0, draws = 0;
};

struct State {
    bool on = false;
    std::uint32_t every = 300;
    WGPUDevice device = nullptr;
    WGPUQuerySet queries = nullptr;
    WGPUBuffer resolve_buf = nullptr, read_buf = nullptr;
    std::array<WGPUPassTimestampWrites, kSlots> writes{};
    std::array<Slot, kSlots> slots{};
    std::uint32_t used = 0;      // slots handed out since the last collect()
    std::uint32_t resolved = 0;  // slots resolve() copied into read_buf
    std::uint64_t dropped = 0;   // passes that found no free slot
    std::array<Totals, kKinds> totals{};
    std::uint64_t since = ~0ull;  // first vblank of the current report
    std::uint64_t submits = 0;
};

State g;

WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = size;
    bd.usage = usage;
    return wgpuDeviceCreateBuffer(g.device, &bd);
}

std::uint32_t take(Kind kind, std::uint64_t pixels, std::uint32_t draws) {
    if (g.used >= kSlots) {
        ++g.dropped;
        return kSlots;
    }
    const std::uint32_t s = g.used++;
    g.slots[s] = {kind, pixels, draws};
    return s;
}

void print(std::uint64_t vblank) {
    const std::uint64_t frames = vblank > g.since ? vblank - g.since : 1;
    std::uint64_t all = 0, passes = 0;
    for (const Totals &t : g.totals) all += t.ns, passes += t.passes;
    std::fprintf(stderr, "[hwgs-prof] vblanks %llu-%llu: %.2f ms GPU per vblank in %.1f timed passes per vblank (%llu submits, %llu passes untimed)\n",
                 static_cast<unsigned long long>(g.since), static_cast<unsigned long long>(vblank), static_cast<double>(all) / 1e6 / static_cast<double>(frames),
                 static_cast<double>(passes) / static_cast<double>(frames), static_cast<unsigned long long>(g.submits), static_cast<unsigned long long>(g.dropped));
    for (int k = 0; k < kKinds; ++k) {
        const Totals &t = g.totals[k];
        if (!t.passes) continue;
        std::fprintf(stderr, "[hwgs-prof]   %-16s %7.2f ms/vblank %5.1f%%  %7.1f passes/vblank  %7.1f us/pass  %6.2f Mpx/pass",
                     kName[k], static_cast<double>(t.ns) / 1e6 / static_cast<double>(frames), all ? 100.0 * static_cast<double>(t.ns) / static_cast<double>(all) : 0.0,
                     static_cast<double>(t.passes) / static_cast<double>(frames), static_cast<double>(t.ns) / 1e3 / static_cast<double>(t.passes),
                     static_cast<double>(t.pixels) / 1e6 / static_cast<double>(t.passes));
        if (t.draws) std::fprintf(stderr, "  %.1f draws/pass", static_cast<double>(t.draws) / static_cast<double>(t.passes));
        std::fprintf(stderr, "\n");
    }
    g.totals = {};
    g.dropped = 0;
    g.submits = 0;
    g.since = vblank;
}

}  // namespace

bool on() noexcept { return g.on; }

void init(WGPUDevice device, bool timestamps) {
    const std::string spec = os::env("NFG_HWGS_PROF");
    if (spec.empty()) return;
    if (!os::env("PS2_TIME").empty()) {
        // PS2_TIME's flush_and_wait submits from the emulation thread while the drawing thread submits too, so two submits
        // would share these query slots and the read-back buffer.
        std::fprintf(stderr, "[hwgs-prof] off: PS2_TIME submits from the emulation thread as well; time the run another way\n");
        return;
    }
    if (!timestamps) {
        std::fprintf(stderr, "[hwgs-prof] NFG_HWGS_PROF is set, but this GPU has no timestamp queries: nothing is measured\n");
        return;
    }
    const unsigned long every = std::strtoul(spec.c_str(), nullptr, 10);
    g.every = every ? static_cast<std::uint32_t>(every) : 300u;
    g.device = device;
    WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
    qd.type = WGPUQueryType_Timestamp;
    qd.count = kSlots * 2;
    g.queries = wgpuDeviceCreateQuerySet(device, &qd);
    g.resolve_buf = make_buffer(kSlots * 16ull, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
    g.read_buf = make_buffer(kSlots * 16ull, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (!g.queries || !g.resolve_buf || !g.read_buf) {
        std::fprintf(stderr, "[hwgs-prof] could not make the query set or its buffers: nothing is measured\n");
        shutdown();
        return;
    }
    for (std::uint32_t s = 0; s < kSlots; ++s) {
        g.writes[s] = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        g.writes[s].querySet = g.queries;
        g.writes[s].beginningOfPassWriteIndex = s * 2;
        g.writes[s].endOfPassWriteIndex = s * 2 + 1;
    }
    g.on = true;
    std::fprintf(stderr, "[hwgs-prof] on: GPU time per NFG-HWGS pass kind, printed every %u vblanks (the submit thread is off while measuring)\n", g.every);
}

const WGPUPassTimestampWrites *next(Kind kind, std::uint64_t pixels, std::uint32_t draws) {
    if (!g.on) return nullptr;
    const std::uint32_t s = take(kind, pixels, draws);
    return s < kSlots ? &g.writes[s] : nullptr;
}

std::uint32_t bracket_begin(WGPUCommandEncoder enc, Kind kind, std::uint64_t pixels) {
    if (!g.on || !enc) return kSlots;
    const std::uint32_t s = take(kind, pixels, 0);
    if (s >= kSlots) return kSlots;
    WGPUPassTimestampWrites w = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    w.querySet = g.queries;
    w.endOfPassWriteIndex = s * 2;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    cd.timestampWrites = &w;
    if (WGPUComputePassEncoder p = wgpuCommandEncoderBeginComputePass(enc, &cd)) {
        wgpuComputePassEncoderEnd(p);
        wgpuComputePassEncoderRelease(p);
    }
    return s;
}

void bracket_end(WGPUCommandEncoder enc, std::uint32_t slot) {
    if (!g.on || !enc || slot >= kSlots) return;
    WGPUPassTimestampWrites w = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    w.querySet = g.queries;
    w.beginningOfPassWriteIndex = slot * 2 + 1;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    cd.timestampWrites = &w;
    if (WGPUComputePassEncoder p = wgpuCommandEncoderBeginComputePass(enc, &cd)) {
        wgpuComputePassEncoderEnd(p);
        wgpuComputePassEncoderRelease(p);
    }
}

void resolve(WGPUCommandEncoder enc) {
    if (!g.on || !enc || g.used == 0) return;
    wgpuCommandEncoderResolveQuerySet(enc, g.queries, 0, g.used * 2, g.resolve_buf, 0);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g.resolve_buf, 0, g.read_buf, 0, g.used * 16ull);
    g.resolved = g.used;
}

void collect(std::uint64_t vblank) {
    if (!g.on) return;
    if (g.since == ~0ull) g.since = vblank;
    ++g.submits;
    if (g.resolved) {
        struct Wait {
            bool done = false;
            WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Success;
        } wait;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void *w, void *) {
            auto *wt = static_cast<Wait *>(w);
            wt->status = status;
            wt->done = true;
            // Aborted: the device is going away at the end of the run, which leaves nothing worth saying.
            if (status != WGPUMapAsyncStatus_Success && status != WGPUMapAsyncStatus_Aborted)
                std::fprintf(stderr, "[hwgs-prof] reading the timestamps failed (status %d: %.*s)\n", static_cast<int>(status),
                             static_cast<int>(message.data && message.length != WGPU_STRLEN ? message.length : 0), message.data ? message.data : "");
        };
        cb.userdata1 = &wait;
        wgpuBufferMapAsync(g.read_buf, WGPUMapMode_Read, 0, g.resolved * 16ull, cb);
        while (!wait.done) wgpuDevicePoll(g.device, true, nullptr);
        if (wait.status != WGPUMapAsyncStatus_Success) {
            g.used = g.resolved = 0;
            return;
        }
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g.read_buf, 0, g.resolved * 16ull));
        for (std::uint32_t s = 0; t && s < g.resolved; ++s) {
            Totals &tot = g.totals[g.slots[s].kind];
            ++tot.passes;
            tot.pixels += g.slots[s].pixels;
            tot.draws += g.slots[s].draws;
            if (t[s * 2 + 1] > t[s * 2]) tot.ns += t[s * 2 + 1] - t[s * 2];
        }
        wgpuBufferUnmap(g.read_buf);
    }
    g.used = g.resolved = 0;
    if (vblank >= g.since + g.every) print(vblank);
}

void shutdown() {
    g.on = false;
    if (g.read_buf) { wgpuBufferRelease(g.read_buf); g.read_buf = nullptr; }
    if (g.resolve_buf) { wgpuBufferRelease(g.resolve_buf); g.resolve_buf = nullptr; }
    if (g.queries) { wgpuQuerySetRelease(g.queries); g.queries = nullptr; }
    g.device = nullptr;
    g.used = g.resolved = 0;
}

}  // namespace ps2::gs::gpu::nfg_hwgs::prof

#endif
