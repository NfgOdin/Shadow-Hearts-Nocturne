// Written by NFG.
#pragma once

#include "nfg_rtx/rtx_config.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct IDXGIFactory6;
struct IDXGIAdapter4;
struct ID3D12Device5;
struct ID3D12CommandQueue;
struct ID3D12CommandAllocator;
struct ID3D12GraphicsCommandList4;

namespace nfg::rtx {

struct ShaderCompileResult {
    bool ok = false;
    std::vector<std::uint8_t> dxil;
    std::string errors;
};

// Native D3D12 + DXR 1.1 + DXC SM 6.5 device wrapper for the NVIDIA-only RTX pipeline.
// All Win32 / COM internals live in Impl so public headers stay lightweight and warning-free.
class RtxDevice {
public:
    RtxDevice();
    ~RtxDevice();

    RtxDevice(const RtxDevice &) = delete;
    RtxDevice &operator=(const RtxDevice &) = delete;

    // Initialize D3D12 device (preferring NVIDIA adapter 0x10DE), DXR 1.1 capability query,
    // command queues, and dynamic DXC (third_party/dxc/dxcompiler.dll) shader compiler.
    // If `dxc_search_dir` is non-empty, searches there first for dxcompiler.dll / dxil.dll.
    bool init(bool enable_debug_layer = false, const std::string &dxc_search_dir = {});
    void shutdown();

    bool is_initialized() const noexcept;
    const RtxCapabilities &capabilities() const noexcept;

    // Refresh live DXGI VRAM usage & budget metrics (critical on 4 GB cards like RTX 2050).
    void refresh_vram_stats();

    // Compile an HLSL shader string to DXIL bytecode using DXC (e.g. target = "cs_6_5" or "lib_6_5").
    ShaderCompileResult compile_hlsl(const std::string &source,
                                     const std::string &entry_point,
                                     const std::string &target_profile,
                                     const std::string &source_name = "shader.hlsl") const;

    // Wait for all GPU work on the direct queue to complete.
    void wait_idle();

    // Raw native D3D12 handles for Streamline, DXR scene builder, NRD, and RTXDI.
    IDXGIFactory6 *dxgi_factory() const noexcept;
    IDXGIAdapter4 *dxgi_adapter() const noexcept;
    ID3D12Device5 *d3d12_device() const noexcept;
    ID3D12CommandQueue *direct_queue() const noexcept;
    ID3D12CommandQueue *compute_queue() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nfg::rtx
