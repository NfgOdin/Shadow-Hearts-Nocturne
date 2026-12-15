// Written by NFG.
#pragma once

#include "nfg_rtx/rtx_device.hpp"

#include <cstdint>
#include <memory>

struct ID3D12GraphicsCommandList4;

namespace nfg::rtx {

struct DxrTriangle {
    float v0[3];
    float v1[3];
    float v2[3];
    float albedo[3];
    float roughness;
    // bit 0: 1 = direct RT shading (synthetic), 0 = PS2 hybrid modulation
    // bits 1..2 (PS2 hybrid): 0 = Default, 1 = Floor, 2 = MatteOrganic, 3 = MetallicSpec
    std::uint32_t flags;
};

struct DxrTraceDesc {
    const DxrTriangle *triangles = nullptr;
    std::uint32_t triangle_count = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t frame_index = 0;
    bool rt_shadows = true;
    bool rt_reflections = true;
    float roughness_bias = 0.0f;
    float aspect = 0.0f;             // frustum aspect matching triangle projection (0 -> render_w/render_h)
    std::uint64_t scene_id = 0;      // non-zero monotonic id; matching last built scene skips BLAS/TLAS rebuild
    std::uint32_t frame_slot = 0;    // 0 or 1 for double-buffered upload heaps
    bool half_res = false;           // trace PS2 hybrid rays at half-res + bilateral upsample
    float light_dir[3] = {0.42f, 0.80f, -0.43f};
    float sky_tint[3] = {0.12f, 0.15f, 0.22f};

    // CPU handles on the caller's shader-visible descriptor heap for t0 (TLAS) and t1 (TriAttribs SRV).
    std::size_t srv_t0_cpu_ptr = 0;
    std::size_t srv_t1_cpu_ptr = 0;
    // GPU base pointer for contiguous SRVs: t0=TLAS, t1=TriAttribs, t2=curr_color, t3=curr_depth.
    std::uint64_t srv_table_gpu_ptr = 0;
    // GPU base pointer for contiguous UAVs: u0=rt_color_hdr, u1=diffuse_albedo, u2=specular_albedo, u3=normal_roughness, u4=spec_hit_dist.
    std::uint64_t uav_table_gpu_ptr = 0;

    // Optional descriptor handles for half-res DXR intermediate textures (used when half_res == true):
    // CPU/GPU base for 3 contiguous UAVs (u0=half_illum, u1=half_norm_rough, u2=half_hit_dist).
    std::size_t half_uav_cpu_ptr = 0;
    std::uint64_t half_uav_gpu_ptr = 0;
    // CPU base for 3 contiguous SRVs (t2=half_illum, t3=half_norm_rough, t4=half_hit_dist);
    // caller places t0=curr_color and t1=curr_depth right before them at half_upsample_srv_gpu_ptr.
    std::size_t half_srv_cpu_ptr = 0;
    std::uint64_t half_upsample_srv_gpu_ptr = 0;
    std::uint32_t desc_stride = 0;
};

// Native DXR 1.1 dynamic BLAS/TLAS builder + SM 6.5 inline RayQuery pass.
// Generates ray-traced soft directional shadows, 1-bounce glossy reflections, and linear HDR +
// G-buffer inputs formatted directly for Streamline DLSS Ray Reconstruction (sl.dlss_d).
class DxrScene {
public:
    static constexpr std::uint32_t kMaxTriangles = 32768u;

    DxrScene();
    ~DxrScene();

    DxrScene(const DxrScene &) = delete;
    DxrScene &operator=(const DxrScene &) = delete;

    bool init(RtxDevice &device);
    void shutdown();
    bool is_initialized() const noexcept;

    std::uint32_t last_triangle_count() const noexcept;

    // Uploads triangles, rebuilds BLAS/TLAS, and dispatches the inline RayQuery compute pass.
    // Caller must keep `srv_uav_heap` bound on `cmd_list` and transition t2/t3 to NON_PIXEL_SHADER_RESOURCE
    // and u0..u4 to UNORDERED_ACCESS before calling.
    bool build_and_trace(ID3D12GraphicsCommandList4 *cmd_list, const DxrTraceDesc &desc);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nfg::rtx
