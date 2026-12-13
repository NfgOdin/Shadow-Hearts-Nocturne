// Written by NFG.
// Layer 1d: the .glb character swap. gpu.cpp collects a swapped character's triangles by palette, this file works out
// the pose and draws the model in their place.

#include "psx/gpu.hpp"
#include "psx/gpu_hw.hpp"
#include "psx/model_swap.hpp"
#include "psx/pgxp.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace psx {

int Gpu::swap_character_of_clut(int clut_x, int clut_y, int tex_depth) const noexcept {
    if (tex_depth != 1) return -1;
    const std::uint32_t cx = static_cast<std::uint32_t>(clut_x & 1023);
    const std::uint32_t cy = static_cast<std::uint32_t>(clut_y & 511);
    const std::uint32_t key = (cy << 10) | cx;
    std::uint32_t h = 2166136261u;
    bool known = false;
    for (int i = 0; i < ms_clut_cache_n_ && !known; ++i) {
        if (ms_clut_cache_[i].key != key) continue;
        h = ms_clut_cache_[i].hash;
        known = true;
    }
    if (!known) {
        const std::uint16_t *const row = vram.data() + cy * kVramWidth;
        for (std::uint32_t c = 0; c < 256u; ++c) {
            const std::uint16_t val = row[(cx + c) & 1023u];
            h ^= (val & 0xFFu); h *= 16777619u;
            h ^= (val >> 8);    h *= 16777619u;
        }
        if (ms_clut_cache_n_ < 16) ms_clut_cache_[ms_clut_cache_n_++] = ClutCacheEntry{key, h};
    }
    for (int i = 0; i < model_swap::kSwapCharacterCount; ++i) {
        if (model_swap::kSwapCharacters[static_cast<std::size_t>(i)].clut_hash != h) continue;
        ms_clut_verified_ = true;
        return i;
    }
    return -1;
}

bool Gpu::model_swap_pending(int min_tris) const noexcept {
    for (const SwapTrack &tr : ms_tracks_)
        if (tr.tri_count >= min_tris && !tr.flushed) return true;
    return false;
}

void Gpu::reset_model_swap_frame() const noexcept {
    for (SwapTrack &tr : ms_tracks_) {
        tr.tri_count = 0;
        tr.z_sum = tr.r_sum = tr.g_sum = tr.b_sum = 0.0f;
        tr.gte_slot_count = 0;
        tr.fg_weap_count = 0;
        tr.min_x = tr.min_y = 1e9f;
        tr.max_x = tr.max_y = -1e9f;
        tr.flushed = false;
    }
    ms_clut_cache_n_ = 0;
    ms_enemy_tri_count_ = 0;
    ms_enemy_x_sum_ = ms_enemy_z_sum_ = 0.0f;
}

void Gpu::flush_model_swap() const {
    // Farthest first: each model has its own depth buffer, so the order decides who is in front.
    std::array<int, model_swap::kSwapCharacterCount> order{};
    int n = 0;
    for (int i = 0; i < model_swap::kSwapCharacterCount; ++i) {
        const auto idx = static_cast<std::size_t>(i);
        SwapTrack &tr = ms_tracks_[idx];
        if (tr.flushed || tr.tri_count < 12) continue;
        tr.flushed = true;
        if (is_hw_renderer_active() && model_swap_models[idx] && model_swap_models[idx]->valid()) order[static_cast<std::size_t>(n++)] = i;
    }
    auto depth = [&](int i) {
        const SwapTrack &tr = ms_tracks_[static_cast<std::size_t>(i)];
        return tr.z_sum / static_cast<float>(tr.tri_count);
    };
    std::sort(order.begin(), order.begin() + n, [&](int a, int b) { return depth(a) > depth(b); });
    for (int i = 0; i < n; ++i) flush_model_swap_track(order[static_cast<std::size_t>(i)]);
}

void Gpu::replay_weapon_tris(SwapTrack &tr) const {
    for (int wi = 0; wi < tr.fg_weap_count; ++wi) {
        const FgWeapTri &wt = tr.fg_weap_tris[wi];
        HwVertex wv[3]{};
        for (int k = 0; k < 3; ++k) {
            wv[k].x = wt.x[k]; wv[k].y = wt.y[k]; wv[k].z = wt.z[k];
            wv[k].r = wt.r[k]; wv[k].g = wt.g[k]; wv[k].b = wt.b[k];
            wv[k].u = wt.u[k]; wv[k].v = wt.v[k];
            wv[k].texpage_x = wt.texpage_x; wv[k].texpage_y = wt.texpage_y;
            wv[k].clut_x = wt.clut_x; wv[k].clut_y = wt.clut_y;
            wv[k].tex_depth = wt.tex_depth; wv[k].tex_window = wt.tex_window;
            wv[k].flags = wt.flags;
        }
        hw_->draw_triangle(wv[0], wv[1], wv[2], false, 0,
                           wt.clip_x1, wt.clip_y1, wt.clip_x2, wt.clip_y2, const_cast<std::uint16_t *>(vram.data()));
    }
    tr.fg_weap_count = 0;
}

void Gpu::flush_model_swap_track(int who) const {
    const model_swap::GlbModel &model = *model_swap_models[static_cast<std::size_t>(who)];
    SwapTrack &tr = ms_tracks_[static_cast<std::size_t>(who)];
    const float bw = tr.max_x - tr.min_x;
    const float raw_bh = tr.max_y - tr.min_y;
    const float cx = 0.5f * (tr.min_x + tr.max_x);
    const float feet_y = tr.max_y;
    const float avg_z = std::max(100.0f, tr.z_sum / static_cast<float>(tr.tri_count));

    // Extract the live 16/17-bone PS1 skeleton directly from GTE RTPS/RTPT ring buffer FIRST!
    // Scanning by contiguous seq in gte_xforms works even when:
    //   - a ponytail/hair bone (#3, same tr as Head #2) rotates independently (17 slots!)
    //   - One or more limbs are back-face culled or clipped off-screen
    //   - A foreground mask tile triggered an early flush mid-body
    model_swap::ModelDrawParams dp = model_swap_params;
    dp.standing_height = model_swap::kSwapCharacters[static_cast<std::size_t>(who)].standing_height;
    // The GPU thread hands over its own copy of the GTE transform ring, kept in step with the GP0 stream.
    const auto &xforms = gte_ring_ ? *gte_ring_ : pgxp::state().gte_xforms;
    if (model.has_skin && model.mapped_humanoid_count >= 12 &&
        tr.gte_slot_count >= 1) {
        constexpr std::uint32_t kMask = static_cast<std::uint32_t>(pgxp::kMaxGteXforms - 1u);
        auto get_xf = [&](std::uint32_t seq) -> const pgxp::GteTransform * {
            if (seq == 0u) return nullptr;
            const auto &xf = xforms[(seq - 1u) & kMask];
            return (xf.seq == seq && xf.h > 0) ? &xf : nullptr;
        };
        auto same_tr = [](const pgxp::GteTransform &a, const pgxp::GteTransform &b, int tol) -> bool {
            return std::abs(a.tr[0] - b.tr[0]) <= tol &&
                   std::abs(a.tr[1] - b.tr[1]) <= tol &&
                   std::abs(a.tr[2] - b.tr[2]) <= tol;
        };

        auto dist = [&](std::uint32_t a, std::uint32_t b) {
            const auto *xa = get_xf(a), *xb = get_xf(b);
            return std::hypot(static_cast<float>(xa->tr[0] - xb->tr[0]), static_cast<float>(xa->tr[1] - xb->tr[1]),
                              static_cast<float>(xa->tr[2] - xb->tr[2]));
        };
        auto same_length = [](float a, float b) { return std::min(a, b) > 100.0f && std::fabs(a - b) < 0.08f * std::max(a, b); };
        auto same_arms = [&](std::uint32_t a, std::uint32_t b) {
            return same_length(dist(a, a + 1u), dist(b, b + 1u)) && same_length(dist(a + 1u, a + 2u), dist(b + 1u, b + 2u));
        };
        // Koudelka's right side is sent first, Edward's and James's left side. A bone's own +X points to the
        // character's left, so the bones say which is which.
        auto a_is_left = [&](std::uint32_t body, std::uint32_t a, std::uint32_t b) {
            const auto *xb = get_xf(body), *xa0 = get_xf(a), *xb0 = get_xf(b);
            float d = 0.0f;
            for (int r = 0; r < 3; ++r) d += static_cast<float>(xb->rt[r][0]) * static_cast<float>(xa0->tr[r] - xb0->tr[r]);
            return d > 0.0f;
        };

        std::uint32_t valid_seqs[64]{};
        int valid_n = 0;
        std::uint32_t newest_seq = 0u;
        for (int i = 0; i < tr.gte_slot_count; ++i) {
            const std::uint16_t sl = tr.gte_slots[i];
            if (sl >= pgxp::kMaxGteXforms) continue;
            const auto &xf = xforms[sl];
            if (xf.seq > 0u && xf.h > 0) {
                valid_seqs[valid_n++] = xf.seq;
                if (xf.seq > newest_seq) newest_seq = xf.seq;
            }
        }
        if (valid_n > 0 && newest_seq > 0u) {
            // Focus on the current-frame seq cluster (reject any ancient stale slot >64 behind)
            std::uint32_t min_seq = newest_seq;
            for (int i = 0; i < valid_n; ++i) {
                if (newest_seq - valid_seqs[i] <= 64u && valid_seqs[i] < min_seq) {
                    min_seq = valid_seqs[i];
                }
            }
            const std::uint32_t scan_lo = (min_seq > 20u) ? (min_seq - 20u) : 1u;
            const std::uint32_t scan_hi = newest_seq;

            int best_score = -1;
            float best_zdiff = 1e9f;
            std::uint32_t best_seqs[16]{};
            std::uint32_t best_base = 0u;

            for (std::uint32_t base = scan_lo; base <= scan_hi; ++base) {
                const auto *x0 = get_xf(base);
                const auto *x1 = get_xf(base + 1u);
                const auto *x2 = get_xf(base + 2u);
                if (!x0 || !x1 || !x2) continue;
                if (x1->h != x0->h || x2->h != x0->h) continue;
                // Must be a real character skeleton (neck separated from torso, not a flat prop)
                if (same_tr(*x0, *x1, 40)) continue;

                // Optional ponytail/hair bone right after Head (#2) with identical tr
                const auto *x3 = get_xf(base + 3u);
                const bool has_hair = (x3 && x3->h == x0->h && same_tr(*x2, *x3, 24));
                const std::uint32_t arm_r = base + (has_hair ? 4u : 3u);

                // Search Hips (exact same tr as Torso #0) allowing 0, 1, or 2 weapon/accessory slots
                // between HandR (arm_r+2) and UpperArmL (hips-3)
                for (std::uint32_t extra_weap = 0u; extra_weap <= 2u; ++extra_weap) {
                    const std::uint32_t hips = arm_r + 6u + extra_weap;
                    const auto *xhips = get_xf(hips);
                    if (!xhips || xhips->h != x0->h || !same_tr(*x0, *xhips, 24)) continue;

                    // A held weapon follows the hand that holds it, which can be either arm's
                    std::uint32_t arm_2 = hips - 3u;
                    bool arms_ok = true;
                    for (std::uint32_t k = arm_r; k < hips && arms_ok; ++k) arms_ok = get_xf(k) != nullptr;
                    if (arms_ok && extra_weap > 0u && !same_arms(arm_r, arm_2) && same_arms(arm_r, arm_r + 3u)) arm_2 = arm_r + 3u;

                    std::uint32_t cand[16] = {
                        base,          base + 1u,     base + 2u,      // 0..2:  Torso, Neck, Head
                        arm_r,         arm_r + 1u,    arm_r + 2u,     // 3..5:  UpperArmR, LowerArmR, HandR
                        arm_2,         arm_2 + 1u,    arm_2 + 2u,     // 6..8:  UpperArmL, LowerArmL, HandL
                        hips,                                         // 9:     Hips (== Torso tr)
                        hips + 1u,     hips + 2u,     hips + 3u,      // 10..12: UpperLegR, LowerLegR, FootR
                        hips + 4u,     hips + 5u,     hips + 6u       // 13..15: UpperLegL, LowerLegL, FootL
                    };
                    bool chain_ok = true;
                    for (int k = 0; k < 16; ++k) {
                        const auto *xk = get_xf(cand[k]);
                        if (!xk || xk->h != x0->h) { chain_ok = false; break; }
                    }
                    if (!chain_ok) continue;
                    if (a_is_left(base, cand[3], cand[6])) std::swap_ranges(cand + 3, cand + 6, cand + 6);
                    if (a_is_left(hips, cand[10], cand[13])) std::swap_ranges(cand + 10, cand + 13, cand + 13);

                    const std::uint32_t end_seq = hips + 7u;
                    int hits = 0;
                    for (int i = 0; i < valid_n; ++i) {
                        if (valid_seqs[i] >= base && valid_seqs[i] < end_seq) {
                            ++hits;
                        }
                    }
                    if (hits <= 0) continue;
                    const float zdiff = std::fabs(static_cast<float>(x0->tr[2]) - avg_z);
                    if (hits > best_score || (hits == best_score && zdiff < best_zdiff)) {
                        best_score = hits;
                        best_zdiff = zdiff;
                        best_base = base;
                        for (int k = 0; k < 16; ++k) best_seqs[k] = cand[k];
                    }
                }
            }

            // Some scene models send the bones in another order: hips, one leg, the other leg, torso, neck, head, then
            // the arms, with a torso joint of its own. Both legs and both arms have to match in length, so scenery
            // and half a skeleton never pass for one.
            if (best_base == 0u) {
                for (std::uint32_t hips = scan_lo; hips <= scan_hi; ++hips) {
                    bool present = true;
                    for (std::uint32_t k = 0u; k < 16u && present; ++k) {
                        const auto *xk = get_xf(hips + k);
                        present = xk && xk->h == get_xf(hips)->h;
                    }
                    if (!present || dist(hips, hips + 7u) > 150.0f) continue;
                    const auto *head = get_xf(hips + 9u), *after_head = get_xf(hips + 10u);
                    const std::uint32_t arm_a = hips + (same_tr(*head, *after_head, 24) ? 11u : 10u);
                    const std::uint32_t arm_b = arm_a + 3u, leg_a = hips + 1u, leg_b = hips + 4u;
                    if (!get_xf(arm_b + 2u)) continue;
                    if (!same_length(dist(leg_a, leg_a + 1u), dist(leg_b, leg_b + 1u)) ||
                        !same_length(dist(leg_a + 1u, leg_a + 2u), dist(leg_b + 1u, leg_b + 2u)) ||
                        !same_arms(arm_a, arm_b))
                        continue;
                    int hits = 0;
                    for (int i = 0; i < valid_n; ++i)
                        if (valid_seqs[i] >= hips && valid_seqs[i] < arm_b + 3u) ++hits;
                    if (hits < 8 || hits <= best_score) continue;
                    const bool arm_left = a_is_left(hips + 7u, arm_a, arm_b), leg_left = a_is_left(hips, leg_a, leg_b);
                    const std::uint32_t ar = arm_left ? arm_b : arm_a, al = arm_left ? arm_a : arm_b;
                    const std::uint32_t lr = leg_left ? leg_b : leg_a, ll = leg_left ? leg_a : leg_b;
                    const std::uint32_t order[16] = {hips + 7u, hips + 8u, hips + 9u, ar, ar + 1u, ar + 2u, al, al + 1u,
                                                     al + 2u, hips, lr, lr + 1u, lr + 2u, ll, ll + 1u, ll + 2u};
                    std::copy(std::begin(order), std::end(order), std::begin(best_seqs));
                    best_base = hips + 7u;
                    best_score = hits;
                }
            }

            if (best_base > 0u) {
                std::array<model_swap::Ps1BonePose, 16> skel{};
                for (int k = 0; k < 16; ++k) {
                    const auto *xf = get_xf(best_seqs[k]);
                    constexpr float kInv4096 = 1.0f / 4096.0f;
                    for (int r = 0; r < 3; ++r) {
                        for (int c = 0; c < 3; ++c) {
                            skel[static_cast<std::size_t>(k)].rt[r * 3 + c] =
                                static_cast<float>(xf->rt[r][c]) * kInv4096;
                        }
                    }
                    skel[static_cast<std::size_t>(k)].tr[0] = static_cast<float>(xf->tr[0]);
                    skel[static_cast<std::size_t>(k)].tr[1] = static_cast<float>(xf->tr[1]);
                    skel[static_cast<std::size_t>(k)].tr[2] = static_cast<float>(xf->tr[2]);
                }
                const auto *x0 = get_xf(best_base);
                if (x0) {
                    const float hips_z = 0.5f * (skel[10].tr[2] + skel[13].tr[2]);
                    if (hips_z >= 32.0f && hips_z <= 65000.0f) {
                        dp.has_ps1_skeleton = true;
                        dp.ps1_bones = skel;
                        dp.cam_h = static_cast<float>(x0->h);
                        dp.cam_ofx = static_cast<float>(x0->ofx + tr.off_x);
                        dp.cam_ofy = static_cast<float>(x0->ofy + tr.off_y);
                        dp.depth_z = hips_z;
                        tr.last_skel = skel;
                        tr.last_cam_h = dp.cam_h;
                        tr.last_cam_ofx = static_cast<float>(x0->ofx);
                        tr.last_cam_ofy = static_cast<float>(x0->ofy);
                        tr.have_last_skel = true;
                    }
                }
            }
        }
    }

    // Clip-relative anchor coords (prefer exact projected PS1 hips when live skeleton is active!)
    float rel_cx = cx - static_cast<float>(tr.clip_x1);
    float rel_feet_y = feet_y - static_cast<float>(tr.clip_y1);
    float track_z = avg_z;
    if (dp.has_ps1_skeleton) {
        const float hx = 0.5f * (dp.ps1_bones[10].tr[0] + dp.ps1_bones[13].tr[0]);
        const float hy = std::max(dp.ps1_bones[12].tr[1], dp.ps1_bones[15].tr[1]) + 115.0f;
        const float hz = std::max(32.0f, dp.depth_z);
        rel_cx = (dp.cam_ofx - static_cast<float>(tr.clip_x1)) + (hx * dp.cam_h) / hz;
        rel_feet_y = (dp.cam_ofy - static_cast<float>(tr.clip_y1)) + (hy * dp.cam_h) / hz;
        track_z = hz;
    }


    const bool cut = !tr.have_prev ||
                     (model_swap_params.in_battle != tr.prev_in_battle) ||
                     std::fabs(rel_cx - tr.prev_rel_cx) > 32.0f ||
                     std::fabs(rel_feet_y - tr.prev_rel_feet_y) > 32.0f ||
                     std::fabs(track_z - tr.prev_z) > std::max(600.0f, tr.prev_z * 0.25f);

    // If a single frame had no extractable skeleton, reuse last PS1 skeleton on same camera angle
    if (!dp.has_ps1_skeleton && tr.have_last_skel && !cut &&
        model.has_skin && model.mapped_humanoid_count >= 12) {
        dp.has_ps1_skeleton = true;
        dp.ps1_bones = tr.last_skel;
        dp.cam_h = tr.last_cam_h;
        dp.cam_ofx = tr.last_cam_ofx + static_cast<float>(tr.off_x);
        dp.cam_ofy = tr.last_cam_ofy + static_cast<float>(tr.off_y);
        dp.depth_z = 0.5f * (tr.last_skel[10].tr[2] + tr.last_skel[13].tr[2]);
    }
    if (cut && !dp.has_ps1_skeleton) {
        tr.have_last_skel = false;
    }

    // Only apply 2D bounding-box sanity rejection in non-skeleton fallback mode (never drop valid 3D PS1 skeletons!)
    if (!dp.has_ps1_skeleton && (bw < 6.0f || raw_bh < 14.0f || raw_bh > 380.0f)) {
        replay_weapon_tris(tr);
        return;
    }

    if (cut) {
        tr.smooth_k = raw_bh * track_z;
        tr.smooth_bh = raw_bh;
        tr.vel_x = 0.0f;
        tr.vel_z = 0.0f;
        tr.live_speed = 0.0f;
        if (model_swap_params.in_battle && ms_enemy_tri_count_ >= 12) {
            const float ecx = ms_enemy_x_sum_ / static_cast<float>(ms_enemy_tri_count_);
            const float ez = ms_enemy_z_sum_ / static_cast<float>(ms_enemy_tri_count_);
            const float edx = ecx - rel_cx;
            const float edz = (ez - track_z) * (raw_bh / track_z);
            if (std::hypot(edx, edz) > 1.0f) {
                tr.live_yaw = std::atan2(edx, -edz);
            }
        }
    } else {
        // Depth-locked perspective constant K = height * depth_z eliminates walk-cycle height jitter
        const float inst_k = raw_bh * track_z;
        tr.smooth_k = tr.smooth_k * 0.94f + inst_k * 0.06f;
        const float persp_bh = std::clamp(tr.smooth_k / track_z, raw_bh * 0.86f, raw_bh * 1.14f);
        tr.smooth_bh = tr.smooth_bh * 0.78f + persp_bh * 0.22f;

        // Measure real camera-relative 3D displacement in consistent pixel units
        const float dx = rel_cx - tr.prev_rel_cx;
        const float dz_px = (track_z - tr.prev_z) * (std::max(tr.smooth_bh, 40.0f) / track_z) * 2.2f;
        tr.vel_x = tr.vel_x * 0.65f + dx * 0.35f;
        tr.vel_z = tr.vel_z * 0.65f + dz_px * 0.35f;

        const float speed_px = std::hypot(tr.vel_x, tr.vel_z);
        const float move_thresh = model_swap_params.pad_moving ? 0.14f : 0.32f;
        if (speed_px > move_thresh) {
            const float target_yaw = std::atan2(tr.vel_x, -tr.vel_z);
            float diff = target_yaw - tr.live_yaw;
            constexpr float kPi = 3.1415926535f;
            while (diff > kPi) diff -= 2.0f * kPi;
            while (diff < -kPi) diff += 2.0f * kPi;
            tr.live_yaw += diff * 0.28f;
            const float target_spd = std::clamp(speed_px / 1.35f, 0.55f, 1.0f);
            tr.live_speed = tr.live_speed * 0.75f + target_spd * 0.25f;
        } else {
            tr.live_speed *= 0.78f;
            if (tr.live_speed < 0.02f) tr.live_speed = 0.0f;
            // In battle when idle, smoothly face the enemy cluster!
            if (model_swap_params.in_battle && ms_enemy_tri_count_ >= 12) {
                const float ecx = ms_enemy_x_sum_ / static_cast<float>(ms_enemy_tri_count_);
                const float ez = ms_enemy_z_sum_ / static_cast<float>(ms_enemy_tri_count_);
                const float edx = ecx - rel_cx;
                const float edz = (ez - track_z) * (tr.smooth_bh / track_z);
                if (std::hypot(edx, edz) > 1.0f) {
                    const float target_yaw = std::atan2(edx, -edz);
                    float diff = target_yaw - tr.live_yaw;
                    constexpr float kPi = 3.1415926535f;
                    while (diff > kPi) diff -= 2.0f * kPi;
                    while (diff < -kPi) diff += 2.0f * kPi;
                    tr.live_yaw += diff * 0.15f;
                }
            }
        }
    }

    constexpr float kPi = 3.1415926535f;
    while (tr.live_yaw > kPi) tr.live_yaw -= 2.0f * kPi;
    while (tr.live_yaw < -kPi) tr.live_yaw += 2.0f * kPi;

    if (tr.live_speed > 0.03f) {
        tr.stride_phase += (1.0f / 60.0f) * (6.2f + 4.2f * tr.live_speed);
        if (tr.stride_phase > 628.3185f) tr.stride_phase -= 628.3185f;
    }

    // Smoothly blend alive idle polish (breathing, relaxed elbows, subtle look-around) when standing still in exploration
    const bool is_exp_idle = (!model_swap_params.in_battle && tr.live_speed < 0.08f && !model_swap_params.pad_moving);
    const float target_idle = is_exp_idle ? 1.0f : 0.0f;
    const float idle_rate = is_exp_idle ? 0.08f : 0.35f;  // ease into idle, snap cleanly into walk/battle
    tr.idle_blend += (target_idle - tr.idle_blend) * idle_rate;

    tr.have_prev = true;
    tr.prev_in_battle = model_swap_params.in_battle;
    tr.prev_rel_cx = rel_cx;
    tr.prev_rel_feet_y = rel_feet_y;
    tr.prev_z = track_z;

    dp.screen_cx = cx;
    dp.screen_feet_y = feet_y;
    dp.screen_height_px = tr.smooth_bh;
    if (!dp.has_ps1_skeleton) dp.depth_z = avg_z;
    dp.yaw_rad = model_swap_params.yaw_rad + tr.live_yaw;
    dp.move_speed = tr.live_speed;
    dp.stride_phase = tr.stride_phase;
    dp.idle_blend = tr.idle_blend;
    dp.clip_x1 = tr.clip_x1; dp.clip_y1 = tr.clip_y1;
    dp.clip_x2 = tr.clip_x2; dp.clip_y2 = tr.clip_y2;

    // Sample the character's real PS1 vertex color (128/255 = neutral 1.0x; 0 = fade-to-black; warm orange near torches)
    const float inv_t = 1.0f / static_cast<float>(std::max(1, tr.tri_count));
    dp.ps1_tint_rgb[0] = std::clamp(tr.r_sum * inv_t * 2.0f, 0.0f, 1.85f);
    dp.ps1_tint_rgb[1] = std::clamp(tr.g_sum * inv_t * 2.0f, 0.0f, 1.85f);
    dp.ps1_tint_rgb[2] = std::clamp(tr.b_sum * inv_t * 2.0f, 0.0f, 1.85f);

    hw_->draw_glb_model(model, dp);

    // Replay any foreground PS1 battle weapon triangles right on top of the HD hand/body (still behind 2D HUD!)
    replay_weapon_tris(tr);
}

}  // namespace psx
