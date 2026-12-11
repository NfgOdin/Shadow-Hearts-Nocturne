// Written by NFG.
// F10 Full Debug HUD: drawing with a FullHudCache must write exactly the pixels the direct (uncached) path writes,
// on every redraw, at every window size, whatever is already in the buffer. Disc-free.

#include "debug_hud.hpp"
#include "ui_draw.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

debug_hud::Snapshot make_snapshot(int variant, int frame) {
    debug_hud::Snapshot s;
    s.title = "NOCTURNE DEBUG  Shadow Hearts: Covenant (PS2)";
    s.subtitle = (variant % 3 == 2) ? std::string() : ("NfgOdin @ abc1234  frame " + std::to_string(frame));
    s.turbo_active = (variant % 4 == 1);
    s.turbo_badge = "TURBO x" + std::to_string(2 + frame % 3);
    s.show_frame_graph = (variant % 5 != 3);
    s.target_frame_ms = (variant % 2) ? 16.667f : 20.0f;
    const int left_secs = 2 + variant % 4;
    const int right_secs = 1 + (variant * 7) % 5;
    for (int i = 0; i < left_secs; ++i) {
        debug_hud::Section sec{"LEFT SECTION " + std::to_string(i), {}};
        const int rows = (i == 1 && variant % 6 == 4) ? 0 : 2 + (variant + i) % 9;
        for (int r = 0; r < rows; ++r) {
            sec.rows.push_back({"Label " + std::to_string(r) + (r % 3 == 0 ? " with a much longer name than fits" : ""),
                                std::to_string(frame * 31 + r * 7) + "." + std::to_string(frame % 10) + " ms",
                                static_cast<debug_hud::Tone>((r + frame) % 6)});
        }
        s.left_sections.push_back(sec);
    }
    for (int i = 0; i < right_secs; ++i) {
        debug_hud::Section sec{"RIGHT " + std::to_string(i), {}};
        const int rows = 1 + (variant * 3 + i) % 12;
        for (int r = 0; r < rows; ++r) {
            sec.rows.push_back({"Metric " + std::to_string(r),
                                (r % 4 == 0) ? std::string(90, 'W') : (std::to_string(frame + r) + " / 60.0 fps"),
                                static_cast<debug_hud::Tone>(r % 6)});
        }
        s.right_sections.push_back(sec);
    }
    return s;
}

debug_hud::FrameTimeHistory make_hist(int frame) {
    debug_hud::FrameTimeHistory h;
    const int n = 20 + (frame * 37) % 200;
    for (int i = 0; i < n; ++i) h.push(14.0f + static_cast<float>((i * 13 + frame) % 29));
    return h;
}

// Something other overlays may have drawn before the HUD: a filled block plus a stray pixel.
void prefill(std::vector<std::uint32_t> &buf, int w, int h, int x, int y, int bw, int bh) {
    for (int j = y; j < y + bh && j < h; ++j)
        for (int i = x; i < x + bw && i < w; ++i)
            buf[static_cast<std::size_t>(j) * w + i] = ui_draw::rgba(40 + i % 50, 90, 140, 180);
}

void check_same(const char *what, int w, int h, int variant, int frame, const std::vector<std::uint32_t> &want,
                const std::vector<std::uint32_t> &got) {
    ++g_checks;
    if (want == got) return;
    std::size_t diff = 0, first = 0;
    for (std::size_t i = 0; i < want.size(); ++i) {
        if (want[i] != got[i]) {
            if (diff == 0) first = i;
            ++diff;
        }
    }
    ++g_failures;
    std::fprintf(stderr, "[FAIL] %s %dx%d variant=%d frame=%d: %zu pixels differ, first at (%zu,%zu) want=%08X got=%08X\n",
                 what, w, h, variant, frame, diff, first % w, first / w, want[first], got[first]);
}

// One redraw both ways from the same starting buffer.
void compare(const char *what, debug_hud::FullHudCache &cache, int w, int h, int variant, int frame, int top_offset,
             const std::vector<std::uint32_t> &start, bool clip = false) {
    const auto snap = make_snapshot(variant, frame);
    const auto hist = make_hist(frame);
    std::vector<std::uint32_t> want = start, got = start;
    ui_draw::Surface sw(want.data(), w, h), sg(got.data(), w, h);
    if (clip) {
        sw.set_clip(30, 20, w - 60, h - 40);
        sg.set_clip(30, 20, w - 60, h - 40);
    }
    debug_hud::draw_full(sw, snap, hist, top_offset, nullptr);
    debug_hud::draw_full(sg, snap, hist, top_offset, &cache);
    check_same(what, w, h, variant, frame, want, got);
}

}  // namespace

int main() {
    const int sizes[][2] = {{320, 200}, {640, 480}, {859, 600}, {1280, 720}, {1536, 864}, {1600, 900},
                            {1600, 1200}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
    for (const auto &sz : sizes) {
        const int w = sz[0], h = sz[1];
        const std::vector<std::uint32_t> empty(static_cast<std::size_t>(w) * h, 0u);
        for (int variant = 0; variant < 12; ++variant) {
            debug_hud::FullHudCache cache;
            // First draw builds the cache, the next ones reuse it with new values (the 0.2 s redraws).
            for (int frame = 0; frame < 4; ++frame) compare("empty buffer", cache, w, h, variant, frame, 0, empty);
            compare("top offset", cache, w, h, variant, 5, 24, empty);
            compare("back to no offset", cache, w, h, variant, 6, 0, empty);
            compare("clip rect set", cache, w, h, variant, 7, 0, empty, true);

            // Something drawn under the left column (falls back to direct drawing) ...
            auto under = empty;
            prefill(under, w, h, 10, h / 3, w / 3, 40);
            compare("overlay under a card", cache, w, h, variant, 8, 0, under);
            // ... and something in the open centre only (cache still used).
            auto centre = empty;
            prefill(centre, w, h, w / 2 - 40, h / 2 - 20, 80, 40);
            compare("overlay in the centre", cache, w, h, variant, 9, 0, centre);
            // Alpha-0 pixels with colour left in them count as empty for blending.
            auto ghost = empty;
            for (std::size_t i = 0; i < ghost.size(); i += 7) ghost[i] = 0x00FFFFFFu;
            compare("alpha-0 colour", cache, w, h, variant, 10, 0, ghost);
        }
        // Layout changes mid-stream with one cache (row counts, turbo, subtitle, graph), like a live session.
        debug_hud::FullHudCache cache;
        for (int step = 0; step < 24; ++step) compare("layout changes", cache, w, h, (step * 5) % 12, step, 0, empty);
    }

    // Frames the host holds or speeds stay out of the stats: a window left unfocused at 15 FPS (gaps of 66 ms) must not count as
    // hitches. Only a frame with none of the three counts.
    for (int bits = 0; bits < 8; ++bits) {
        ++g_checks;
        const bool counts = debug_hud::frame_counts_for_stats(bits & 1, bits & 2, bits & 4);
        if (counts != (bits == 0)) {
            ++g_failures;
            std::fprintf(stderr, "frame_counts_for_stats(menu=%d, throttled=%d, turbo=%d) gave %d\n", bits & 1, (bits >> 1) & 1, (bits >> 2) & 1, counts);
        }
    }
    {
        // Fed only the frames that count, 30 s of throttled 66 ms frames leave the hitch count at 0.
        debug_hud::FrameTimeHistory hist;
        for (int i = 0; i < 450; ++i)
            if (debug_hud::frame_counts_for_stats(false, true, false)) hist.push(66.7f);
        for (int i = 0; i < 120; ++i) hist.push(16.7f);
        ++g_checks;
        if (hist.compute_stats().hitches_10s != 0) {
            ++g_failures;
            std::fprintf(stderr, "throttled frames reached the hitch count\n");
        }
    }

    if (g_failures) {
        std::fprintf(stderr, "nocturne_debug_hud_test FAILED (%d of %d checks)\n", g_failures, g_checks);
        return 1;
    }
    std::printf("nocturne_debug_hud_test PASSED (%d cached-vs-direct Full HUD redraws pixel-identical)\n", g_checks);
    return 0;
}
