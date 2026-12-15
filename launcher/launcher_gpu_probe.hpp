// Written by NFG.
#pragma once

// One-time DXGI adapter scan used to decide whether the NFG-RTX special build is offered at all.
// dxgi.dll is loaded on demand so the launcher keeps no link-time dependency on it, and the answer is
// cached for the life of the process (the settings page redraws every frame).

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi.h>

#include <cwchar>
#include <string>

namespace nocturne::gpu_probe {

struct RtxProbe {
    bool has_nvidia_rtx = false;
    std::wstring adapter_name;  // the first NVIDIA RTX adapter found, empty when none
};

// NVIDIA's vendor id plus "RTX" in the adapter name covers GeForce RTX, Quadro RTX and the RTX A / Ada
// workstation cards. GTX and older cards have no Tensor cores, so DLSS can never run on them.
inline bool is_nvidia_rtx_adapter(unsigned vendor_id, const wchar_t *description) {
    return vendor_id == 0x10DEu && description && std::wcsstr(description, L"RTX") != nullptr;
}

inline RtxProbe scan_adapters() {
    RtxProbe out;
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    if (!dxgi) return out;
    using CreateFactoryFn = HRESULT(WINAPI *)(REFIID, void **);
    auto create = reinterpret_cast<CreateFactoryFn>(reinterpret_cast<void *>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
    IDXGIFactory1 *factory = nullptr;
    if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory) {
        IDXGIAdapter1 *adapter = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            const bool ok = SUCCEEDED(adapter->GetDesc1(&desc));
            adapter->Release();
            adapter = nullptr;
            if (ok && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 && is_nvidia_rtx_adapter(desc.VendorId, desc.Description)) {
                out.has_nvidia_rtx = true;
                out.adapter_name = desc.Description;
                break;
            }
        }
        factory->Release();
    }
    FreeLibrary(dxgi);
    return out;
}

inline const RtxProbe &rtx_probe() {
    static const RtxProbe cached = scan_adapters();
    return cached;
}

}  // namespace nocturne::gpu_probe
