// Written by NFG.
#pragma once

// Koudelka [BETA] "Runtime GPU Texture Dumping" host glue: owns the psx::texdump::Dumper, hooks it into
// the GPU, and writes PNGs with the shared PNG codec. Same setting (tex_dump), folder
// (<game>/dumps/textures/{world_3d,ui_2d}/) and file naming as the PS2 dumper.

#include "ps2/png_codec.hpp"
#include "psx/gpu.hpp"
#include "psx/tex_dump.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>

namespace psx_host {

class TexDumpController {
public:
    // Turns dumping on or off. `root` is the dumps/textures folder. Turning it off flushes pending
    // PNG writes and detaches the dumper so the GPU pays nothing per frame.
    void apply(psx::Gpu &gpu, bool on, const std::filesystem::path &root) {
        if (on) {
            if (dumper_ && dumper_->root() == root) {
                gpu.set_tex_dumper(dumper_.get());
                return;
            }
            gpu.set_tex_dumper(nullptr);
            flush_and_count();
            dumper_ = std::make_unique<psx::texdump::Dumper>(
                root, [](const std::filesystem::path &p, std::uint32_t w, std::uint32_t h, const std::uint32_t *rgba) {
                    return ps2::png::encode_rgba(p, w, h, rgba, /*from_ps2_alpha=*/false);
                });
            gpu.set_tex_dumper(dumper_.get());
            return;
        }
        gpu.set_tex_dumper(nullptr);
        flush_and_count();
    }

    bool active() const noexcept { return dumper_ != nullptr; }

    // PNGs written since the engine started (all dumper instances).
    std::size_t written() const {
        return written_before_ + (dumper_ ? static_cast<std::size_t>(dumper_->stats().written) : 0u);
    }

    psx::texdump::Stats stats() const { return dumper_ ? dumper_->stats() : psx::texdump::Stats{}; }

    void wait_idle() {
        if (dumper_) dumper_->wait_idle();
    }

private:
    void flush_and_count() {
        if (!dumper_) return;
        dumper_->wait_idle();
        written_before_ += static_cast<std::size_t>(dumper_->stats().written);
        dumper_.reset();
    }

    std::unique_ptr<psx::texdump::Dumper> dumper_;
    std::size_t written_before_ = 0;
};

}  // namespace psx_host
