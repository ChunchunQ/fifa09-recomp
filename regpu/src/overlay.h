#pragma once
// [mk9] ReXGlue's ImGui overlays (the F1 friends panel, invite toasts, achievement toasts) on ReGPU.
//
// ReGPU has no ReXGlue presenter, so ReXApp runs its overlays in "detached" mode with the
// ImmediateDrawer the app returns from OnCreateImmediateDrawer: this one. It never draws on the UI
// thread: the app records ImGui's output there (mk9_regpu_overlay_capture, a UIDrawContext with no
// GPU behind it) and ReGPU's Present (Host::presentOverlay) replays the latest recording over the
// frame with its own command list on ReGPU's queue. Textures keep their pixels on the CPU and are
// uploaded at their first replay.
#include <cstdint>

#include <rex/ui/immediate_drawer.h>
#include <rex/ui/presenter.h>

namespace glue2gpu
{
// Host::presentOverlay.
void OverlayPresent(void* queue, void* back_buffer);
} // namespace glue2gpu

// Exports for the game (mk9_app.h looks them up in rexgpu-regpu.dll).
extern "C" __declspec(dllexport) rex::ui::ImmediateDrawer* mk9_regpu_create_overlay_drawer();
// Called at every Present with the back buffer size; returns false when nothing is to be drawn
// (no dialogs open). The game schedules a capture on its UI thread from it.
extern "C" __declspec(dllexport) void mk9_regpu_set_overlay_callback(bool (*callback)(void* user, uint32_t width,
                                                                                    uint32_t height),
                                                                   void* user);
// Records one ImGui frame: draw() runs ImGuiDrawer::Draw with the given context.
extern "C" __declspec(dllexport) void mk9_regpu_overlay_capture(rex::ui::ImmediateDrawer* drawer, uint32_t width,
                                                               uint32_t height,
                                                               void (*draw)(void* user, rex::ui::UIDrawContext& ctx),
                                                               void* user);
