// Written by NFG.
// Shadow Hearts: Nocturne — Native Multi-Threaded PCSX2 (.dds/.png) -> Nocturne Texture Pack Converter
// Uses Nocturne's zero-dependency C++20 DDS (RGBA8/BGRA8/BC1/BC2/BC3/BC4/BC5/BC7) & PNG codecs.

#include "ps2/dds_codec.hpp"
#include "ps2/png_codec.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kFpDim = 16;
constexpr int kFpBytes = kFpDim * kFpDim * 4;

std::string to_lower_ascii(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_pow2(std::uint32_t v) { return v != 0u && (v & (v - 1u)) == 0u; }

bool parse_hex16(const char *s, std::uint64_t &out) {
    std::uint64_t v = 0;
    for (int i = 0; i < 16; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::uint64_t d = 0;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        else return false;
        v = (v << 4) | d;
    }
    out = v;
    return true;
}

// Recognize Nocturne's "<16hex>_<16hex>[_<w>x<h>].(png|dds)" (strictly '_' separator so PCSX2 '-' hashes don't false-match).
bool is_nocturne_hashed_name(const std::string &filename, std::uint64_t &th, std::uint64_t &ch) {
    const fs::path p(filename);
    const std::string ext = to_lower_ascii(p.extension().string());
    if (ext != ".png" && ext != ".dds") return false;
    const std::string stem = p.stem().string();
    std::size_t off = 0;
    if (stem.size() >= 20 && (stem.compare(0, 4, "tex_") == 0 || stem.compare(0, 4, "TEX_") == 0)) off = 4;
    if (stem.size() < off + 33) return false;
    if (!parse_hex16(stem.c_str() + off, th)) return false;
    if (stem[off + 16] != '_') return false;
    off += 17;
    if (stem.size() >= off + 5 && (stem.compare(off, 5, "clut_") == 0 || stem.compare(off, 5, "CLUT_") == 0)) off += 5;
    if (stem.size() < off + 16) return false;
    if (!parse_hex16(stem.c_str() + off, ch)) return false;
    const std::size_t end = off + 16;
    if (end < stem.size() && stem[end] != '_') return false;
    return true;
}

bool decode_image(const fs::path &p, std::uint32_t &w, std::uint32_t &h, std::vector<std::uint32_t> &rgba) {
    const std::string ext = to_lower_ascii(p.extension().string());
    if (ext == ".dds") return ps2::dds::decode_rgba(p, w, h, rgba, /*ps2_alpha=*/false);
    if (ext == ".png") return ps2::png::decode_rgba(p, w, h, rgba, /*ps2_alpha=*/false);
    return false;
}

struct Fingerprint {
    std::array<std::uint8_t, kFpBytes> px{};
    std::array<int, 4> mean{};
};

void compute_fingerprint(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h, bool flip_y, Fingerprint &fp) {
    std::int64_t tot[4] = {};
    for (int fy = 0; fy < kFpDim; ++fy) {
        const std::uint32_t y0 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(fy) * h) / kFpDim);
        const std::uint32_t y1 = std::max<std::uint32_t>(y0 + 1u, static_cast<std::uint32_t>((static_cast<std::uint64_t>(fy + 1) * h) / kFpDim));
        for (int fx = 0; fx < kFpDim; ++fx) {
            const std::uint32_t x0 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(fx) * w) / kFpDim);
            const std::uint32_t x1 = std::max<std::uint32_t>(x0 + 1u, static_cast<std::uint32_t>((static_cast<std::uint64_t>(fx + 1) * w) / kFpDim));
            std::uint64_t sum[4] = {};
            std::uint64_t cnt = 0;
            const std::uint32_t step_y = std::max<std::uint32_t>(1u, (y1 - y0) / 8u);
            const std::uint32_t step_x = std::max<std::uint32_t>(1u, (x1 - x0) / 8u);
            for (std::uint32_t y = y0; y < y1; y += step_y) {
                const std::uint32_t sy = flip_y ? (h - 1u - y) : y;
                const std::uint32_t *row = rgba + static_cast<std::size_t>(sy) * w;
                for (std::uint32_t x = x0; x < x1; x += step_x) {
                    const std::uint32_t c = row[x];
                    sum[0] += (c & 0xFFu);
                    sum[1] += ((c >> 8) & 0xFFu);
                    sum[2] += ((c >> 16) & 0xFFu);
                    sum[3] += ((c >> 24) & 0xFFu);
                    ++cnt;
                }
            }
            const std::size_t dst = static_cast<std::size_t>((fy * kFpDim + fx) * 4);
            for (int ch = 0; ch < 4; ++ch) {
                const std::uint8_t v = cnt ? static_cast<std::uint8_t>((sum[ch] + (cnt >> 1)) / cnt) : 0u;
                fp.px[dst + ch] = v;
                tot[ch] += v;
            }
        }
    }
    for (int ch = 0; ch < 4; ++ch) fp.mean[ch] = static_cast<int>(tot[ch] / (kFpDim * kFpDim));
}

float fp_mae(const Fingerprint &a, const Fingerprint &b, float bailout_mae) {
    const int mean_diff = std::abs(a.mean[0] - b.mean[0]) + std::abs(a.mean[1] - b.mean[1]) +
                          std::abs(a.mean[2] - b.mean[2]) + std::abs(a.mean[3] - b.mean[3]);
    if (static_cast<float>(mean_diff) * 0.25f > bailout_mae * 1.4f) return 999.0f;

    std::uint64_t acc = 0;
    const std::uint64_t limit = static_cast<std::uint64_t>(bailout_mae * static_cast<float>(kFpBytes)) + 1ull;
    for (int i = 0; i < kFpBytes; ++i) {
        acc += static_cast<std::uint64_t>(std::abs(static_cast<int>(a.px[i]) - static_cast<int>(b.px[i])));
        if (acc > limit) return 999.0f;
    }
    return static_cast<float>(acc) / static_cast<float>(kFpBytes);
}

struct RefTex {
    std::uint64_t tex_hash = 0;
    std::uint64_t clut_hash = 0;
    std::uint32_t w = 0;
    std::uint32_t h = 0;
    Fingerprint fp{};
};

std::uint32_t aspect_bucket(std::uint32_t w, std::uint32_t h) {
    if (h == 0u) return 0u;
    return static_cast<std::uint32_t>((static_cast<std::uint64_t>(w) * 16ull + (h >> 1)) / h);
}

bool valid_hd_scale(std::uint32_t src_w, std::uint32_t src_h, std::uint32_t ref_w, std::uint32_t ref_h) {
    if (!is_pow2(src_w) || !is_pow2(src_h)) return false;
    if (src_w == ref_w && src_h == ref_h) return true;
    if (src_w == ref_w * 2u && src_h == ref_h * 2u) return true;
    if (src_w == ref_w * 4u && src_h == ref_h * 4u) return true;
    if (src_w == ref_w * 8u && src_h == ref_h * 8u) return true;
    return false;
}

}  // namespace

#include "../host/build_stamp.hpp"

int main(int argc, char **argv) {
    (void)nocturne::build_stamp::embedded_marker();
    fs::path input_dir;
    fs::path ref_dir;
    fs::path output_dir;
    float threshold = 18.0f;
    bool json_out = false;
    int threads = static_cast<int>(std::max<unsigned>(1u, std::min<unsigned>(8u, std::thread::hardware_concurrency())));

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--input" && i + 1 < argc) input_dir = argv[++i];
        else if (a == "--ref" && i + 1 < argc) ref_dir = argv[++i];
        else if (a == "--output" && i + 1 < argc) output_dir = argv[++i];
        else if (a == "--threshold" && i + 1 < argc) threshold = std::strtof(argv[++i], nullptr);
        else if (a == "--jobs" && i + 1 < argc) threads = std::max(1, std::atoi(argv[++i]));
        else if (a == "--json") json_out = true;
    }

    if (input_dir.empty() || output_dir.empty()) {
        std::fprintf(stderr, "Usage: nfg_texconv --input <pack_dir> [--ref <pkb_ref_dir>] --output <out_dir> [--threshold 18.0] [--jobs N] [--json]\n");
        return 2;
    }

    std::error_code ec;
    if (!fs::is_directory(input_dir, ec)) {
        std::fprintf(stderr, "Error: input directory not found: %s\n", input_dir.string().c_str());
        return 1;
    }
    fs::create_directories(output_dir, ec);

    // Collect reference Nocturne PKB PNGs (if provided)
    std::vector<fs::path> ref_files;
    if (!ref_dir.empty() && fs::is_directory(ref_dir, ec)) {
        for (const auto &it : fs::recursive_directory_iterator(ref_dir, fs::directory_options::skip_permission_denied, ec)) {
            if (!it.is_regular_file(ec)) continue;
            if (to_lower_ascii(it.path().extension().string()) == ".png") ref_files.push_back(it.path());
        }
    }

    std::vector<RefTex> refs;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> buckets;
    if (!ref_files.empty()) {
        if (!json_out) {
            std::printf("[1/3] Indexing %zu reference Nocturne textures...\n", ref_files.size());
            std::fflush(stdout);
        }
        refs.resize(ref_files.size());
        std::vector<std::uint8_t> ref_ok(ref_files.size(), 0);
        std::atomic<std::size_t> next_idx{0};
        auto worker = [&]() {
            std::vector<std::uint32_t> rgba;
            for (;;) {
                const std::size_t idx = next_idx.fetch_add(1);
                if (idx >= ref_files.size()) break;
                std::uint64_t th = 0, ch = 0;
                if (!is_nocturne_hashed_name(ref_files[idx].filename().string(), th, ch)) continue;
                std::uint32_t w = 0, h = 0;
                if (!ps2::png::decode_rgba(ref_files[idx], w, h, rgba, false)) continue;
                RefTex rt{};
                rt.tex_hash = th;
                rt.clut_hash = ch;
                rt.w = w;
                rt.h = h;
                compute_fingerprint(rgba.data(), w, h, false, rt.fp);
                refs[idx] = rt;
                ref_ok[idx] = 1;
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t) pool.emplace_back(worker);
        for (auto &t : pool) t.join();

        for (std::size_t i = 0; i < refs.size(); ++i) {
            if (ref_ok[i]) buckets[aspect_bucket(refs[i].w, refs[i].h)].push_back(i);
        }
    }

    // Collect input .dds and .png files
    std::vector<fs::path> in_files;
    for (const auto &it : fs::recursive_directory_iterator(input_dir, fs::directory_options::skip_permission_denied, ec)) {
        if (!it.is_regular_file(ec)) continue;
        const std::string ext = to_lower_ascii(it.path().extension().string());
        if (ext == ".dds" || ext == ".png") in_files.push_back(it.path());
    }
    std::sort(in_files.begin(), in_files.end());

    if (!json_out) {
        std::printf("[2/3] Converting %zu texture(s) (.dds/.png)...\n", in_files.size());
        std::fflush(stdout);
    }

    std::atomic<std::size_t> next_in{0};
    std::atomic<std::size_t> done_cnt{0};
    std::atomic<std::size_t> direct_cnt{0};
    std::atomic<std::size_t> matched_cnt{0};
    std::atomic<std::size_t> flipped_cnt{0};
    std::atomic<std::size_t> unmatched_cnt{0};
    std::atomic<std::size_t> decode_err_cnt{0};
    std::mutex out_mtx;
    std::vector<std::string> unmatched_names;

    auto conv_worker = [&]() {
        std::vector<std::uint32_t> rgba;
        Fingerprint fp_norm{}, fp_flip{};
        for (;;) {
            const std::size_t idx = next_in.fetch_add(1);
            if (idx >= in_files.size()) break;
            const fs::path &src_p = in_files[idx];
            const std::string fname = src_p.filename().string();
            const std::string ext = to_lower_ascii(src_p.extension().string());

            std::uint64_t direct_th = 0, direct_ch = 0;
            if (is_nocturne_hashed_name(fname, direct_th, direct_ch)) {
                // Already Nocturne-named (.dds or .png) -> lossless direct copy!
                std::error_code cec;
                fs::copy_file(src_p, output_dir / src_p.filename(), fs::copy_options::overwrite_existing, cec);
                direct_cnt.fetch_add(1);
            } else {
                std::uint32_t w = 0, h = 0;
                if (!decode_image(src_p, w, h, rgba)) {
                    decode_err_cnt.fetch_add(1);
                } else {
                    const auto bit = buckets.find(aspect_bucket(w, h));
                    std::size_t best_idx = static_cast<std::size_t>(-1);
                    float best_mae = threshold;
                    bool best_flip = false;

                    if (bit != buckets.end() && !bit->second.empty()) {
                        compute_fingerprint(rgba.data(), w, h, false, fp_norm);
                        compute_fingerprint(rgba.data(), w, h, true, fp_flip);
                        for (const std::size_t ri : bit->second) {
                            const RefTex &rt = refs[ri];
                            if (!valid_hd_scale(w, h, rt.w, rt.h)) continue;
                            const float m0 = fp_mae(fp_norm, rt.fp, best_mae);
                            if (m0 < best_mae) {
                                best_mae = m0;
                                best_idx = ri;
                                best_flip = false;
                            }
                            const float m1 = fp_mae(fp_flip, rt.fp, best_mae);
                            if (m1 + 1.5f < best_mae) {
                                best_mae = m1;
                                best_idx = ri;
                                best_flip = true;
                            }
                        }
                    }

                    if (best_idx != static_cast<std::size_t>(-1)) {
                        const RefTex &rt = refs[best_idx];
                        const std::uint32_t orig_w = rt.w ? rt.w : w;
                        const std::uint32_t orig_h = rt.h ? rt.h : h;
                        char out_name[96] = {};
                        if (best_flip) {
                            // Vertically flip pixels and save as PNG so orientation is right-side-up in Nocturne.
                            // Filename suffix MUST encode the original PS2 texture dimensions (rt.w x rt.h)
                            // so runtime TexPackManager::resolve_or_enqueue validates against orig_w/orig_h.
                            std::snprintf(out_name, sizeof(out_name), "%016llx_%016llx_%ux%u.png",
                                          static_cast<unsigned long long>(rt.tex_hash),
                                          static_cast<unsigned long long>(rt.clut_hash), orig_w, orig_h);
                            std::vector<std::uint32_t> flipped(rgba.size());
                            for (std::uint32_t y = 0; y < h; ++y) {
                                std::memcpy(flipped.data() + static_cast<std::size_t>(y) * w,
                                            rgba.data() + static_cast<std::size_t>(h - 1u - y) * w,
                                            static_cast<std::size_t>(w) * 4u);
                            }
                            {
                                std::lock_guard<std::mutex> lk(out_mtx);
                                ps2::png::encode_rgba(output_dir / out_name, w, h, flipped.data(), false);
                            }
                            flipped_cnt.fetch_add(1);
                        } else {
                            // Lossless pass-through copy preserving original .dds or .png!
                            // Encode original PS2 dimensions (rt.w x rt.h) in filename for TexPackManager.
                            std::snprintf(out_name, sizeof(out_name), "%016llx_%016llx_%ux%u%s",
                                          static_cast<unsigned long long>(rt.tex_hash),
                                          static_cast<unsigned long long>(rt.clut_hash), orig_w, orig_h, ext.c_str());
                            std::error_code cec;
                            std::lock_guard<std::mutex> lk(out_mtx);
                            fs::copy_file(src_p, output_dir / out_name, fs::copy_options::overwrite_existing, cec);
                        }
                        matched_cnt.fetch_add(1);
                    } else {
                        unmatched_cnt.fetch_add(1);
                        std::lock_guard<std::mutex> lk(out_mtx);
                        if (unmatched_names.size() < 200) unmatched_names.push_back(fname);
                    }
                }
            }

            const std::size_t done = done_cnt.fetch_add(1) + 1;
            if (!json_out && (done == in_files.size() || (done % 25) == 0)) {
                std::lock_guard<std::mutex> lk(out_mtx);
                std::printf("[2/3] Progress: %zu/%zu (matched=%zu direct=%zu unmatched=%zu)\n",
                            done, in_files.size(), matched_cnt.load(), direct_cnt.load(), unmatched_cnt.load());
                std::fflush(stdout);
            }
        }
    };

    std::vector<std::thread> cpool;
    for (int t = 0; t < threads; ++t) cpool.emplace_back(conv_worker);
    for (auto &t : cpool) t.join();

    // Write concise conversion report inside output folder
    {
        std::ofstream rf(output_dir / "conversion_report.txt", std::ios::binary | std::ios::trunc);
        if (rf) {
            rf << "Shadow Hearts: Nocturne — PCSX2 Texture Pack Conversion Report\n"
               << "Total input textures : " << in_files.size() << "\n"
               << "Direct Nocturne hits : " << direct_cnt.load() << "\n"
               << "Matched PCSX2 -> SHN : " << matched_cnt.load() << " (Y-flipped: " << flipped_cnt.load() << ")\n"
               << "Unmatched            : " << unmatched_cnt.load() << "\n"
               << "Decode errors        : " << decode_err_cnt.load() << "\n";
            if (!unmatched_names.empty()) {
                rf << "\nFirst unmatched files:\n";
                for (const auto &u : unmatched_names) rf << "  - " << u << "\n";
            }
        }
    }

    const std::size_t total_ok = direct_cnt.load() + matched_cnt.load();
    if (json_out) {
        std::printf("{\"total\":%zu,\"converted\":%zu,\"direct\":%zu,\"matched\":%zu,\"flipped\":%zu,\"unmatched\":%zu,\"decode_errors\":%zu}\n",
                    in_files.size(), total_ok, direct_cnt.load(), matched_cnt.load(), flipped_cnt.load(),
                    unmatched_cnt.load(), decode_err_cnt.load());
    } else {
        std::printf("[3/3] Done! Converted %zu / %zu texture(s) -> %s (direct=%zu, matched=%zu, unmatched=%zu, errors=%zu)\n",
                    total_ok, in_files.size(), output_dir.string().c_str(),
                    direct_cnt.load(), matched_cnt.load(), unmatched_cnt.load(), decode_err_cnt.load());
    }
    return 0;
}
