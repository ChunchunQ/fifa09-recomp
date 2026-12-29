// Builds without the DLSS or FidelityFX SDK (REGPU_DLSS / REGPU_FSR3 off): those upscalers report
// unavailable and the renderer falls back as it does on hardware without them.
// [mk9] REGPU_UPSCALER_MODULE: DLSS and FSR 3 live in regpu-upscalers.dll (upscaler_module.cpp), loaded from this
// module's folder on first use; missing DLL = unavailable, as above.
#include "gpu/fsr3.h"
#include "gpu/fg.h"

#ifdef REGPU_UPSCALER_MODULE
#include <windows.h>

#include "log.h"

namespace
{
struct UpscalerModule
{
    bool (*dlssInit)(ID3D12Device*) = nullptr;
    bool (*dlssEvaluate)(ID3D12GraphicsCommandList*, const DlssSetup*, const DlssFrame*) = nullptr;
    bool (*fsr3Evaluate)(ID3D12Device*, ID3D12GraphicsCommandList*, const DlssSetup*, const DlssFrame*, float) = nullptr;
    // FSR 4 (fsr3.cpp, opt-in with REGPU_FSR4=1); absent in an older regpu-upscalers.dll: FSR 3 instead
    bool (*fsr4Evaluate)(ID3D12Device*, ID3D12GraphicsCommandList*, const DlssSetup*, const DlssFrame*, float) = nullptr;
    // [mk9] frame generation (fsr3_fg.cpp); absent in an older regpu-upscalers.dll
    bool (*fgCreateSwapChain)(IDXGIFactory*, ID3D12CommandQueue*, HWND, const DXGI_SWAP_CHAIN_DESC1*, IDXGISwapChain4**) = nullptr;
    void (*fgDestroySwapChain)() = nullptr;
    bool (*fgPrepare)(ID3D12Device*, const FgFrame*) = nullptr;
    void (*fgBeforePresent)() = nullptr;
    // [mk9] DLSS frame generation (dlssg.cpp)
    bool (*dlssgCreateSwapChain)(IDXGIFactory*, ID3D12CommandQueue*, HWND, const DXGI_SWAP_CHAIN_DESC1*, IDXGISwapChain4**) = nullptr;
    void (*dlssgCall)(int, const FgFrame*, bool*) = nullptr;
};

void LogLine(const char* line) { Log("%s", line); }

const UpscalerModule& Module()
{
    static const UpscalerModule m = [] {
        UpscalerModule u;
        // This module's folder (the renderer plugin sits beside the game's exe), else the exe's.
        wchar_t path[MAX_PATH] = {};
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&LogLine), &self);
        GetModuleFileNameW(self, path, MAX_PATH);
        if (wchar_t* slash = wcsrchr(path, L'\\'))
            slash[1] = 0;
        wcscat_s(path, L"regpu-upscalers.dll");
        // Its own imports (amd_fidelityfx_loader_dx12.dll) from its folder too.
        HMODULE h = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!h)
        {
            Log("upscale: regpu-upscalers.dll not found (DLSS and FSR 3 off; FSR 1 instead)");
            return u;
        }
        auto version = reinterpret_cast<int (*)()>(GetProcAddress(h, "RegpuUpscalersVersion"));
        auto setLog = reinterpret_cast<void (*)(void (*)(const char*))>(GetProcAddress(h, "RegpuUpscalersSetLog"));
        if (!version || version() != 1 || !setLog)
        {
            Log("upscale: regpu-upscalers.dll is from another build: ignored");
            return u;
        }
        setLog(&LogLine);
        u.dlssInit = reinterpret_cast<decltype(u.dlssInit)>(GetProcAddress(h, "RegpuDlssInit"));
        u.dlssEvaluate = reinterpret_cast<decltype(u.dlssEvaluate)>(GetProcAddress(h, "RegpuDlssEvaluate"));
        u.fsr3Evaluate = reinterpret_cast<decltype(u.fsr3Evaluate)>(GetProcAddress(h, "RegpuFsr3Evaluate"));
        u.fsr4Evaluate = reinterpret_cast<decltype(u.fsr4Evaluate)>(GetProcAddress(h, "RegpuFsr4Evaluate"));
        u.fgCreateSwapChain = reinterpret_cast<decltype(u.fgCreateSwapChain)>(GetProcAddress(h, "RegpuFgCreateSwapChain"));
        u.fgDestroySwapChain = reinterpret_cast<decltype(u.fgDestroySwapChain)>(GetProcAddress(h, "RegpuFgDestroySwapChain"));
        u.fgPrepare = reinterpret_cast<decltype(u.fgPrepare)>(GetProcAddress(h, "RegpuFgPrepare"));
        u.fgBeforePresent = reinterpret_cast<decltype(u.fgBeforePresent)>(GetProcAddress(h, "RegpuFgBeforePresent"));
        if (!u.fgCreateSwapChain || !u.fgDestroySwapChain || !u.fgPrepare || !u.fgBeforePresent)
            u.fgCreateSwapChain = nullptr;
        u.dlssgCreateSwapChain = reinterpret_cast<decltype(u.dlssgCreateSwapChain)>(GetProcAddress(h, "RegpuDlssgCreateSwapChain"));
        u.dlssgCall = reinterpret_cast<decltype(u.dlssgCall)>(GetProcAddress(h, "RegpuDlssgCall"));
        if (!u.dlssgCall)
            u.dlssgCreateSwapChain = nullptr;
        Log("upscale: regpu-upscalers.dll loaded");
        return u;
    }();
    return m;
}
}

bool DlssInit(ID3D12Device* device) { return Module().dlssInit && Module().dlssInit(device); }
bool DlssEvaluate(ID3D12GraphicsCommandList* list, const DlssSetup& setup, const DlssFrame& frame)
{
    return Module().dlssEvaluate && Module().dlssEvaluate(list, &setup, &frame);
}
bool Fsr3Evaluate(ID3D12Device* device, ID3D12GraphicsCommandList* list, const DlssSetup& setup, const DlssFrame& frame, float sharpness)
{
    return Module().fsr3Evaluate && Module().fsr3Evaluate(device, list, &setup, &frame, sharpness);
}
bool Fsr4Evaluate(ID3D12Device* device, ID3D12GraphicsCommandList* list, const DlssSetup& setup, const DlssFrame& frame, float sharpness)
{
    if (!Module().fsr4Evaluate)
        return Fsr3Evaluate(device, list, setup, frame, sharpness);
    return Module().fsr4Evaluate(device, list, &setup, &frame, sharpness);
}
bool FgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
    IDXGISwapChain4** swapChain)
{
    *swapChain = nullptr;
    if (!Module().fgCreateSwapChain)
    {
        Log("fg: frame generation needs a newer regpu-upscalers.dll (with FSR 3)");
        return false;
    }
    return Module().fgCreateSwapChain(factory, queue, hwnd, desc, swapChain);
}
void FgDestroySwapChain()
{
    if (Module().fgCreateSwapChain)
        Module().fgDestroySwapChain();
}
bool FgPrepare(ID3D12Device* device, const FgFrame& frame)
{
    return Module().fgCreateSwapChain && Module().fgPrepare(device, &frame);
}
void FgBeforePresent()
{
    if (Module().fgCreateSwapChain)
        Module().fgBeforePresent();
}
bool DlssgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
    IDXGISwapChain4** swapChain)
{
    *swapChain = nullptr;
    if (!Module().dlssgCreateSwapChain)
    {
        Log("dlssg: DLSS frame generation needs a regpu-upscalers.dll built with Streamline");
        return false;
    }
    return Module().dlssgCreateSwapChain(factory, queue, hwnd, desc, swapChain);
}
static bool DlssgCall(int what, const FgFrame* frame = nullptr)
{
    bool result = false;
    if (Module().dlssgCreateSwapChain)
        Module().dlssgCall(what, frame, &result);
    return result;
}
void DlssgDestroySwapChain() { DlssgCall(0); }
void DlssgUnload() { DlssgCall(1); }
void DlssgFrameStart() { DlssgCall(2); }
bool DlssgPrepare(const FgFrame& frame) { return DlssgCall(3, &frame); }
void DlssgBeforePresent() { DlssgCall(4); }
void DlssgAfterPresent() { DlssgCall(5); }
#else
#ifndef REGPU_DLSS
bool DlssInit(ID3D12Device*) { return false; }
bool DlssEvaluate(ID3D12GraphicsCommandList*, const DlssSetup&, const DlssFrame&) { return false; }
#endif
#ifndef REGPU_FSR3
bool Fsr3Evaluate(ID3D12Device*, ID3D12GraphicsCommandList*, const DlssSetup&, const DlssFrame&, float) { return false; }
bool Fsr4Evaluate(ID3D12Device*, ID3D12GraphicsCommandList*, const DlssSetup&, const DlssFrame&, float) { return false; }
bool FgCreateSwapChain(IDXGIFactory*, ID3D12CommandQueue*, HWND, const DXGI_SWAP_CHAIN_DESC1*, IDXGISwapChain4** swapChain)
{
    *swapChain = nullptr;
    return false;
}
void FgDestroySwapChain() {}
bool FgPrepare(ID3D12Device*, const FgFrame&) { return false; }
void FgBeforePresent() {}
#endif
// DLSS frame generation only exists in regpu-upscalers.dll.
bool DlssgCreateSwapChain(IDXGIFactory*, ID3D12CommandQueue*, HWND, const DXGI_SWAP_CHAIN_DESC1*, IDXGISwapChain4** swapChain)
{
    *swapChain = nullptr;
    return false;
}
void DlssgDestroySwapChain() {}
void DlssgUnload() {}
void DlssgFrameStart() {}
bool DlssgPrepare(const FgFrame&) { return false; }
void DlssgBeforePresent() {}
void DlssgAfterPresent() {}
#endif
