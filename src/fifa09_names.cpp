// [shirtnames] Shirt names with letters of the next name ("KILE" for KING, "BAEN" for BALE; 27 Dec 2026). While a match loads the game makes a
// picture of every shirt name: it writes the letters into one sheet (512x256, one byte a pixel) with the processor, draws a few quads from it, and two
// or three frames later writes the next name's letters into the same sheet. It never asks whether the graphics card has read the sheet: on the
// console it always had. Here the renderer can be some frames late (a busy PC, shaders being built), and then reads letters of the next name.
// So before the game writes into the sheet (sub_82926078 clears it, sub_82926400 draws letters into it) wait until all queued drawing has been read.
// Test: REGPU_TEST_LAG=60 in a ReGPU with the test code made ten of 22 names wrong without this.
#include <atomic>
#include <chrono>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include <windows.h>

REXCVAR_DEFINE_BOOL(fifa09_name_wait, true, "Fifa09", "Wait for the renderer before the sheet of letters for shirt names is written again");

namespace {
void WaitForRenderer() {
  if (!REXCVAR_GET(fifa09_name_wait)) return;
  using Fn = bool (*)(uint32_t);
  static const Fn wait = [] {
    const HMODULE m = GetModuleHandleW(L"rexgpu-regpu.dll");
    const Fn f = m ? reinterpret_cast<Fn>(GetProcAddress(m, "port_regpu_wait_commands")) : nullptr;
    REXLOG_INFO("[shirtnames] {}", f ? "on" : "off (no ReGPU)");
    return f;
  }();
  if (!wait) return;
  const auto t = std::chrono::steady_clock::now();
  const bool ok = wait(500);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
  static std::atomic<int> said{0};
  if ((!ok || ms > 20.0) && said++ < 40) REXLOG_INFO("[shirtnames] waited {:.1f} ms for the renderer{}", ms, ok ? "" : ", gave up");
}
}  // namespace

REX_EXTERN(__imp__sub_82926078);
REX_EXTERN(sub_82926078) {
  WaitForRenderer();
  __imp__sub_82926078(ctx, base);
}

REX_EXTERN(__imp__sub_82926400);
REX_EXTERN(sub_82926400) {
  WaitForRenderer();
  __imp__sub_82926400(ctx, base);
}
