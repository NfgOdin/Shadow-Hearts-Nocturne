// Written by NFG.
#pragma once

#include "psx/gpu_hw.hpp"

#include <algorithm>
#include <cmath>

namespace psx::seam_fill {

// [BETA] Upscaled seam fill for small opaque 3D polygons.
// Koudelka's character meshes have half-pixel holes between triangles (measured 2026-12-05 on her face: no triangle
// covers the whole-pixel corners (113,128), (114,128), (114,129)). The PS1 tests whole-pixel sample points, and a
// hole that small contains none, so it never shows at native resolution (psx-spx "GPU Render Polygon Commands").
// Rendering at 2x and up samples inside the hole and the background shows through. Growing each small triangle's
// edges outward by `grow` native pixels closes holes up to ~2x that width (less near sharp corners, where the miter
// clamp holds the corner back). Attributes (UV, colour, depth) are extrapolated with the original triangle's
// barycentrics so the texture mapping does not shift.

inline constexpr int kMaxSpan = 6;           // native pixels; same group that keeps whole-pixel PGXP corners
inline constexpr float kMiterLimit = 1.5f;   // a corner moves at most this many times `grow`
inline constexpr float kGrow = 0.35f;        // native pixels. Measured 2026-12-05: closes the straight-on face gap fully and
                                             // leaves ~4 px of the sideways one at 4x; 0.5 closes both but smears faces.

// With PGXP on, every corner keeps its precise position (pgxp::snap_polygon), so seams that whole-pixel rounding used to
// line up need a little more cover, on bigger polygons too. Measured 2026-12-11 on five saves: 0.35 left more gaps than
// whole-pixel corners did in two of them; 0.5 leaves fewer in four and about the same in one, outline size unchanged.
inline constexpr int kMaxSpanPrecise = 12;
inline constexpr float kGrowPrecise = 0.5f;

inline void expand(HwVertex &a, HwVertex &b, HwVertex &c, float grow, float miter_limit = kMiterLimit) noexcept {
    HwVertex *v[3] = {&a, &b, &c};
    const float px[3] = {a.x, b.x, c.x};
    const float py[3] = {a.y, b.y, c.y};
    const float area = (px[1] - px[0]) * (py[2] - py[0]) - (py[1] - py[0]) * (px[2] - px[0]);
    if (!(std::fabs(area) > 1e-3f) || !(grow > 0.0f)) return;
    const float cx = (px[0] + px[1] + px[2]) / 3.0f;
    const float cy = (py[0] + py[1] + py[2]) / 3.0f;

    // Outward unit normal and offset line constant for edge i (vertex i -> vertex i+1).
    float nx[3], ny[3], nc[3];
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        float ex = px[j] - px[i], ey = py[j] - py[i];
        const float len = std::sqrt(ex * ex + ey * ey);
        if (!(len > 1e-4f)) return;
        float ux = ey / len, uy = -ex / len;
        if (ux * (cx - px[i]) + uy * (cy - py[i]) > 0.0f) { ux = -ux; uy = -uy; }
        nx[i] = ux; ny[i] = uy;
        nc[i] = ux * px[i] + uy * py[i] + grow;
    }

    float qx[3], qy[3];
    for (int k = 0; k < 3; ++k) {
        const int ea = (k + 2) % 3;  // edge ending at k
        const int eb = k;            // edge starting at k
        const float det = nx[ea] * ny[eb] - ny[ea] * nx[eb];
        float dx, dy;
        if (std::fabs(det) < 1e-4f) {
            dx = nx[eb] * grow; dy = ny[eb] * grow;
        } else {
            const float ix = (nc[ea] * ny[eb] - ny[ea] * nc[eb]) / det;
            const float iy = (nx[ea] * nc[eb] - nc[ea] * nx[eb]) / det;
            dx = ix - px[k]; dy = iy - py[k];
        }
        const float dl = std::sqrt(dx * dx + dy * dy);
        const float lim = miter_limit * grow;
        if (dl > lim) { dx *= lim / dl; dy *= lim / dl; }
        qx[k] = px[k] + dx; qy[k] = py[k] + dy;
    }

    const HwVertex o0 = a, o1 = b, o2 = c;
    const float inv = 1.0f / area;
    for (int k = 0; k < 3; ++k) {
        const float x = qx[k], y = qy[k];
        const float b0 = ((px[1] - x) * (py[2] - y) - (py[1] - y) * (px[2] - x)) * inv;
        const float b1 = ((px[2] - x) * (py[0] - y) - (py[2] - y) * (px[0] - x)) * inv;
        const float b2 = 1.0f - b0 - b1;
        HwVertex &d = *v[k];
        d.x = x; d.y = y;
        d.u = b0 * o0.u + b1 * o1.u + b2 * o2.u;
        d.v = b0 * o0.v + b1 * o1.v + b2 * o2.v;
        d.r = std::clamp(b0 * o0.r + b1 * o1.r + b2 * o2.r, 0.0f, 1.0f);
        d.g = std::clamp(b0 * o0.g + b1 * o1.g + b2 * o2.g, 0.0f, 1.0f);
        d.b = std::clamp(b0 * o0.b + b1 * o1.b + b2 * o2.b, 0.0f, 1.0f);
        d.z = std::max(1.0f, b0 * o0.z + b1 * o1.z + b2 * o2.z);
    }
}

}  // namespace psx::seam_fill
