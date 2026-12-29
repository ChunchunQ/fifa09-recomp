// [mk9] NVIDIA DLSS frame generation (DLSS-G) through Streamline 2.14 (MIT headers; NVIDIA's signed runtime
// sl.interposer.dll, sl.common.dll, sl.dlss_g.dll, sl.reflex.dll, sl.pcl.dll and nvngx_dlssg.dll beside the exe).
// RTX 40 / 50 with hardware-accelerated GPU scheduling on. Built into regpu-upscalers.dll (REGPU_DLSSG); see fg.h.
//
// Manual hooking (Streamline's ProgrammingGuideManualHooking.md): sl.interposer.dll is loaded at run time (its
// signature checked first) and slInit runs the first time DLSS-G is chosen; ReGPU's device already exists, which
// manual hooking allows. The swap chain is made through Streamline's DXGI factory proxy, so its Present, GetBuffer,
// GetCurrentBackBufferIndex and ResizeBuffers go through Streamline (the presenter uses the proxy for everything).
// Turning DLSS-G off re-makes a plain swap chain (NVIDIA's guide, section 18).
//
// Per frame (renderer thread): DlssgFrameStart (frame token, Reflex sleep, simulation / render markers),
// DlssgPrepare in EvaluateTemporal (common constants + depth and motion vectors tagged on the frame's command
// list), DlssgBeforePresent (DLSS-G on for frames that were prepared, present start marker), DlssgAfterPresent.
// The game's camera is unknown here: identity matrices with "camera motion included" in the motion vectors.
#include "gpu/fg.h"

#include <cstdlib>
#include <string>
#include <utility>

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_security.h>

#include "log.h"

namespace
{
struct Sl
{
    HMODULE module = nullptr;
    PFun_slInit* init = nullptr;
    PFun_slShutdown* shutdown = nullptr;
    PFun_slIsFeatureSupported* isFeatureSupported = nullptr;
    PFun_slSetFeatureLoaded* setFeatureLoaded = nullptr;
    PFun_slSetTagForFrame* setTagForFrame = nullptr;
    PFun_slSetConstants* setConstants = nullptr;
    PFun_slUpgradeInterface* upgradeInterface = nullptr;
    PFun_slGetFeatureFunction* getFeatureFunction = nullptr;
    PFun_slGetNewFrameToken* getNewFrameToken = nullptr;
    PFun_slSetD3DDevice* setD3DDevice = nullptr;
    bool initialized = false;
    bool failed = false;
    // this run
    IDXGIFactory* factoryProxy = nullptr;
    bool active = false; // the swap chain is Streamline's
    sl::FrameToken* token = nullptr;
    uint32_t frameIndex = 0;
    bool started = false;  // DlssgFrameStart this frame
    bool prepared = false; // DlssgPrepare this frame
    sl::DLSSGMode mode = sl::DLSSGMode::eOff;
} g_sl;

const sl::ViewportHandle kViewport{ 0 };

void SlLog(sl::LogType type, const char* msg)
{
    if (type == sl::LogType::eInfo)
        return;
    // Streamline repeats a problem every frame: the first 40 lines of a run are enough.
    static int lines = 0;
    if (++lines > 40)
        return;
    std::string line = msg ? msg : "";
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
        line.pop_back();
    Log("dlssg: streamline %s: %s", type == sl::LogType::eError ? "error" : "warning", line.c_str());
}

std::wstring ModuleFolder()
{
    wchar_t path[MAX_PATH] = {};
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&SlLog), &self);
    GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring dir = path;
    if (const size_t slash = dir.find_last_of(L'\\'); slash != std::wstring::npos)
        dir.resize(slash);
    return dir;
}

template <typename T> bool Bind(T*& fn, const char* name)
{
    fn = reinterpret_cast<T*>(GetProcAddress(g_sl.module, name));
    if (!fn)
        Log("dlssg: sl.interposer.dll has no %s", name);
    return fn != nullptr;
}

// Streamline loaded and initialised for `device` (once per run; a failure is not retried).
bool EnsureStreamline(ID3D12Device* device)
{
    if (g_sl.initialized)
        return true;
    if (g_sl.failed)
        return false;
    g_sl.failed = true;
    const std::wstring dir = ModuleFolder();
    const std::wstring interposer = dir + L"\\sl.interposer.dll";
    if (GetFileAttributesW(interposer.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        Log("dlssg: sl.interposer.dll not found beside the renderer: DLSS frame generation unavailable");
        return false;
    }
    if (!sl::security::verifyEmbeddedSignature(interposer.c_str()))
    {
        Log("dlssg: sl.interposer.dll is not signed by NVIDIA: not loaded");
        return false;
    }
    g_sl.module = LoadLibraryExW(interposer.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_sl.module)
    {
        Log("dlssg: sl.interposer.dll could not be loaded (Windows error %lu)", GetLastError());
        return false;
    }
    if (!Bind(g_sl.init, "slInit") || !Bind(g_sl.shutdown, "slShutdown") || !Bind(g_sl.isFeatureSupported, "slIsFeatureSupported") ||
        !Bind(g_sl.setFeatureLoaded, "slSetFeatureLoaded") || !Bind(g_sl.setTagForFrame, "slSetTagForFrame") ||
        !Bind(g_sl.setConstants, "slSetConstants") || !Bind(g_sl.upgradeInterface, "slUpgradeInterface") ||
        !Bind(g_sl.getFeatureFunction, "slGetFeatureFunction") || !Bind(g_sl.getNewFrameToken, "slGetNewFrameToken") ||
        !Bind(g_sl.setD3DDevice, "slSetD3DDevice"))
        return false;

    static const sl::Feature features[] = { sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL };
    static std::wstring pluginDir;
    pluginDir = dir;
    static const wchar_t* paths[1];
    paths[0] = pluginDir.c_str();
    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = getenv("REGPU_DLSSG_VERBOSE") ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
    pref.pathsToPlugins = paths;
    pref.numPathsToPlugins = 1;
    pref.logMessageCallback = &SlLog;
    // Manual hooking, no over-the-air downloads (the package ships the runtime it was tested with).
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging; // (slSetTagForFrame)
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = uint32_t(std::size(features));
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "1.0";
    pref.projectId = "6b3a9c2e-4f1d-4e8a-9b7c-2d5f8e1a3c47"; // the port's NGX project id (dlss.cpp, regpu-nr.dll)
    pref.renderAPI = sl::RenderAPI::eD3D12;
    sl::Result r = g_sl.init(pref, sl::kSDKVersion);
    if (r != sl::Result::eOk)
    {
        Log("dlssg: slInit failed (%d)", int(r));
        return false;
    }
    r = g_sl.setD3DDevice(device);
    if (r != sl::Result::eOk)
    {
        Log("dlssg: slSetD3DDevice failed (%d)", int(r));
        return false;
    }
    const LUID luid = device->GetAdapterLuid();
    sl::AdapterInfo adapter{};
    adapter.deviceLUID = reinterpret_cast<uint8_t*>(const_cast<LUID*>(&luid));
    adapter.deviceLUIDSizeInBytes = sizeof(LUID);
    r = g_sl.isFeatureSupported(sl::kFeatureDLSS_G, adapter);
    if (r != sl::Result::eOk)
    {
        Log("dlssg: DLSS frame generation not supported here (%d): needs an RTX 40/50, a recent driver and "
            "hardware-accelerated GPU scheduling (Windows: Settings > System > Display > Graphics)", int(r));
        return false;
    }
    sl::ReflexOptions reflex{};
    reflex.mode = sl::ReflexMode::eLowLatency;
    r = slReflexSetOptions(reflex);
    if (r != sl::Result::eOk)
        Log("dlssg: Reflex options failed (%d)", int(r));
    g_sl.initialized = true;
    g_sl.failed = false;
    Log("dlssg: Streamline ready");
    return true;
}
}

// The helpers of sl_dlss_g.h / sl_reflex.h / sl_pcl.h look their functions up through this (normally from
// sl.interposer.lib, which we do not link: the DLL is loaded only when DLSS-G is chosen).
extern "C" sl::Result slGetFeatureFunction(sl::Feature feature, const char* functionName, void*& function)
{
    if (!g_sl.getFeatureFunction)
        return sl::Result::eErrorNotInitialized;
    return g_sl.getFeatureFunction(feature, functionName, function);
}

bool DlssgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
    IDXGISwapChain4** swapChain)
{
    *swapChain = nullptr;
    ID3D12Device* device = nullptr;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device))))
        return false;
    const bool ready = EnsureStreamline(device);
    device->Release();
    if (!ready)
        return false;
    if (g_sl.active)
        DlssgDestroySwapChain();
    sl::Result r = g_sl.setFeatureLoaded(sl::kFeatureDLSS_G, true);
    if (r != sl::Result::eOk)
    {
        Log("dlssg: DLSS-G could not be loaded (%d)", int(r));
        return false;
    }
    if (!g_sl.factoryProxy)
    {
        IDXGIFactory* proxy = factory;
        proxy->AddRef(); // the proxy takes this reference
        r = g_sl.upgradeInterface(reinterpret_cast<void**>(&proxy));
        if (r != sl::Result::eOk)
        {
            proxy->Release();
            Log("dlssg: DXGI factory proxy failed (%d)", int(r));
            g_sl.setFeatureLoaded(sl::kFeatureDLSS_G, false);
            return false;
        }
        g_sl.factoryProxy = proxy;
    }
    IDXGIFactory2* factory2 = nullptr;
    IDXGISwapChain1* sc1 = nullptr;
    HRESULT hr = g_sl.factoryProxy->QueryInterface(IID_PPV_ARGS(&factory2));
    if (SUCCEEDED(hr))
    {
        hr = factory2->CreateSwapChainForHwnd(queue, hwnd, desc, nullptr, nullptr, &sc1);
        factory2->Release();
    }
    IDXGISwapChain4* sc4 = nullptr;
    if (SUCCEEDED(hr))
    {
        hr = sc1->QueryInterface(IID_PPV_ARGS(&sc4));
        sc1->Release();
    }
    if (FAILED(hr) || !sc4)
    {
        Log("dlssg: swap chain through Streamline failed (%08lX)", hr);
        g_sl.setFeatureLoaded(sl::kFeatureDLSS_G, false);
        return false;
    }
    g_sl.active = true;
    g_sl.mode = sl::DLSSGMode::eOff;
    g_sl.started = g_sl.prepared = false;
    *swapChain = sc4;
    Log("dlssg: DLSS frame generation swap chain %ux%u", desc->Width, desc->Height);
    return true;
}

void DlssgDestroySwapChain()
{
    if (!g_sl.active)
        return;
    sl::DLSSGOptions off{};
    off.mode = sl::DLSSGMode::eOff;
    slDLSSGSetOptions(kViewport, off);
    g_sl.mode = sl::DLSSGMode::eOff;
    g_sl.active = false;
    g_sl.started = g_sl.prepared = false;
    // The caller releases the swap chain (the proxy) after this; DLSS-G is unloaded when the next swap chain is
    // made without it (DlssgUnload) so its present queue is gone by then.
    Log("dlssg: DLSS frame generation swap chain closed");
}

void DlssgUnload()
{
    if (g_sl.initialized && !g_sl.active)
        g_sl.setFeatureLoaded(sl::kFeatureDLSS_G, false);
}

void DlssgFrameStart()
{
    if (!g_sl.active)
        return;
    g_sl.frameIndex++;
    if (g_sl.getNewFrameToken(g_sl.token, &g_sl.frameIndex) != sl::Result::eOk || !g_sl.token)
    {
        g_sl.started = false;
        return;
    }
    g_sl.started = true;
    g_sl.prepared = false;
    static const bool sleep = getenv("REGPU_DLSSG_NO_SLEEP") == nullptr;
    if (sleep)
        slReflexSleep(*g_sl.token);
    slPCLSetMarker(sl::PCLMarker::eSimulationStart, *g_sl.token);
    slPCLSetMarker(sl::PCLMarker::eSimulationEnd, *g_sl.token);
    slPCLSetMarker(sl::PCLMarker::eRenderSubmitStart, *g_sl.token);
}

bool DlssgPrepare(const FgFrame& f)
{
    if (!g_sl.active || !g_sl.started)
        return false;
    if (g_sl.prepared)
        return true;
    sl::Constants c{};
    sl::float4x4 identity{};
    for (uint32_t i = 0; i < 4; i++)
        identity.setRow(i, sl::float4(i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f, i == 3 ? 1.0f : 0.0f));
    c.cameraViewToClip = c.clipToCameraView = c.clipToLensClip = c.clipToPrevClip = c.prevClipToClip = identity;
    c.jitterOffset = sl::float2(f.jitterX, f.jitterY);
    // ReGPU's motion vectors are in UV units (x render size = pixels): Streamline wants [-1, 1] style values,
    // scaled by mvecScale to UV.
    c.mvecScale = sl::float2(f.motionScaleX / float(f.renderWidth), f.motionScaleY / float(f.renderHeight));
    c.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    c.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
    c.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
    c.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
    c.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
    c.cameraNear = 0.1f;
    c.cameraFar = 10000.0f;
    c.cameraFOV = 1.0f;
    c.cameraAspectRatio = float(f.renderWidth) / float(f.renderHeight ? f.renderHeight : 1);
    c.motionVectorsInvalidValue = 0.0f;
    c.depthInverted = f.depthInverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.reset = f.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    sl::Result r = g_sl.setConstants(c, *g_sl.token, kViewport);
    if (r != sl::Result::eOk)
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("dlssg: constants failed (%d)", int(r));
        return false;
    }
    // Copied by Streamline now (eOnlyValidNow: ReGPU reuses them next frame), in their current state.
    const sl::Extent extent{ 0, 0, f.renderWidth, f.renderHeight };
    sl::Resource depth(sl::ResourceType::eTex2d, f.depth, nullptr, nullptr, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    sl::Resource motion(sl::ResourceType::eTex2d, f.motion, nullptr, nullptr, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    const sl::ResourceTag tags[] = { sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &extent),
        sl::ResourceTag(&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &extent) };
    r = g_sl.setTagForFrame(*g_sl.token, kViewport, tags, uint32_t(std::size(tags)), f.list);
    if (r != sl::Result::eOk)
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("dlssg: tags failed (%d)", int(r));
        return false;
    }
    g_sl.prepared = true;
    return true;
}

void DlssgBeforePresent()
{
    if (!g_sl.active)
        return;
    const sl::DLSSGMode want = g_sl.prepared ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    if (want != g_sl.mode)
    {
        sl::DLSSGOptions o{};
        o.mode = want;
        o.numFramesToGenerate = 1;
        const sl::Result r = slDLSSGSetOptions(kViewport, o);
        if (r == sl::Result::eOk)
            g_sl.mode = want;
        else
        {
            static int logged = 0;
            if (logged++ < 3)
                Log("dlssg: options failed (%d)", int(r));
        }
    }
    if (g_sl.started)
    {
        slPCLSetMarker(sl::PCLMarker::eRenderSubmitEnd, *g_sl.token);
        slPCLSetMarker(sl::PCLMarker::ePresentStart, *g_sl.token);
    }
}

void DlssgAfterPresent()
{
    if (g_sl.active && g_sl.started)
        slPCLSetMarker(sl::PCLMarker::ePresentEnd, *g_sl.token);
    g_sl.started = g_sl.prepared = false;
}
