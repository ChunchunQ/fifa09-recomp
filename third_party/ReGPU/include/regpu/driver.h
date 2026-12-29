#pragma once
// For hosts whose kernel already implements the Vd* video exports (ReXGlue): the GPU services
// those exports reach. A XenonRecomp port doesn't need this; ReGPU provides the exports itself
// (REGPU_GUEST_EXPORTS).
#include <cstdint>

namespace regpu::driver
{
// VdInitializeRingBuffer: ptr is the ring's physical address, its size 1 << (sizeLog2 + 3) bytes.
void InitializeRingBuffer(uint32_t ptr, uint32_t sizeLog2);
// VdEnableRingBufferRPtrWriteBack: ptr is the physical address the read pointer is copied to.
void EnableReadPointerWriteBack(uint32_t ptr, uint32_t blockSizeLog2);
// VdSetGraphicsInterruptCallback. Starts ReGPU's interrupt and command processor threads.
void SetInterruptCallback(uint32_t callback, uint32_t userData);

// The guest's vblank rate, for a host whose VdQueryVideoMode reports its own refresh rate: the
// title paces itself by it. 0 returns to ReGPU's own (twice the frame cap, 120-720 Hz).
void SetRefreshRate(double hz);

// Sets a REGPU_* live switch, for a host that needs one on by default. Unlike setting the
// environment variable, this also reaches switches read when the library loads.
void SetSwitch(const char* name, bool on);

// Sleeps until ReGPU writes something the title may wait for (a fence, the read pointer), at most `ms`; returns at once when
// *word is not `raw` any more (both as they lie in guest memory, big-endian). For a port's hook in D3D's fence wait loop,
// which never sleeps on its own: docs in the port kit (GRAPHICS.md, [fencewait]).
void WaitForGpuWrite(const volatile uint32_t* word, uint32_t raw, uint32_t ms);

// [cmdwait] Waits until the command processor has read all the title has queued, at most `ms` milliseconds; false: not in that time. For a title
// that rewrites one picture with the CPU again and again and draws it in between without waiting for the GPU (FIFA 09: one sheet of letters for
// all shirt names, a new name every second or third frame): on the console the GPU is never that late. A port's hook calls it before the write.
bool WaitForCommands(uint32_t ms);

// The register file (guest 0x7FC80000 + index * 4), for the host's MMIO handler. Without
// REGPU_GUEST_EXPORTS the registers live in host memory, so guest accesses must come here.
uint32_t ReadRegister(uint32_t index);
void WriteRegister(uint32_t index, uint32_t value);
} // namespace regpu::driver
