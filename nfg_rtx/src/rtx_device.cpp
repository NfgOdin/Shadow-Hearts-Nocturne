// Written by NFG.
#include "nfg_rtx/rtx_device.hpp"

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
#include <wrl/client.h>
#endif

#include <cstdio>
#include <cstring>
#include <filesystem>

namespace nfg::rtx {

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

std::string wide_to_utf8(const wchar_t *wstr) {
    if (!wstr || !*wstr) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<std::size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string &str) {
    if (str.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring out(static_cast<std::size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, out.data(), len);
    return out;
}

// Minimal COM ABI declarations for DirectX Shader Compiler (dxcompiler.dll) so we can
// compile SM 6.5+ / DXR 1.1 (cs_6_5 / lib_6_5) HLSL shaders cleanly under llvm-mingw.
constexpr std::uint32_t kDxcCpUtf8 = 65001u;

enum DxcOutKind : std::uint32_t {
    kDxcOutNone = 0,
    kDxcOutObject = 1,
    kDxcOutErrors = 2,
};

struct DxcBuffer {
    const void *ptr;
    SIZE_T size;
    UINT32 encoding;
};

struct IDxcBlob : public IUnknown {
    virtual LPVOID STDMETHODCALLTYPE GetBufferPointer() = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetBufferSize() = 0;
};

struct IDxcBlobEncoding : public IDxcBlob {
    virtual HRESULT STDMETHODCALLTYPE GetEncoding(BOOL *known, UINT32 *code_page) = 0;
};

struct IDxcBlobUtf8 : public IDxcBlobEncoding {
    virtual LPCSTR STDMETHODCALLTYPE GetStringPointer() = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetStringLength() = 0;
};

struct IDxcOperationResult : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetStatus(HRESULT *status) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResult(IDxcBlob **result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetErrorBuffer(IDxcBlobEncoding **errors) = 0;
};

struct IDxcResult : public IDxcOperationResult {
    virtual BOOL STDMETHODCALLTYPE HasOutput(DxcOutKind kind) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOutput(DxcOutKind kind, REFIID iid, void **ppv, void **output_name) = 0;
};

struct IDxcCompiler3 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Compile(
        const DxcBuffer *source,
        LPCWSTR *arguments,
        UINT32 arg_count,
        IUnknown *include_handler,
        REFIID riid,
        LPVOID *result) = 0;
    virtual HRESULT STDMETHODCALLTYPE Disassemble(
        const DxcBuffer *object,
        REFIID riid,
        LPVOID *result) = 0;
};

using DxcCreateInstanceFn = HRESULT(WINAPI *)(REFCLSID rclsid, REFIID riid, LPVOID *ppv);

constexpr CLSID kClsidDxcCompiler = {
    0x73e22d93, 0xe6ce, 0x47f3, {0xb5, 0xbf, 0xf0, 0x66, 0x4f, 0x39, 0xc1, 0xb0}};
constexpr IID kIidIDxcCompiler3 = {
    0x228b4687, 0x5a6a, 0x4730, {0x90, 0x0c, 0x97, 0x02, 0xb2, 0x20, 0x3f, 0x54}};
constexpr IID kIidIDxcResult = {
    0x58346cda, 0xdde7, 0x4497, {0x94, 0x61, 0x6f, 0x87, 0xaf, 0x5e, 0x06, 0x59}};
constexpr IID kIidIDxcBlob = {
    0x8ba5fb08, 0x5195, 0x40e2, {0xac, 0x58, 0x0d, 0x98, 0x9c, 0x3a, 0x01, 0x02}};
constexpr IID kIidIDxcBlobUtf8 = {
    0x3da636c9, 0xba71, 0x4024, {0xa3, 0x01, 0x30, 0xcb, 0xf1, 0x25, 0x30, 0x5b}};

std::string hr_hex(HRESULT hr) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(hr));
    return buf;
}

}  // namespace

struct RtxDevice::Impl {
    RtxCapabilities caps;
    ComPtr<IDXGIFactory6> factory;
    ComPtr<IDXGIAdapter4> adapter;
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12CommandQueue> direct_queue;
    ComPtr<ID3D12CommandQueue> compute_queue;
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event = nullptr;
    std::uint64_t fence_value = 0;

    HMODULE dxil_dll = nullptr;
    HMODULE dxc_dll = nullptr;
    ComPtr<IDxcCompiler3> dxc_compiler;

    bool load_dxc(const std::string &search_dir) {
        std::vector<std::filesystem::path> dirs;
        if (!search_dir.empty()) {
            dirs.emplace_back(search_dir);
        }
        wchar_t exe_path[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
            auto exe_dir = std::filesystem::path(exe_path).parent_path();
            dirs.push_back(exe_dir);
            dirs.push_back(exe_dir / "dxc");
            dirs.push_back(exe_dir / ".." / ".." / "third_party" / "dxc");
        }
        dirs.push_back(std::filesystem::current_path() / "third_party" / "dxc");

        for (const auto &d : dirs) {
            auto dxc_path = d / "dxcompiler.dll";
            if (!std::filesystem::exists(dxc_path)) continue;
            auto dxil_path = d / "dxil.dll";
            if (std::filesystem::exists(dxil_path)) {
                dxil_dll = LoadLibraryW(dxil_path.c_str());
            }
            dxc_dll = LoadLibraryW(dxc_path.c_str());
            if (dxc_dll) break;
        }
        if (!dxc_dll) {
            dxc_dll = LoadLibraryW(L"dxcompiler.dll");
        }
        if (!dxc_dll) return false;

        auto create_fn = reinterpret_cast<DxcCreateInstanceFn>(
            GetProcAddress(dxc_dll, "DxcCreateInstance"));
        if (!create_fn) return false;

        HRESULT hr = create_fn(kClsidDxcCompiler, kIidIDxcCompiler3,
                               reinterpret_cast<void **>(dxc_compiler.GetAddressOf()));
        return SUCCEEDED(hr) && dxc_compiler != nullptr;
    }

    void release_all() {
        if (device && direct_queue && fence && fence_event) {
            const std::uint64_t v = ++fence_value;
            if (SUCCEEDED(direct_queue->Signal(fence.Get(), v))) {
                if (fence->GetCompletedValue() < v) {
                    fence->SetEventOnCompletion(v, fence_event);
                    WaitForSingleObject(fence_event, 5000);
                }
            }
        }
        dxc_compiler.Reset();
        if (dxc_dll) {
            FreeLibrary(dxc_dll);
            dxc_dll = nullptr;
        }
        if (dxil_dll) {
            FreeLibrary(dxil_dll);
            dxil_dll = nullptr;
        }
        if (fence_event) {
            CloseHandle(fence_event);
            fence_event = nullptr;
        }
        fence.Reset();
        compute_queue.Reset();
        direct_queue.Reset();
        device.Reset();
        adapter.Reset();
        factory.Reset();
        caps = {};
    }
};

RtxDevice::RtxDevice() : impl_(std::make_unique<Impl>()) {}
RtxDevice::~RtxDevice() { shutdown(); }

bool RtxDevice::init(bool enable_debug_layer, const std::string &dxc_search_dir) {
    shutdown();

    if (enable_debug_layer) {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
        }
    }

    UINT factory_flags = enable_debug_layer ? DXGI_CREATE_FACTORY_DEBUG : 0u;
    HRESULT hr = CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(&impl_->factory));
    if (FAILED(hr)) {
        impl_->caps.last_error = "CreateDXGIFactory2 failed: " + hr_hex(hr);
        return false;
    }

    // Prefer NVIDIA discrete GPU (VendorId == 0x10DE), falling back to highest-performance hardware adapter.
    ComPtr<IDXGIAdapter4> fallback_adapter;
    for (UINT idx = 0;; ++idx) {
        ComPtr<IDXGIAdapter1> cand;
        if (impl_->factory->EnumAdapterByGpuPreference(
                idx, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&cand)) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(cand->GetDesc1(&desc))) continue;
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

        ComPtr<IDXGIAdapter4> cand4;
        if (FAILED(cand.As(&cand4))) continue;

        if (!fallback_adapter) {
            fallback_adapter = cand4;
        }
        if (desc.VendorId == 0x10DEu) {
            impl_->adapter = cand4;
            break;
        }
    }
    if (!impl_->adapter) {
        impl_->adapter = fallback_adapter;
    }
    if (!impl_->adapter) {
        impl_->caps.last_error = "No hardware DXGI adapter found";
        return false;
    }

    DXGI_ADAPTER_DESC3 adesc = {};
    if (SUCCEEDED(impl_->adapter->GetDesc3(&adesc))) {
        impl_->caps.adapter_name = wide_to_utf8(adesc.Description);
        impl_->caps.vendor_id = adesc.VendorId;
        impl_->caps.device_id = adesc.DeviceId;
        impl_->caps.dedicated_vram_mb = static_cast<std::uint64_t>(adesc.DedicatedVideoMemory) / (1024ull * 1024ull);
        impl_->caps.is_nvidia = (adesc.VendorId == 0x10DEu);
    }

    hr = D3D12CreateDevice(impl_->adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&impl_->device));
    if (FAILED(hr)) {
        impl_->caps.last_error = "D3D12CreateDevice(ID3D12Device5) failed: " + hr_hex(hr);
        return false;
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS5 opts5 = {};
    if (SUCCEEDED(impl_->device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opts5, sizeof(opts5)))) {
        if (opts5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1) {
            impl_->caps.dxr_tier = 11;
        } else if (opts5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0) {
            impl_->caps.dxr_tier = 10;
        }
    }
    impl_->caps.is_rtx = impl_->caps.is_nvidia && (impl_->caps.dxr_tier >= 10);

    D3D12_COMMAND_QUEUE_DESC qdesc = {};
    qdesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qdesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    hr = impl_->device->CreateCommandQueue(&qdesc, IID_PPV_ARGS(&impl_->direct_queue));
    if (FAILED(hr)) {
        impl_->caps.last_error = "CreateCommandQueue(DIRECT) failed: " + hr_hex(hr);
        return false;
    }

    qdesc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
    hr = impl_->device->CreateCommandQueue(&qdesc, IID_PPV_ARGS(&impl_->compute_queue));
    if (FAILED(hr)) {
        impl_->caps.last_error = "CreateCommandQueue(COMPUTE) failed: " + hr_hex(hr);
        return false;
    }

    hr = impl_->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&impl_->fence));
    if (FAILED(hr)) {
        impl_->caps.last_error = "CreateFence failed: " + hr_hex(hr);
        return false;
    }
    impl_->fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl_->fence_event) {
        impl_->caps.last_error = "CreateEventW failed";
        return false;
    }

    impl_->caps.dxc_available = impl_->load_dxc(dxc_search_dir);
    refresh_vram_stats();
    impl_->caps.initialized = true;
    return true;
}

void RtxDevice::shutdown() {
    if (impl_) impl_->release_all();
}

bool RtxDevice::is_initialized() const noexcept {
    return impl_ && impl_->caps.initialized;
}

const RtxCapabilities &RtxDevice::capabilities() const noexcept {
    return impl_->caps;
}

void RtxDevice::refresh_vram_stats() {
    if (!impl_ || !impl_->adapter) return;
    DXGI_QUERY_VIDEO_MEMORY_INFO mem = {};
    if (SUCCEEDED(impl_->adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mem))) {
        impl_->caps.vram_budget_mb = mem.Budget / (1024ull * 1024ull);
        impl_->caps.vram_usage_mb = mem.CurrentUsage / (1024ull * 1024ull);
    }
}

ShaderCompileResult RtxDevice::compile_hlsl(const std::string &source,
                                            const std::string &entry_point,
                                            const std::string &target_profile,
                                            const std::string &source_name) const {
    ShaderCompileResult out;
    if (!impl_ || !impl_->dxc_compiler) {
        out.errors = "DXC compiler (dxcompiler.dll) is not loaded";
        return out;
    }

    std::wstring wname = utf8_to_wide(source_name);
    std::wstring wentry = utf8_to_wide(entry_point);
    std::wstring wtarget = utf8_to_wide(target_profile);

    std::vector<LPCWSTR> args;
    args.push_back(wname.c_str());
    if (!wentry.empty()) {
        args.push_back(L"-E");
        args.push_back(wentry.c_str());
    }
    args.push_back(L"-T");
    args.push_back(wtarget.c_str());
    args.push_back(L"-O3");
    args.push_back(L"-HV");
    args.push_back(L"2021");

    DxcBuffer buf = {};
    buf.ptr = source.data();
    buf.size = source.size();
    buf.encoding = kDxcCpUtf8;

    ComPtr<IDxcResult> res;
    HRESULT hr = impl_->dxc_compiler->Compile(
        &buf,
        args.data(),
        static_cast<UINT32>(args.size()),
        nullptr,
        kIidIDxcResult,
        reinterpret_cast<void **>(res.GetAddressOf()));
    if (FAILED(hr) || !res) {
        out.errors = "IDxcCompiler3::Compile call failed: " + hr_hex(hr);
        return out;
    }

    if (res->HasOutput(kDxcOutErrors)) {
        ComPtr<IDxcBlobUtf8> err_blob;
        if (SUCCEEDED(res->GetOutput(kDxcOutErrors, kIidIDxcBlobUtf8,
                                     reinterpret_cast<void **>(err_blob.GetAddressOf()), nullptr)) &&
            err_blob && err_blob->GetStringLength() > 0) {
            out.errors.assign(err_blob->GetStringPointer(), err_blob->GetStringLength());
        }
    }

    HRESULT compile_status = E_FAIL;
    res->GetStatus(&compile_status);
    if (FAILED(compile_status)) {
        if (out.errors.empty()) {
            out.errors = "DXC compile failed with status " + hr_hex(compile_status);
        }
        return out;
    }

    ComPtr<IDxcBlob> obj;
    hr = res->GetOutput(kDxcOutObject, kIidIDxcBlob,
                        reinterpret_cast<void **>(obj.GetAddressOf()), nullptr);
    if (FAILED(hr) || !obj || obj->GetBufferSize() == 0) {
        out.errors = "DXC returned empty DXIL object";
        return out;
    }

    const auto *bytes = static_cast<const std::uint8_t *>(obj->GetBufferPointer());
    out.dxil.assign(bytes, bytes + obj->GetBufferSize());
    out.ok = true;
    return out;
}

void RtxDevice::wait_idle() {
    if (!impl_ || !impl_->direct_queue || !impl_->fence || !impl_->fence_event) return;
    const std::uint64_t v = ++impl_->fence_value;
    if (SUCCEEDED(impl_->direct_queue->Signal(impl_->fence.Get(), v))) {
        if (impl_->fence->GetCompletedValue() < v) {
            impl_->fence->SetEventOnCompletion(v, impl_->fence_event);
            WaitForSingleObject(impl_->fence_event, 5000);
        }
    }
}

IDXGIFactory6 *RtxDevice::dxgi_factory() const noexcept { return impl_ ? impl_->factory.Get() : nullptr; }
IDXGIAdapter4 *RtxDevice::dxgi_adapter() const noexcept { return impl_ ? impl_->adapter.Get() : nullptr; }
ID3D12Device5 *RtxDevice::d3d12_device() const noexcept { return impl_ ? impl_->device.Get() : nullptr; }
ID3D12CommandQueue *RtxDevice::direct_queue() const noexcept { return impl_ ? impl_->direct_queue.Get() : nullptr; }
ID3D12CommandQueue *RtxDevice::compute_queue() const noexcept { return impl_ ? impl_->compute_queue.Get() : nullptr; }

#else
struct RtxDevice::Impl { RtxCapabilities caps; };
RtxDevice::RtxDevice() : impl_(std::make_unique<Impl>()) {}
RtxDevice::~RtxDevice() = default;
bool RtxDevice::init(bool, const std::string &) { return false; }
void RtxDevice::shutdown() {}
bool RtxDevice::is_initialized() const noexcept { return false; }
const RtxCapabilities &RtxDevice::capabilities() const noexcept { return impl_->caps; }
void RtxDevice::refresh_vram_stats() {}
ShaderCompileResult RtxDevice::compile_hlsl(const std::string &, const std::string &, const std::string &, const std::string &) const { return {}; }
void RtxDevice::wait_idle() {}
IDXGIFactory6 *RtxDevice::dxgi_factory() const noexcept { return nullptr; }
IDXGIAdapter4 *RtxDevice::dxgi_adapter() const noexcept { return nullptr; }
ID3D12Device5 *RtxDevice::d3d12_device() const noexcept { return nullptr; }
ID3D12CommandQueue *RtxDevice::direct_queue() const noexcept { return nullptr; }
ID3D12CommandQueue *RtxDevice::compute_queue() const noexcept { return nullptr; }
#endif

}  // namespace nfg::rtx
