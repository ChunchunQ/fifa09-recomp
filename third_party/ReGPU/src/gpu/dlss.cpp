// NVIDIA DLSS (Super Resolution, and DLAA at native scale) through NGX. The renderer hands
// over the scene's colour, depth and motion vectors at render size and gets the upscaled
// image in the output texture (see TemporalEvaluate in renderer.cpp). Needs nvngx_dlss.dll
// next to the executable (copied there by the build) and an RTX GPU.
#include "gpu/dlss.h"

#include <windows.h>

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>

#include "log.h"

namespace
{
struct Dlss
{
    bool tried = false, available = false;
    ID3D12Device* device = nullptr;
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    DlssSetup setup{};
    unsigned preset = 0; // [dlaapreset]
} g_dlss;

// Made up for this port (NGX wants a GUID-shaped project id).
const char kProjectId[] = "6b3a9c2e-4f1d-4e8a-9b7c-2d5f8e1a3c47";

// [mk9] NGX's own messages (errors and warnings) in the renderer's log.
void NVSDK_CONV NgxLog(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
    static int lines = 0;
    if (lines++ < 40)
        Log("ngx: %s", message);
}
}

bool DlssInit(ID3D12Device* device)
{
    if (g_dlss.tried)
        return g_dlss.available;
    g_dlss.tried = true;
    g_dlss.device = device;
    wchar_t path[MAX_PATH] = L".";
    GetTempPathW(MAX_PATH, path);
    // [mk9] nvngx_dlss.dll is looked for beside this module too (the game's folder), not only beside the exe.
    static wchar_t dir[MAX_PATH] = L".";
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&DlssInit), &self);
    GetModuleFileNameW(self, dir, MAX_PATH);
    if (wchar_t* slash = wcsrchr(dir, L'\\'))
        *slash = 0;
    static const wchar_t* paths[] = { dir };
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo.Path = paths;
    info.PathListInfo.Length = 1;
    info.LoggingInfo.LoggingCallback = &NgxLog;
    info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
    NVSDK_NGX_Result r = NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", path, device, &info);
    if (NVSDK_NGX_FAILED(r))
    {
        Log("dlss: NGX init failed (%08X): not an NVIDIA RTX GPU or driver, or nvngx_dlss.dll missing", unsigned(r));
        return false;
    }
    r = NVSDK_NGX_D3D12_GetCapabilityParameters(&g_dlss.params);
    int supported = 0, needsUpdate = 0, initResult = 0;
    if (NVSDK_NGX_SUCCEED(r))
    {
        NVSDK_NGX_Parameter_GetI(g_dlss.params, NVSDK_NGX_Parameter_SuperSampling_Available, &supported);
        NVSDK_NGX_Parameter_GetI(g_dlss.params, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsUpdate);
        NVSDK_NGX_Parameter_GetI(g_dlss.params, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &initResult);
    }
    if (!supported)
    {
        Log("dlss: not available on this GPU%s (capability %08X, feature init %08X, dll folder %ls)",
            needsUpdate ? " (needs a newer driver)" : "", unsigned(r), unsigned(initResult), dir);
        return false;
    }
    g_dlss.available = true;
    Log("dlss: ready");
    return true;
}

bool DlssEvaluate(ID3D12GraphicsCommandList* list, const DlssSetup& setup, const DlssFrame& frame)
{
    if (!g_dlss.available)
        return false;
    // (Re)create the feature when its sizes, quality or HDR mode change.
    // [dlaapreset] NVIDIA's render preset (model): REGPU_DLSS_PRESET=<letter> for every mode, REGPU_DLAA_PRESET=<letter> for DLAA
    // alone (a port's choice); read every frame, not set: the DLL's own choice per mode. FIFA 08, 23 Dec 2026: the default K (and J)
    // draws dark vertical lines over jittered grass in DLAA for some frames after a camera change; M, L and F do not.
    const char* presetEnv = getenv("REGPU_DLSS_PRESET");
    if ((!presetEnv || !*presetEnv) && setup.quality == 0)
        presetEnv = getenv("REGPU_DLAA_PRESET");
    const unsigned preset = presetEnv && *presetEnv >= 'A' && *presetEnv <= 'O' ? unsigned(*presetEnv - 'A' + 1) : 0;
    const bool presetChanged = preset != g_dlss.preset;
    g_dlss.preset = preset;
    if (!g_dlss.feature || presetChanged || !(setup == g_dlss.setup))
    {
        if (g_dlss.feature)
        {
            NVSDK_NGX_D3D12_ReleaseFeature(g_dlss.feature);
            g_dlss.feature = nullptr;
        }
        static const NVSDK_NGX_PerfQuality_Value qualities[] = { NVSDK_NGX_PerfQuality_Value_DLAA, NVSDK_NGX_PerfQuality_Value_MaxQuality,
            NVSDK_NGX_PerfQuality_Value_Balanced, NVSDK_NGX_PerfQuality_Value_MaxPerf, NVSDK_NGX_PerfQuality_Value_UltraPerformance };
        NVSDK_NGX_DLSS_Create_Params create{};
        create.Feature.InWidth = setup.renderWidth;
        create.Feature.InHeight = setup.renderHeight;
        create.Feature.InTargetWidth = setup.outputWidth;
        create.Feature.InTargetHeight = setup.outputHeight;
        create.Feature.InPerfQualityValue = qualities[setup.quality > 4 ? 1 : setup.quality];
        create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure |
            (setup.depthInverted ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted : 0) | (setup.hdr ? NVSDK_NGX_DLSS_Feature_Flags_IsHDR : 0);
        for (const char* hint : { NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                 NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                 NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance })
            NVSDK_NGX_Parameter_SetUI(g_dlss.params, hint, g_dlss.preset);
        const NVSDK_NGX_Result r = NGX_D3D12_CREATE_DLSS_EXT(list, 1, 1, &g_dlss.feature, g_dlss.params, &create);
        if (NVSDK_NGX_FAILED(r))
        {
            Log("dlss: create failed (%08X) for %ux%u -> %ux%u", unsigned(r), setup.renderWidth, setup.renderHeight, setup.outputWidth,
                setup.outputHeight);
            g_dlss.available = false;
            return false;
        }
        g_dlss.setup = setup;
        const char presetName[2] = { char(preset ? 'A' + preset - 1 : 0), 0 };
        Log("dlss: %ux%u -> %ux%u, quality %u%s, preset %s", setup.renderWidth, setup.renderHeight, setup.outputWidth, setup.outputHeight, setup.quality,
            setup.hdr ? ", HDR" : "", preset ? presetName : "default");
    }
    NVSDK_NGX_D3D12_DLSS_Eval_Params eval{};
    eval.Feature.pInColor = frame.color;
    eval.Feature.pInOutput = frame.output;
    eval.pInDepth = frame.depth;
    eval.pInMotionVectors = frame.motion;
    eval.InJitterOffsetX = frame.jitterX;
    eval.InJitterOffsetY = frame.jitterY;
    eval.InRenderSubrectDimensions = { setup.renderWidth, setup.renderHeight };
    eval.InReset = frame.reset ? 1 : 0;
    eval.InMVScaleX = frame.motionScaleX;
    eval.InMVScaleY = frame.motionScaleY;
    eval.InFrameTimeDeltaInMsec = frame.frameTimeMs;
    const NVSDK_NGX_Result r = NGX_D3D12_EVALUATE_DLSS_EXT(list, g_dlss.feature, g_dlss.params, &eval);
    if (NVSDK_NGX_FAILED(r))
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("dlss: evaluate failed (%08X)", unsigned(r));
        return false;
    }
    return true;
}
