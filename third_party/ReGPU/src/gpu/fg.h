#pragma once
// [mk9] Frame generation: a generated picture between two of the game's, presented by a swap chain of the vendor's.
// Needs ReGPU's depth and motion vectors, so DLSS / DLAA / FSR 3 must run. The game still runs at its own speed:
// only the screen gets more pictures. Both live in regpu-upscalers.dll (the vendors' SDKs stay out of the renderer):
// - AMD FSR frame generation (fsr3_fg.cpp, FSR SDK 2.4 FidelityFX API; amd_fidelityfx_framegeneration_dx12.dll),
//   any GPU: FidelityFX's frame-interpolation swap chain.
// - NVIDIA DLSS frame generation (dlssg.cpp, Streamline 2.14; sl.*.dll + nvngx_dlssg.dll), RTX 40/50: Streamline's
//   swap chain proxy, with Reflex.
#include <cstdint>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

struct FgFrame
{
    ID3D12GraphicsCommandList* list; // the real command list, executed before this frame's present
    ID3D12Resource *depth, *motion;  // NON_PIXEL_SHADER_RESOURCE; the render size in their top left
    uint32_t renderWidth, renderHeight;
    uint32_t displayWidth, displayHeight;           // the swap chain's buffers
    int32_t rectX, rectY, rectWidth, rectHeight;    // where the picture is in them (black bars outside)
    float jitterX, jitterY;                         // render pixels, as given to the upscaler
    float motionScaleX, motionScaleY;               // motion texture values to render pixels
    float frameTimeMs;
    bool reset, depthInverted;
};

// --- AMD FSR (fsr3_fg.cpp) ---
// The swap chain for `hwnd` made by FidelityFX (`desc` as for IDXGIFactory2::CreateSwapChainForHwnd). False when
// unavailable (regpu-upscalers.dll or amd_fidelityfx_framegeneration_dx12.dll missing).
bool FgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
    IDXGISwapChain4** swapChain);
// Ends frame generation and the swap chain's context (host GPU idle); the caller releases its references after.
void FgDestroySwapChain();
// This frame gets a generated picture before it: records frame generation's preparation into frame.list.
bool FgPrepare(ID3D12Device* device, const FgFrame& frame);
// Right before the swap chain's Present: a frame that had no FgPrepare is presented alone.
void FgBeforePresent();

// --- NVIDIA DLSS (dlssg.cpp) ---
// The swap chain made through Streamline with DLSS-G loaded. False when unavailable (no RTX 40/50, no hardware GPU
// scheduling, Streamline's DLLs missing or unsigned): see regpu.log's "dlssg:" lines.
bool DlssgCreateSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc,
    IDXGISwapChain4** swapChain);
// Turns DLSS-G off before the caller releases the swap chain; DlssgUnload after the release.
void DlssgDestroySwapChain();
void DlssgUnload();
// At the start of the renderer's frame: Streamline's frame token, Reflex sleep and markers.
void DlssgFrameStart();
// Constants and the depth / motion vectors for this frame (tagged on frame.list).
bool DlssgPrepare(const FgFrame& frame);
// Around the swap chain's Present.
void DlssgBeforePresent();
void DlssgAfterPresent();
