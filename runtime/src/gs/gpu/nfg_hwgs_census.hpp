// Written by NFG.
#pragma once

// NFG_HWGS_CENSUS=1: which draws NFG-HWGS hands back to the painter, and why, in more detail than the reason counts of
// report(). Each fallback batch is filed under the check that refused it (the same order classify_setup uses) plus the
// GS state that check looked at: frame and texture format, the ALPHA word, the setup flags, frame base and width.
// The table is printed at the end of the run, largest batch count first. A measuring aid, off unless the variable is set.

#include "nfg_hwgs.hpp"

#include <cstdint>

namespace ps2::gs::gpu::nfg_hwgs::census {

bool enabled() noexcept;

// Called for every batch the classifier sent to the painter. `setup_overlaps` may be null (then `any_overlap` counts
// for every setup). `maxx` is the batch's right edge, for FbWidth.
void record(const Classification &cls,
            const std::uint32_t *setups,
            std::uint32_t setup_count,
            std::uint32_t setup_words,
            const std::uint8_t *setup_overlaps,
            bool any_overlap,
            std::uint32_t fbp,
            std::uint32_t fbw,
            int maxx,
            const std::uint32_t *prims,
            std::uint32_t prim_count) noexcept;

void report();

}  // namespace ps2::gs::gpu::nfg_hwgs::census
