// [mk9] AMD FSR frame generation through the FidelityFX API (see fg.h). Built into regpu-upscalers.dll with FSR 3
// (REGPU_FSR3); the loader (amd_fidelityfx_loader_dx12.dll) finds amd_fidelityfx_framegeneration_dx12.dll in the
// same folder.
//
// Per presented frame: EvaluateTemporal (after DLSS / DLAA / FSR) calls FgPrepare, which configures frame generation
// for this frame and records its preparation (depth + motion vectors) into the frame's command list; the swap chain's
// Present then generates the picture between the previous frame and this one and paces both. A frame without the
// temporal path (no depth or motion: menus before a fight, a failed upscale) is configured with generation off.
// frameID counts presents and must go up by exactly one each time; a gap resets frame generation.
#include "gpu/fg.h"

#include <cstdlib>

#include <ffx_api.h>
#include <ffx_framegeneration.h>
#include <dx12/ffx_api_dx12.h>
#include <dx12/ffx_api_framegeneration_dx12.h>

#include "log.h"

namespace
{
struct Fg
{
    ffxContext swapChainContext = nullptr;
    ffxContext context = nullptr;
    IDXGISwapChain4* swapChain = nullptr; // the presenter's reference
    uint64_t frameId = 0;
    bool prepared = false;   // FgPrepare ran since the last present
    bool generating = false; // the last configure turned generation on
    bool failed = false;     // the context could not be made: not tried again
    uint32_t displayWidth = 0, displayHeight = 0;
    bool depthInverted = true;
} g_fg;

ffxReturnCode_t Generate(ffxDispatchDescFrameGeneration* params, void* user)
{
    return ffxDispatch(static_cast<ffxContext*>(user), &params->header);
}

bool Configure(bool generate, int32_t x, int32_t y, int32_t w, int32_t h)
{
    ffxConfigureDescFrameGeneration c{};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = g_fg.swapChain;
    c.frameGenerationEnabled = generate;
    c.frameGenerationCallback = generate ? &Generate : nullptr;
    c.frameGenerationCallbackUserContext = generate ? &g_fg.context : nullptr;
    c.presentCallback = nullptr; // FidelityFX's own (no separate UI image: the HUD is in the picture)
    c.HUDLessColor = FfxApiResource{};
    c.allowAsyncWorkloads = false;
    c.onlyPresentGenerated = false;
    // REGPU_FG_DEBUG=1: FidelityFX's tear and pacing lines on the screen.
    static const bool debug = getenv("REGPU_FG_DEBUG") != nullptr;
    c.flags = debug ? (FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_TEAR_LINES | FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_PACING_LINES) : 0u;
    c.generationRect = { x, y, w, h };
    c.frameID = g_fg.frameId;
    const ffxReturnCode_t r = ffxConfigure(&g_fg.context, &c.header);
    g_fg.generating = generate && r == FFX_API_RETURN_OK;
    if (r != FFX_API_RETURN_OK)
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("fg: configure failed (%d)", int(r));
    }
    return r == FFX_API_RETURN_OK;
}

void DestroyContext()
{
    if (!g_fg.context)
        return;
    g_fg.frameId++;
    Configure(false, 0, 0, int32_t(g_fg.displayWidth), int32_t(g_fg.displayHeight));
    ffxDestroyContext(&g_fg.context, nullptr);
    g_fg.context = nullptr;
    g_fg.generating = false;
}

bool EnsureContext(ID3D12Device* device, const FgFrame& f)
{
    if (g_fg.context && g_fg.displayWidth == f.displayWidth && g_fg.displayHeight == f.displayHeight &&
        g_fg.depthInverted == f.depthInverted)
        return true;
    if (g_fg.failed)
        return false;
    DestroyContext();
    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = device;
    ffxCreateContextDescFrameGenerationVersion version{};
    version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
    version.version = FFX_FRAMEGENERATION_VERSION;
    backend.header.pNext = &version.header;
    ffxCreateContextDescFrameGeneration create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    create.header.pNext = &backend.header;
    create.flags = f.depthInverted ? FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED : 0u;
    create.displaySize = { f.displayWidth, f.displayHeight };
    // The render size changes with the DLSS / FSR quality; the display size covers all of them.
    create.maxRenderSize = { f.displayWidth, f.displayHeight };
    create.backBufferFormat = FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    const ffxReturnCode_t r = ffxCreateContext(&g_fg.context, &create.header, nullptr);
    if (r != FFX_API_RETURN_OK)
    {
        Log("fg: frame generation context failed (%d): amd_fidelityfx_framegeneration_dx12.dll missing or too old?", int(r));
        g_fg.context = nullptr;
        g_fg.failed = true;
        return false;
    }
    g_fg.displayWidth = f.displayWidth;
    g_fg.displayHeight = f.displayHeight;
    g_fg.depthInverted = f.depthInverted;
    Log("fg: frame generation %ux%u", f.displayWidth, f.displayHeight);
    return true;
}
}

bool FgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
    IDXGISwapChain4** swapChain)
{
    *swapChain = nullptr;
    if (g_fg.swapChainContext)
        FgDestroySwapChain();
    DXGI_SWAP_CHAIN_DESC1 d = *desc;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen{};
    fullscreen.Windowed = TRUE; // borderless: never exclusive fullscreen
    ffxCreateContextDescFrameGenerationSwapChainVersionDX12 version{};
    version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;
    version.version = FFX_FRAMEGENERATION_SWAPCHAIN_DX12_VERSION;
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 c{};
    c.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
    c.header.pNext = &version.header;
    IDXGISwapChain4* sc = nullptr;
    c.swapchain = &sc;
    c.hwnd = hwnd;
    c.desc = &d;
    c.fullscreenDesc = &fullscreen;
    c.dxgiFactory = factory;
    c.gameQueue = queue;
    const ffxReturnCode_t r = ffxCreateContext(&g_fg.swapChainContext, &c.header, nullptr);
    if (r != FFX_API_RETURN_OK || !sc)
    {
        Log("fg: frame generation swap chain failed (%d): amd_fidelityfx_framegeneration_dx12.dll missing?", int(r));
        if (g_fg.swapChainContext)
            ffxDestroyContext(&g_fg.swapChainContext, nullptr);
        g_fg.swapChainContext = nullptr;
        return false;
    }
    g_fg.swapChain = sc;
    g_fg.frameId = 0;
    g_fg.prepared = g_fg.generating = false;
    *swapChain = sc;
    Log("fg: frame generation swap chain %ux%u", d.Width, d.Height);
    return true;
}

void FgDestroySwapChain()
{
    if (!g_fg.swapChainContext)
        return;
    DestroyContext();
    ffxDispatchDescFrameGenerationSwapChainWaitForPresentsDX12 wait{};
    wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_WAIT_FOR_PRESENTS_DX12;
    ffxDispatch(&g_fg.swapChainContext, &wait.header);
    ffxDestroyContext(&g_fg.swapChainContext, nullptr);
    g_fg.swapChainContext = nullptr;
    g_fg.swapChain = nullptr;
    g_fg.prepared = g_fg.generating = false;
    Log("fg: frame generation swap chain closed");
}

bool FgPrepare(ID3D12Device* device, const FgFrame& f)
{
    if (!g_fg.swapChainContext)
        return false;
    if (g_fg.prepared) // (a second scene this frame)
        return g_fg.generating;
    if (!EnsureContext(device, f))
        return false;
    g_fg.frameId++;
    g_fg.prepared = true;
    if (!Configure(true, f.rectX, f.rectY, f.rectWidth, f.rectHeight))
        return false;
    ffxDispatchDescFrameGenerationPrepareV2 p{};
    p.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    p.frameID = g_fg.frameId;
    p.flags = 0;
    p.commandList = f.list;
    p.renderSize = { f.renderWidth, f.renderHeight };
    p.jitterOffset = { f.jitterX, f.jitterY };
    p.motionVectorScale = { f.motionScaleX, f.motionScaleY };
    p.frameTimeDelta = f.frameTimeMs;
    p.reset = f.reset;
    // The game's camera is unknown here; typical values (as for the FSR 3 upscaler).
    p.cameraNear = 0.1f;
    p.cameraFar = 10000.0f;
    p.cameraFovAngleVertical = 1.0f;
    p.viewSpaceToMetersFactor = 1.0f;
    p.depth = ffxApiGetResourceDX12(f.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    p.motionVectors = ffxApiGetResourceDX12(f.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    p.cameraUp[1] = 1.0f;
    p.cameraRight[0] = 1.0f;
    p.cameraForward[2] = 1.0f;
    const ffxReturnCode_t r = ffxDispatch(&g_fg.context, &p.header);
    if (r != FFX_API_RETURN_OK)
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("fg: prepare failed (%d)", int(r));
        // Nothing to generate from: this frame goes out alone.
        Configure(false, f.rectX, f.rectY, f.rectWidth, f.rectHeight);
        return false;
    }
    return true;
}

void FgBeforePresent()
{
    if (g_fg.context && !g_fg.prepared && g_fg.generating)
    {
        g_fg.frameId++;
        Configure(false, 0, 0, int32_t(g_fg.displayWidth), int32_t(g_fg.displayHeight));
    }
    g_fg.prepared = false;
}
