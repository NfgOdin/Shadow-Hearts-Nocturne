// Written by NFG.
#include "nfg_hwgs_depth.hpp"

#if defined(PS2_GPU) && !defined(__EMSCRIPTEN__)

#include <cstdio>
#include <cstring>
#include <string>

namespace ps2::gs::gpu::nfg_hwgs::depth {

namespace {

// Where a pixel is read and the linearization match display_depth in gs.wgsl. The depth texture holds z / zmax, so
// 1 - z is that function's z_norm for every Z format. MSAA reads sample 0: an average of two surfaces is neither.
constexpr const char *kShader = R"(
struct Params {
    p0 : vec4<u32>,  // dbx, dby, source width, source height (GS pixels)
    p1 : vec4<u32>,  // scale, halved, output width, output height
    p2 : vec4<u32>,  // first output word, 0, texture width, texture height
};
@group(0) @binding(0) var<uniform> pr : Params;
@group(0) @binding(1) var<storage, read_write> depth_out : array<f32>;
@group(0) @binding(2) var depth_tex : DEPTH_TYPE;

@compute @workgroup_size(8, 8)
fn scene_depth(@builtin(global_invocation_id) gid : vec3<u32>) {
    let dw = pr.p1.z;
    let dh = pr.p1.w;
    if (gid.x >= dw || gid.y >= dh) {
        return;
    }
    let scale = max(pr.p1.x, 1u);
    let sx = (gid.x * pr.p0.z * scale) / max(dw, 1u);
    let sy = (gid.y * pr.p0.w * scale) / max(dh, 1u);
    let tx = pr.p0.x * scale + sx;
    let ty = pr.p0.y * scale + select(sy, sy / 2u, pr.p1.y != 0u);
    var z = 0.0;
    if (tx < pr.p2.z && ty < pr.p2.w) {
        z = textureLoad(depth_tex, vec2<i32>(i32(tx), i32(ty)), 0);
    }
    let z_norm = 1.0 - clamp(z, 0.0, 1.0);
    depth_out[pr.p2.x + gid.y * dw + gid.x] = clamp((0.08 * z_norm) / ((1.0 - z_norm) + 0.08 * z_norm), 0.0, 1.0);
}
)";

struct State {
    WGPUDevice device = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUComputePipeline pipeline = nullptr;
    bool tried = false;
} g;

WGPUStringView sv(const char *s) noexcept { return WGPUStringView{s, std::strlen(s)}; }

}  // namespace

bool ready(WGPUDevice device, std::uint32_t msaa) {
    if (g.tried) return g.pipeline != nullptr;
    g.tried = true;
    g.device = device;

    std::string text = kShader;
    const std::string key = "DEPTH_TYPE";
    text.replace(text.find(key), key.size(), msaa > 1u ? "texture_depth_multisampled_2d" : "texture_depth_2d");
    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = WGPUStringView{text.data(), text.size()};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &src.chain;
    md.label = sv("nfg_hwgs_scene_depth");
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(device, &md);

    WGPUBindGroupLayoutEntry e[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for (std::uint32_t i = 0; i < 3; ++i) {
        e[i].binding = i;
        e[i].visibility = WGPUShaderStage_Compute;
    }
    e[0].buffer.type = WGPUBufferBindingType_Uniform;
    e[1].buffer.type = WGPUBufferBindingType_Storage;
    e[2].texture.sampleType = WGPUTextureSampleType_Depth;
    e[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    e[2].texture.multisampled = msaa > 1u;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 3;
    ld.entries = e;
    g.layout = wgpuDeviceCreateBindGroupLayout(device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g.layout;
    WGPUPipelineLayout pl = g.layout ? wgpuDeviceCreatePipelineLayout(device, &pld) : nullptr;
    if (module && pl) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = pl;
        cd.compute.module = module;
        cd.compute.entryPoint = sv("scene_depth");
        g.pipeline = wgpuDeviceCreateComputePipeline(device, &cd);
    }
    if (pl) wgpuPipelineLayoutRelease(pl);
    if (module) wgpuShaderModuleRelease(module);
    if (!g.pipeline) std::fprintf(stderr, "[nfg-hwgs] could not make the scene depth pass; SSAO and SSGI stay off with the Hardware GS\n");
    return g.pipeline != nullptr;
}

void encode(WGPUComputePassEncoder pass, WGPUTextureView depth, WGPUBuffer params, std::uint32_t params_offset,
            std::uint32_t params_size, WGPUBuffer out, std::uint32_t out_w, std::uint32_t out_h) {
    if (!pass || !depth || !params || !out || !g.pipeline) return;
    WGPUBindGroupEntry e[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    for (std::uint32_t i = 0; i < 3; ++i) e[i].binding = i;
    e[0].buffer = params;
    e[0].offset = params_offset;
    e[0].size = params_size;
    e[1].buffer = out;
    e[1].size = WGPU_WHOLE_SIZE;
    e[2].textureView = depth;
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g.layout;
    d.entryCount = 3;
    d.entries = e;
    // Made for this one pass (at most one a picture): the depth textures and the parameter buffer come and go, and a
    // kept group would have to follow both.
    WGPUBindGroup group = wgpuDeviceCreateBindGroup(g.device, &d);
    if (!group) return;
    wgpuComputePassEncoderSetPipeline(pass, g.pipeline);
    wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass, (out_w + 7u) / 8u, (out_h + 7u) / 8u, 1u);
    wgpuBindGroupRelease(group);
}

void shutdown() {
    if (g.pipeline) wgpuComputePipelineRelease(g.pipeline);
    if (g.layout) wgpuBindGroupLayoutRelease(g.layout);
    g = {};
}

}  // namespace ps2::gs::gpu::nfg_hwgs::depth

#endif
