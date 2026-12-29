// [mk9] ReGPU neural-rendering plugin interface: regpu-nr.dll.
//
// An optional DLL beside the renderer (rexgpu-regpu.dll) that runs a neural rendering pass (for example DLSS 5
// "neural rendering") on the game's own frame: the 3D scene after DLSS / DLAA / FSR, before the game's
// post-processing and HUD, with the depth and motion vectors ReGPU renders for its temporal upscalers.
// ReGPU loads it the first time Config::neural is on; no DLL = no pass (the setting then does nothing).
//
// A plugin exports four C functions (no C++ across the boundary):
//   int  RegpuNrVersion(void);                               // REGPU_NR_PLUGIN_VERSION it was built for
//   bool RegpuNrInit(const RegpuNrInit* init);               // once; false = unavailable (logged by the plugin)
//   bool RegpuNrEvaluate(const RegpuNrFrame* frame);         // every frame the setting is on
//   void RegpuNrShutdown(void);                              // at exit
// Evaluate records into frame->list (the renderer's command list, already in recording state) and returns
// true when frame->output holds the result; false keeps the frame as it was. It may change the list's
// descriptor heaps, root signatures and pipeline: ReGPU sets its own again afterwards. Resource states on entry
// (and expected on return): color, depth, motion D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
// D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE (color) / NON_PIXEL_SHADER_RESOURCE (depth, motion);
// output D3D12_RESOURCE_STATE_UNORDERED_ACCESS.
#pragma once
#include <stdint.h>

#include <d3d12.h>

#define REGPU_NR_PLUGIN_VERSION 1

struct RegpuNrInit
{
    uint32_t version;              // REGPU_NR_PLUGIN_VERSION
    ID3D12Device* device;
    ID3D12CommandQueue* queue;     // the queue the frame's list is submitted on
    void (*log)(const char* line); // into ReGPU's log (regpu.log)
};

struct RegpuNrFrame
{
    uint32_t version;                  // REGPU_NR_PLUGIN_VERSION
    ID3D12GraphicsCommandList* list;
    // The scene image after upscaling: output size, DXGI_FORMAT_R8G8B8A8_UNORM (SDR) or
    // DXGI_FORMAT_R16G16B16A16_FLOAT (hdr below).
    ID3D12Resource* color;
    // Where the result goes: same size and format as color, UAV-capable.
    ID3D12Resource* output;
    uint32_t width, height;            // of color / output
    // Depth (DXGI_FORMAT_R32_FLOAT) and motion (DXGI_FORMAT_R16G16_FLOAT: previous minus current position in UV
    // units) of the render: the top-left renderWidth x renderHeight of these textures.
    ID3D12Resource* depth;
    ID3D12Resource* motion;
    uint32_t renderWidth, renderHeight;
    float motionScaleX, motionScaleY;  // motion texture values -> render pixels
    float jitterX, jitterY;            // this frame's sub-pixel jitter, render pixels
    bool depthInverted;                // 1 = near, 0 = far
    bool hdr;
    bool reset;                        // camera cut / first frame: no history
    float frameTimeMs;
    float strength;                    // 0..1, the game's setting (Config::neuralStrength)
};
