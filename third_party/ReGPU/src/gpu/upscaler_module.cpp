// [mk9] regpu-upscalers.dll: DLSS (dlss.cpp, NVIDIA's DLSS SDK) and FSR 3/4 (fsr3.cpp, AMD's signed FidelityFX
// DLLs) outside the renderer, built with REGPU_UPSCALER_MODULE. Both SDKs come under their vendors' licences, not
// an open-source one: keeping them in a module of their own lets a package ship or leave them out by file
// (upscaler_stubs.cpp loads this DLL from the renderer's folder if it is there; without it the renderer falls back
// to FSR 1 as on a GPU without DLSS). Only these C exports cross the boundary; Log goes back to the renderer's log.
#include <cstdarg>
#include <cstdio>

#include "gpu/fsr3.h"
#include "gpu/fg.h"
#include "log.h"

namespace
{
void (*g_log)(const char*) = nullptr;
}

// The renderer's Log, through the callback it set (log.h's other functions are not used here).
void Log(const char* fmt, ...)
{
    char line[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (g_log)
        g_log(line);
}

extern "C" __declspec(dllexport) int RegpuUpscalersVersion() { return 1; }
extern "C" __declspec(dllexport) void RegpuUpscalersSetLog(void (*log)(const char*)) { g_log = log; }

extern "C" __declspec(dllexport) bool RegpuDlssInit(ID3D12Device* device)
{
#ifdef REGPU_DLSS
    return DlssInit(device);
#else
    (void)device;
    return false;
#endif
}

extern "C" __declspec(dllexport) bool RegpuDlssEvaluate(ID3D12GraphicsCommandList* list, const DlssSetup* setup, const DlssFrame* frame)
{
#ifdef REGPU_DLSS
    return DlssEvaluate(list, *setup, *frame);
#else
    (void)list, (void)setup, (void)frame;
    return false;
#endif
}

// [mk9] Frame generation (fsr3_fg.cpp); optional exports: the renderer looks them up by name.
extern "C" __declspec(dllexport) bool RegpuFgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd,
    const DXGI_SWAP_CHAIN_DESC1* desc, IDXGISwapChain4** swapChain)
{
#ifdef REGPU_FSR3
    return FgCreateSwapChain(factory, queue, hwnd, desc, swapChain);
#else
    (void)factory, (void)queue, (void)hwnd, (void)desc, (void)swapChain;
    return false;
#endif
}
extern "C" __declspec(dllexport) void RegpuFgDestroySwapChain()
{
#ifdef REGPU_FSR3
    FgDestroySwapChain();
#endif
}
extern "C" __declspec(dllexport) bool RegpuFgPrepare(ID3D12Device* device, const FgFrame* frame)
{
#ifdef REGPU_FSR3
    return FgPrepare(device, *frame);
#else
    (void)device, (void)frame;
    return false;
#endif
}
extern "C" __declspec(dllexport) void RegpuFgBeforePresent()
{
#ifdef REGPU_FSR3
    FgBeforePresent();
#endif
}
// [mk9] DLSS frame generation (dlssg.cpp); optional exports too.
extern "C" __declspec(dllexport) bool RegpuDlssgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd,
    const DXGI_SWAP_CHAIN_DESC1* desc, IDXGISwapChain4** swapChain)
{
#ifdef REGPU_DLSSG
    return DlssgCreateSwapChain(factory, queue, hwnd, desc, swapChain);
#else
    (void)factory, (void)queue, (void)hwnd, (void)desc;
    *swapChain = nullptr;
    return false;
#endif
}
extern "C" __declspec(dllexport) void RegpuDlssgCall(int what, const FgFrame* frame, bool* result)
{
    // One export for the per-frame calls: 0 destroy, 1 unload, 2 frame start, 3 prepare, 4 before present, 5 after present.
#ifdef REGPU_DLSSG
    switch (what)
    {
    case 0: DlssgDestroySwapChain(); break;
    case 1: DlssgUnload(); break;
    case 2: DlssgFrameStart(); break;
    case 3: *result = DlssgPrepare(*frame); break;
    case 4: DlssgBeforePresent(); break;
    case 5: DlssgAfterPresent(); break;
    }
#else
    (void)what, (void)frame;
    if (result)
        *result = false;
#endif
}
extern "C" __declspec(dllexport) bool RegpuFsr3Evaluate(ID3D12Device* device, ID3D12GraphicsCommandList* list, const DlssSetup* setup,
    const DlssFrame* frame, float sharpness)
{
#ifdef REGPU_FSR3
    return Fsr3Evaluate(device, list, *setup, *frame, sharpness);
#else
    (void)device, (void)list, (void)setup, (void)frame, (void)sharpness;
    return false;
#endif
}
extern "C" __declspec(dllexport) bool RegpuFsr4Evaluate(ID3D12Device* device, ID3D12GraphicsCommandList* list, const DlssSetup* setup,
    const DlssFrame* frame, float sharpness)
{
#ifdef REGPU_FSR3
    return Fsr4Evaluate(device, list, *setup, *frame, sharpness);
#else
    (void)device, (void)list, (void)setup, (void)frame, (void)sharpness;
    return false;
#endif
}
