// Written by NFG.
#pragma once

// Photo Mode free camera for Koudelka ([BETA]).
//
// The frozen frame is saved to memory. Every time the camera moves, the machine is put back to that save, the GTE is
// told to look through the free camera (psx::gte_photo_cam_set), and the game runs until it has shown a frame drawn
// wholly from the new view (two display flips, at most kMaxRedrawFrames). Leaving puts the save back once more, so the
// game goes on exactly as it was frozen. Nothing of this is written to a save state or a memory card.
//
// A save state leaves out some live parts of the machine (the CD drive's replies and sector buffer, the SPU's XA queue
// and filters, the MDEC FIFOs, PGXP's sub-pixel tracking). The drive reads nonstop during play, so those are kept
// here too and put back with it.
//
// What moves: everything the game projects through the GTE (characters, battle arenas, effects placed in 3D).
// What does not: painted 2D backgrounds (field rooms) and 2D HUD. In a field room the characters slide over a fixed
// painting, which is honest to say rather than to hide. Movies are refused.

#include "psx/cdrom.hpp"
#include "psx/gte.hpp"
#include "psx/pgxp.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace psx {
class System;
class Gpu;
class Mdec;
class Spu;
}  // namespace psx

namespace psx_freecam {

inline constexpr int kMaxRedrawFrames = 8;

// An orbit camera in the frozen camera's space (x right, y down, z ahead, the game's camera-space units).
struct Pose {
    double pivot[3] = {0.0, 0.0, 1.0};
    double dist = 1.0;    // camera distance behind the pivot
    double yaw = 0.0;     // radians, turning right is positive
    double pitch = 0.0;   // radians, looking down is positive
};

// The pose that shows exactly what the game's own camera showed: pivot straight ahead at depth d.
Pose home_pose(double depth);
psx::GtePhotoCam to_gte(const Pose &pose);

enum class Refusal { none, movie, snapshot_failed };

class FreeCam {
public:
    FreeCam();
    ~FreeCam();

    bool active() const noexcept { return active_; }
    // Saves the frozen machine and measures the depth at the screen centre with one redraw.
    Refusal begin(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);
    // Redraws from the save with the current pose. Returns how many emulated frames it ran (0 on failure).
    int redraw(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);
    // The same save and redraw through the game's own camera, for a paused picture that should show a changed setting
    // (the hats, while the F1 menu is open). end() puts the game back here too.
    Refusal begin_still(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);
    int redraw_still(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);
    // Puts the save back and turns the free camera off.
    void end(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);

    // Input, all scaled by dt seconds. strafe/forward/rise in -1..1 move the orbit point; yaw/pitch in -1..1 orbit;
    // dolly in -1..1 moves the camera toward (+) or away from (-) the orbit point.
    void move(double strafe, double forward, double rise, double dt);
    void orbit(double yaw, double pitch, double dt);
    void dolly(double amount, double dt);
    void reset() { pose_ = home_; dirty_ = true; }
    void set_pose(const Pose &p) { pose_ = p; dirty_ = true; }
    void touch() { dirty_ = true; }  // redraw with the same pose (the 2D HUD was toggled)

    bool dirty() const noexcept { return dirty_; }
    const Pose &pose() const noexcept { return pose_; }
    const Pose &home() const noexcept { return home_; }
    int probe_samples() const noexcept { return probe_samples_; }

private:
    Refusal take_save(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);
    bool restore(psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);
    int run_until_shown(psx::System &sys, psx::Gpu &gpu);
    void drop_save();

    bool active_ = false;
    bool dirty_ = false;
    int probe_samples_ = 0;
    Pose pose_;
    Pose home_;
    std::vector<std::uint8_t> snapshot_;
    psx::Cdrom::Transient cd_live_;
    psx::pgxp::Saved pgxp_live_;
    std::unique_ptr<psx::Spu> spu_live_;
    std::unique_ptr<psx::Mdec> mdec_live_;
};

// --photo-cam yaw_deg,pitch_deg,dolly,strafe,rise[,end] for a headless run: turns the free camera on at the end of the
// run, moves it, redraws, and prints what happened, so the frame dump that follows shows the free camera view. With a
// sixth field of 1 it leaves the free camera again and runs on, to check the game is put back exactly.
void headless_check(const std::string &arg, psx::System &sys, psx::Gpu &gpu, psx::Mdec &mdec, psx::Spu &spu);

}  // namespace psx_freecam
