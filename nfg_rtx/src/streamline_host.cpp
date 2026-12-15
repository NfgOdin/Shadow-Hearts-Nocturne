// Written by NFG.
#include "nfg_rtx/streamline_host.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#endif

#if defined(_WIN32) && defined(NFG_HAS_STREAMLINE_HEADERS)
#include <sl.h>
#include <sl_dlss.h>
#include <sl_dlss_d.h>
#include <sl_dlss_g.h>
#include <sl_nis.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#endif

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace nfg::rtx {

#if defined(_WIN32) && defined(NFG_HAS_STREAMLINE_HEADERS)
namespace {

void sl_log_callback(sl::LogType type, const char *msg) {
    if (!msg) return;
    const char *tag = (type == sl::LogType::eError) ? "ERR"
                    : (type == sl::LogType::eWarn)  ? "WRN"
                                                    : "INF";
    std::fprintf(stderr, "[SL/%s] %s", tag, msg);
}

std::string wide_to_utf8(const std::wstring &w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<std::size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), len, nullptr, nullptr);
    return out;
}

sl::float4x4 identity_4x4() {
    sl::float4x4 m{};
    m.row[0] = sl::float4(1.0f, 0.0f, 0.0f, 0.0f);
    m.row[1] = sl::float4(0.0f, 1.0f, 0.0f, 0.0f);
    m.row[2] = sl::float4(0.0f, 0.0f, 1.0f, 0.0f);
    m.row[3] = sl::float4(0.0f, 0.0f, 0.0f, 1.0f);
    return m;
}

sl::float4x4 perspective_lh_4x4(float tan_half_fov, float aspect, float zn, float zf) {
    const float y_scale = 1.0f / std::max(tan_half_fov, 1e-4f);
    const float x_scale = y_scale / std::max(aspect, 1e-4f);
    const float q = zf / std::max(zf - zn, 1e-4f);
    sl::float4x4 m{};
    m.row[0] = sl::float4(x_scale, 0.0f, 0.0f, 0.0f);
    m.row[1] = sl::float4(0.0f, y_scale, 0.0f, 0.0f);
    m.row[2] = sl::float4(0.0f, 0.0f, q, 1.0f);
    m.row[3] = sl::float4(0.0f, 0.0f, -zn * q, 0.0f);
    return m;
}

sl::float4x4 inv_perspective_lh_4x4(float tan_half_fov, float aspect, float zn, float zf) {
    const float y_scale = 1.0f / std::max(tan_half_fov, 1e-4f);
    const float x_scale = y_scale / std::max(aspect, 1e-4f);
    const float q = zf / std::max(zf - zn, 1e-4f);
    const float inv_neg_zn_q = -1.0f / (zn * q);
    sl::float4x4 m{};
    m.row[0] = sl::float4(1.0f / x_scale, 0.0f, 0.0f, 0.0f);
    m.row[1] = sl::float4(0.0f, 1.0f / y_scale, 0.0f, 0.0f);
    m.row[2] = sl::float4(0.0f, 0.0f, 0.0f, inv_neg_zn_q);
    m.row[3] = sl::float4(0.0f, 0.0f, 1.0f, 1.0f / zn);
    return m;
}

sl::DLSSMode to_sl_dlss_mode(DlssMode mode) {
    switch (mode) {
        case DlssMode::Off:              return sl::DLSSMode::eOff;
        case DlssMode::Dlaa:             return sl::DLSSMode::eDLAA;
        case DlssMode::Quality:          return sl::DLSSMode::eMaxQuality;
        case DlssMode::Balanced:         return sl::DLSSMode::eBalanced;
        case DlssMode::Performance:      return sl::DLSSMode::eMaxPerformance;
        case DlssMode::UltraPerformance: return sl::DLSSMode::eUltraPerformance;
    }
    return sl::DLSSMode::eOff;
}

sl::ReflexMode to_sl_reflex_mode(ReflexMode mode) {
    switch (mode) {
        case ReflexMode::Off:     return sl::ReflexMode::eOff;
        case ReflexMode::On:      return sl::ReflexMode::eLowLatency;
        case ReflexMode::OnBoost: return sl::ReflexMode::eLowLatencyWithBoost;
    }
    return sl::ReflexMode::eOff;
}

void fill_dlss_presets(sl::DLSSOptions &opts) {
    opts.dlaaPreset = sl::DLSSPreset::ePresetK;
    opts.qualityPreset = sl::DLSSPreset::ePresetK;
    opts.balancedPreset = sl::DLSSPreset::ePresetK;
    opts.performancePreset = sl::DLSSPreset::ePresetM;
    opts.ultraPerformancePreset = sl::DLSSPreset::ePresetL;
}

void fill_dlss_rr_presets(sl::DLSSDOptions &opts) {
    opts.dlaaPreset = sl::DLSSDPreset::ePresetD;
    opts.qualityPreset = sl::DLSSDPreset::ePresetD;
    opts.balancedPreset = sl::DLSSDPreset::ePresetD;
    opts.performancePreset = sl::DLSSDPreset::ePresetD;
    opts.ultraPerformancePreset = sl::DLSSDPreset::ePresetD;
    opts.ultraQualityPreset = sl::DLSSDPreset::ePresetD;
}

std::string sl_err(const char *what, sl::Result res) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s failed (sl::Result=%d)", what, static_cast<int>(res));
    return buf;
}

}  // namespace

struct StreamlineHost::Impl {
    StreamlineFeatureStatus status;
    HMODULE interposer = nullptr;

    // Core Streamline exports
    PFun_slInit *fn_init = nullptr;
    PFun_slShutdown *fn_shutdown = nullptr;
    PFun_slSetD3DDevice *fn_set_d3d_device = nullptr;
    PFun_slIsFeatureSupported *fn_is_feature_supported = nullptr;
    PFun_slGetNewFrameToken *fn_get_new_frame_token = nullptr;
    PFun_slSetConstants *fn_set_constants = nullptr;
    PFun_slSetTagForFrame *fn_set_tag_for_frame = nullptr;
    PFun_slEvaluateFeature *fn_evaluate_feature = nullptr;
    PFun_slFreeResources *fn_free_resources = nullptr;
    PFun_slUpgradeInterface *fn_upgrade_interface = nullptr;
    PFun_slGetNativeInterface *fn_get_native_interface = nullptr;
    PFun_slGetFeatureFunction *fn_get_feature_function = nullptr;

    // Feature-specific exports resolved after bind_d3d12_device()
    PFun_slDLSSGetOptimalSettings *fn_dlss_optimal = nullptr;
    PFun_slDLSSSetOptions *fn_dlss_set_options = nullptr;
    PFun_slDLSSGetState *fn_dlss_get_state = nullptr;
    PFun_slDLSSDGetOptimalSettings *fn_dlssd_optimal = nullptr;
    PFun_slDLSSDSetOptions *fn_dlssd_set_options = nullptr;
    PFun_slDLSSDGetState *fn_dlssd_get_state = nullptr;
    PFun_slDLSSGSetOptions *fn_dlssg_set_options = nullptr;
    PFun_slDLSSGGetState *fn_dlssg_get_state = nullptr;
    PFun_slNISSetOptions *fn_nis_set_options = nullptr;
    PFun_slNISGetState *fn_nis_get_state = nullptr;
    PFun_slReflexSetOptions *fn_reflex_set_options = nullptr;
    PFun_slReflexSleep *fn_reflex_sleep = nullptr;
    PFun_slReflexGetState *fn_reflex_get_state = nullptr;
    PFun_slPCLSetMarker *fn_pcl_set_marker = nullptr;

    bool device_bound = false;
    ReflexMode active_reflex = ReflexMode::Off;
    std::wstring plugin_dir_storage;

    std::filesystem::path find_interposer(const std::string &sdk_bin_dir) const {
        std::vector<std::filesystem::path> dirs;
        if (!sdk_bin_dir.empty()) {
            dirs.emplace_back(sdk_bin_dir);
        }
        wchar_t exe_path[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
            auto exe_dir = std::filesystem::path(exe_path).parent_path();
            dirs.push_back(exe_dir);
            dirs.push_back(exe_dir / "nvidia");
            dirs.push_back(exe_dir / ".." / ".." / "third_party" / "nvidia" / "streamline" / "bin" / "x64");
        }
        auto cwd = std::filesystem::current_path();
        dirs.push_back(cwd / "third_party" / "nvidia" / "streamline" / "bin" / "x64");
        dirs.push_back(cwd / "third_party" / "nvidia" / "streamline" / "bin" / "x64" / "development");

        for (const auto &d : dirs) {
            auto p = d / "sl.interposer.dll";
            if (std::filesystem::exists(p)) {
                return std::filesystem::weakly_canonical(p);
            }
        }
        return {};
    }

    void resolve_feature_functions() {
        if (!fn_get_feature_function) return;
        auto get_fn = [&](sl::Feature f, const char *name, auto &out) {
            void *p = nullptr;
            if (fn_get_feature_function(f, name, p) == sl::Result::eOk && p) {
                out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(p);
            }
        };
        if (status.dlss_sr) {
            get_fn(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", fn_dlss_optimal);
            get_fn(sl::kFeatureDLSS, "slDLSSSetOptions", fn_dlss_set_options);
            get_fn(sl::kFeatureDLSS, "slDLSSGetState", fn_dlss_get_state);
        }
        if (status.dlss_rr) {
            get_fn(sl::kFeatureDLSS_RR, "slDLSSDGetOptimalSettings", fn_dlssd_optimal);
            get_fn(sl::kFeatureDLSS_RR, "slDLSSDSetOptions", fn_dlssd_set_options);
            get_fn(sl::kFeatureDLSS_RR, "slDLSSDGetState", fn_dlssd_get_state);
        }
        if (status.dlss_g) {
            get_fn(sl::kFeatureDLSS_G, "slDLSSGSetOptions", fn_dlssg_set_options);
            get_fn(sl::kFeatureDLSS_G, "slDLSSGGetState", fn_dlssg_get_state);
        }
        if (status.nis) {
            get_fn(sl::kFeatureNIS, "slNISSetOptions", fn_nis_set_options);
            get_fn(sl::kFeatureNIS, "slNISGetState", fn_nis_get_state);
        }
        if (status.reflex) {
            get_fn(sl::kFeatureReflex, "slReflexSetOptions", fn_reflex_set_options);
            get_fn(sl::kFeatureReflex, "slReflexSleep", fn_reflex_sleep);
            get_fn(sl::kFeatureReflex, "slReflexGetState", fn_reflex_get_state);
        }
        get_fn(sl::kFeaturePCL, "slPCLSetMarker", fn_pcl_set_marker);
    }

    void cleanup() {
        if (status.sdk_initialized && fn_shutdown) {
            fn_shutdown();
        }
        if (interposer) {
            FreeLibrary(interposer);
            interposer = nullptr;
        }
        fn_init = nullptr;
        fn_shutdown = nullptr;
        fn_set_d3d_device = nullptr;
        fn_is_feature_supported = nullptr;
        fn_get_new_frame_token = nullptr;
        fn_set_constants = nullptr;
        fn_set_tag_for_frame = nullptr;
        fn_evaluate_feature = nullptr;
        fn_free_resources = nullptr;
        fn_upgrade_interface = nullptr;
        fn_get_native_interface = nullptr;
        fn_get_feature_function = nullptr;

        fn_dlss_optimal = nullptr;
        fn_dlss_set_options = nullptr;
        fn_dlss_get_state = nullptr;
        fn_dlssd_optimal = nullptr;
        fn_dlssd_set_options = nullptr;
        fn_dlssd_get_state = nullptr;
        fn_dlssg_set_options = nullptr;
        fn_dlssg_get_state = nullptr;
        fn_nis_set_options = nullptr;
        fn_nis_get_state = nullptr;
        fn_reflex_set_options = nullptr;
        fn_reflex_sleep = nullptr;
        fn_reflex_get_state = nullptr;
        fn_pcl_set_marker = nullptr;

        device_bound = false;
        active_reflex = ReflexMode::Off;
        status = {};
    }
};

StreamlineHost::StreamlineHost() : impl_(std::make_unique<Impl>()) {}
StreamlineHost::~StreamlineHost() { shutdown(); }

bool StreamlineHost::init(const std::string &sdk_bin_dir, bool enable_log) {
    shutdown();

    auto dll_path = impl_->find_interposer(sdk_bin_dir);
    if (dll_path.empty()) {
        impl_->status.last_error = "sl.interposer.dll not found (run scripts/fetch_nvidia_sdks.py)";
        return false;
    }

    impl_->interposer = LoadLibraryW(dll_path.c_str());
    if (!impl_->interposer) {
        impl_->status.last_error = "LoadLibraryW(sl.interposer.dll) failed";
        return false;
    }
    impl_->status.interposer_path = wide_to_utf8(dll_path.wstring());

    auto load_export = [&](const char *name, auto &out) {
        out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(GetProcAddress(impl_->interposer, name));
    };
    load_export("slInit", impl_->fn_init);
    load_export("slShutdown", impl_->fn_shutdown);
    load_export("slSetD3DDevice", impl_->fn_set_d3d_device);
    load_export("slIsFeatureSupported", impl_->fn_is_feature_supported);
    load_export("slGetNewFrameToken", impl_->fn_get_new_frame_token);
    load_export("slSetConstants", impl_->fn_set_constants);
    load_export("slSetTagForFrame", impl_->fn_set_tag_for_frame);
    load_export("slEvaluateFeature", impl_->fn_evaluate_feature);
    load_export("slFreeResources", impl_->fn_free_resources);
    load_export("slUpgradeInterface", impl_->fn_upgrade_interface);
    load_export("slGetNativeInterface", impl_->fn_get_native_interface);
    load_export("slGetFeatureFunction", impl_->fn_get_feature_function);

    if (!impl_->fn_init || !impl_->fn_shutdown || !impl_->fn_set_d3d_device ||
        !impl_->fn_is_feature_supported || !impl_->fn_get_new_frame_token ||
        !impl_->fn_set_constants || !impl_->fn_evaluate_feature || !impl_->fn_get_feature_function) {
        impl_->status.last_error = "Missing required exports in sl.interposer.dll";
        impl_->cleanup();
        return false;
    }

    impl_->plugin_dir_storage = dll_path.parent_path().wstring();
    const wchar_t *plugin_paths[] = {impl_->plugin_dir_storage.c_str()};

    const sl::Feature features[] = {
        sl::kFeatureDLSS,
        sl::kFeatureDLSS_RR,
        sl::kFeatureDLSS_G,
        sl::kFeatureNIS,
        sl::kFeatureReflex,
        sl::kFeaturePCL,
    };

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = enable_log ? sl::LogLevel::eVerbose : sl::LogLevel::eOff;
    pref.pathsToPlugins = plugin_paths;
    pref.numPathsToPlugins = 1;
    pref.logMessageCallback = enable_log ? sl_log_callback : nullptr;
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = static_cast<uint32_t>(sizeof(features) / sizeof(features[0]));
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "1.0.0";
    pref.projectId = "d7a8e41c-9b2f-4e1a-8c3d-5f6a7b8c9d0e";
    pref.renderAPI = sl::RenderAPI::eD3D12;
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking |
                 sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging;

    sl::Result res = impl_->fn_init(pref, sl::kSDKVersion);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slInit", res);
        impl_->cleanup();
        return false;
    }

    impl_->status.sdk_initialized = true;
    return true;
}

void StreamlineHost::shutdown() {
    if (impl_) impl_->cleanup();
}

bool StreamlineHost::bind_d3d12_device(ID3D12Device *device,
                                       std::uint32_t adapter_luid_low,
                                       std::int32_t adapter_luid_high) {
    if (!impl_ || !impl_->status.sdk_initialized || !device || !impl_->fn_set_d3d_device) {
        return false;
    }
    sl::Result res = impl_->fn_set_d3d_device(device);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slSetD3DDevice", res);
        return false;
    }
    impl_->device_bound = true;
    query_features(adapter_luid_low, adapter_luid_high);
    impl_->resolve_feature_functions();
    return true;
}

bool StreamlineHost::upgrade_interface(void **base_interface) {
    if (!impl_ || !impl_->status.sdk_initialized || !impl_->fn_upgrade_interface || !base_interface) {
        return false;
    }
    sl::Result res = impl_->fn_upgrade_interface(base_interface);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slUpgradeInterface", res);
        return false;
    }
    return true;
}

bool StreamlineHost::get_native_interface(void *proxy_interface, void **base_interface) {
    if (!impl_ || !impl_->status.sdk_initialized || !impl_->fn_get_native_interface || !base_interface) {
        return false;
    }
    sl::Result res = impl_->fn_get_native_interface(proxy_interface, base_interface);
    return res == sl::Result::eOk;
}

StreamlineFeatureStatus StreamlineHost::query_features(std::uint32_t adapter_luid_low,
                                                       std::int32_t adapter_luid_high) {
    if (!impl_ || !impl_->status.sdk_initialized || !impl_->fn_is_feature_supported) {
        return impl_ ? impl_->status : StreamlineFeatureStatus{};
    }

    LUID luid{};
    luid.LowPart = adapter_luid_low;
    luid.HighPart = adapter_luid_high;

    sl::AdapterInfo info{};
    info.deviceLUID = reinterpret_cast<uint8_t *>(&luid);
    info.deviceLUIDSizeInBytes = sizeof(luid);

    impl_->status.dlss_sr = (impl_->fn_is_feature_supported(sl::kFeatureDLSS, info) == sl::Result::eOk);
    impl_->status.dlss_rr = (impl_->fn_is_feature_supported(sl::kFeatureDLSS_RR, info) == sl::Result::eOk);
    impl_->status.dlss_g = (impl_->fn_is_feature_supported(sl::kFeatureDLSS_G, info) == sl::Result::eOk);
    impl_->status.reflex = (impl_->fn_is_feature_supported(sl::kFeatureReflex, info) == sl::Result::eOk);
    impl_->status.nis = (impl_->fn_is_feature_supported(sl::kFeatureNIS, info) == sl::Result::eOk);
    return impl_->status;
}

DlssRenderSize StreamlineHost::query_dlss_optimal_size(DlssMode mode,
                                                       std::uint32_t output_w,
                                                       std::uint32_t output_h) const {
    DlssRenderSize out{};
    if (!impl_ || !impl_->device_bound || !impl_->fn_dlss_optimal ||
        mode == DlssMode::Off || output_w == 0 || output_h == 0) {
        return out;
    }

    sl::DLSSOptions opts{};
    fill_dlss_presets(opts);
    opts.mode = to_sl_dlss_mode(mode);
    opts.outputWidth = output_w;
    opts.outputHeight = output_h;

    sl::DLSSOptimalSettings settings{};
    if (impl_->fn_dlss_optimal(opts, settings) != sl::Result::eOk ||
        settings.optimalRenderWidth == 0 || settings.optimalRenderHeight == 0) {
        return out;
    }

    out.width = settings.optimalRenderWidth;
    out.height = settings.optimalRenderHeight;
    out.min_width = settings.renderWidthMin;
    out.min_height = settings.renderHeightMin;
    out.max_width = settings.renderWidthMax;
    out.max_height = settings.renderHeightMax;
    out.optimal_sharpness = settings.optimalSharpness;
    out.valid = true;
    return out;
}

bool StreamlineHost::set_dlss_options(std::uint32_t viewport_id,
                                      DlssMode mode,
                                      std::uint32_t output_w,
                                      std::uint32_t output_h,
                                      bool hdr) {
    if (!impl_ || !impl_->device_bound || !impl_->fn_dlss_set_options) {
        return false;
    }
    sl::ViewportHandle viewport(viewport_id);
    sl::DLSSOptions opts{};
    fill_dlss_presets(opts);
    opts.mode = to_sl_dlss_mode(mode);
    opts.outputWidth = output_w;
    opts.outputHeight = output_h;
    opts.colorBuffersHDR = hdr ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    opts.useAutoExposure = sl::Boolean::eTrue;
    opts.alphaUpscalingEnabled = sl::Boolean::eFalse;

    sl::Result res = impl_->fn_dlss_set_options(viewport, opts);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slDLSSSetOptions", res);
        return false;
    }
    return true;
}

DlssRenderSize StreamlineHost::query_dlss_rr_optimal_size(DlssMode mode,
                                                           std::uint32_t output_w,
                                                           std::uint32_t output_h) const {
    DlssRenderSize out{};
    if (!impl_ || !impl_->device_bound || !impl_->fn_dlssd_optimal ||
        mode == DlssMode::Off || output_w == 0 || output_h == 0) {
        return out;
    }

    sl::DLSSDOptions opts{};
    fill_dlss_rr_presets(opts);
    opts.mode = to_sl_dlss_mode(mode);
    opts.outputWidth = output_w;
    opts.outputHeight = output_h;
    opts.colorBuffersHDR = sl::Boolean::eTrue;
    opts.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
    opts.worldToCameraView = identity_4x4();
    opts.cameraViewToWorld = identity_4x4();

    sl::DLSSDOptimalSettings settings{};
    if (impl_->fn_dlssd_optimal(opts, settings) != sl::Result::eOk ||
        settings.optimalRenderWidth == 0 || settings.optimalRenderHeight == 0) {
        return out;
    }

    out.width = settings.optimalRenderWidth;
    out.height = settings.optimalRenderHeight;
    out.min_width = settings.renderWidthMin;
    out.min_height = settings.renderHeightMin;
    out.max_width = settings.renderWidthMax;
    out.max_height = settings.renderHeightMax;
    out.optimal_sharpness = settings.optimalSharpness;
    out.valid = true;
    return out;
}

bool StreamlineHost::set_dlss_rr_options(std::uint32_t viewport_id,
                                          DlssMode mode,
                                          std::uint32_t output_w,
                                          std::uint32_t output_h) {
    if (!impl_ || !impl_->device_bound || !impl_->fn_dlssd_set_options) {
        return false;
    }
    sl::ViewportHandle viewport(viewport_id);
    sl::DLSSDOptions opts{};
    fill_dlss_rr_presets(opts);
    opts.mode = to_sl_dlss_mode(mode);
    opts.outputWidth = output_w;
    opts.outputHeight = output_h;
    opts.colorBuffersHDR = sl::Boolean::eTrue;
    opts.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
    opts.worldToCameraView = identity_4x4();
    opts.cameraViewToWorld = identity_4x4();
    opts.alphaUpscalingEnabled = sl::Boolean::eFalse;

    sl::Result res = impl_->fn_dlssd_set_options(viewport, opts);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slDLSSDSetOptions", res);
        return false;
    }
    return true;
}

bool StreamlineHost::set_nis_sharpen_options(std::uint32_t viewport_id,
                                             bool enabled,
                                             float sharpness,
                                             bool hdr) {
    if (!impl_ || !impl_->device_bound || !impl_->fn_nis_set_options) {
        return false;
    }
    sl::ViewportHandle viewport(viewport_id);
    sl::NISOptions opts{};
    opts.mode = enabled ? sl::NISMode::eSharpen : sl::NISMode::eOff;
    opts.hdrMode = hdr ? sl::NISHDR::eLinear : sl::NISHDR::eNone;
    opts.sharpness = std::clamp(sharpness, 0.0f, 1.0f);

    sl::Result res = impl_->fn_nis_set_options(viewport, opts);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slNISSetOptions", res);
        return false;
    }
    return true;
}

bool StreamlineHost::set_reflex_options(ReflexMode mode, std::uint32_t frame_limit_us) {
    if (!impl_ || !impl_->device_bound || !impl_->fn_reflex_set_options) {
        return false;
    }
    sl::ReflexOptions opts{};
    opts.mode = to_sl_reflex_mode(mode);
    opts.frameLimitUs = frame_limit_us;
    opts.useMarkersToOptimize = false;

    sl::Result res = impl_->fn_reflex_set_options(opts);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slReflexSetOptions", res);
        return false;
    }
    impl_->active_reflex = mode;
    return true;
}

bool StreamlineHost::begin_frame(std::uint32_t frame_index, void **out_frame_token) {
    if (out_frame_token) *out_frame_token = nullptr;
    if (!impl_ || !impl_->status.sdk_initialized || !impl_->fn_get_new_frame_token || !out_frame_token) {
        return false;
    }

    sl::FrameToken *token = nullptr;
    sl::Result res = impl_->fn_get_new_frame_token(token, &frame_index);
    if (res != sl::Result::eOk || !token) {
        impl_->status.last_error = sl_err("slGetNewFrameToken", res);
        return false;
    }

    if (impl_->active_reflex != ReflexMode::Off && impl_->fn_reflex_sleep) {
        impl_->fn_reflex_sleep(*token);
    }
    if (impl_->fn_pcl_set_marker) {
        impl_->fn_pcl_set_marker(sl::PCLMarker::eSimulationStart, *token);
    }

    *out_frame_token = token;
    return true;
}

void StreamlineHost::mark_pcl(PclMarkerKind kind, void *frame_token) {
    if (!impl_ || !impl_->fn_pcl_set_marker || !frame_token) return;
    auto *token = static_cast<sl::FrameToken *>(frame_token);
    sl::PCLMarker m = sl::PCLMarker::eSimulationEnd;
    switch (kind) {
        case PclMarkerKind::SimEnd:            m = sl::PCLMarker::eSimulationEnd; break;
        case PclMarkerKind::RenderSubmitStart: m = sl::PCLMarker::eRenderSubmitStart; break;
        case PclMarkerKind::RenderSubmitEnd:   m = sl::PCLMarker::eRenderSubmitEnd; break;
        case PclMarkerKind::PresentStart:      m = sl::PCLMarker::ePresentStart; break;
        case PclMarkerKind::PresentEnd:        m = sl::PCLMarker::ePresentEnd; break;
    }
    impl_->fn_pcl_set_marker(m, *token);
}

bool StreamlineHost::evaluate_dlss(ID3D12GraphicsCommandList *cmd_list,
                                   void *frame_token,
                                   std::uint32_t viewport_id,
                                   const DlssEvalDesc &desc) {
    if (!impl_ || !impl_->device_bound || !impl_->status.dlss_sr || !cmd_list || !frame_token ||
        !desc.color_in || !desc.color_out || !desc.depth || !desc.mvec ||
        desc.render_w == 0 || desc.render_h == 0 || desc.output_w == 0 || desc.output_h == 0) {
        return false;
    }

    auto *token = static_cast<sl::FrameToken *>(frame_token);
    sl::ViewportHandle viewport(viewport_id);

    sl::Constants consts{};
    consts.cameraViewToClip = identity_4x4();
    consts.clipToCameraView = identity_4x4();
    consts.clipToPrevClip = identity_4x4();
    consts.prevClipToClip = identity_4x4();
    consts.jitterOffset = sl::float2(desc.jitter_x, desc.jitter_y);
    consts.mvecScale = sl::float2(1.0f / static_cast<float>(desc.render_w),
                                  1.0f / static_cast<float>(desc.render_h));
    consts.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    consts.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
    consts.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
    consts.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
    consts.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
    consts.cameraNear = 0.1f;
    consts.cameraFar = 1000.0f;
    consts.cameraFOV = 1.0472f;
    consts.cameraAspectRatio = static_cast<float>(desc.render_w) / static_cast<float>(desc.render_h);
    consts.depthInverted = desc.depth_inverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    consts.cameraMotionIncluded = sl::Boolean::eTrue;
    consts.motionVectors3D = sl::Boolean::eFalse;
    consts.reset = desc.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;

    sl::Result res = impl_->fn_set_constants(consts, *token, viewport);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slSetConstants", res);
        return false;
    }

    auto make_res = [](ID3D12Resource *ptr, std::uint32_t state, std::uint32_t w, std::uint32_t h, std::uint32_t fmt) {
        sl::Resource r(sl::ResourceType::eTex2d, ptr, nullptr, nullptr, state);
        r.width = w;
        r.height = h;
        r.nativeFormat = fmt;
        r.mipLevels = 1;
        r.arrayLayers = 1;
        return r;
    };

    sl::Resource r_in = make_res(desc.color_in, desc.color_in_state, desc.render_w, desc.render_h, desc.color_in_format);
    sl::Resource r_out = make_res(desc.color_out, desc.color_out_state, desc.output_w, desc.output_h, desc.color_out_format);
    sl::Resource r_depth = make_res(desc.depth, desc.depth_state, desc.render_w, desc.render_h, desc.depth_format);
    sl::Resource r_mvec = make_res(desc.mvec, desc.mvec_state, desc.render_w, desc.render_h, desc.mvec_format);

    sl::Extent render_ext{0, 0, desc.render_w, desc.render_h};
    sl::Extent output_ext{0, 0, desc.output_w, desc.output_h};

    sl::ResourceTag tag_in(&r_in, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_out(&r_out, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, &output_ext);
    sl::ResourceTag tag_depth(&r_depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_mvec(&r_mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);

    const sl::BaseStructure *inputs[] = {&viewport, &tag_in, &tag_out, &tag_depth, &tag_mvec};
    res = impl_->fn_evaluate_feature(sl::kFeatureDLSS, *token, inputs, 5, cmd_list);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slEvaluateFeature(DLSS)", res);
        return false;
    }
    return true;
}

bool StreamlineHost::evaluate_dlss_rr(ID3D12GraphicsCommandList *cmd_list,
                                      void *frame_token,
                                      std::uint32_t viewport_id,
                                      const DlssRrEvalDesc &desc) {
    if (!impl_ || !impl_->device_bound || !impl_->status.dlss_rr || !cmd_list || !frame_token ||
        !desc.color_in || !desc.color_out || !desc.depth || !desc.mvec ||
        !desc.diffuse_albedo || !desc.specular_albedo || !desc.normal_roughness ||
        desc.render_w == 0 || desc.render_h == 0 || desc.output_w == 0 || desc.output_h == 0) {
        return false;
    }

    auto *token = static_cast<sl::FrameToken *>(frame_token);
    sl::ViewportHandle viewport(viewport_id);

    constexpr float kTanHalfFov = 0.41421356f;
    constexpr float kCamNear = 0.5f;
    constexpr float kCamFar = 50.0f;
    const float rr_aspect = (desc.output_h > 0)
        ? (static_cast<float>(desc.output_w) / static_cast<float>(desc.output_h))
        : (16.0f / 9.0f);
    sl::Constants consts{};
    consts.cameraViewToClip = perspective_lh_4x4(kTanHalfFov, rr_aspect, kCamNear, kCamFar);
    consts.clipToCameraView = inv_perspective_lh_4x4(kTanHalfFov, rr_aspect, kCamNear, kCamFar);
    consts.clipToPrevClip = identity_4x4();
    consts.prevClipToClip = identity_4x4();
    consts.jitterOffset = sl::float2(desc.jitter_x, desc.jitter_y);
    consts.mvecScale = sl::float2(1.0f / static_cast<float>(desc.render_w),
                                  1.0f / static_cast<float>(desc.render_h));
    consts.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    consts.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
    consts.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
    consts.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
    consts.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
    consts.cameraNear = kCamNear;
    consts.cameraFar = kCamFar;
    consts.cameraFOV = 0.785398f;
    consts.cameraAspectRatio = rr_aspect;
    consts.depthInverted = desc.depth_inverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    consts.cameraMotionIncluded = sl::Boolean::eTrue;
    consts.motionVectors3D = sl::Boolean::eFalse;
    consts.reset = desc.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;

    sl::Result res = impl_->fn_set_constants(consts, *token, viewport);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slSetConstants(DLSS-RR)", res);
        return false;
    }

    auto make_res = [](ID3D12Resource *ptr, std::uint32_t state, std::uint32_t w, std::uint32_t h, std::uint32_t fmt) {
        sl::Resource r(sl::ResourceType::eTex2d, ptr, nullptr, nullptr, state);
        r.width = w;
        r.height = h;
        r.nativeFormat = fmt;
        r.mipLevels = 1;
        r.arrayLayers = 1;
        return r;
    };

    sl::Resource r_in = make_res(desc.color_in, desc.color_in_state, desc.render_w, desc.render_h, desc.color_in_format);
    sl::Resource r_out = make_res(desc.color_out, desc.color_out_state, desc.output_w, desc.output_h, desc.color_out_format);
    sl::Resource r_depth = make_res(desc.depth, desc.depth_state, desc.render_w, desc.render_h, desc.depth_format);
    sl::Resource r_mvec = make_res(desc.mvec, desc.mvec_state, desc.render_w, desc.render_h, desc.mvec_format);
    sl::Resource r_alb = make_res(desc.diffuse_albedo, desc.diffuse_albedo_state, desc.render_w, desc.render_h, desc.diffuse_albedo_format);
    sl::Resource r_spec = make_res(desc.specular_albedo, desc.specular_albedo_state, desc.render_w, desc.render_h, desc.specular_albedo_format);
    sl::Resource r_nrm = make_res(desc.normal_roughness, desc.normal_roughness_state, desc.render_w, desc.render_h, desc.normal_roughness_format);
    sl::Resource r_hit = desc.specular_hit_distance
        ? make_res(desc.specular_hit_distance, desc.specular_hit_distance_state, desc.render_w, desc.render_h, desc.specular_hit_distance_format)
        : sl::Resource(sl::ResourceType::eTex2d, nullptr);

    sl::Extent render_ext{0, 0, desc.render_w, desc.render_h};
    sl::Extent output_ext{0, 0, desc.output_w, desc.output_h};

    sl::ResourceTag tag_in(&r_in, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_out(&r_out, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, &output_ext);
    sl::ResourceTag tag_depth(&r_depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_mvec(&r_mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_alb(&r_alb, sl::kBufferTypeAlbedo, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_spec(&r_spec, sl::kBufferTypeSpecularAlbedo, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_nrm(&r_nrm, sl::kBufferTypeNormalRoughness, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);
    sl::ResourceTag tag_hit(&r_hit, sl::kBufferTypeSpecularHitDistance, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);

    std::vector<const sl::BaseStructure *> inputs = {
        &viewport, &tag_in, &tag_out, &tag_depth, &tag_mvec, &tag_alb, &tag_spec, &tag_nrm
    };
    if (desc.specular_hit_distance) {
        inputs.push_back(&tag_hit);
    }

    res = impl_->fn_evaluate_feature(sl::kFeatureDLSS_RR, *token, inputs.data(),
                                     static_cast<std::uint32_t>(inputs.size()), cmd_list);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slEvaluateFeature(DLSS-RR)", res);
        return false;
    }
    return true;
}

bool StreamlineHost::evaluate_nis_sharpen(ID3D12GraphicsCommandList *cmd_list,
                                          void *frame_token,
                                          std::uint32_t viewport_id,
                                          const NisEvalDesc &desc) {
    if (!impl_ || !impl_->device_bound || !impl_->status.nis || !cmd_list || !frame_token ||
        !desc.color_in || !desc.color_out || desc.width == 0 || desc.height == 0) {
        return false;
    }

    auto *token = static_cast<sl::FrameToken *>(frame_token);
    sl::ViewportHandle viewport(viewport_id);

    auto make_res = [](ID3D12Resource *ptr, std::uint32_t state, std::uint32_t w, std::uint32_t h, std::uint32_t fmt) {
        sl::Resource r(sl::ResourceType::eTex2d, ptr, nullptr, nullptr, state);
        r.width = w;
        r.height = h;
        r.nativeFormat = fmt;
        r.mipLevels = 1;
        r.arrayLayers = 1;
        return r;
    };

    sl::Resource r_in = make_res(desc.color_in, desc.color_in_state, desc.width, desc.height, desc.color_in_format);
    sl::Resource r_out = make_res(desc.color_out, desc.color_out_state, desc.width, desc.height, desc.color_out_format);
    sl::Extent ext{0, 0, desc.width, desc.height};

    sl::ResourceTag tag_in(&r_in, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent, &ext);
    sl::ResourceTag tag_out(&r_out, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, &ext);

    const sl::BaseStructure *inputs[] = {&viewport, &tag_in, &tag_out};
    sl::Result res = impl_->fn_evaluate_feature(sl::kFeatureNIS, *token, inputs, 3, cmd_list);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slEvaluateFeature(NIS)", res);
        return false;
    }
    return true;
}

bool StreamlineHost::set_common_constants(void *frame_token,
                                          std::uint32_t viewport_id,
                                          std::uint32_t render_w,
                                          std::uint32_t render_h,
                                          bool reset,
                                          bool depth_inverted) {
    if (!impl_ || !impl_->device_bound || !impl_->fn_set_constants || !frame_token ||
        render_w == 0 || render_h == 0) {
        return false;
    }
    auto *token = static_cast<sl::FrameToken *>(frame_token);
    sl::ViewportHandle viewport(viewport_id);

    sl::Constants consts{};
    consts.cameraViewToClip = identity_4x4();
    consts.clipToCameraView = identity_4x4();
    consts.clipToPrevClip = identity_4x4();
    consts.prevClipToClip = identity_4x4();
    consts.jitterOffset = sl::float2(0.0f, 0.0f);
    consts.mvecScale = sl::float2(1.0f / static_cast<float>(render_w),
                                  1.0f / static_cast<float>(render_h));
    consts.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    consts.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
    consts.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
    consts.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
    consts.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
    consts.cameraNear = 0.1f;
    consts.cameraFar = 1000.0f;
    consts.cameraFOV = 1.0472f;
    consts.cameraAspectRatio = static_cast<float>(render_w) / static_cast<float>(render_h);
    consts.depthInverted = depth_inverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    consts.cameraMotionIncluded = sl::Boolean::eTrue;
    consts.motionVectors3D = sl::Boolean::eFalse;
    consts.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;

    const sl::Result res = impl_->fn_set_constants(consts, *token, viewport);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slSetConstants", res);
        return false;
    }
    return true;
}

bool StreamlineHost::set_dlss_g_options(std::uint32_t viewport_id, const DlssGOptionsDesc &desc) {
    if (!impl_ || !impl_->device_bound || !impl_->status.dlss_g || !impl_->fn_dlssg_set_options) {
        return false;
    }
    sl::ViewportHandle viewport(viewport_id);
    sl::DLSSGOptions opts{};
    opts.mode = desc.enabled ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    opts.numFramesToGenerate = desc.num_frames_to_generate > 0u ? desc.num_frames_to_generate : 1u;
    if (!desc.enabled && desc.retain_resources_when_off) {
        opts.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;
    }
    opts.numBackBuffers = desc.num_backbuffers;
    opts.mvecDepthWidth = desc.mvec_depth_w;
    opts.mvecDepthHeight = desc.mvec_depth_h;
    opts.colorWidth = desc.color_w;
    opts.colorHeight = desc.color_h;
    opts.colorBufferFormat = desc.color_format;
    opts.mvecBufferFormat = desc.mvec_format;
    opts.depthBufferFormat = desc.depth_format;
    opts.hudLessBufferFormat = desc.hudless_format;

    const sl::Result res = impl_->fn_dlssg_set_options(viewport, opts);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slDLSSGSetOptions", res);
        return false;
    }
    return true;
}

bool StreamlineHost::query_dlss_g_state(std::uint32_t viewport_id, DlssGStateInfo &out) const {
    out = {};
    if (!impl_ || !impl_->device_bound || !impl_->status.dlss_g || !impl_->fn_dlssg_get_state) {
        return false;
    }
    sl::ViewportHandle viewport(viewport_id);
    sl::DLSSGState st{};
    const sl::Result res = impl_->fn_dlssg_get_state(viewport, st, nullptr);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slDLSSGGetState", res);
        return false;
    }
    out.ok = (st.status == sl::DLSSGStatus::eOk);
    out.status_flags = static_cast<std::uint32_t>(st.status);
    out.num_frames_presented = st.numFramesActuallyPresented;
    out.max_frames_to_generate = st.numFramesToGenerateMax;
    out.min_dim = st.minWidthOrHeight;
    out.vsync_supported = (st.bIsVsyncSupportAvailable == sl::Boolean::eTrue);
    out.dynamic_mfg_supported = (st.bIsDynamicMFGSupported == sl::Boolean::eTrue);
    return true;
}

bool StreamlineHost::tag_dlss_g_frame(ID3D12GraphicsCommandList *cmd_list,
                                      void *frame_token,
                                      std::uint32_t viewport_id,
                                      const DlssGTagDesc &desc) {
    if (!impl_ || !impl_->device_bound || !impl_->status.dlss_g || !impl_->fn_set_tag_for_frame ||
        !cmd_list || !frame_token || !desc.depth || !desc.mvec ||
        desc.render_w == 0 || desc.render_h == 0) {
        return false;
    }
    auto *token = static_cast<sl::FrameToken *>(frame_token);
    sl::ViewportHandle viewport(viewport_id);

    auto make_res = [](ID3D12Resource *ptr, std::uint32_t state, std::uint32_t w, std::uint32_t h, std::uint32_t fmt) {
        sl::Resource r(sl::ResourceType::eTex2d, ptr, nullptr, nullptr, state);
        r.width = w;
        r.height = h;
        r.nativeFormat = fmt;
        r.mipLevels = 1;
        r.arrayLayers = 1;
        return r;
    };

    sl::Resource r_depth = make_res(desc.depth, desc.depth_state, desc.render_w, desc.render_h, desc.depth_format);
    sl::Resource r_mvec = make_res(desc.mvec, desc.mvec_state, desc.render_w, desc.render_h, desc.mvec_format);
    sl::Extent render_ext{0, 0, desc.render_w, desc.render_h};

    sl::ResourceTag tag_depth(&r_depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &render_ext);
    sl::ResourceTag tag_mvec(&r_mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &render_ext);

    std::vector<sl::ResourceTag> tags;
    tags.reserve(4);
    tags.push_back(tag_depth);
    tags.push_back(tag_mvec);

    sl::Resource r_hud{};
    sl::Extent win_ext{0, 0, desc.window_w, desc.window_h};
    const bool full_win = (desc.vp_x == 0u && desc.vp_y == 0u &&
                           desc.vp_w == desc.window_w && desc.vp_h == desc.window_h);
    if (full_win && desc.hudless && desc.window_w > 0 && desc.window_h > 0) {
        r_hud = make_res(desc.hudless, desc.hudless_state, desc.window_w, desc.window_h, desc.hudless_format);
        tags.emplace_back(&r_hud, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, &win_ext);
    } else {
        tags.emplace_back(nullptr, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent);
    }

    sl::Extent bb_ext{desc.vp_x, desc.vp_y, desc.vp_w, desc.vp_h};
    if (!full_win && desc.vp_w > 0 && desc.vp_h > 0) {
        tags.emplace_back(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{}, &bb_ext);
    } else {
        tags.emplace_back(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{});
    }

    const sl::Result res = impl_->fn_set_tag_for_frame(
        *token, viewport, tags.data(), static_cast<std::uint32_t>(tags.size()), cmd_list);
    if (res != sl::Result::eOk) {
        impl_->status.last_error = sl_err("slSetTagForFrame(DLSS-G)", res);
        return false;
    }
    return true;
}

void StreamlineHost::clear_dlss_g_tags(ID3D12GraphicsCommandList *cmd_list,
                                       void *frame_token,
                                       std::uint32_t viewport_id) {
    if (!impl_ || !impl_->device_bound || !impl_->status.dlss_g || !impl_->fn_set_tag_for_frame ||
        !cmd_list || !frame_token) {
        return;
    }
    auto *token = static_cast<sl::FrameToken *>(frame_token);
    sl::ViewportHandle viewport(viewport_id);
    sl::ResourceTag tags[] = {
        sl::ResourceTag(nullptr, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow),
        sl::ResourceTag(nullptr, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent),
        sl::ResourceTag(nullptr, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent),
        sl::ResourceTag(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle{}),
    };
    impl_->fn_set_tag_for_frame(*token, viewport, tags, static_cast<std::uint32_t>(std::size(tags)), cmd_list);
}

void StreamlineHost::free_viewport_resources(std::uint32_t viewport_id) {
    if (!impl_ || !impl_->device_bound || !impl_->fn_free_resources) return;
    sl::ViewportHandle viewport(viewport_id);
    if (impl_->status.dlss_g && impl_->fn_dlssg_set_options) {
        sl::DLSSGOptions off{};
        off.mode = sl::DLSSGMode::eOff;
        impl_->fn_dlssg_set_options(viewport, off);
        impl_->fn_free_resources(sl::kFeatureDLSS_G, viewport);
    }
    if (impl_->status.dlss_sr) {
        impl_->fn_free_resources(sl::kFeatureDLSS, viewport);
    }
    if (impl_->status.dlss_rr) {
        impl_->fn_free_resources(sl::kFeatureDLSS_RR, viewport);
    }
    if (impl_->status.nis) {
        impl_->fn_free_resources(sl::kFeatureNIS, viewport);
    }
}

const StreamlineFeatureStatus &StreamlineHost::status() const noexcept {
    return impl_->status;
}

bool StreamlineHost::is_initialized() const noexcept {
    return impl_ && impl_->status.sdk_initialized;
}

#else

struct StreamlineHost::Impl {
    StreamlineFeatureStatus status;
};

StreamlineHost::StreamlineHost() : impl_(std::make_unique<Impl>()) {}
StreamlineHost::~StreamlineHost() = default;

bool StreamlineHost::init(const std::string &, bool) {
    impl_->status = {};
    impl_->status.last_error = "Built without Streamline SDK headers (run scripts/fetch_nvidia_sdks.py then reconfigure CMake)";
    return false;
}

void StreamlineHost::shutdown() {
    if (impl_) impl_->status = {};
}

bool StreamlineHost::bind_d3d12_device(ID3D12Device *, std::uint32_t, std::int32_t) { return false; }
bool StreamlineHost::upgrade_interface(void **) { return false; }
bool StreamlineHost::get_native_interface(void *, void **) { return false; }

StreamlineFeatureStatus StreamlineHost::query_features(std::uint32_t, std::int32_t) {
    return impl_ ? impl_->status : StreamlineFeatureStatus{};
}

DlssRenderSize StreamlineHost::query_dlss_optimal_size(DlssMode, std::uint32_t, std::uint32_t) const { return {}; }
DlssRenderSize StreamlineHost::query_dlss_rr_optimal_size(DlssMode, std::uint32_t, std::uint32_t) const { return {}; }
bool StreamlineHost::set_dlss_options(std::uint32_t, DlssMode, std::uint32_t, std::uint32_t, bool) { return false; }
bool StreamlineHost::set_dlss_rr_options(std::uint32_t, DlssMode, std::uint32_t, std::uint32_t) { return false; }
bool StreamlineHost::set_nis_sharpen_options(std::uint32_t, bool, float, bool) { return false; }
bool StreamlineHost::set_reflex_options(ReflexMode, std::uint32_t) { return false; }
bool StreamlineHost::begin_frame(std::uint32_t, void **out) { if (out) *out = nullptr; return false; }
void StreamlineHost::mark_pcl(PclMarkerKind, void *) {}
bool StreamlineHost::set_common_constants(void *, std::uint32_t, std::uint32_t, std::uint32_t, bool, bool) { return false; }
bool StreamlineHost::set_dlss_g_options(std::uint32_t, const DlssGOptionsDesc &) { return false; }
bool StreamlineHost::query_dlss_g_state(std::uint32_t, DlssGStateInfo &out) const { out = {}; return false; }
bool StreamlineHost::tag_dlss_g_frame(ID3D12GraphicsCommandList *, void *, std::uint32_t, const DlssGTagDesc &) { return false; }
void StreamlineHost::clear_dlss_g_tags(ID3D12GraphicsCommandList *, void *, std::uint32_t) {}
bool StreamlineHost::evaluate_dlss(ID3D12GraphicsCommandList *, void *, std::uint32_t, const DlssEvalDesc &) { return false; }
bool StreamlineHost::evaluate_dlss_rr(ID3D12GraphicsCommandList *, void *, std::uint32_t, const DlssRrEvalDesc &) { return false; }
bool StreamlineHost::evaluate_nis_sharpen(ID3D12GraphicsCommandList *, void *, std::uint32_t, const NisEvalDesc &) { return false; }
void StreamlineHost::free_viewport_resources(std::uint32_t) {}

const StreamlineFeatureStatus &StreamlineHost::status() const noexcept { return impl_->status; }
bool StreamlineHost::is_initialized() const noexcept { return false; }

#endif

}  // namespace nfg::rtx
