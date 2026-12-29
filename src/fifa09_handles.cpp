// [staleclose] The SDK makes the event behind a guest critical section at its first contention and keeps the handle
// only in the section's header. A handle the game closes twice can be that event by then: the next RtlLeaveCriticalSection sets a freed event and the
// game ends. So: no NtClose of an event / semaphore / mutant the guest never got,
// and one spare reference for every section's event.
#include <atomic>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xobject.h>

#include <Windows.h>

using rex::system::XObject;

namespace {
constexpr uint32_t kSignature = 0x58454E00u;  // the SDK's mark in a header that has its own object (XObject::StashHandle)
std::atomic<uint8_t> g_spare[1 << 18];

PPCFunc* Original(const char* name) { return reinterpret_cast<PPCFunc*>(GetProcAddress(GetModuleHandleW(L"rexruntime.dll"), name)); }

uint32_t Be(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

void KeepEvent(uint32_t section) {  // header: +8 the mark, +0xC the handle
  const uint8_t* p = REX_KERNEL_MEMORY()->TranslateVirtual<const uint8_t*>(section);
  if (Be(p + 8) != kSignature) return;
  const uint32_t handle = Be(p + 12), slot = (handle & 0x00FFFFFFu) >> 2;
  if (slot >= sizeof(g_spare) || g_spare[slot].load(std::memory_order_relaxed) || g_spare[slot].exchange(1)) return;
  REX_KERNEL_OBJECTS()->RetainHandle(handle);
}
}  // namespace

REX_EXTERN(__imp__NtClose) {
  static PPCFunc* const original = Original("__imp__NtClose");
  const uint32_t handle = ctx.r3.u32;
  {
    auto object = REX_KERNEL_OBJECTS()->LookupObject<XObject>(handle);
    if (object && !object->guest_object() &&
        (object->type() == XObject::Type::Event || object->type() == XObject::Type::Semaphore || object->type() == XObject::Type::Mutant)) {
      static std::atomic<int> n{0};
      if (n++ < 40) REXLOG_INFO("[staleclose] close of {:08X} (dispatcher header, skipped), lr {:08X}", handle, uint32_t(ctx.lr));
      ctx.r3.u64 = 0;
      return;
    }
  }
  original(ctx, base);
}

REX_EXTERN(__imp__RtlEnterCriticalSection) {
  static PPCFunc* const original = Original("__imp__RtlEnterCriticalSection");
  const uint32_t section = ctx.r3.u32;
  original(ctx, base);
  KeepEvent(section);
}

REX_EXTERN(__imp__RtlLeaveCriticalSection) {
  static PPCFunc* const original = Original("__imp__RtlLeaveCriticalSection");
  KeepEvent(ctx.r3.u32);
  original(ctx, base);
}
