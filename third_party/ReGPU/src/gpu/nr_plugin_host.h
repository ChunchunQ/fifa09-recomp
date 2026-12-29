#pragma once
// [mk9] The renderer's side of regpu-nr.dll (nr_plugin.cpp; interface: include/regpu/nr_plugin.h).
#include <regpu/nr_plugin.h>

// Loads and starts the plugin on first call; false without it (or when it cannot run on this PC).
bool NrPluginReady(ID3D12Device* device, ID3D12CommandQueue* queue);
// Records the pass; true when frame.output holds the result.
bool NrPluginEvaluate(const RegpuNrFrame& frame);
void NrPluginShutdown();
