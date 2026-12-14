#include "nocturne_rtx/rtx_device.hpp"
#include "nocturne_rtx/streamline_host.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

constexpr const char *kDxrProbeShader = R"HLSL(
RaytracingAccelerationStructure g_scene : register(t0);
RWTexture2D<float4> g_out : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    RayDesc ray;
    ray.Origin = float3(0.0, 0.0, 0.0);
    ray.Direction = normalize(float3(float(dtid.x) * 0.001, float(dtid.y) * 0.001, 1.0));
    ray.TMin = 0.001;
    ray.TMax = 1000.0;

    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(g_scene, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();

    float hit = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? 1.0 : 0.0;
    g_out[dtid.xy] = float4(hit, hit, hit, 1.0);
}
)HLSL";

}  // namespace

int main(int argc, char **argv) {
    std::string sl_dir;
    std::string dxc_dir;
    bool sl_log = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sl-dir" && i + 1 < argc) sl_dir = argv[++i];
        else if (a == "--dxc-dir" && i + 1 < argc) dxc_dir = argv[++i];
        else if (a == "--sl-log") sl_log = true;
    }

    std::printf("=== Nocturne RTX Hardware & SDK Probe ===\n");

    nocturne::rtx::StreamlineHost sl;
    const bool sl_ok = sl.init(sl_dir, sl_log);
    std::printf("[Streamline] init: %s", sl_ok ? "OK" : "NOT LOADED");
    if (!sl.status().interposer_path.empty()) {
        std::printf(" (%s)", sl.status().interposer_path.c_str());
    }
    if (!sl_ok && !sl.status().last_error.empty()) {
        std::printf(" — %s", sl.status().last_error.c_str());
    }
    std::printf("\n");

    nocturne::rtx::RtxDevice dev;
    if (!dev.init(false, dxc_dir)) {
        std::fprintf(stderr, "[RtxDevice] FAILED: %s\n", dev.capabilities().last_error.c_str());
        return 1;
    }

    const auto &caps = dev.capabilities();
    std::printf("[D3D12] Adapter:       %s (Vendor 0x%04X, Device 0x%04X)\n",
                caps.adapter_name.c_str(), caps.vendor_id, caps.device_id);
    std::printf("[D3D12] NVIDIA RTX:    %s\n", caps.is_rtx ? "YES" : "NO");
    std::printf("[D3D12] DXR Tier:      %s\n",
                caps.dxr_tier == 11 ? "1.1 (Inline RayQuery + TraceRay)"
                : caps.dxr_tier == 10 ? "1.0 (TraceRay)"
                                      : "None");
    std::printf("[D3D12] VRAM:          %llu MiB dedicated | %llu MiB budget | %llu MiB used\n",
                static_cast<unsigned long long>(caps.dedicated_vram_mb),
                static_cast<unsigned long long>(caps.vram_budget_mb),
                static_cast<unsigned long long>(caps.vram_usage_mb));
    std::printf("[DXC]   Compiler:      %s\n", caps.dxc_available ? "LOADED (SM 6.5+)" : "MISSING");

    if (!caps.dxc_available) {
        std::fprintf(stderr, "[DXC] FAILED: dxcompiler.dll not found\n");
        return 2;
    }

    auto compiled = dev.compile_hlsl(kDxrProbeShader, "main", "cs_6_5", "dxr_probe.hlsl");
    if (!compiled.ok) {
        std::fprintf(stderr, "[DXC] RayQuery cs_6_5 compile FAILED:\n%s\n", compiled.errors.c_str());
        return 3;
    }
    std::printf("[DXC]   RayQuery 6.5:  OK (%zu bytes DXIL)\n", compiled.dxil.size());

#ifdef _WIN32
    if (sl_ok && dev.dxgi_adapter() && dev.d3d12_device()) {
        DXGI_ADAPTER_DESC3 desc = {};
        if (SUCCEEDED(dev.dxgi_adapter()->GetDesc3(&desc))) {
            sl.bind_d3d12_device(dev.d3d12_device(),
                                 desc.AdapterLuid.LowPart,
                                 desc.AdapterLuid.HighPart);
            const auto st = sl.status();
            std::printf("[Streamline] DLSS SR (Super Res / DLAA): %s\n", st.dlss_sr ? "SUPPORTED" : "UNSUPPORTED");
            std::printf("[Streamline] DLSS RR (Ray Reconstruct):  %s\n", st.dlss_rr ? "SUPPORTED" : "UNSUPPORTED");
            std::printf("[Streamline] DLSS-G  (Frame Gen RTX40+): %s\n", st.dlss_g ? "SUPPORTED" : "UNSUPPORTED (requires RTX 40+)");
            std::printf("[Streamline] NVIDIA Reflex Low Latency:  %s\n", st.reflex ? "SUPPORTED" : "UNSUPPORTED");
            std::printf("[Streamline] NVIDIA Image Scaling (NIS): %s\n", st.nis ? "SUPPORTED" : "UNSUPPORTED");
        }
    }
#endif

    dev.wait_idle();
    sl.shutdown();
    dev.shutdown();
    std::printf("=== Probe PASSED ===\n");
    return 0;
}
