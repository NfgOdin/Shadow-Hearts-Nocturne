// Written by NFG.
#pragma once

#include "nfg_rtx/rtx_config.hpp"

#include <cstdint>
#include <memory>
#include <string>

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
struct IDXGIFactory;
struct IDXGISwapChain;

namespace nfg::rtx {

struct StreamlineFeatureStatus {
    bool sdk_initialized = false;
    bool dlss_sr = false;
    bool dlss_rr = false;
    bool dlss_g = false;
    bool reflex = false;
    bool nis = false;
    std::string interposer_path;
    std::string last_error;
};

enum class PclMarkerKind : int {
    SimEnd = 0,
    RenderSubmitStart = 1,
    RenderSubmitEnd = 2,
    PresentStart = 3,
    PresentEnd = 4,
};

struct DlssEvalDesc {
    ID3D12Resource *color_in = nullptr;
    std::uint32_t color_in_state = 0;
    std::uint32_t color_in_format = 0;
    ID3D12Resource *color_out = nullptr;
    std::uint32_t color_out_state = 0;
    std::uint32_t color_out_format = 0;
    ID3D12Resource *depth = nullptr;
    std::uint32_t depth_state = 0;
    std::uint32_t depth_format = 0;
    ID3D12Resource *mvec = nullptr;
    std::uint32_t mvec_state = 0;
    std::uint32_t mvec_format = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t output_w = 0;
    std::uint32_t output_h = 0;
    float jitter_x = 0.0f;
    float jitter_y = 0.0f;
    bool depth_inverted = false;
    bool reset = false;
};

struct DlssRrEvalDesc {
    ID3D12Resource *color_in = nullptr;
    std::uint32_t color_in_state = 0;
    std::uint32_t color_in_format = 0;
    ID3D12Resource *color_out = nullptr;
    std::uint32_t color_out_state = 0;
    std::uint32_t color_out_format = 0;
    ID3D12Resource *depth = nullptr;
    std::uint32_t depth_state = 0;
    std::uint32_t depth_format = 0;
    ID3D12Resource *mvec = nullptr;
    std::uint32_t mvec_state = 0;
    std::uint32_t mvec_format = 0;
    ID3D12Resource *diffuse_albedo = nullptr;
    std::uint32_t diffuse_albedo_state = 0;
    std::uint32_t diffuse_albedo_format = 0;
    ID3D12Resource *specular_albedo = nullptr;
    std::uint32_t specular_albedo_state = 0;
    std::uint32_t specular_albedo_format = 0;
    ID3D12Resource *normal_roughness = nullptr;
    std::uint32_t normal_roughness_state = 0;
    std::uint32_t normal_roughness_format = 0;
    ID3D12Resource *specular_hit_distance = nullptr;
    std::uint32_t specular_hit_distance_state = 0;
    std::uint32_t specular_hit_distance_format = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t output_w = 0;
    std::uint32_t output_h = 0;
    float jitter_x = 0.0f;
    float jitter_y = 0.0f;
    bool depth_inverted = false;
    bool reset = false;
};

struct NisEvalDesc {
    ID3D12Resource *color_in = nullptr;
    std::uint32_t color_in_state = 0;
    std::uint32_t color_in_format = 0;
    ID3D12Resource *color_out = nullptr;
    std::uint32_t color_out_state = 0;
    std::uint32_t color_out_format = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct DlssGOptionsDesc {
    bool enabled = false;
    bool retain_resources_when_off = false;
    std::uint32_t num_frames_to_generate = 1;
    std::uint32_t num_backbuffers = 3;
    std::uint32_t mvec_depth_w = 0;
    std::uint32_t mvec_depth_h = 0;
    std::uint32_t color_w = 0;
    std::uint32_t color_h = 0;
    std::uint32_t color_format = 0;
    std::uint32_t mvec_format = 0;
    std::uint32_t depth_format = 0;
    std::uint32_t hudless_format = 0;
};

struct DlssGStateInfo {
    bool ok = false;
    std::uint32_t status_flags = 0;
    std::uint32_t num_frames_presented = 1;
    std::uint32_t max_frames_to_generate = 0;
    std::uint32_t min_dim = 0;
    bool vsync_supported = false;
    bool dynamic_mfg_supported = false;
};

struct DlssGTagDesc {
    ID3D12Resource *depth = nullptr;
    std::uint32_t depth_state = 0;
    std::uint32_t depth_format = 0;
    ID3D12Resource *mvec = nullptr;
    std::uint32_t mvec_state = 0;
    std::uint32_t mvec_format = 0;
    ID3D12Resource *hudless = nullptr;
    std::uint32_t hudless_state = 0;
    std::uint32_t hudless_format = 0;
    std::uint32_t render_w = 0;
    std::uint32_t render_h = 0;
    std::uint32_t window_w = 0;
    std::uint32_t window_h = 0;
    std::uint32_t vp_x = 0;
    std::uint32_t vp_y = 0;
    std::uint32_t vp_w = 0;
    std::uint32_t vp_h = 0;
};

// Dynamic runtime host for NVIDIA Streamline SDK (sl.interposer.dll).
// Loads sl.interposer.dll via LoadLibraryW so builds remain 100% link-compatible with
// llvm-mingw and gracefully degrade when Streamline DLLs or NVIDIA GPUs are absent.
class StreamlineHost {
public:
    StreamlineHost();
    ~StreamlineHost();

    StreamlineHost(const StreamlineHost &) = delete;
    StreamlineHost &operator=(const StreamlineHost &) = delete;

    // Must be called BEFORE creating IDXGIFactory / ID3D12Device when using full interposer mode,
    // or before calling bind_d3d12_device() for explicit device registration.
    bool init(const std::string &sdk_bin_dir = {}, bool enable_log = false);
    void shutdown();

    // Register an existing D3D12 device with Streamline and query supported features on the adapter.
    bool bind_d3d12_device(ID3D12Device *device, std::uint32_t adapter_luid_low, std::int32_t adapter_luid_high);

    // Upgrade a native COM pointer (IDXGIFactory / IDXGISwapChain) to its Streamline proxy.
    bool upgrade_interface(void **base_interface);
    bool get_native_interface(void *proxy_interface, void **base_interface);

    // Query Streamline feature support (DLSS SR, DLSS RR, DLSS-G, Reflex, NIS) for the given adapter LUID.
    StreamlineFeatureStatus query_features(std::uint32_t adapter_luid_low, std::int32_t adapter_luid_high);

    // DLSS / DLSS-RR / NIS / Reflex configuration & evaluation helpers.
    DlssRenderSize query_dlss_optimal_size(DlssMode mode, std::uint32_t output_w, std::uint32_t output_h) const;
    DlssRenderSize query_dlss_rr_optimal_size(DlssMode mode, std::uint32_t output_w, std::uint32_t output_h) const;
    bool set_dlss_options(std::uint32_t viewport_id, DlssMode mode, std::uint32_t output_w, std::uint32_t output_h, bool hdr = false);
    bool set_dlss_rr_options(std::uint32_t viewport_id, DlssMode mode, std::uint32_t output_w, std::uint32_t output_h);
    bool set_nis_sharpen_options(std::uint32_t viewport_id, bool enabled, float sharpness, bool hdr = false);
    bool set_reflex_options(ReflexMode mode, std::uint32_t frame_limit_us = 0);

    // Per-frame token, Reflex sleep, PCL latency markers, and feature evaluation.
    bool begin_frame(std::uint32_t frame_index, void **out_frame_token);
    void mark_pcl(PclMarkerKind kind, void *frame_token);
    bool set_common_constants(void *frame_token,
                              std::uint32_t viewport_id,
                              std::uint32_t render_w,
                              std::uint32_t render_h,
                              bool reset,
                              bool depth_inverted = false);
    bool set_dlss_g_options(std::uint32_t viewport_id, const DlssGOptionsDesc &desc);
    bool query_dlss_g_state(std::uint32_t viewport_id, DlssGStateInfo &out) const;
    bool tag_dlss_g_frame(ID3D12GraphicsCommandList *cmd_list,
                          void *frame_token,
                          std::uint32_t viewport_id,
                          const DlssGTagDesc &desc);
    void clear_dlss_g_tags(ID3D12GraphicsCommandList *cmd_list,
                           void *frame_token,
                           std::uint32_t viewport_id);
    bool evaluate_dlss(ID3D12GraphicsCommandList *cmd_list,
                       void *frame_token,
                       std::uint32_t viewport_id,
                       const DlssEvalDesc &desc);
    bool evaluate_dlss_rr(ID3D12GraphicsCommandList *cmd_list,
                          void *frame_token,
                          std::uint32_t viewport_id,
                          const DlssRrEvalDesc &desc);
    bool evaluate_nis_sharpen(ID3D12GraphicsCommandList *cmd_list,
                              void *frame_token,
                              std::uint32_t viewport_id,
                              const NisEvalDesc &desc);
    void free_viewport_resources(std::uint32_t viewport_id);

    const StreamlineFeatureStatus &status() const noexcept;
    bool is_initialized() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nfg::rtx
