// Written by NFG.
// NFG PS1 Host UI, Save-State Thumbnails, Debug HUD & Input Helpers (extracted from host/psx_main.cpp)

#include "psx_host_ui.hpp"
#include "nfg_psx_rtx_bridge.hpp"
#include "win_perf.hpp"
#include "button_prompts.hpp"
#include "i18n.hpp"

#include "psx/state.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>

namespace psx_host {

namespace fs = std::filesystem;

std::string read_text_file(const fs::path &p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) return {};
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

void write_text_file(const fs::path &p, const std::string &text) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (ofs.is_open()) ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string now_display_timestamp() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char buf[32] = {};
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &local);
    return buf;
}

// Migrate any legacy root-level Koudelka save states (games/koudelka/slot_N.state)
// into games/koudelka/states/slot_N.state so the Nocturne Launcher displays all slots.
void migrate_legacy_states(const fs::path &game_dir, const fs::path &states_dir) {
    std::error_code ec;
    for (int s = 0; s < 10; ++s) {
        const std::string fname = "slot_" + std::to_string(s) + ".state";
        const fs::path old_path = game_dir / fname;
        const fs::path new_path = states_dir / fname;
        if (fs::is_regular_file(old_path, ec) && !fs::exists(new_path, ec)) {
            fs::create_directories(states_dir, ec);
            fs::rename(old_path, new_path, ec);
            if (ec) {
                ec.clear();
                fs::copy_file(old_path, new_path, fs::copy_options::overwrite_existing, ec);
                if (!ec) fs::remove(old_path, ec);
            }
        }
    }
}

bool write_slot_thumb_ps2thb1(const fs::path &thumb_path, const std::vector<std::uint32_t> &rgba, int w, int h) {
    if (w <= 0 || h <= 0 || rgba.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) return false;
    constexpr std::uint32_t kThumbW = 160u;
    constexpr std::uint32_t kThumbH = 112u;
    static constexpr char kMagic[8] = {'P', 'S', '2', 'T', 'H', 'B', '1', 0};

    std::vector<std::uint8_t> out(16u + static_cast<std::size_t>(kThumbW) * kThumbH * 3u, 0u);
    std::memcpy(out.data(), kMagic, 8);
    std::memcpy(out.data() + 8, &kThumbW, 4);
    std::memcpy(out.data() + 12, &kThumbH, 4);

    std::uint8_t *dst = out.data() + 16;
    for (std::uint32_t y = 0; y < kThumbH; ++y) {
        const double sy = (static_cast<double>(y) + 0.5) * static_cast<double>(h) / static_cast<double>(kThumbH) - 0.5;
        const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, h - 1);
        const int y1 = std::min(y0 + 1, h - 1);
        const double fy = std::clamp(sy - y0, 0.0, 1.0);
        for (std::uint32_t x = 0; x < kThumbW; ++x) {
            const double sx = (static_cast<double>(x) + 0.5) * static_cast<double>(w) / static_cast<double>(kThumbW) - 0.5;
            const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, w - 1);
            const int x1 = std::min(x0 + 1, w - 1);
            const double fx = std::clamp(sx - x0, 0.0, 1.0);

            const std::uint32_t c00 = rgba[static_cast<std::size_t>(y0) * w + x0];
            const std::uint32_t c10 = rgba[static_cast<std::size_t>(y0) * w + x1];
            const std::uint32_t c01 = rgba[static_cast<std::size_t>(y1) * w + x0];
            const std::uint32_t c11 = rgba[static_cast<std::size_t>(y1) * w + x1];

            const double w00 = (1.0 - fx) * (1.0 - fy);
            const double w10 = fx * (1.0 - fy);
            const double w01 = (1.0 - fx) * fy;
            const double w11 = fx * fy;

            auto blend_ch = [&](int shift) -> std::uint8_t {
                const double v = ((c00 >> shift) & 0xFFu) * w00 +
                                 ((c10 >> shift) & 0xFFu) * w10 +
                                 ((c01 >> shift) & 0xFFu) * w01 +
                                 ((c11 >> shift) & 0xFFu) * w11;
                return static_cast<std::uint8_t>(std::clamp(static_cast<int>(v + 0.5), 0, 255));
            };
            const std::size_t di = (static_cast<std::size_t>(y) * kThumbW + x) * 3u;
            dst[di + 0] = blend_ch(0);   // R (ABGR8888 little-endian)
            dst[di + 1] = blend_ch(8);   // G
            dst[di + 2] = blend_ch(16);  // B
        }
    }
    std::ofstream ofs(thumb_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char *>(out.data()), static_cast<std::streamsize>(out.size()));
    return ofs.good();
}

bool save_koudelka_slot(const fs::path &states_dir, int slot,
                        const psx::System &sys, const psx::Gpu &gpu,
                        const psx::Mdec &mdec, const psx::Spu &spu) {
    std::error_code ec;
    fs::create_directories(states_dir, ec);
    const std::string base = "slot_" + std::to_string(std::clamp(slot, 0, 9));
    const fs::path state_path = states_dir / (base + ".state");
    if (!psx::save_state_file(state_path.string(), sys, gpu, mdec, spu)) return false;

    const std::size_t bytes = fs::is_regular_file(state_path, ec)
                                  ? static_cast<std::size_t>(fs::file_size(state_path, ec))
                                  : 0u;
    const int disc = std::clamp(sys.cdrom.active_disc(), 1, 4);
    const psx_state::PartySnapshot snap = psx_state::inspect_ram(sys.mem.ram);
    const int party_lv = snap.valid ? snap.max_level : 0;
    const double fps_div = gpu.is_pal() ? 50.0 : 60.0;
    const double playtime_sec = (snap.valid && snap.playtime_frames > 0u)
                                    ? (static_cast<double>(snap.playtime_frames) / fps_div)
                                    : (static_cast<double>(sys.frame_count) / fps_div);
    char meta[512];
    std::snprintf(meta, sizeof meta,
                  "timestamp=%s\nframe=%llu\nbytes=%zu\ndisc=%d\narea=Nemeton Monastery (Disc %d)\nlevel=%d\nplaytime=%.2f\n",
                  now_display_timestamp().c_str(),
                  static_cast<unsigned long long>(sys.frame_count),
                  bytes,
                  disc,
                  disc,
                  party_lv,
                  playtime_sec);
    write_text_file(states_dir / (base + ".meta"), meta);

    std::vector<std::uint32_t> frame_rgba;
    int fw = 0, fh = 0;
    gpu.present_rgba8888(frame_rgba, fw, fh);
    if (fw > 0 && fh > 0) {
        write_slot_thumb_ps2thb1(states_dir / (base + ".thumb"), frame_rgba, fw, fh);
    }
    return true;
}


PsxSlotPreview load_psx_slot_preview(const fs::path &states_dir, int slot) {
    PsxSlotPreview p;
    slot = std::clamp(slot, 0, 9);
    p.loaded_slot = slot;
    const std::string base = "slot_" + std::to_string(slot);
    const fs::path state_path = states_dir / (base + ".state");
    std::error_code ec;
    p.exists = fs::is_regular_file(state_path, ec);
    if (!p.exists) return p;

    const auto sz = fs::file_size(state_path, ec);
    if (!ec) {
        char buf[32];
        if (sz >= 1024u * 1024u) {
            std::snprintf(buf, sizeof buf, "%.2f MB", static_cast<double>(sz) / (1024.0 * 1024.0));
        } else {
            std::snprintf(buf, sizeof buf, "%.0f KB", static_cast<double>(sz) / 1024.0);
        }
        p.size_text = buf;
    }

    const std::string meta = read_text_file(states_dir / (base + ".meta"));
    std::size_t pos = 0;
    while (pos < meta.size()) {
        std::size_t nl = meta.find('\n', pos);
        std::string line = (nl == std::string::npos) ? meta.substr(pos) : meta.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t eq = line.find('=');
        if (eq != std::string::npos) {
            const std::string k = line.substr(0, eq);
            const std::string v = line.substr(eq + 1);
            if (k == "timestamp") p.timestamp = v;
            else if (k == "area") p.area = v;
            else if (k == "disc") p.disc = std::atoi(v.c_str());
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }

    std::ifstream tf(states_dir / (base + ".thumb"), std::ios::binary);
    if (tf.is_open()) {
        char hdr[16] = {};
        if (tf.read(hdr, 16) && std::memcmp(hdr, "PS2THB1\0", 8) == 0) {
            std::uint32_t tw = 0, th = 0;
            std::memcpy(&tw, hdr + 8, 4);
            std::memcpy(&th, hdr + 12, 4);
            if (tw > 0 && th > 0 && tw <= 640 && th <= 480) {
                const std::size_t rgb_bytes = static_cast<std::size_t>(tw) * th * 3u;
                std::vector<std::uint8_t> rgb(rgb_bytes);
                if (tf.read(reinterpret_cast<char *>(rgb.data()), static_cast<std::streamsize>(rgb_bytes))) {
                    p.thumb_w = static_cast<int>(tw);
                    p.thumb_h = static_cast<int>(th);
                    p.thumb_rgba.resize(static_cast<std::size_t>(tw) * th);
                    for (std::size_t i = 0; i < p.thumb_rgba.size(); ++i) {
                        p.thumb_rgba[i] = ui_draw::rgba(rgb[i * 3 + 0], rgb[i * 3 + 1], rgb[i * 3 + 2], 255);
                    }
                }
            }
        }
    }
    return p;
}

void apply_post_fx(std::vector<std::uint32_t> &rgba, int w, int h, const keymap::Config &cfg) {
    const bool need_color = (cfg.brightness != 0 || cfg.contrast != 100);
    const bool need_scan = (cfg.scanlines > 0);
    if (!need_color && !need_scan) return;

    const int br_offset = (cfg.brightness * 255) / 100;
    const int contrast_mul = (cfg.contrast * 256) / 100;
    const int scan_Keep = 256 - std::clamp(cfg.scanlines * 2, 0, 220);

    for (int y = 0; y < h; ++y) {
        const bool is_scanline = need_scan && ((y & 1) != 0);
        std::uint32_t *row = rgba.data() + y * w;
        for (int x = 0; x < w; ++x) {
            std::uint32_t px = row[x];
            int r = px & 0xFF;
            int g = (px >> 8) & 0xFF;
            int b = (px >> 16) & 0xFF;
            if (need_color) {
                r = (((r - 128) * contrast_mul) >> 8) + 128 + br_offset;
                g = (((g - 128) * contrast_mul) >> 8) + 128 + br_offset;
                b = (((b - 128) * contrast_mul) >> 8) + 128 + br_offset;
                r = std::clamp(r, 0, 255);
                g = std::clamp(g, 0, 255);
                b = std::clamp(b, 0, 255);
            }
            if (is_scanline) {
                r = (r * scan_Keep) >> 8;
                g = (g * scan_Keep) >> 8;
                b = (b * scan_Keep) >> 8;
            }
            row[x] = static_cast<std::uint32_t>(r) |
                     (static_cast<std::uint32_t>(g) << 8) |
                     (static_cast<std::uint32_t>(b) << 16) |
                     0xFF000000u;
        }
    }
}

// Format active PS1 disc serial (e.g. "SLES_028.99" -> "SLES-02899"), falling back to NTSC-U Koudelka serials.
std::string format_psx_disc_serial(const psx::Cdrom &cdrom) {
    const std::string raw = cdrom.active_boot_exe();
    if (raw.size() >= 10) {
        std::string out;
        out.reserve(raw.size());
        for (char c : raw) {
            if (c == '_') out.push_back('-');
            else if (c == '.') continue;
            else if (c >= 'a' && c <= 'z') out.push_back(static_cast<char>(c - ('a' - 'A')));
            else out.push_back(c);
        }
        if (!out.empty()) return out;
    }
    const int ad = cdrom.active_disc();
    return ad == 1 ? "SLUS-01051" : (ad == 2 ? "SLUS-01100" : (ad == 3 ? "SLUS-01101" : "SLUS-01102"));
}

const nocturne::build_stamp::HudBuildInfo &psx_hud_build_info() {
    static const nocturne::build_stamp::HudBuildInfo s_info = []() {
        (void)nocturne::build_stamp::embedded_marker();
        std::error_code ec;
        return nocturne::build_stamp::compute_hud_build_info(std::filesystem::current_path(ec));
    }();
    return s_info;
}

debug_hud::Snapshot build_psx_debug_hud_snapshot(
    int win_w, int win_h, double fps_smooth, double cpu_pct, double ram_mb, std::uint64_t total_frames,
    bool turbo_active, int turbo_mul, const keymap::Config &cfg, const PsxVideoExtras &vex,
    const psx::System &sys, const psx::Gpu &gpu, const psx::Mdec &mdec, const psx::Spu &spu,
    const ps2sound::SoundPipe &sound_pipe, const mod_engine::Engine &mod_eng, const coop::CoopSession &coop,
    SDL_GameController *controller, const debug_hud::FrameTimeHistory &hist) {
    debug_hud::Snapshot snap;
    const auto &binfo = psx_hud_build_info();
    snap.title = "Koudelka (PS1)";
    const int disc = std::clamp(sys.cdrom.active_disc(), 1, 4);
    const int disc_cnt = std::max(1, sys.cdrom.disc_count());
    const std::string ser = format_psx_disc_serial(sys.cdrom);
    char sub[220];
    std::snprintf(sub, sizeof(sub), "%s  •  Disc %d/%d  •  %s", ser.c_str(), disc, disc_cnt, binfo.compact_tag.c_str());
    snap.subtitle = sub;

    snap.turbo_active = turbo_active;
    if (turbo_active) {
        snap.turbo_badge = (turbo_mul == 15) ? "TURBO 1.5x" : ("TURBO " + std::to_string(turbo_mul) + "x");
    }

    const auto fstats = hist.compute_stats();
    const double cur_fps = fps_smooth > 0.1 ? fps_smooth : static_cast<double>(fstats.fps_avg);
    const double cur_ms = cur_fps > 0.1 ? (1000.0 / cur_fps) : static_cast<double>(fstats.avg_ms);

    // ---- LEFT 1: PERFORMANCE & TIMING ----
    {
        debug_hud::Section sec;
        sec.title = "PERFORMANCE & TIMING";
        char buf[128];

        std::snprintf(buf, sizeof(buf), "%.1f FPS  (1%% low %.0f)", cur_fps, fstats.count > 0 ? fstats.fps_1pct_low : cur_fps);
        const debug_hud::Tone fps_tone = turbo_active ? debug_hud::Tone::Accent
                                       : (cur_fps >= 55.0 ? debug_hud::Tone::Good
                                       : (cur_fps >= 30.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Bad));
        sec.rows.push_back({"Frame Rate", buf, fps_tone});

        std::snprintf(buf, sizeof(buf), "%.2f ms  (avg %.1f / max %.1f)", cur_ms, fstats.avg_ms, fstats.max_ms);
        const debug_hud::Tone ms_tone = (cur_ms <= 18.5) ? debug_hud::Tone::Good
                                      : (cur_ms <= 34.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Bad);
        sec.rows.push_back({"Frame Time", buf, ms_tone});

        const char *bneck = "PACED (60 Hz)";
        debug_hud::Tone bneck_tone = debug_hud::Tone::Good;
        if (turbo_active) {
            bneck = "TURBO";
            bneck_tone = debug_hud::Tone::Accent;
        } else if (cpu_pct > 85.0 && cur_fps < 55.0) {
            bneck = "CPU-BOUND";
            bneck_tone = (cur_fps < 45.0) ? debug_hud::Tone::Bad : debug_hud::Tone::Warn;
        } else if (fstats.hitches_10s >= 3) {
            bneck = "HITCHES";
            bneck_tone = debug_hud::Tone::Warn;
        }
        sec.rows.push_back({"Bottleneck", bneck, bneck_tone});

        std::snprintf(buf, sizeof(buf), "%.0f%% process  •  %.0f MB RAM", cpu_pct, ram_mb);
        sec.rows.push_back({"CPU / Memory", buf, cpu_pct > 85.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Normal});

        const std::uint32_t cpu_mul = sys.effective_cpu_clock_mul();
        std::snprintf(buf, sizeof(buf), "frame #%llu  •  R3000A %.2f MHz (%ux)",
                      static_cast<unsigned long long>(total_frames),
                      33.8688 * static_cast<double>(cpu_mul),
                      static_cast<unsigned>(cpu_mul));
        sec.rows.push_back({"Emulation", buf, cpu_mul > 1u ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});
        const debug_hud::Tone b_tone = binfo.mismatch ? debug_hud::Tone::Bad
                                     : (binfo.is_dev ? debug_hud::Tone::Warn : debug_hud::Tone::Good);
        sec.rows.push_back({"Build / Files", binfo.full_value, b_tone});

        snap.left_sections.push_back(std::move(sec));
    }

    // ---- LEFT 2: PS1 CORE & AUDIO ----
    {
        debug_hud::Section sec;
        sec.title = "PS1 CORE & AUDIO";
        char buf[128];

        std::snprintf(buf, sizeof(buf), "%llu prims  •  %llu VRAM xfers",
                      static_cast<unsigned long long>(gpu.primitives_drawn),
                      static_cast<unsigned long long>(gpu.vram_uploads));
        sec.rows.push_back({"PS1 GPU", buf, debug_hud::Tone::Normal});

        const std::uint64_t aot_total = sys.aot_hits + sys.interp_fallbacks;
        const double aot_pct = aot_total > 0u
            ? (100.0 * static_cast<double>(sys.aot_hits) / static_cast<double>(aot_total))
            : 100.0;
        if (!sys.aot_enabled) {
            std::snprintf(buf, sizeof(buf), "INTERPRETER (AOT OFF)  •  GLB %s",
                          gpu.model_swap_active() ? "ON" : "OFF");
        } else {
            std::snprintf(buf, sizeof(buf), "AOT %.1f%%  •  GLB %s",
                          aot_pct, gpu.model_swap_active() ? "ON" : "OFF");
        }
        sec.rows.push_back({"AOT / Models", buf,
                            gpu.model_swap_active() ? debug_hud::Tone::Accent
                                                    : (aot_pct < 90.0 ? debug_hud::Tone::Warn : debug_hud::Tone::Normal)});

        if (gpu.pgxp_enabled) {
            const std::uint64_t total_pgxp = gpu.pgxp_hits + gpu.pgxp_misses;
            const double hit_pct = total_pgxp > 0 ? (100.0 * static_cast<double>(gpu.pgxp_hits) / static_cast<double>(total_pgxp)) : 100.0;
            const bool low_pgxp = (total_pgxp >= 100u && hit_pct < 95.0);
            std::snprintf(buf, sizeof(buf), "%.1f%% hit  (%llu / %llu)%s",
                          hit_pct, static_cast<unsigned long long>(gpu.pgxp_hits),
                          static_cast<unsigned long long>(total_pgxp),
                          low_pgxp ? "  [LOW!]" : "");
            sec.rows.push_back({"GTE PGXP", buf, low_pgxp ? debug_hud::Tone::Warn : debug_hud::Tone::Good});
        } else {
            sec.rows.push_back({"GTE PGXP", "OFF", debug_hud::Tone::Muted});
        }

        static std::uint64_t s_last_mdec_blocks = 0;
        static int s_mdec_hold = 0;
        if (mdec.blocks_decoded != s_last_mdec_blocks || mdec.active_cmd != 0 || gpu.is_24bit) {
            s_last_mdec_blocks = mdec.blocks_decoded;
            s_mdec_hold = 20;
        } else if (s_mdec_hold > 0) {
            --s_mdec_hold;
        }
        const bool fmv_live = (s_mdec_hold > 0 || gpu.is_24bit);
        const bool hw_active = gpu.is_hw_renderer_active();
        std::string fmv_tag;
        if (!hw_active) {
            fmv_tag = "SW: Off";
        } else if (gpu.fmv_upscale == 3) {
            fmv_tag = "FMV-2Pass db" + std::to_string(gpu.fmv_deblock) + "/sh" + std::to_string(gpu.fmv_sharpness);
        } else if (gpu.fmv_upscale == 2) {
            fmv_tag = "FMV-Strong db" + std::to_string(gpu.fmv_deblock) + "/sh" + std::to_string(gpu.fmv_sharpness);
        } else if (gpu.fmv_upscale == 1) {
            fmv_tag = "FMV-Std db" + std::to_string(gpu.fmv_deblock) + "/sh" + std::to_string(gpu.fmv_sharpness);
        } else if (gpu.fsr_upscale) {
            fmv_tag = "FSR";
        } else {
            fmv_tag = "Off";
        }
        if (hw_active && gpu.fmv_upscale > 0 && gpu.fmv_split_pos > 0) {
            fmv_tag += "+SPLIT " + std::to_string(std::clamp(gpu.fmv_split_pos, 5, 95)) + "%";
        }
        if (fmv_live) {
            std::snprintf(buf, sizeof(buf), "ACTIVE  •  %llu blks  [%s]",
                          static_cast<unsigned long long>(mdec.blocks_decoded), fmv_tag.c_str());
            sec.rows.push_back({"MDEC / FMV", buf,
                                (hw_active && (gpu.fmv_upscale > 0 || gpu.fsr_upscale)) ? debug_hud::Tone::Good : debug_hud::Tone::Accent});
        } else {
            std::snprintf(buf, sizeof(buf), "Idle (%llu blks)  •  Enh: %s",
                          static_cast<unsigned long long>(mdec.blocks_decoded), fmv_tag.c_str());
            sec.rows.push_back({"MDEC / FMV", buf,
                                (hw_active && gpu.fmv_upscale > 0) ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});
        }

        // CD-ROM 64 MiB Hot-File RAM Cache + Sliding Window + Prefetch
        {
            const double used_mb = static_cast<double>(sys.cdrom.hot_cache_bytes()) / (1024.0 * 1024.0);
            const double max_mb = static_cast<double>(sys.cdrom.hot_cache_max_bytes()) / (1024.0 * 1024.0);
            const std::uint64_t hits = sys.cdrom.hot_cache_hits() + sys.cdrom.large_win_hits() + sys.cdrom.prefetch_hits();
            const std::uint64_t misses = sys.cdrom.hot_cache_misses() + sys.cdrom.large_win_misses();
            const std::uint64_t tot = hits + misses;
            if (tot > 0u) {
                const double hit_pct = 100.0 * static_cast<double>(hits) / static_cast<double>(tot);
                std::snprintf(buf, sizeof(buf), "%.1f/%.0f MB (%zu files)  •  %.1f%% hit  •  PF %llu",
                              used_mb, max_mb, sys.cdrom.hot_cache_entries(), hit_pct,
                              static_cast<unsigned long long>(sys.cdrom.prefetch_hits()));
                sec.rows.push_back({"CD RAM Cache", buf, hit_pct >= 80.0 ? debug_hud::Tone::Good : debug_hud::Tone::Normal});
            } else {
                std::snprintf(buf, sizeof(buf), "0.0/%.0f MB  •  Ready (LRU + Prefetch ON)", max_mb);
                sec.rows.push_back({"CD RAM Cache", buf, debug_hud::Tone::Muted});
            }
        }

        int active_voices = 0;
        for (const auto &v : spu.voices) {
            if (v.phase != psx::Spu::EnvPhase::Off) ++active_voices;
        }
        const auto ps = sound_pipe.stats();
        std::snprintf(buf, sizeof(buf), "%02d/24 voices  •  %03.0f ms  •  %.2fx",
                      active_voices, std::clamp(sound_pipe.queued_ms(), 0.0, 999.0), sound_pipe.tempo());
        const debug_hud::Tone aud_tone = (sound_pipe.queued_ms() < 8.0 || sound_pipe.queued_ms() > 180.0)
                                       ? debug_hud::Tone::Warn : debug_hud::Tone::Good;
        sec.rows.push_back({"SPU1 / XA", buf, aud_tone});

        std::snprintf(buf, sizeof(buf), "dry %llu  •  drop %llu  •  CD %s (%llu sec)",
                      static_cast<unsigned long long>(ps.dry),
                      static_cast<unsigned long long>(ps.dropped),
                      sys.cdrom.fast_loading() ? "16x" : "1x/2x",
                      static_cast<unsigned long long>(sys.cdrom.form1_sectors_delivered()));
        sec.rows.push_back({"Audio / CD", buf, (ps.dry > 0 || ps.dropped > 0) ? debug_hud::Tone::Warn : debug_hud::Tone::Muted});

        const bool beta_now = (cfg.experimental_beta != 0);
        std::snprintf(buf, sizeof(buf), "Beta %s  •  LowLat %s  •  TurboLd %s",
                      beta_now ? "ON" : "OFF",
                      (beta_now && cfg.low_latency != 0) ? "ON" : "OFF",
                      (beta_now && cfg.turbo_loads != 0) ? "ON" : "OFF");
        sec.rows.push_back({"Runtime Modes", buf, beta_now ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});

        snap.left_sections.push_back(std::move(sec));
    }

    // ---- RIGHT 1: RENDERER & VISUALS ----
    {
        debug_hud::Section sec;
        sec.title = "RENDERER & VISUALS";
        char buf[160];

        sec.rows.push_back({"Backend",
                            gpu.is_hw_renderer_active() ? "Direct3D 11 (Hardware GPU)" : "Software (CPU Rasterizer)",
                            gpu.is_hw_renderer_active() ? debug_hud::Tone::Accent : debug_hud::Tone::Normal});

        std::snprintf(buf, sizeof(buf), "Win %dx%d  •  PS1 %dx%d (%dx)",
                      win_w, win_h, 320 * gpu.scale, 240 * gpu.scale, gpu.scale);
        sec.rows.push_back({"Resolution", buf, debug_hud::Tone::Normal});

        std::snprintf(buf, sizeof(buf), "%s  •  %s  •  %s",
                      kPsxAspectLabels[std::clamp(vex.aspect_mode, 0, 6)],
                      gpu.vsync ? "VSync ON" : (gpu.is_hw_renderer_active() ? "Flip+Tear" : "VSync OFF"),
                      gpu.is_hdr_active()
                          ? "scRGB HDR"
                          : (gpu.is_24bit ? "24-bit FMV" : (gpu.disable_dithering ? "24-bit Smooth" : "15-bit Bayer")));
        sec.rows.push_back({"Display", buf, gpu.is_hdr_active() ? debug_hud::Tone::Good : debug_hud::Tone::Muted});

        const double perf_freq = static_cast<double>(std::max<Uint64>(1u, SDL_GetPerformanceFrequency()));
        const auto vram = win_perf::query_process_vram_mb(static_cast<double>(SDL_GetPerformanceCounter()) / perf_freq);
        if (vram.valid) {
            std::snprintf(buf, sizeof(buf), "%llu / %llu MB",
                          static_cast<unsigned long long>(vram.used_mb),
                          static_cast<unsigned long long>(vram.budget_mb));
            const bool high_vram = vram.budget_mb > 0 && (vram.used_mb * 100u >= vram.budget_mb * 85u);
            sec.rows.push_back({"VRAM", buf, high_vram ? debug_hud::Tone::Warn : debug_hud::Tone::Normal});
        }

        std::string fx;
        if (gpu.pgxp_enabled) fx += "PGXP ";
        if (gpu.fmv_upscale == 3) fx += "FMV-2Pass";
        else if (gpu.fmv_upscale == 2) fx += "FMV-Strong";
        else if (gpu.fmv_upscale == 1) fx += "FMV-Std";
        if (gpu.fmv_upscale > 0) {
            if (gpu.fmv_split_pos > 0) fx += "+SPLIT(" + std::to_string(std::clamp(gpu.fmv_split_pos, 5, 95)) + "%)";
            fx += " ";
        }
        if (gpu.fsr_upscale) fx += "FSR ";
        if (gpu.cas_sharpening) fx += "CAS ";
        if (gpu.fxaa) fx += "FXAA ";
        if (vex.bloom > 0) fx += "Bloom ";
        if (cfg.scanlines > 0) fx += "Scanlines";
        if (fx.empty()) fx = "Stock Clean";
        sec.rows.push_back({"Post-FX", fx, debug_hud::Tone::Muted});

        snap.right_sections.push_back(std::move(sec));
    }

    if (const auto rtx = nfg::psx_rtx::hud_stats(); rtx.active) {
        debug_hud::Section sec;
        sec.title = "NFG-RTX (Streamline) [BETA]";
        char buf[160];
        if (rtx.dlss_active) {
            std::snprintf(buf, sizeof(buf), "%s (%s)  |  Req: %s",
                          rtx.dlss_effective_label, rtx.dlss_status, rtx.dlss_requested_label);
        } else {
            std::snprintf(buf, sizeof(buf), "%s  |  Req: %s",
                          rtx.dlss_status, rtx.dlss_requested_label);
        }
        const debug_hud::Tone dlss_tone = rtx.dlss_active ? debug_hud::Tone::Good
            : (rtx.vram_fallback || std::strcmp(rtx.dlss_requested_label, "Off") != 0 ? debug_hud::Tone::Warn : debug_hud::Tone::Muted);
        sec.rows.push_back({"DLSS SR", buf, dlss_tone});

        if (rtx.ngx_max_w > 0) {
            std::snprintf(buf, sizeof(buf), "%ux%u -> %ux%u  |  NGX %ux%u..%ux%u",
                          rtx.render_w, rtx.render_h, rtx.output_w, rtx.output_h,
                          rtx.ngx_min_w, rtx.ngx_min_h, rtx.ngx_max_w, rtx.ngx_max_h);
        } else {
            std::snprintf(buf, sizeof(buf), "%ux%u -> %ux%u  |  Win %ux%u",
                          rtx.render_w, rtx.render_h, rtx.output_w, rtx.output_h,
                          rtx.window_w, rtx.window_h);
        }
        sec.rows.push_back({"Scale / NGX", buf, debug_hud::Tone::Normal});

        std::snprintf(buf, sizeof(buf), "Optical-Flow  |  Cuts %llu  |  dL %.3f",
                      static_cast<unsigned long long>(rtx.cut_reset_count),
                      rtx.mean_luma_delta);
        sec.rows.push_back({"MVs / Cuts", buf, rtx.cut_reset_now ? debug_hud::Tone::Warn : debug_hud::Tone::Accent});

        std::snprintf(buf, sizeof(buf), "NIS %s (%d%%)  |  Reflex %s",
                      rtx.nis_active ? "On" : "Off", rtx.nis_sharpness_pct,
                      rtx.reflex_label);
        sec.rows.push_back({"NIS / Reflex", buf, debug_hud::Tone::Normal});

        char fg_lbl[64];
        if (rtx.frame_gen_active) {
            std::snprintf(fg_lbl, sizeof(fg_lbl), "%s (%ux)", rtx.frame_gen_status, rtx.frame_gen_presented);
        } else {
            std::snprintf(fg_lbl, sizeof(fg_lbl), "%s", rtx.frame_gen_status);
        }
        const char *dxr_lbl = (rtx.dxr_tier == 11) ? "DXR 1.1" : (rtx.dxr_tier == 10 ? "DXR 1.0" : "No DXR");
        std::snprintf(buf, sizeof(buf), "FG: %s  |  %s", fg_lbl, dxr_lbl);
        sec.rows.push_back({"Frame Gen / DXR", buf, rtx.frame_gen_active ? debug_hud::Tone::Good : debug_hud::Tone::Muted});

        std::snprintf(buf, sizeof(buf), "%llu/%llu MB (Cap %llu)  |  %.2f ms (Up %.2f / GPU %.2f)",
                      static_cast<unsigned long long>(rtx.vram_usage_mb),
                      static_cast<unsigned long long>(rtx.vram_budget_mb),
                      static_cast<unsigned long long>(rtx.vram_cap_mb),
                      rtx.present_ms, rtx.upload_ms, rtx.gpu_exec_ms);
        sec.rows.push_back({"VRAM / Time", buf, rtx.vram_fallback ? debug_hud::Tone::Warn : debug_hud::Tone::Accent});
        snap.right_sections.push_back(std::move(sec));
    }

    // ---- RIGHT 2: SESSION, MODS & CO-OP ----
    {
        debug_hud::Section sec;
        sec.title = "SESSION, MODS & CO-OP";
        char buf[160];

        const std::size_t mod_cnt = mod_eng.active_mod_names().size();
        std::snprintf(buf, sizeof(buf), "%zu loaded%s", mod_cnt, mod_eng.dev_mode() ? "  (MOD-DEV: Shift+F10)" : "");
        sec.rows.push_back({"Gameplay Mods", buf, mod_cnt > 0 ? debug_hud::Tone::Accent : debug_hud::Tone::Muted});

        std::string pad_str = "Keyboard";
        if (controller) {
            const char *cname = SDL_GameControllerName(controller);
            pad_str = (cname && cname[0]) ? std::string(cname) : std::string("Gamepad");
        }
        sec.rows.push_back({"Input", pad_str, debug_hud::Tone::Normal});

        if (coop.active()) {
            const std::uint32_t rtt = coop.max_peer_rtt_ms();
            std::snprintf(buf, sizeof(buf), "%s  •  %s  •  RTT %u ms",
                          coop.has_authority() ? "AUTHORITY" : "SPECTATING",
                          coop.authority_owner_name().c_str(), rtt);
            const debug_hud::Tone ct = rtt > 140 ? debug_hud::Tone::Bad
                                     : (rtt > 80 ? debug_hud::Tone::Warn : debug_hud::Tone::Good);
            sec.rows.push_back({"Co-op Status", buf, ct});
            if (!coop.kdl_turn_diag().empty()) {
                sec.rows.push_back({"Turn Diag", coop.kdl_turn_diag(), debug_hud::Tone::Accent});
            }
        } else {
            sec.rows.push_back({"Co-op", "Solo Offline", debug_hud::Tone::Muted});
        }

        snap.right_sections.push_back(std::move(sec));
    }

    // ---- RIGHT 3: LIVE GAME / VRAM STATE ----
    {
        debug_hud::Section sec;
        sec.title = "LIVE GAME STATE";
        char buf[128];
        std::snprintf(buf, sizeof(buf), "VRAM (%03d,%03d)  •  Disp %s",
                      gpu.disp_vram_x, gpu.disp_vram_y, gpu.display_disabled ? "BLANK" : "ACTIVE");
        sec.rows.push_back({"Display Window", buf, debug_hud::Tone::Normal});
        std::snprintf(buf, sizeof(buf), "Disc %d/%d  •  Lid %s",
                      disc, disc_cnt, sys.cdrom.lid_open() ? "OPEN" : "CLOSED");
        sec.rows.push_back({"Disc Tray", buf, sys.cdrom.lid_open() ? debug_hud::Tone::Warn : debug_hud::Tone::Good});
        snap.right_sections.push_back(std::move(sec));
    }

    return snap;
}

void draw_hud_and_toast(ui_draw::Surface &surf, bool show_hud, double fps, bool turbo, int turbo_mul,
                        int active_disc, int scale, const std::string &toast_msg, double toast_until, double now,
                        const std::string &coop_diag) {
    using namespace ui_draw;
    if (show_hud || turbo) {
        const auto &binfo = psx_hud_build_info();
        char hud[320];
        if (turbo) {
            const std::string tlabel = (turbo_mul == 15) ? "1.5x" : (std::to_string(turbo_mul) + "x");
            std::snprintf(hud, sizeof(hud), ">> TURBO %s  •  %.1f FPS  •  DISC %d  •  %dx  •  %s",
                          tlabel.c_str(), fps, active_disc, scale, binfo.compact_tag.c_str());
        } else if (!coop_diag.empty()) {
            std::snprintf(hud, sizeof(hud), "%.1f FPS  •  %s  •  %s", fps, coop_diag.c_str(), binfo.compact_tag.c_str());
        } else {
            std::snprintf(hud, sizeof(hud), "%.1f FPS (%.2f ms)  •  DISC %d/4  •  %dx  •  %s",
                          fps, fps > 0.1 ? (1000.0 / fps) : 0.0, active_disc, scale, binfo.compact_tag.c_str());
        }
        if (const auto rtx = nfg::psx_rtx::hud_stats(); rtx.active) {
            char rtxbuf[96];
            if (rtx.dlss_active) {
                std::snprintf(rtxbuf, sizeof(rtxbuf), "  |  NFG-RTX DLSS %s%s",
                              rtx.dlss_label,
                              rtx.reflex_active ? " +Reflex" : "");
            } else if (rtx.vram_fallback) {
                std::snprintf(rtxbuf, sizeof(rtxbuf), "  |  NFG-RTX [VRAM CAP]");
            } else {
                std::snprintf(rtxbuf, sizeof(rtxbuf), "  |  NFG-RTX (%s)", rtx.dlss_status);
            }
            std::strncat(hud, rtxbuf, sizeof(hud) - std::strlen(hud) - 1);
        }
        const std::uint32_t pill_bdr = binfo.mismatch ? rgba(235, 86, 86, 235)
                                     : (turbo || binfo.is_dev ? rgba(235, 185, 85, 235) : rgba(165, 130, 80, 190));
        draw_pill(surf, 12, 10, 24, FontStyle::Sans, 12, true, hud,
                  rgba(16, 12, 20, 215),
                  pill_bdr,
                  turbo ? rgba(255, 225, 140) : rgba(235, 225, 210));
    }

    if (!toast_msg.empty() && now < toast_until) {
        const auto tm = measure_text(FontStyle::Sans, 13, true, toast_msg);
        const int pw = tm.width + 28;
        const int px = std::max(12, surf.width - pw - 14);
        draw_pill(surf, px, 10, 26, FontStyle::Sans, 13, true, toast_msg,
                  rgba(26, 18, 28, 235), rgba(215, 175, 95, 235), rgba(250, 230, 180));
    }
}

void draw_photo_mode_bar(ui_draw::Surface &surf, float zoom, float roll_deg,
                         float pan_x, float pan_y, bool frozen, bool hud_hidden, int free_cam) {
    using namespace ui_draw;
    const int sw = surf.width;
    const int sh = surf.height;
    const float sc = std::clamp(static_cast<float>(sh) / 720.0f, 0.80f, 1.45f);
    const auto spx = [&](float base, int lo = 1) -> int {
        return std::max(lo, static_cast<int>(base * sc + 0.5f));
    };

    const int bar_w = std::clamp(sw * 90 / 100, std::min(sw - 16, 540), 1140);
    const int bar_h = spx(60.0f, 46);
    const int bx = std::max(8, (sw - bar_w) / 2);
    const int by = std::max(8, sh - bar_h - spx(14.0f, 10));

    surf.fill_gradient_rounded_rect(bx, by, bar_w, bar_h, 10.0f, rgba(24, 17, 28, 236), rgba(14, 10, 18, 240));
    surf.stroke_rounded_rect(bx, by, bar_w, bar_h, 10.0f, 1.4f, rgba(196, 154, 88, 230));

    char stat_buf[256];
    if (free_cam == 2) {
        std::snprintf(stat_buf, sizeof stat_buf, "PHOTO MODE  •  %s  •  2D HUD: %s",
                      nocturne::i18n::tr("photo.bar_freecam", "FREE CAMERA [BETA]").c_str(),
                      hud_hidden ? "HIDDEN" : "SHOWN");
    } else {
        std::snprintf(stat_buf, sizeof stat_buf,
                      "PHOTO MODE  •  %s  •  2D HUD: %s  •  Zoom: %.2fx  •  Tilt: %+.1f deg  •  Pan: (%+.2f, %+.2f)",
                      frozen ? "FROZEN" : "LIVE",
                      hud_hidden ? "HIDDEN" : "SHOWN",
                      static_cast<double>(zoom),
                      static_cast<double>(roll_deg),
                      static_cast<double>(pan_x),
                      static_cast<double>(pan_y));
    }

    const int top_px = spx(13.0f, 10);
    const int bot_px = spx(11.0f, 9);
    const int pad_x = spx(16.0f, 10);
    const std::string line1 = fit_text_px(FontStyle::Sans, top_px, true, stat_buf, bar_w - pad_x * 2);
    std::string help;
    if (free_cam == 2) {
        help = nocturne::prompts::hint({{nocturne::prompts::Act::Shot, "shot", "Capture"}, {nocturne::prompts::Act::Exit, "exit", "Exit"}, {nocturne::prompts::Act::Move, "move", "Move"}, {nocturne::prompts::Act::UpDown, "updown", "Up/Down"}, {nocturne::prompts::Act::Orbit, "orbit", "Orbit"}, {nocturne::prompts::Act::Dolly, "dolly", "Dolly"}, {nocturne::prompts::Act::Slide, "slide", "Slide"}, {nocturne::prompts::Act::Reset, "reset", "Reset"}, {nocturne::prompts::Act::FreeCam, "freecam_off", "Free Camera Off"}, {nocturne::prompts::Act::Hud, "hud", "HUD"}}, "  •  ");
    } else {
        help = nocturne::prompts::hint({{nocturne::prompts::Act::Shot, "shot", "Capture"}, {nocturne::prompts::Act::Exit, "exit", "Exit"}, {nocturne::prompts::Act::Pan, "pan", "Pan"}, {nocturne::prompts::Act::Zoom, "zoom", "Zoom"}, {nocturne::prompts::Act::Tilt, "tilt", "Tilt"}, {nocturne::prompts::Act::Step, "step", "+1 Frame"}, {nocturne::prompts::Act::Live, "live", "Live"}, {nocturne::prompts::Act::Hud, "hud", "HUD"}, {nocturne::prompts::Act::Reset, "reset", "Reset"}, {nocturne::prompts::Act::Bar, "bar", "Bar"}}, "  •  ");
        if (free_cam == 1) help = nocturne::prompts::hint({{nocturne::prompts::Act::FreeCam, "freecam", "Free Camera [BETA]"}}) + "  •  " + help;
    }
    const std::string line2 = fit_text_px(FontStyle::Sans, bot_px, false, help, bar_w - pad_x * 2);

    draw_text(surf, bx + pad_x, by + spx(9.0f, 6), FontStyle::Sans, top_px, true, line1, rgba(245, 222, 165));
    draw_text(surf, bx + pad_x, by + spx(33.0f, 24), FontStyle::Sans, bot_px, false, line2, rgba(188, 180, 200));
}

void update_pad_from_inputs(psx::PadState &pad, const keymap::Config &cfg,
                            const std::uint8_t *kb, SDL_GameController *ctrl, bool &f1_combo_latch,
                            bool modern_pad) {
    std::uint16_t pressed = 0;

    auto action_held = [&](keymap::Action act) -> bool {
        const bool alt_held = (kb[SDL_SCANCODE_LALT] || kb[SDL_SCANCODE_RALT]);
        for (int code : cfg.inputs[act]) {
            if (code == SDL_SCANCODE_RETURN && alt_held) continue;
            if (code >= 0 && code < SDL_NUM_SCANCODES && kb[code]) return true;
        }
        return false;
    };

    if (action_held(keymap::DpadUp) || action_held(keymap::LeftUp)) pressed |= psx::kPadUp;
    if (action_held(keymap::DpadDown) || action_held(keymap::LeftDown)) pressed |= psx::kPadDown;
    if (action_held(keymap::DpadLeft) || action_held(keymap::LeftLeft)) pressed |= psx::kPadLeft;
    if (action_held(keymap::DpadRight) || action_held(keymap::LeftRight)) pressed |= psx::kPadRight;
    if (action_held(keymap::Cross)) pressed |= psx::kPadCross;
    if (action_held(keymap::Circle)) pressed |= psx::kPadCircle;
    if (action_held(keymap::Square)) pressed |= psx::kPadSquare;
    if (action_held(keymap::Triangle)) pressed |= psx::kPadTriangle;
    if (action_held(keymap::L1)) pressed |= psx::kPadL1;
    if (action_held(keymap::R1)) pressed |= psx::kPadR1;
    if (action_held(keymap::L2)) pressed |= psx::kPadL2;
    if (action_held(keymap::R2)) pressed |= psx::kPadR2;
    if (action_held(keymap::L3)) pressed |= psx::kPadL3;
    if (action_held(keymap::R3)) pressed |= psx::kPadR3;
    if (action_held(keymap::Start)) pressed |= psx::kPadStart;
    if (action_held(keymap::Select)) pressed |= psx::kPadSelect;

    if (ctrl) {
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_DPAD_UP)) pressed |= psx::kPadUp;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) pressed |= psx::kPadDown;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) pressed |= psx::kPadLeft;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) pressed |= psx::kPadRight;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_A)) pressed |= (modern_pad ? psx::kPadCircle : psx::kPadCross);
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_B)) pressed |= (modern_pad ? psx::kPadCross : psx::kPadCircle);
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_X)) pressed |= psx::kPadSquare;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_Y)) pressed |= psx::kPadTriangle;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) pressed |= psx::kPadL1;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) pressed |= psx::kPadR1;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_LEFTSTICK)) pressed |= psx::kPadL3;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) pressed |= psx::kPadR3;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_START)) pressed |= psx::kPadStart;
        if (SDL_GameControllerGetButton(ctrl, SDL_CONTROLLER_BUTTON_BACK)) pressed |= psx::kPadSelect;
        if (SDL_GameControllerGetAxis(ctrl, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 8000) pressed |= psx::kPadL2;
        if (SDL_GameControllerGetAxis(ctrl, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 8000) pressed |= psx::kPadR2;

        const Sint16 lx = SDL_GameControllerGetAxis(ctrl, SDL_CONTROLLER_AXIS_LEFTX);
        const Sint16 ly = SDL_GameControllerGetAxis(ctrl, SDL_CONTROLLER_AXIS_LEFTY);
        if (ly < -12000) pressed |= psx::kPadUp;
        if (ly >  12000) pressed |= psx::kPadDown;
        if (lx < -12000) pressed |= psx::kPadLeft;
        if (lx >  12000) pressed |= psx::kPadRight;
    }

    g_psx_raw_pad_mask = pressed;
    const std::uint16_t held = pressed;  // every button down, before any chord is taken out
    const bool combo = nocturne::hotkeys::pad_chord_active(pressed, g_psx_hotkeys.menu_pad);
    f1_combo_latch = combo;

    // Swallow active menu/hotkey chords so Start+Select (or any custom chord) NEVER leaks
    // to Koudelka and triggers its built-in PS1 soft-reset.
    if (combo) {
        g_psx_block_pad_until_release = true;
        pressed &= static_cast<std::uint16_t>(~g_psx_hotkeys.menu_pad);
    }
    if (nocturne::hotkeys::pad_chord_active(pressed, g_psx_hotkeys.ffw_toggle_pad)) {
        pressed &= static_cast<std::uint16_t>(~g_psx_hotkeys.ffw_toggle_pad);
    }
    if (nocturne::hotkeys::pad_chord_active(pressed, g_psx_hotkeys.ffw_hold_pad)) {
        pressed &= static_cast<std::uint16_t>(~g_psx_hotkeys.ffw_hold_pad);
    }
    // Held until every button is up. Testing what is left after the chord was taken out ended the block while
    // Start and Select were still down, so whichever was let go last reached the game.
    if (g_psx_block_pad_until_release) {
        if (held == 0u) g_psx_block_pad_until_release = false;
        pressed = 0u;
    }

    // PS1 controller buttons are active-low (0 = pressed, 1 = released)
    pad.buttons = static_cast<std::uint16_t>(~pressed);
}


}  // namespace psx_host
