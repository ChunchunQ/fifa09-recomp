// The game's own memory runs short on a PC that plays for hours without a restart. Its heaps are set up at boot from memoryfw.ini (or a copy
// inside default.xex) and sized for a console session. Hooks: config/memory_hooks.toml. All of them do nothing while the heaps are healthy.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

namespace {
uint8_t* Host(uint32_t addr) { return addr < 0x10000 ? nullptr : REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(addr); }
uint32_t Load(uint32_t addr) {
  const uint8_t* p = Host(addr);
  return p ? uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3] : 0xDEADBEEF;
}

// Blocks from the kernel's heap that replace what a full game heap could not give.
class Spare {
 public:
  uint32_t Take(uint32_t bytes, uint32_t align) {
    const uint32_t a = REX_KERNEL_MEMORY()->SystemHeapAlloc(bytes, align);
    if (!a) return 0;
    if (uint8_t* p = Host(a)) std::memset(p, 0, bytes);
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_.insert(a);
    return a;
  }
  bool Give(uint32_t a) {  // false: not one of ours, the game frees it
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!blocks_.erase(a)) return false;
    }
    REX_KERNEL_MEMORY()->SystemHeapFree(a);
    return true;
  }

 private:
  std::mutex mutex_;
  std::unordered_set<uint32_t> blocks_;
};
Spare g_font, g_ui;

// "size=1.8M" -> "size=3.8M" in the AddAllocator lines of one allocator (same length only).
int Resize(std::string& text, const char* allocator, const char* from, const char* to) {
  int n = 0;
  for (size_t pos = 0; (pos = text.find("AddAllocator", pos)) != std::string::npos;) {
    const size_t end = std::min(text.find('\n', pos), text.size());
    const std::string line = text.substr(pos, end - pos);
    const size_t a = line.find(allocator), after = a + std::strlen(allocator), f = line.find(from);
    if (a != std::string::npos && f != std::string::npos && (after >= line.size() || line[after] == ' ' || line[after] == '\t')) {
      text.replace(pos + f, std::strlen(from), to);
      ++n;
    }
    pos = end;
  }
  return n;
}
}  // namespace

// Career mode, first match: a freed chunk of the RenderWare heap had been written to, and the allocator followed its broken link (r10 = the
// link of chunk r4, r30 = the list's head). Real chunks are 8-byte aligned: cut the list there, the damaged chunk is lost, the game goes on.
void HeapListGuard(PPCRegister& r4, PPCRegister& r10, PPCRegister& r29, PPCRegister& r30) {
  const uint32_t link = r10.u32;
  if (link == r30.u32 || ((link & 7) == 0 && link >= 0x10000 && Host(link + 12))) return;
  static std::atomic<int> said{0};
  if (said++ < 20) REXLOG_WARN("[heap] {:08X}: chunk {:08X} has a broken link {:08X}, list cut", r29.u32, r4.u32, link);
  r10.u64 = r30.u32;
}

// The text of memoryfw.ini just before it is parsed (r1 + 0x280, r31 bytes): more room for the fonts, taken from the 240 MB rendering heap.
void MemoryIniHook(PPCRegister& r1, PPCRegister& r31) {
  const uint32_t len = r31.u32;
  uint8_t* p = len < 64 || len > 0x10000 ? nullptr : Host(r1.u32 + 0x280);
  if (!p) return;
  std::string text(reinterpret_cast<char*>(p), len);
  const int fonts = Resize(text, "TLFontPP", "size=1.8M", "size=3.8M"), scene = Resize(text, "SRenderingPP", "size=240M", "size=238M");
  if (text.size() != len) return;
  std::memcpy(p, text.data(), len);
  REXLOG_INFO("[heap] fonts 1.8M -> 3.8M ({} lines), rendering 240M -> 238M ({})", fonts, scene);
}

// The font library's allocator: r1 + 96 = the header it got, r31 = bytes asked for. A full heap gave 0 and the game wrote to address 4.
void FontAllocHook(PPCRegister& r1, PPCRegister& r31) {
  uint8_t* slot = Host(r1.u32 + 96);
  const uint32_t want = r31.u32 + 12;
  if (!slot || Load(r1.u32 + 96) || want < 16 || want > 64u << 20) return;
  const uint32_t a = g_font.Take(want, 0x20);
  slot[0] = uint8_t(a >> 24), slot[1] = uint8_t(a >> 16), slot[2] = uint8_t(a >> 8), slot[3] = uint8_t(a);
  static std::atomic<int> said{0};
  if (said++ < 10) REXLOG_WARN("[heap] font heap full: {} bytes from the kernel's heap ({:08X})", want, a);
}
bool FontFreeHook(PPCRegister& r31) { return g_font.Give(r31.u32); }

// A text that was left without its font: keep the size it was asked for.
bool FontScaleHook(PPCRegister& r3) { return r3.u32 < 0x10000; }

// The menu library's allocator: r3 = what it got, its size at r1 + 0x50, alignment at r1 + 0x54.
void MenuAllocHook(PPCRegister& r3, PPCRegister& r1) {
  if (r3.u32) return;
  const uint32_t bytes = Load(r1.u32 + 0x50), align = Load(r1.u32 + 0x54);
  if (!bytes || bytes > 64u << 20) return;
  r3.u64 = g_ui.Take(bytes, align >= 16 && align <= 4096 ? align : 16);
  static std::atomic<int> said{0};
  if (said++ < 10) REXLOG_WARN("[heap] menu heap full: {} bytes from the kernel's heap ({:08X})", bytes, r3.u32);
}
bool MenuFreeHook(PPCRegister& r3) { return g_ui.Give(r3.u32); }
