// [wide] Screens wider than 16:9. ReGPU draws the picture as wide as the window; the match's own camera has to be told, or the game works out its shadows and what
// it leaves out at the sides for a 16:9 view. Every camera leaves through sub_82B71D08 (r3 = the view it fills in, r4 = the camera manager, r5 = which of its views): sub_82B28178
// writes +4 = half the width at distance 1, +8 = half the height. Only the width grows, so the height of the picture stays the game's.
// PORT_NO_WIDE_CAMERA=1: ReGPU alone.
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <windows.h>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

namespace {
float GetF(uint8_t* base, uint32_t a) {
  const uint32_t v = __builtin_bswap32(*reinterpret_cast<volatile uint32_t*>(base + a));
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void SetF(uint8_t* base, uint32_t a, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  *reinterpret_cast<volatile uint32_t*>(base + a) = __builtin_bswap32(v);
}
std::atomic<float> g_by{1.0f};  // how much wider the match is drawn
}  // namespace

REX_EXTERN(__imp__sub_82B71D08);
REX_EXTERN(sub_82B71D08) {
  using WideFn = float (*)();
  static const WideFn wide = [] {
    HMODULE m = GetModuleHandleW(L"rexgpu-regpu.dll");
    return m && !std::getenv("PORT_NO_WIDE_CAMERA") ? reinterpret_cast<WideFn>(GetProcAddress(m, "port_regpu_game_wide")) : nullptr;
  }();
  const uint32_t view = ctx.r3.u32, which = ctx.r5.u32;
  __imp__sub_82B71D08(ctx, base);
  const float by = wide ? wide() : 1.0f;  // 1 on a 16:9 screen
  g_by.store(by, std::memory_order_relaxed);
  if (by <= 1.0f) return;
  const float x = GetF(base, view + 4), y = GetF(base, view + 8);
  static uint32_t told = 0;
  if (which < 32 && !(told & 1u << which)) {
    told |= 1u << which;
    REXLOG_INFO("[wide] match camera {}: half width {}, half height {}, {} times as wide", which, x, y, by);
  }
  SetF(base, view + 4, x * by);
}
