// What costs an Xbox 360 game frames or a processor core on a PC: waiting loops that never sleep.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <rex/chrono/clock.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/ppc/func.h>

#include <algorithm>
#include <cstdint>

namespace port::fps {

// One round of D3D's wait for the graphics card: sleeps until ReGPU writes a fence or its read pointer (1 ms at most) while the word the
// game looks at still holds the value it saw last. word_ptr = where the device keeps the word's address, last = where the wait's own block
// (r3) keeps the last value.
inline void WaitForGpu(uint32_t r3, uint8_t* base, uint32_t word_ptr, uint32_t last) {
  using WaitFn = void (*)(const volatile uint32_t*, uint32_t, uint32_t);
  static const WaitFn wait = [] {
    HMODULE m = GetModuleHandleW(L"rexgpu-regpu.dll");
    auto f = m ? reinterpret_cast<WaitFn>(GetProcAddress(m, "port_regpu_wait_write")) : nullptr;
    REXLOG_INFO("[fencewait] {}", f ? "on" : "not in this renderer");
    return f;
  }();
  if (!wait) return;
  // 0xE0000000 and up lies one page further on the PC (as REX_LOAD_U32 reads it): for EVERY read [deckfence], the D3D device itself can lie
  // there (UCL 06-07 F89BF900, FIFA 07, FIFA 09, Euro 2008). Without this nothing sleeps, although the log says "on".
  const auto host = [base](uint32_t a) { return base + a + (a >= 0xE0000000u ? 0x1000u : 0u); };
  const auto load = [host](uint32_t a) { return __builtin_bswap32(*reinterpret_cast<volatile uint32_t*>(host(a))); };
  const uint32_t word = load(load(r3) + word_ptr);
  if (!word) return;
  wait(reinterpret_cast<volatile uint32_t*>(host(word)), __builtin_bswap32(load(r3 + last)), 1);
}

// For a game's own limiter that waits in a loop without a sleep: sleeps until 0.1 ms before `target` (guest time base ticks, what mftb
// gives) and returns; the game's loop does the rest as before.
inline void SleepUntilTicks(uint64_t target) {
  const uint64_t now = rex::chrono::Clock::QueryGuestTickCount(), f = rex::chrono::Clock::guest_tick_frequency();
  const int64_t left = int64_t(target - now);
  if (left <= 0 || !f) return;
  const int64_t us = left * 1000000 / int64_t(f);
  if (us < 150) return;
  thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* high resolution */, TIMER_ALL_ACCESS);
  LARGE_INTEGER due;
  due.QuadPart = -std::min<int64_t>(us - 100, 20000) * 10;
  if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
}

}  // namespace port::fps

// PORT_FENCE_WAIT(sub_82723220, 10896, 8): wraps the game's wait function. At file scope, once, in the program the generated function is
// linked into (a game with a DLL .xex: the DLL's target). No codegen needed.
#define PORT_FENCE_WAIT(func, word_ptr, last)                                                              \
  REX_EXTERN(__imp__##func);                                                                               \
  REX_EXTERN(func) {                                                                                       \
    if (REXCVAR_GET(fifa09_fence_sleep)) port::fps::WaitForGpu(ctx.r3.u32, base, word_ptr, last);           \
    __imp__##func(ctx, base);                                                                              \
  }
