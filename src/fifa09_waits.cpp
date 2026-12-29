// Two threads of this game waited in loops that never sleep,
// a whole core each: D3D's wait for the graphics card (sub_822F51B8) and the main loop's
// limiter (sub_82309B78: reads the time base until [r3+0] + [r3+24] / r4). Both sleep now; the game's own checks run as before.
#include <rex/cvar.h>

#include "port_fps.h"

REXCVAR_DEFINE_BOOL(fifa09_fence_sleep, true, "Fifa09", "The render thread sleeps while it waits for the graphics card instead of burning a core");
REXCVAR_DEFINE_BOOL(fifa09_limiter_sleep, true, "Fifa09", "The main loop's limiter sleeps instead of burning a core");

PORT_FENCE_WAIT(sub_822F51B8, 10896, 8)

namespace {
uint64_t Load64(uint8_t* base, uint32_t a) {
  return __builtin_bswap64(*reinterpret_cast<volatile uint64_t*>(base + a + (a >= 0xE0000000u ? 0x1000u : 0u)));
}
}  // namespace

REX_EXTERN(__imp__sub_82309B78);
REX_EXTERN(sub_82309B78) {
  const int64_t rate = ctx.r4.s32;
  if (rate > 0 && REXCVAR_GET(fifa09_limiter_sleep)) {
    const uint32_t t = ctx.r3.u32;
    port::fps::SleepUntilTicks(uint64_t(int64_t(Load64(base, t + 24)) / rate) + Load64(base, t));
  }
  __imp__sub_82309B78(ctx, base);
}

