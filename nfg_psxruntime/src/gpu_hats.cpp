// Written by NFG.
// [BETA] Draws the hats of hats.hpp. The PS1 has no depth buffer: the game sends triangles far to near. A hat is drawn at
// the moment everything still to come is in front of the head, so scenery, other characters and menus cover it as they
// cover the head. The wearer's own triangles go into a depth buffer first, so the head hides the back of the hat.

#include "psx/gpu.hpp"
#include "psx/gpu_hw.hpp"
#include "psx/hats.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace psx {
namespace {

constexpr float kHeadReach = 260.0f;  // PS1 units: no part of a head or hat comes this far out from the joint
constexpr float kBodyReach = 1600.0f;  // and no part of the body this far
constexpr std::size_t kMaxMaskTris = 1024;

// Last frame's count of head triangles tells when this frame's head is complete.
bool head_complete(int now, int last) { return last > 0 && now * 4 >= last * 3; }

}  // namespace

void Gpu::track_hat(int who, const Vertex &v0, const Vertex &v1, const Vertex &v2, bool shaded) const {
    HatTrack &tr = hat_tracks_[static_cast<std::size_t>(who)];
    if (tr.drawn) return;
    if (tr.tri_count == 0) {
        tr.clip_x1 = clip_x1; tr.clip_y1 = clip_y1;
        tr.clip_x2 = clip_x2; tr.clip_y2 = clip_y2;
        tr.off_x = offset_x; tr.off_y = offset_y;
    }
    const Vertex *const v[3] = {&v0, &v1, &v2};
    hats::MaskTri mask{};
    for (int k = 0; k < 3; ++k) {
        mask.x[k] = v[k]->fx; mask.y[k] = v[k]->fy; mask.z[k] = v[k]->fz;
        tr.z_sum += v[k]->fz / 3.0f;
        const Vertex &c = shaded ? *v[k] : v0;
        tr.r_sum += static_cast<float>(c.r) / 765.0f;
        tr.g_sum += static_cast<float>(c.g) / 765.0f;
        tr.b_sum += static_cast<float>(c.b) / 765.0f;
        const std::uint16_t slot = v[k]->gte_slot;
        if (slot == 0xFFFFu) continue;
        const int at = static_cast<int>(std::find(tr.gte_slots, tr.gte_slots + tr.gte_slot_count, slot) - tr.gte_slots);
        if (at == tr.gte_slot_count) {
            if (at >= 64) continue;
            tr.gte_slots[tr.gte_slot_count++] = slot;
            tr.slot_tris[at] = 0;
        }
        if (k == 0) ++tr.slot_tris[at];
    }
    if (tr.mask.size() < kMaxMaskTris) tr.mask.push_back(mask);
    ++tr.tri_count;
    // A few bones can fit the wrong skeleton (seen in battles), so look again with every new bone.
    if (tr.tri_count >= 12 && tr.searched_slots != tr.gte_slot_count) {
        tr.searched_slots = tr.gte_slot_count;
        tr.found = find_skeleton(tr.gte_slots, tr.gte_slot_count, tr.z_sum / static_cast<float>(tr.tri_count), tr.skel);
    }
}

void Gpu::hats_before_triangle(const Vertex &v0, const Vertex &v1, const Vertex &v2, bool use_pgxp) const {
    float far_z = 0.0f;
    bool panel = false, small = false;
    if (use_pgxp) {
        far_z = std::max({v0.fz, v1.fz, v2.fz});
    } else {
        // A flat upright triangle is menu or HUD. Small ones can be a piece of a character PGXP has no depth for.
        panel = (v0.x == v1.x || v0.y == v1.y) && (v1.x == v2.x || v1.y == v2.y || v0.x == v2.x || v0.y == v2.y);
        small = std::max({v0.x, v1.x, v2.x}) - std::min({v0.x, v1.x, v2.x}) <= 24;
        if (!panel) return;
    }
    for (int i = 0; i < model_swap::kSwapCharacterCount; ++i) {
        HatTrack &tr = hat_tracks_[static_cast<std::size_t>(i)];
        const int head = tr.head_tris();  // none yet: the head is still to come, or the skeleton is a wrong guess
        if (tr.drawn || head == 0) continue;
        const bool now = use_pgxp ? far_z < tr.skel.bones[2].tr[2] - kHeadReach
                                  : (!small || head_complete(head, tr.last_head_tris));
        if (now) draw_hat(i);
    }
}

void Gpu::hats_before_sprite(bool small) const {
    for (int i = 0; i < model_swap::kSwapCharacterCount; ++i) {
        HatTrack &tr = hat_tracks_[static_cast<std::size_t>(i)];
        const int head = tr.head_tris();
        if (!tr.drawn && head > 0 && (!small || head_complete(head, tr.last_head_tris))) draw_hat(i);
    }
}

void Gpu::draw_hat(int who) const {
    const auto idx = static_cast<std::size_t>(who);
    HatTrack &tr = hat_tracks_[idx];
    const hats::Worn &worn = hats_worn[idx];
    tr.drawn = true;
    const model_swap::Ps1BonePose &head = tr.skel.bones[2];
    if (!worn.hat || !is_hw_renderer_active() || head.tr[2] < 32.0f) return;

    // PGXP gives a few triangles the depth of something else. They must not hide the hat.
    std::erase_if(tr.mask, [&](const hats::MaskTri &t) {
        return std::any_of(t.z, t.z + 3, [&](float z) { return std::fabs(z - head.tr[2]) > kBodyReach; });
    });

    model_swap::ModelDrawParams dp = model_swap_params;
    dp.rigid = true;
    dp.rigid_mat = hats::place(worn, head, hats::kHeads[idx]);
    dp.mask = tr.mask.data();
    dp.mask_count = static_cast<int>(tr.mask.size());
    dp.cam_h = tr.skel.cam_h;
    dp.cam_ofx = tr.skel.ofx + static_cast<float>(tr.off_x);
    dp.cam_ofy = tr.skel.ofy + static_cast<float>(tr.off_y);
    dp.depth_z = head.tr[2];
    dp.y_offset_px = 0.0f;
    dp.clip_x1 = tr.clip_x1; dp.clip_y1 = tr.clip_y1;
    dp.clip_x2 = tr.clip_x2; dp.clip_y2 = tr.clip_y2;
    const float tint = 2.0f / static_cast<float>(std::max(1, tr.tri_count));  // 128 of 255 is the PS1's neutral light
    dp.ps1_tint_rgb[0] = std::clamp(tr.r_sum * tint, 0.0f, 1.85f);
    dp.ps1_tint_rgb[1] = std::clamp(tr.g_sum * tint, 0.0f, 1.85f);
    dp.ps1_tint_rgb[2] = std::clamp(tr.b_sum * tint, 0.0f, 1.85f);
    hw_->draw_glb_model(worn.hat->model, dp);
}

void Gpu::draw_hat_on_model(int who, const model_swap::GlbModel &model, const model_swap::ModelDrawParams &body) const {
    const auto idx = static_cast<std::size_t>(who);
    const hats::Worn &worn = hats_worn[idx];
    if (!worn.hat) return;
    HatModelHead &cache = hat_model_heads_[idx];
    if (cache.vertices != model.vertices.data() || cache.path != model.source_path) {
        cache.vertices = model.vertices.data();
        cache.path = model.source_path;
        cache.head = hats::measure_head(model);
    }
    model_swap::Ps1BonePose head;
    hats::Head shape;
    if (!hats::pose_head(model, body, cache.head, head, shape)) return;
    model_swap::ModelDrawParams dp = body;
    dp.rigid = true;
    dp.rigid_mat = hats::place(worn, head, shape);
    dp.keep_depth = true;
    dp.depth_z += 35.0f;  // counts as this much nearer, so loose hair stays under the hat
    hw_->draw_glb_model(worn.hat->model, dp);
}

void Gpu::end_hat_frame() const {
    for (int i = 0; i < model_swap::kSwapCharacterCount; ++i) {
        HatTrack &tr = hat_tracks_[static_cast<std::size_t>(i)];
        if (tr.tri_count == 0) continue;
        const int head = tr.head_tris();
        if (!tr.drawn && head > 0) draw_hat(i);
        // NFG_HAT_LOG=1: the head's size in its own bone space, which is where hats::kHeads comes from
        static const bool log = std::getenv("NFG_HAT_LOG") != nullptr;
        if (log) log_hat_head(i);
        if (head > 0) tr.last_head_tris = head;  // a picture can be shown halfway through a drawing list
        tr.tri_count = tr.gte_slot_count = tr.searched_slots = 0;
        tr.z_sum = tr.r_sum = tr.g_sum = tr.b_sum = 0.0f;
        tr.found = tr.drawn = false;
        tr.mask.clear();
    }
}

void Gpu::log_hat_head(int who) const {
    const HatTrack &tr = hat_tracks_[static_cast<std::size_t>(who)];
    if (!tr.found) {
        std::fprintf(stderr, "[hat] %s: no skeleton (%d tris)\n", model_swap::kSwapCharacters[static_cast<std::size_t>(who)].name, tr.tri_count);
        return;
    }
    const model_swap::Ps1BonePose &b = tr.skel.bones[2];
    const float ox = tr.skel.ofx + static_cast<float>(tr.off_x), oy = tr.skel.ofy + static_cast<float>(tr.off_y);
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (const hats::MaskTri &t : tr.mask) {
        for (int k = 0; k < 3; ++k) {
            const float d[3] = {(t.x[k] - ox) * t.z[k] / tr.skel.cam_h - b.tr[0],
                                (t.y[k] - oy) * t.z[k] / tr.skel.cam_h - b.tr[1], t.z[k] - b.tr[2]};
            float p[3];
            for (int c = 0; c < 3; ++c) p[c] = d[0] * b.rt[c] + d[1] * b.rt[3 + c] + d[2] * b.rt[6 + c];
            if (p[1] > -60.0f) continue;  // above the joint only: +Y is down
            for (int c = 0; c < 3; ++c) { lo[c] = std::min(lo[c], p[c]); hi[c] = std::max(hi[c], p[c]); }
        }
    }
    std::fprintf(stderr, "[hat] %s: tris %d head %d z %.0f, head x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n",
                 model_swap::kSwapCharacters[static_cast<std::size_t>(who)].name, tr.tri_count, tr.head_tris(), b.tr[2],
                 lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
}

}  // namespace psx
