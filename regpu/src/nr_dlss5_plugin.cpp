// regpu-nr.dll: DLSS 5 neural rendering ("DLSSNR", NGX feature 18) for the ReGPU neural-rendering hook
// (third_party/ReGPU include/regpu/nr_plugin.h).
//
// The runtime, nvngx_dlssnr.dll, is NOT shipped: the player puts it beside fifa09.exe. Without it this plugin says
// so in regpu.log and the F1 row stays without effect.
//
// The public DLSS SDK has no DLSS 5 interface yet (the feature is NVSDK_NGX_Feature_Reserved18), and NVIDIA's
// NGX core only hands that feature to the titles it was released for. So, as the community tools do (RenoDX,
// Veyra, reuc-recomp), the plugin starts NGX for this device through the SDK as usual, then loads the
// runtime itself and calls its exported NGX entry points directly. The runtime asks for the name of the
// module that calls it and expects NGX's core: its GetModuleFileNameW import is pointed at a function that
// answers "nvngx.dll" for this plugin's own module (the caller) and the executable's; every other call goes to
// Windows. Init_Ext is given the application id the runtime accepts from NGX's core (as Veyra does).
//
// Inputs: the scene after DLSS / DLAA / FSR (jitter already resolved), depth and motion of the render. ReGPU
// turns DLAA on underneath when Upscaling is Off, so the colour is always anti-aliased.
#include <cstdlib>
#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>

#include <regpu/nr_plugin.h>

namespace
{
constexpr NVSDK_NGX_Feature kFeature = NVSDK_NGX_Feature_Reserved18; // DLSS 5 neural rendering
// The project id of this port (the same one regpu-upscalers.dll gives NGX for DLSS / DLAA).
constexpr char kProjectId[] = "6b3a9c2e-4f1d-4e8a-9b7c-2d5f8e1a3c47";
constexpr wchar_t kRuntime[] = L"nvngx_dlssnr.dll";
constexpr unsigned long long kCoreAppId = 0x0876232Cull; // what NGX's core passes the runtime's Init_Ext
constexpr uint32_t kFramesInFlight = 4; // features replaced at a resize are released this many evaluations later

RegpuNrInit g_init{};

void Log(const char* format, ...)
{
    if (!g_init.log)
        return;
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    std::string text = "dlss5: ";
    text += line;
    g_init.log(text.c_str());
}

void NVSDK_CONV NgxLog(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
    static std::atomic<int> lines{ 0 };
    if (lines.fetch_add(1) < 60 && g_init.log)
    {
        std::string text = "dlss5 ngx: ";
        text += message;
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        g_init.log(text.c_str());
    }
}

const char* ResultName(NVSDK_NGX_Result r)
{
    switch (r)
    {
    case NVSDK_NGX_Result_Success: return "Success";
    case NVSDK_NGX_Result_FAIL_FeatureNotSupported: return "FeatureNotSupported";
    case NVSDK_NGX_Result_FAIL_PlatformError: return "PlatformError";
    case NVSDK_NGX_Result_FAIL_FeatureAlreadyExists: return "FeatureAlreadyExists";
    case NVSDK_NGX_Result_FAIL_FeatureNotFound: return "FeatureNotFound";
    case NVSDK_NGX_Result_FAIL_InvalidParameter: return "InvalidParameter";
    case NVSDK_NGX_Result_FAIL_NotInitialized: return "NotInitialized";
    case NVSDK_NGX_Result_FAIL_UnsupportedInputFormat: return "UnsupportedInputFormat";
    case NVSDK_NGX_Result_FAIL_MissingInput: return "MissingInput";
    case NVSDK_NGX_Result_FAIL_UnableToInitializeFeature: return "UnableToInitializeFeature";
    case NVSDK_NGX_Result_FAIL_OutOfDate: return "OutOfDate";
    case NVSDK_NGX_Result_FAIL_OutOfGPUMemory: return "OutOfGPUMemory";
    case NVSDK_NGX_Result_FAIL_UnsupportedFormat: return "UnsupportedFormat";
    case NVSDK_NGX_Result_FAIL_Denied: return "Denied";
    case NVSDK_NGX_Result_FAIL_NotImplemented: return "NotImplemented";
    default: return "error";
    }
}

HMODULE SelfModule()
{
    static HMODULE self = [] {
        HMODULE h = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&SelfModule), &h);
        return h;
    }();
    return self;
}

// The runtime's view of "who calls me": NGX's core module, for this plugin's module and the executable's.
DWORD WINAPI RuntimeModuleName(HMODULE module, LPWSTR name, DWORD size)
{
    if (!module || (module != SelfModule() && module != GetModuleHandleW(nullptr)) || !name || !size)
        return GetModuleFileNameW(module, name, size);
    constexpr wchar_t core[] = L"nvngx.dll";
    constexpr DWORD length = DWORD(std::size(core) - 1);
    if (size <= length)
    {
        name[0] = 0;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    wmemcpy(name, core, length + 1);
    return length;
}

// Points `module`'s import of `function` (by name, any DLL) at `replacement`. false when it has no such import.
bool RedirectImport(HMODULE module, const char* function, void* replacement)
{
    auto* base = reinterpret_cast<uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const uint32_t imageSize = nt->OptionalHeader.SizeOfImage;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || dir.VirtualAddress >= imageSize)
        return false;
    for (auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
         reinterpret_cast<const uint8_t*>(desc + 1) <= base + imageSize && desc->Name; ++desc)
    {
        if (!desc->OriginalFirstThunk || desc->OriginalFirstThunk >= imageSize || !desc->FirstThunk || desc->FirstThunk >= imageSize)
            continue;
        const auto* lookup = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
        auto* bound = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
        for (; reinterpret_cast<const uint8_t*>(lookup + 1) <= base + imageSize && lookup->u1.AddressOfData; ++lookup, ++bound)
        {
            if (IMAGE_SNAP_BY_ORDINAL64(lookup->u1.Ordinal) || lookup->u1.AddressOfData >= imageSize)
                continue;
            const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + lookup->u1.AddressOfData);
            const size_t room = imageSize - size_t(lookup->u1.AddressOfData) - offsetof(IMAGE_IMPORT_BY_NAME, Name);
            if (strnlen(byName->Name, room) == room || strcmp(byName->Name, function) != 0)
                continue;
            DWORD old = 0;
            if (!VirtualProtect(&bound->u1.Function, sizeof(void*), PAGE_READWRITE, &old))
                return false;
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&bound->u1.Function), replacement);
            VirtualProtect(&bound->u1.Function, sizeof(void*), old, &old);
            return true;
        }
    }
    return false;
}

struct Runtime
{
    HMODULE module = nullptr;
    NVSDK_NGX_Result (NVSDK_CONV* init)(unsigned long long, const wchar_t*, ID3D12Device*, NVSDK_NGX_Version, const NVSDK_NGX_Parameter*) = nullptr;
    NVSDK_NGX_Result (NVSDK_CONV* create)(ID3D12GraphicsCommandList*, NVSDK_NGX_Feature, const NVSDK_NGX_Parameter*, NVSDK_NGX_Handle**) = nullptr;
    NVSDK_NGX_Result (NVSDK_CONV* evaluate)(ID3D12GraphicsCommandList*, const NVSDK_NGX_Handle*, const NVSDK_NGX_Parameter*, PFN_NVSDK_NGX_ProgressCallback) = nullptr;
    NVSDK_NGX_Result (NVSDK_CONV* release)(NVSDK_NGX_Handle*) = nullptr;
    NVSDK_NGX_Result (NVSDK_CONV* shutdown1)(ID3D12Device*) = nullptr;
    NVSDK_NGX_Result (NVSDK_CONV* shutdown)() = nullptr;
};

struct State
{
    Runtime rt;
    std::wstring dir; // this module's folder (the game's)
    bool sdkStarted = false, runtimeStarted = false;
    NVSDK_NGX_Parameter* createParams = nullptr;
    NVSDK_NGX_Parameter* evalParams = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    uint32_t width = 0, height = 0;           // the feature's size
    int preset = 0;                           // the feature's model (DLSSNR.Hint.Render.Preset)
    uint32_t failedWidth = 0, failedHeight = 0; // creation failed for this size: not retried every frame
    struct Old { NVSDK_NGX_Handle* handle; uint32_t evaluations; };
    std::vector<Old> retired;
    uint64_t evaluations = 0;
} g;

std::wstring ModuleFolder()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(SelfModule(), path, MAX_PATH);
    if (wchar_t* slash = wcsrchr(path, L'\\'))
        *slash = 0;
    return path;
}

template <class T>
bool Bind(T& function, const char* name)
{
    function = reinterpret_cast<T>(GetProcAddress(g.rt.module, name));
    if (!function)
        Log("nvngx_dlssnr.dll has no %s export (not a DLSS 5 runtime?)", name);
    return function != nullptr;
}

bool LoadRuntime()
{
    const std::wstring file = g.dir + L"\\" + kRuntime;
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        Log("nvngx_dlssnr.dll not found beside fifa09.exe: DLSS 5 off (it comes with the game: reinstall or update)");
        return false;
    }
    g.rt.module = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!g.rt.module)
    {
        Log("nvngx_dlssnr.dll could not be loaded (Windows error %lu)", GetLastError());
        return false;
    }
    bool ok = Bind(g.rt.init, "NVSDK_NGX_D3D12_Init_Ext") && Bind(g.rt.create, "NVSDK_NGX_D3D12_CreateFeature") &&
              Bind(g.rt.evaluate, "NVSDK_NGX_D3D12_EvaluateFeature") && Bind(g.rt.release, "NVSDK_NGX_D3D12_ReleaseFeature");
    g.rt.shutdown1 = reinterpret_cast<decltype(g.rt.shutdown1)>(GetProcAddress(g.rt.module, "NVSDK_NGX_D3D12_Shutdown1"));
    g.rt.shutdown = reinterpret_cast<decltype(g.rt.shutdown)>(GetProcAddress(g.rt.module, "NVSDK_NGX_D3D12_Shutdown"));
    if (ok && !RedirectImport(g.rt.module, "GetModuleFileNameW", reinterpret_cast<void*>(&RuntimeModuleName)))
    {
        Log("nvngx_dlssnr.dll: its GetModuleFileNameW import was not found (unknown runtime build)");
        ok = false;
    }
    if (!ok)
    {
        FreeLibrary(g.rt.module);
        g.rt = {};
    }
    return ok;
}

void ReleaseRetired(bool all)
{
    for (size_t i = 0; i < g.retired.size();)
    {
        if (all || g.evaluations - g.retired[i].evaluations >= kFramesInFlight)
        {
            g.rt.release(g.retired[i].handle);
            g.retired.erase(g.retired.begin() + ptrdiff_t(i));
        }
        else
            ++i;
    }
}

void SetResource(NVSDK_NGX_Parameter* p, const char* name, ID3D12Resource* resource, uint32_t width, uint32_t height)
{
    const std::string base = name;
    NVSDK_NGX_Parameter_SetD3d12Resource(p, name, resource);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectBaseX").c_str(), 0);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectBaseY").c_str(), 0);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectWidth").c_str(), width);
    NVSDK_NGX_Parameter_SetUI(p, (base + "SubrectHeight").c_str(), height);
}

// The runtime asks for the ratio of its input to its output: always 1 here (it runs on the final-size scene).
NVSDK_NGX_Result NVSDK_CONV ScalingRatio(NVSDK_NGX_Parameter* p)
{
    if (p)
        NVSDK_NGX_Parameter_SetF(p, "DLSSNR.ScalingRatio", 1.0f);
    return NVSDK_NGX_Result_Success;
}

// The model: 2 = fast (default), 1 = full. REGPU_NR_PRESET is set by the game's F1 row (DLSS5 NR: Fast / Full) through
// the process environment (GetEnvironmentVariable, not getenv: the CRT keeps its own copy), read every frame.
int CurrentPreset()
{
    char v[8] = {};
    const DWORD n = GetEnvironmentVariableA("REGPU_NR_PRESET", v, sizeof(v));
    return n && n < sizeof(v) && atoi(v) == 1 ? 1 : 2;
}

bool CreateFeature(ID3D12GraphicsCommandList* list, uint32_t width, uint32_t height)
{
    if (g.feature)
    {
        g.retired.push_back({ g.feature, uint32_t(g.evaluations) });
        g.feature = nullptr;
    }
    NVSDK_NGX_Parameter* p = g.createParams;
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_CreationNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_VisibilityNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Width, width);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Height, height);
    for (const char* w : { "DLSSNR.Width", "DLSSNR.InputWidth", "DLSSNR.OutputWidth", "DLSSNR.Output.Width" })
        NVSDK_NGX_Parameter_SetUI(p, w, width);
    for (const char* h : { "DLSSNR.Height", "DLSSNR.InputHeight", "DLSSNR.OutputHeight", "DLSSNR.Output.Height" })
        NVSDK_NGX_Parameter_SetUI(p, h, height);
    NVSDK_NGX_Parameter_SetUI(p, "DLSSNR.Upscaling", 0); // same size in and out
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.Scale", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.ScalingRatio", 1.0f);
    NVSDK_NGX_Parameter_SetVoidPointer(p, "DLSSNRComputeScalingRatioCallback", reinterpret_cast<void*>(&ScalingRatio));
    // The fast model (2) by default: ~4 ms less per frame at 2560x1440 than the full model (1) and close to it in
    // look (measured 26 Nov). F1 "Full" sets REGPU_NR_PRESET=1.
    const int preset = CurrentPreset();
    g.preset = preset;
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.Hint.Render.Preset", preset);
    NVSDK_NGX_Parameter_SetI(p, NVSDK_NGX_Parameter_PerfQualityValue, 1);
    const NVSDK_NGX_Result r = g.rt.create(list, kFeature, p, &g.feature);
    if (NVSDK_NGX_FAILED(r) || !g.feature)
    {
        g.feature = nullptr;
        g.failedWidth = width;
        g.failedHeight = height;
        Log("could not start at %ux%u: %s (%08X)%s", width, height, ResultName(r), unsigned(r),
            r == NVSDK_NGX_Result_FAIL_FeatureNotSupported || r == NVSDK_NGX_Result_FAIL_UnableToInitializeFeature
                ? " - this nvngx_dlssnr.dll may not support this GPU (NVIDIA's own build needs an RTX 50)" : "");
        return false;
    }
    g.width = width;
    g.height = height;
    Log("running at %ux%u (%s model)", width, height, preset == 1 ? "full" : "fast");
    return true;
}
}

extern "C" __declspec(dllexport) int RegpuNrVersion() { return REGPU_NR_PLUGIN_VERSION; }

extern "C" __declspec(dllexport) bool RegpuNrInit(const RegpuNrInit* init)
{
    g_init = *init;
    g.dir = ModuleFolder();
    if (!LoadRuntime())
        return false;
    static const wchar_t* paths[1];
    paths[0] = g.dir.c_str();
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo.Path = paths;
    info.PathListInfo.Length = 1;
    info.LoggingInfo.LoggingCallback = &NgxLog;
    info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
    wchar_t data[MAX_PATH] = L".";
    GetTempPathW(MAX_PATH, data);
    NVSDK_NGX_Result r = NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", data, init->device, &info);
    if (NVSDK_NGX_FAILED(r))
    {
        Log("NGX could not start (%s, %08X): not an NVIDIA RTX GPU / driver", ResultName(r), unsigned(r));
        return false;
    }
    g.sdkStarted = true;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_D3D12_AllocateParameters(&g.createParams)) || !g.createParams ||
        NVSDK_NGX_FAILED(NVSDK_NGX_D3D12_AllocateParameters(&g.evalParams)) || !g.evalParams)
    {
        Log("NGX parameter blocks could not be allocated");
        return false;
    }
    r = g.rt.init(kCoreAppId, g.dir.c_str(), init->device, NVSDK_NGX_Version_API, nullptr);
    if (NVSDK_NGX_FAILED(r))
    {
        Log("nvngx_dlssnr.dll could not start (%s, %08X)", ResultName(r), unsigned(r));
        return false;
    }
    g.runtimeStarted = true;
    Log("nvngx_dlssnr.dll loaded");
    return true;
}

extern "C" __declspec(dllexport) bool RegpuNrEvaluate(const RegpuNrFrame* f)
{
    if (!g.runtimeStarted || f->version != REGPU_NR_PLUGIN_VERSION)
        return false;
    ++g.evaluations;
    ReleaseRetired(false);
    const bool modelChanged = g.feature && g.preset != CurrentPreset();
    if (!g.feature || g.width != f->width || g.height != f->height || modelChanged)
    {
        if (!modelChanged && g.failedWidth == f->width && g.failedHeight == f->height)
            return false;
        if (!CreateFeature(f->list, f->width, f->height))
            return false;
    }
    NVSDK_NGX_Parameter* p = g.evalParams;
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_CreationNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_VisibilityNodeMask, 1);
    SetResource(p, "DLSSNR.Color", f->color, f->width, f->height);
    SetResource(p, "DLSSNR.Output", f->output, f->width, f->height);
    SetResource(p, "DLSSNR.Depth", f->depth, f->renderWidth, f->renderHeight);
    SetResource(p, "DLSSNR.MVec", f->motion, f->renderWidth, f->renderHeight);
    // The colour is the upscaler's output: no jitter left in it. Motion: texture values -> colour pixels.
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.JitterOffsetX", 0.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.JitterOffsetY", 0.0f);
    const float toColorX = f->renderWidth ? float(f->width) / float(f->renderWidth) : 1.0f;
    const float toColorY = f->renderHeight ? float(f->height) / float(f->renderHeight) : 1.0f;
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.MVecScaleX", f->motionScaleX * toColorX);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.MVecScaleY", f->motionScaleY * toColorY);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.DepthInverted", f->depthInverted ? 1 : 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.Reset", f->reset ? 1 : 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.Enabled", 1);
    const float strength = f->strength < 0.0f ? 0.0f : f->strength > 1.0f ? 1.0f : f->strength;
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.Intensity", strength);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.GlobalToneStrength", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.LocalToneStrength", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.LocalStructureStrength", 1.0f);
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.SkinStructureStrength", 1.0f);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.UseAutoMask", 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.MaskBlendMode", 0);
    NVSDK_NGX_Parameter_SetUI(p, "DLSSNR.Style", 0);
    NVSDK_NGX_Parameter_SetI(p, "DLSSNR.UICorrection", 0); // the HUD is drawn after this pass
    NVSDK_NGX_Parameter_SetF(p, "DLSSNR.ScalingRatio", 1.0f);
    const NVSDK_NGX_Result r = g.rt.evaluate(f->list, g.feature, p, nullptr);
    if (NVSDK_NGX_FAILED(r))
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("evaluate failed: %s (%08X)", ResultName(r), unsigned(r));
        return false;
    }
    return true;
}

extern "C" __declspec(dllexport) void RegpuNrShutdown()
{
    if (g.runtimeStarted)
    {
        ReleaseRetired(true);
        if (g.feature)
            g.rt.release(g.feature);
        g.feature = nullptr;
        if (g.rt.shutdown1)
            g.rt.shutdown1(g_init.device);
        else if (g.rt.shutdown)
            g.rt.shutdown();
        g.runtimeStarted = false;
    }
    if (g.createParams)
        NVSDK_NGX_D3D12_DestroyParameters(g.createParams);
    if (g.evalParams)
        NVSDK_NGX_D3D12_DestroyParameters(g.evalParams);
    g.createParams = g.evalParams = nullptr;
    // NGX itself stays up: regpu-upscalers.dll shares it for DLSS / DLAA in this process.
}
