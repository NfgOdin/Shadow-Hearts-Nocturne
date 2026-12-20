// Written by NFG.
#include "psx_photo_freecam.hpp"

#include "psx/gpu.hpp"
#include "psx/mdec.hpp"
#include "psx/spu.hpp"
#include "psx/state.hpp"
#include "psx/system.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace psx_freecam {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kPitchLimit = 1.45;  // about 83 degrees, short of straight up or down

}  // namespace

Pose home_pose(double depth) {
    Pose p;
    const double d = std::max(depth, 16.0);
    p.pivot[0] = 0.0;
    p.pivot[1] = 0.0;
    p.pivot[2] = d;
    p.dist = d;
    return p;
}

psx::GtePhotoCam to_gte(const Pose &pose) {
    const double cy = std::cos(pose.yaw), sy = std::sin(pose.yaw);
    const double cp = std::cos(pose.pitch), sp = std::sin(pose.pitch);
    // Look direction, right and down axes (y points down, as in the PS1 camera space).
    const double fwd[3] = {sy * cp, sp, cy * cp};
    const double right[3] = {cy, 0.0, -sy};
    const double down[3] = {fwd[1] * right[2] - fwd[2] * right[1],
                            fwd[2] * right[0] - fwd[0] * right[2],
                            fwd[0] * right[1] - fwd[1] * right[0]};
    psx::GtePhotoCam cam;
    for (int i = 0; i < 3; ++i) {
        cam.rot[0][i] = right[i];
        cam.rot[1][i] = down[i];
        cam.rot[2][i] = fwd[i];
        cam.pos[i] = pose.pivot[i] - pose.dist * fwd[i];
    }
    return cam;
}

FreeCam::FreeCam() = default;
FreeCam::~FreeCam() = default;

Refusal FreeCam::take_save(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    // A movie is MDEC pictures, not 3D: nothing for the camera to move, and its FIFOs are mid stream.
    if (gpu.is_24bit || sys.cdrom.active_str_stream().active) return Refusal::movie;
    snapshot_.clear();
    if (!psx::save_state_to_memory(snapshot_, sys, gpu, mdec, spu) || snapshot_.empty()) {
        drop_save();
        return Refusal::snapshot_failed;
    }
    sys.cdrom.save_transient(cd_live_);
    psx::pgxp::save(pgxp_live_);
    spu_live_ = std::make_unique<psx::Spu>(spu);
    mdec_live_ = std::make_unique<psx::Mdec>(mdec);
    return Refusal::none;
}

Refusal FreeCam::begin_still(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    if (active_) return Refusal::none;
    const Refusal r = take_save(sys, gpu, mdec, spu);
    active_ = r == Refusal::none;
    return r;
}

int FreeCam::redraw_still(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    if (!active_ || !restore(sys, gpu, mdec, spu)) return 0;
    sys.hw.pads[0].buttons = 0xFFFFu;  // what the player holds is for the menu
    return run_until_shown(sys, gpu);
}

Refusal FreeCam::begin(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    if (active_) return Refusal::none;
    if (const Refusal r = take_save(sys, gpu, mdec, spu); r != Refusal::none) return r;

    // One redraw through the unchanged camera measures how deep the middle of the picture is; that is the orbit point.
    const psx::GtePhotoCam identity{};
    psx::gte_photo_cam_set(&identity);
    psx::gte_photo_probe_begin(48, 36);
    run_until_shown(sys, gpu);
    double depth = 0.0;
    probe_samples_ = psx::gte_photo_probe_end(depth);
    psx::gte_photo_cam_set(nullptr);
    if (probe_samples_ < 8) depth = static_cast<double>(std::max<std::uint16_t>(sys.gte.h, 64)) * 2.0;
    home_ = home_pose(depth);
    pose_ = home_;
    if (!restore(sys, gpu, mdec, spu)) {
        drop_save();
        return Refusal::snapshot_failed;
    }
    active_ = true;
    dirty_ = true;
    std::fprintf(stderr, "[photo] free camera on: orbit depth %.0f from %d samples\n", home_.dist, probe_samples_);
    return Refusal::none;
}

bool FreeCam::restore(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    if (snapshot_.empty() || !spu_live_ || !mdec_live_) return false;
    if (!psx::load_state_from_memory(snapshot_.data(), snapshot_.size(), sys, gpu, mdec, spu)) return false;
    sys.cdrom.restore_transient(cd_live_);
    psx::pgxp::restore(pgxp_live_);
    spu = *spu_live_;
    mdec = *mdec_live_;
    return true;
}

void FreeCam::drop_save() {
    snapshot_.clear();
    snapshot_.shrink_to_fit();
    cd_live_ = {};
    pgxp_live_.ram.clear();
    pgxp_live_.ram.shrink_to_fit();
    spu_live_.reset();
    mdec_live_.reset();
}

int FreeCam::run_until_shown(psx::System &sys, psx::Gpu &gpu) {
    // A frame drawn wholly through the free camera is on screen after the second display flip (the first one may show
    // a buffer the game started before the save). A game that never flips gets kMaxRedrawFrames.
    int flips = 0;
    int frames = 0;
    int last_x = gpu.disp_vram_x, last_y = gpu.disp_vram_y;
    while (frames < kMaxRedrawFrames && flips < 2 && !sys.cpu.halted) {
        sys.run_frame();
        ++frames;
        if (gpu.disp_vram_x != last_x || gpu.disp_vram_y != last_y) {
            ++flips;
            last_x = gpu.disp_vram_x;
            last_y = gpu.disp_vram_y;
        }
    }
    return frames;
}

int FreeCam::redraw(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    dirty_ = false;
    if (!active_ || !restore(sys, gpu, mdec, spu)) return 0;
    const psx::GtePhotoCam cam = to_gte(pose_);
    psx::gte_photo_cam_set(&cam);
    const int frames = run_until_shown(sys, gpu);
    psx::gte_photo_cam_set(nullptr);
    return frames;
}

void FreeCam::end(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    psx::gte_photo_cam_set(nullptr);
    if (!active_) return;
    if (!restore(sys, gpu, mdec, spu)) std::fprintf(stderr, "[photo] free camera: could not put the frozen frame back\n");
    active_ = false;
    dirty_ = false;
    drop_save();
    std::fprintf(stderr, "[photo] free camera off\n");
}

void FreeCam::move(double strafe, double forward, double rise, double dt) {
    if (strafe == 0.0 && forward == 0.0 && rise == 0.0) return;
    const double speed = std::max(pose_.dist, home_.dist * 0.25) * 0.9 * dt;
    const double cy = std::cos(pose_.yaw), sy = std::sin(pose_.yaw);
    pose_.pivot[0] += (cy * strafe + sy * forward) * speed;
    pose_.pivot[2] += (-sy * strafe + cy * forward) * speed;
    pose_.pivot[1] -= rise * speed;  // y points down
    dirty_ = true;
}

void FreeCam::orbit(double yaw, double pitch, double dt) {
    if (yaw == 0.0 && pitch == 0.0) return;
    pose_.yaw = std::remainder(pose_.yaw + yaw * 1.6 * dt, 2.0 * kPi);
    pose_.pitch = std::clamp(pose_.pitch + pitch * 1.2 * dt, -kPitchLimit, kPitchLimit);
    dirty_ = true;
}

void FreeCam::dolly(double amount, double dt) {
    if (amount == 0.0) return;
    pose_.dist = std::clamp(pose_.dist * std::exp(-amount * 1.4 * dt), home_.dist * 0.03, home_.dist * 4.0);
    dirty_ = true;
}

void headless_check(const std::string &arg, psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu) {
    double v[6] = {0, 0, 0, 0, 0, 0};
    std::sscanf(arg.c_str(), "%lf,%lf,%lf,%lf,%lf,%lf", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
    const char *busy = sys.cdrom.busy_reason();
    std::printf("[photo-cam] frame=%llu cd=%s gte_h=%u\n", static_cast<unsigned long long>(sys.frame_count),
                busy ? busy : "idle", sys.gte.h);
    static FreeCam cam;  // kept on: the frame dump after this shows the free camera view
    using Clock = std::chrono::steady_clock;
    auto t0 = Clock::now();
    const Refusal r = cam.begin(sys, gpu, mdec, spu);
    const double begin_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (r != Refusal::none) {
        std::printf("[photo-cam] refused: %s\n", r == Refusal::movie ? "movie" : "snapshot failed");
        return;
    }
    Pose p = cam.home();
    p.yaw = v[0] * kPi / 180.0;
    p.pitch = v[1] * kPi / 180.0;
    if (v[2] != 0.0) p.dist = std::clamp(p.dist * std::exp(-v[2]), cam.home().dist * 0.03, cam.home().dist * 4.0);
    p.pivot[0] += v[3] * cam.home().dist;
    p.pivot[1] -= v[4] * cam.home().dist;
    cam.set_pose(p);
    // Redraw twice: the second must give the very same picture (the save is put back each time).
    std::uint64_t hashes[2] = {0, 0};
    double redraw_ms = 0.0;
    int frames = 0;
    for (int pass = 0; pass < 2; ++pass) {
        cam.touch();
        t0 = Clock::now();
        frames = cam.redraw(sys, gpu, mdec, spu);
        redraw_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        std::vector<std::uint32_t> rgba;
        int w = 0, h = 0;
        gpu.present_rgba8888(rgba, w, h);
        std::uint64_t hh = 14695981039346656037ull;
        for (const std::uint32_t px : rgba) hh = (hh ^ px) * 1099511628211ull;
        hashes[pass] = hh;
    }
    std::printf("[photo-cam] on: depth=%.1f samples=%d begin=%.2fms redraw=%.2fms frames=%d repeat_same=%d "
                "pose(yaw=%.1f pitch=%.1f dist=%.1f pivot=%.1f,%.1f,%.1f)\n",
                cam.home().dist, cam.probe_samples(), begin_ms, redraw_ms, frames, hashes[0] == hashes[1] ? 1 : 0,
                v[0], v[1], p.dist, p.pivot[0], p.pivot[1], p.pivot[2]);
    if (v[5] != 0.0) {
        cam.end(sys, gpu, mdec, spu);
        std::printf("[photo-cam] ended at frame %llu\n", static_cast<unsigned long long>(sys.frame_count));
    }
}

}  // namespace psx_freecam
