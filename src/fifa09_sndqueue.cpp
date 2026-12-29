// [sndqueue] The sound engine's command queue has no end check. Every sound
// call of the game appends a command (function, parameters) at queue + used, the mixer thread runs them all and sets used to 0. When the PC is busy the mixer comes late, the queue runs
// over its end into the next block of memory, and the game reads garbage. Here: right after the sound system is made, a queue of our own of 4 MB (the game writes about 200 KB a second: 1 MB ran over too when the mixer was made 6 s late). FIFA 09's older sound engine has the
// same parts at other places: +32 queue, +180 size, +184 used, +188 the most used so far.
// Test only: FIFA09_SNDQUEUE_OFF=1 keeps the game's own queue, FIFA09_SND_STALL=<ms> makes the mixer come that late once every 20 s.
#include <cstdlib>
#include <windows.h>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

namespace {
constexpr uint32_t kQueue = 32, kSize = 180, kUsed = 184, kMost = 188, kOurs = 0x400000;
uint32_t Get(uint8_t* base, uint32_t a) { return __builtin_bswap32(*reinterpret_cast<volatile uint32_t*>(base + a)); }
void Set(uint8_t* base, uint32_t a, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(base + a) = __builtin_bswap32(v); }
DWORD Env(const char* name) {
  char v[16];
  const DWORD n = GetEnvironmentVariableA(name, v, sizeof v);
  return n && n < sizeof v ? static_cast<DWORD>(std::atoi(v)) : 0;
}
uint32_t g_old_size = 0;
}  // namespace

REX_EXTERN(__imp__sub_8237A7D8);  // makes the sound system (r3 allocator, r4 bytes for the queue) -> r3 object, 0 = no memory
REX_EXTERN(sub_8237A7D8) {
  const uint32_t size = ctx.r4.u32;
  __imp__sub_8237A7D8(ctx, base);
  const uint32_t snd = ctx.r3.u32;
  if (!snd || Get(base, snd + kUsed) || Get(base, snd + kSize) != size || size >= kOurs) return;
  g_old_size = size;
  if (Env("FIFA09_SNDQUEUE_OFF")) { REXLOG_WARN("[sndqueue] off: the game's queue of {} bytes", size); return; }
  static uint32_t ours = 0;  // kept for good: a second sound system (after a shutdown) uses it again
  if (!ours) ours = REX_KERNEL_MEMORY()->SystemHeapAlloc(kOurs, 128);
  if (!ours) {
    REXLOG_WARN("[sndqueue] no memory, the game's queue of {} bytes stays", size);
    return;
  }
  REXLOG_INFO("[sndqueue] sound commands: {} bytes at {:08X} instead of {} at {:08X}", kOurs, ours, size, Get(base, snd + kQueue));
  Set(base, snd + kQueue, ours);
  Set(base, snd + kSize, kOurs);
}

REX_EXTERN(__imp__sub_8237AAE8);  // the mixer's turn (r3 object): runs the commands
REX_EXTERN(sub_8237AAE8) {
  static uint32_t said = 0;
  static const DWORD stall = Env("FIFA09_SND_STALL");
  static ULONGLONG next = GetTickCount64() + 60000;
  if (stall && GetTickCount64() > next) {
    next = GetTickCount64() + stall + 20000;
    Sleep(stall);
    REXLOG_INFO("[sndqueue] test: mixer {} ms late, {} bytes waiting", stall, Get(base, ctx.r3.u32 + kUsed));
  }
  const uint32_t snd = ctx.r3.u32;
  __imp__sub_8237AAE8(ctx, base);
  const uint32_t most = Get(base, snd + kMost);
  if (g_old_size && most > g_old_size && most > said + 0x8000) {
    said = most;
    REXLOG_WARN("[sndqueue] {} bytes of commands waited for the mixer (the game's own queue: {})", most, g_old_size);
  }
}
