// rexgpu-regpu for FIFA 09: ReGPU on Direct3D 12 behind ReXGlue's GPU
// plugin interface. Euro 2008's glue (itself MK9's, from Glue2GPU's plugin, MIT) with FIFA 09's boot screen and
// shader finder.
#include "regpu_graphics_system.h"
#include "overlay.h"
#include "stack_dump.h"
#include "fifa09_shader_fixes.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/mmio_handler.h>
#include <rex/system/thread_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#include <rex/system/xvideo.h>
#include <rex/ui/window.h>

#include <regpu/driver.h>
#include <regpu/regpu.h>

// [utf8] ReXGlue's cvars hold UTF-8; a std::string turned into a path is read in the ANSI code page, so a folder
// such as "D:\Yeni klasör" became "D:\Yeni klasÃ¶r" (a player, 28 Nov: shader cache in a second folder).
static std::filesystem::path PathFromUtf8(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return std::filesystem::path(w);
}

#ifdef PORT_PGO_GENERATE // [pgo] clang's profile runtime (CMake PORT_PGO=generate)
extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_reset_counters(void);
#endif

// Settings ReXGlue's own GPU plugin (rexgpu-xenos) defines; with this plugin loaded instead they
// would be unknown. The launcher passes all three.
REXCVAR_DEFINE_BOOL(vsync, true, "Display", "Wait for the display's refresh (ReGPU)");
REXCVAR_DEFINE_INT32(anisotropic_override, -1, "Display",
                     "Texture filtering: -1 the game's, 0 off, 1-5 1x-16x anisotropic (ReGPU)");
REXCVAR_DEFINE_INT32(resolution_scale, 1, "Display",
                     "Drawing size: 1 1280x720, 2 2560x1440, 3 3840x2160 (ReGPU)");

extern const char kFifaPipelineSeed[];  // regpu\seed\pipelines.manifest, compiled in (CMakeLists.txt)
// [uclboot] The game's shaders from the player's files, compiled on the first start, and the screen shown meanwhile.
std::vector<regpu::ScannedShader> FifaStaticShaders(); // fifa09_static_shaders.cpp
bool FifaStaticShadersSaved();
void FifaBootArtStart(); // fifa09_boot_screen.cpp
bool FifaBootScreen(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba);

namespace glue2gpu
{
namespace
{
constexpr uint32_t kRegisterBase = 0x7FC80000;

rex::memory::Memory* g_memory = nullptr;
rex::runtime::FunctionDispatcher* g_dispatcher = nullptr;
rex::system::KernelState* g_kernel = nullptr;

// ReGPU's threads (vblank interrupt, command processor) are guest threads.
std::mutex g_threadsMutex;
std::vector<rex::system::object_ref<rex::system::XHostThread>> g_threads;

std::atomic<bool> g_running{ false };
std::atomic<uint64_t> g_swapCount{ 0 };

// "--name=value" from the command line ("" when absent): these settings are registered after
// ReXGlue parsed it.
std::string StartingFlag(const char* name)
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::string value;
    const std::wstring prefix = L"--" + std::wstring(name, name + strlen(name)) + L"=";
    for (int i = 1; argv && i < argc; i++)
        if (std::wstring_view(argv[i]).rfind(prefix, 0) == 0)
            for (const wchar_t* p = argv[i] + prefix.size(); *p; p++)
                value += char(*p);
    LocalFree(argv);
    return value;
}

uint32_t Alloc(bool physical, uint32_t size, uint32_t align)
{
    if (!physical)
        return g_memory->SystemHeapAlloc(size, align);
    // The 0xA0000000 view (64 KB pages), where ReGPU expects physical memory.
    constexpr uint32_t kPage = 64 * 1024;
    auto* heap = g_memory->LookupHeapByType(true, kPage);
    const uint32_t base = heap->heap_base();
    uint32_t address = 0;
    if (!heap->AllocRange(base, base + heap->heap_size() - 1, (size + kPage - 1) & ~(kPage - 1),
                          std::max(align, kPage),
                          rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                          rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite,
                          /*top_down=*/true, &address))
    {
        REXLOG_ERROR("regpu: physical alloc of {:#x} bytes (align {:#x}) failed", size, align);
        return 0;
    }
    REXLOG_INFO("regpu: physical alloc {:#x} bytes at {:08X}", size, address);
    return address;
}

void CreateThread(const char* name, void (*body)(PPCContext&))
{
    auto* thread = new rex::system::XHostThread(g_kernel, 128 * 1024, 0, [body]() {
        body(*rex::system::XThread::GetCurrentThread()->thread_state()->context());
        return 0;
    });
    thread->set_name(name);
    thread->Create();
    std::lock_guard lock(g_threadsMutex);
    g_threads.emplace_back(thread);
}

uint32_t CurrentPcr()
{
    return rex::system::XThread::GetCurrentThread()->pcr_ptr();
}

// ReGPU sets r3/r4 (source, user data); ExecuteInterrupt takes the dispatcher's lock itself.
void GuestCall(PPCContext& ctx, uint32_t address)
{
    auto* thread = rex::system::XThread::GetCurrentThread();
    uint64_t args[] = { ctx.r3.u64, ctx.r4.u64 };
    g_dispatcher->ExecuteInterrupt(thread->thread_state(), address, args, 2);
}

// GLUE2GPU_WRITEBACK: which resolves are also written to guest memory, for titles that read them
// on the CPU. "some" (default): an image the first time it is resolved and again after 60 frames
// without it; "all" (deferred), "now", "none".
regpu::Writeback ResolveWriteback(const regpu::ResolveCopy& copy)
{
    static const std::string mode = std::getenv("GLUE2GPU_WRITEBACK") ? std::getenv("GLUE2GPU_WRITEBACK") : "some";
    regpu::Writeback w;
    if (mode == "none")
        return w;
    // [f1wb] Small ones every time (up to 64x64): FIFA 09 reads its average picture brightness (16x8) back on the CPU for the
    // exposure; with the first frame's value only, matches in the sun were washed out and evenings too dark.
    static const uint32_t small_pixels = std::getenv("GLUE2GPU_WRITEBACK_SMALL") ? uint32_t(std::atoi(std::getenv("GLUE2GPU_WRITEBACK_SMALL"))) : 4096;
    if (mode == "some" && copy.width * copy.height > small_pixels)
    {
        static std::mutex mutex;
        static std::unordered_map<uint64_t, uint64_t> lastSeen;  // image -> swap of its last resolve
        const uint64_t key = uint64_t(copy.base) << 32 ^ uint64_t(copy.width) << 18 ^ uint64_t(copy.height) << 6 ^
                             copy.format ^ (copy.depth ? 1ull << 63 : 0);
        const uint64_t now = g_swapCount.load(std::memory_order_relaxed);
        std::lock_guard lock(mutex);
        auto [it, fresh] = lastSeen.try_emplace(key, now);
        const bool stale = !fresh && now - it->second > 60;
        it->second = now;
        if (!fresh && !stale)
            return w;
    }
    w.mode = mode == "now" ? regpu::Writeback::Mode::Now : regpu::Writeback::Mode::Deferred;
    return w;
}

void InterruptLockAcquire(int) {}
void InterruptLockRelease() {}

// The title paces itself by VdQueryVideoMode's refresh rate (MK9: video_mode_refresh_rate=60);
// ReGPU's vblank follows it.
void RefreshRateLoop()
{
    while (g_running)
    {
        rex::system::X_VIDEO_MODE mode;
        rex::kernel::xboxkrnl::VdQueryVideoMode(&mode);
        regpu::driver::SetRefreshRate(std::max(1.0, double(float(mode.refresh_rate))));
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

void SetSwitchDefault(const char* name, bool env_too)
{
    if (std::getenv(name))
        return;
    if (env_too)
        _putenv_s(name, "1");
    regpu::driver::SetSwitch(name, true);
}

// [mk9] Upscaling (mk9.exe's cvar mk9_upscaler), read every frame: ReGPU switches the upscaler and
// its quality without a restart. DLSS / FSR 3 come from regpu-upscalers.dll; without it, or on a GPU without DLSS,
// ReGPU falls back to FSR 1. GLUE2GPU_UPSCALER (a test switch) wins.
// [euro2008] Frame rate / VSync (euro2008.exe's fifa09_frame_rate, the SDK's vsync), read every
// frame: ReGPU's frame cap follows them live (the game's video mode refresh follows the same row, RefreshRateLoop).
void ApplyFrameRateSetting()
{
    static std::string last;
    const std::string fr = rex::cvar::GetFlagByName("fifa09_frame_rate");
    const std::string vs = rex::cvar::GetFlagByName("vsync");
    if (fr.empty() || fr + "/" + vs == last)
        return;
    last = fr + "/" + vs;
    const int fps = std::clamp(std::atoi(fr.c_str()), 30, 240);
    regpu::SetFrameLimit(uint32_t(fps), vs != "false");
    REXLOG_INFO("glue2gpu: frame rate {} (vsync {})", fps, vs);
}

void ApplyUpscalerSetting()
{
    if (std::getenv("GLUE2GPU_UPSCALER"))
        return;
    static std::string last = "\x01";
    const auto unquoted = [](std::string v) {
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            v = v.substr(1, v.size() - 2);
        return v;
    };
    std::string value = unquoted(rex::cvar::GetFlagByName("fifa09_upscaler"));
    // "DLSS5 NR + FG" (mk9_neural): neural rendering by regpu-nr.dll; it needs ReGPU's temporal path, so with
    // Upscaling off it runs DLAA (native resolution) underneath.
    // "on" = fast model, "full" = full model: regpu-nr.dll reads REGPU_NR_PRESET (2 fast, 1 full) every frame and
    // recreates its feature when it changes.
    const std::string nr_value = unquoted(rex::cvar::GetFlagByName("fifa09_neural"));
    const bool neural = nr_value == "on" || nr_value == "full";
    SetEnvironmentVariableA("REGPU_NR_PRESET", nr_value == "full" ? "1" : "2");
    // "Frame generation" (mk9_framegen): off / fsr (AMD, ReGPU fsr3_fg.cpp; "on" from the first build) / dlss (NVIDIA,
    // dlssg.cpp); it needs the temporal path too.
    const std::string fg_value = unquoted(rex::cvar::GetFlagByName("fifa09_framegen"));
    const uint32_t framegen = fg_value == "dlss" ? 2u : (fg_value == "fsr" || fg_value == "on") ? 1u : 0u;
    if ((neural || framegen) && (value.empty() || value == "off"))
        value = "dlaa";
    const std::string key = value + (neural ? "+nr" + nr_value : "") + "+fg" + std::to_string(framegen) +
                            "+ms" + std::to_string(regpu::GetConfig().msaa);  // [livemsaa] (upscaling waits for MSAA off)
    if (key == last)
        return;
    last = key;
    regpu::GetConfig().neural = neural ? 1u : 0u;
    regpu::GetConfig().frameGeneration = framegen;
    using Up = regpu::Config::Upscaler;
    struct Mode { const char* name; Up upscaler; uint32_t quality; };
    static const Mode modes[] = { { "dlaa", Up::Dlss, 0 }, { "dlss_quality", Up::Dlss, 1 }, { "dlss_balanced", Up::Dlss, 2 },
        { "dlss_performance", Up::Dlss, 3 }, { "fsr_native", Up::Fsr3, 0 }, { "fsr_quality", Up::Fsr3, 1 },
        { "fsr_balanced", Up::Fsr3, 2 }, { "fsr_performance", Up::Fsr3, 3 } };
    regpu::Config& config = regpu::GetConfig();
    config.upscaler = Up::Off;
    config.quality = 1;
    for (const Mode& m : modes)
        if (value == m.name)
        {
            config.upscaler = m.upscaler;
            config.quality = m.quality;
        }
    // ReGPU's temporal path (motion vectors in a second, single-sample target) does not mix with MSAA: the setting
    // turns MSAA off, which applies after a restart; until then no upscaling.
    if (config.upscaler != Up::Off && config.msaa > 1)
    {
        config.upscaler = Up::Off;
        REXLOG_INFO("glue2gpu: upscaling {} waits for anti-aliasing to turn off (MSAA {}x is on)", value, config.msaa);
        return;
    }
    REXLOG_INFO("glue2gpu: upscaling {}{}{}", config.upscaler == Up::Off ? "off" : value, neural ? ", neural rendering on" : "",
                framegen == 2 ? ", DLSS frame generation" : framegen == 1 ? ", FSR frame generation" : "");
}
// [liveaniso] Texture filtering, read every frame like the upscaler:
// ReGPU writes the new samplers into the next bank and the draws switch to it (renderer.cpp SamplerTable()).
void ApplyTextureFiltering()
{
    static std::string last = "\x01";
    const std::string aniso = rex::cvar::GetFlagByName("anisotropic_override");
    if (aniso == last)
        return;
    const bool first = last == "\x01";
    last = aniso;
    const int level = aniso.empty() ? -1 : std::atoi(aniso.c_str());
    regpu::SetAnisotropy(level <= 0 ? level : 1 << (level - 1));
    if (!first)
        REXLOG_INFO("glue2gpu: texture filtering {} (live)", aniso);
}
// [deck1610] The output for a window narrower than 16:9 (the Steam Deck's 1280x800 screen): as tall as the window's
// shape needs, so ReGPU draws the 16:9 picture in the middle with black bars (Config::RenderSize: never narrower than
// 16:9) instead of the swap chain stretching it to 16:10 ("the picture looks squeezed from the
// sides"). 16:9 and wider windows keep the size asked for.
HWND g_fit_window = nullptr;
uint32_t g_base_height = 0; // the resolution's height at the start, before the window's shape
void FitToWindow(uint32_t& w, uint32_t& h)
{
    RECT c{};
    if (!g_fit_window || !GetClientRect(g_fit_window, &c) || c.right <= 0 || c.bottom <= 0 || !w || !h)
        return;
    const uint64_t cw = uint64_t(c.right), ch = uint64_t(c.bottom);
    // [wide] Wider than 16:9 (21:9, 32:9: the swap chain stretched the 16:9 picture over it): as wide as the window's shape needs. ReGPU then draws a wider view with
    // the menus and the score at 16:9 in the middle, or, with the setting on 16:9, the 16:9 picture between bars (Config::aspectW). A hair off 16:9 (a maximised window) stays.
    regpu::Config& config = regpu::GetConfig();
    config.aspectW = config.aspectH = 0;
    if (cw * 900 > ch * 1624)
    {
        std::string v = rex::cvar::GetFlagByName("fifa09_wide");
        const uint32_t base = w;
        w = uint32_t(uint64_t(h) * cw / ch + 1) & ~1u;
        if (v.find("16:9") != std::string::npos)
            config.aspectW = 16, config.aspectH = 9;
        else if (cw * 9 > ch * 32)
            config.aspectW = 32, config.aspectH = 9;
        REXLOG_INFO("glue2gpu: the window is {}x{} (wider than 16:9): output {}x{} instead of {} wide, {}", c.right, c.bottom, w, h, base,
                    config.aspectW == 16 ? "16:9 between bars" : "the whole width");
        return;
    }
    if (cw * 9 >= ch * 16) // 16:9
        return;
    const uint32_t tall = uint32_t(uint64_t(w) * ch / cw) & ~1u;
    if (tall > h)
    {
        REXLOG_INFO("glue2gpu: the window is {}x{} (narrower than 16:9): output {}x{}, the 16:9 picture between bars",
                    c.right, c.bottom, w, tall);
        h = tall;
    }
}

// [livemsaa] [liveres] Anti-aliasing and Resolution while the game runs:
// regpu::SetMsaa / SetOutputSize, which the renderer takes at the start of its next frame (the GPU idle).
void ApplyLiveRender()
{
    const auto unquoted = [](std::string v) {
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            v = v.substr(1, v.size() - 2);
        return v;
    };
    static std::string lastMsaa = "\x01", lastRender = "\x01";
    // [deckmsaa] Under Wine (the Steam Deck) anti-aliasing stays off: switching it on rebuilds every pipeline, which
    // vkd3d-proton does slowly, and the game froze.
    static const bool wine = [] {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        return nt && GetProcAddress(nt, "wine_get_version") != nullptr;
    }();
    const std::string msaa = wine ? std::string("1") : unquoted(rex::cvar::GetFlagByName("fifa09_msaa"));
    if (msaa != lastMsaa)
    {
        const bool first = lastMsaa == "\x01";
        lastMsaa = msaa;
        const int n = std::atoi(msaa.c_str());
        if (!first)
        {
            regpu::SetMsaa(n == 2 || n == 4 || n == 8 ? uint32_t(n) : 1u);
            REXLOG_INFO("glue2gpu: anti-aliasing {} (live)", msaa);
        }
    }
    std::string render = unquoted(rex::cvar::GetFlagByName("fifa09_render"));
    const std::string preset = render;
    // [wide] The window's shape and the "Wide screen" row count too: from a window to fullscreen the picture was stretched until the next start. Taken when the
    // window has kept its size for half a second (not while it is dragged).
    {
        static LONG cw = 0, ch = 0, usedW = 0, usedH = 0;
        static ULONGLONG since = 0;
        RECT c{};
        if (g_fit_window && !IsIconic(g_fit_window) && GetClientRect(g_fit_window, &c) && c.right > 0 && c.bottom > 0)
        {
            if (c.right != cw || c.bottom != ch)
                cw = c.right, ch = c.bottom, since = GetTickCount64();
            if (!usedW || GetTickCount64() - since > 500)
                usedW = cw, usedH = ch;
        }
        render += "|" + std::to_string(usedW) + "x" + std::to_string(usedH) + "|" + unquoted(rex::cvar::GetFlagByName("fifa09_wide"));
    }
    if (render != lastRender)
    {
        // (the window can have changed between the start and the first picture; the same size does nothing. A size given for a test stays.)
        static const char* given = std::getenv("GLUE2GPU_RES");
        const bool first = lastRender == "\x01" && given && std::string(given) != "1920x1080";
        lastRender = render;
        render = preset;
        uint32_t w = 0, h = 0;
        if (render == "720p") { w = 1280; h = 720; }
        else if (render == "1080p") { w = 1920; h = 1080; }
        else if (render == "1440p") { w = 2560; h = 1440; }
        else if (render == "4k") { w = 3840; h = 2160; }
        else { h = g_base_height; w = h * 16 / 9; } // (auto)
        if (!first && w)
        {
            FitToWindow(w, h);
            regpu::SetOutputSize(w, h);
            REXLOG_INFO("glue2gpu: resolution {} ({}x{}, live)", render, w, h);
        }
    }
}
// [wide] How much wider than 16:9 the picture is (1 on a 16:9 screen), and when the match's camera last asked: it draws that wide itself then (src/fifa09_wide.cpp), and
// ReGPU leaves its view alone. Everything else in 3D ReGPU widens.
std::atomic<float> g_wide{ 1.0f };
std::atomic<uint64_t> g_wide_asked{ 0 };
void ApplyWide()
{
    uint32_t w = 0, h = 0;
    regpu::GetConfig().RenderSize(w, h);
    g_wide.store(h && w * 900ull > h * 1624ull ? float(w) * 9.0f / (float(h) * 16.0f) : 1.0f, std::memory_order_relaxed);
    const uint64_t asked = g_wide_asked.load(std::memory_order_relaxed);
    regpu::SetGameWidescreen(asked && GetTickCount64() - asked < 250);
}
void PresentOverlayFifa(void* queue, void* back_buffer)
{
    ApplyWide();
    ApplyUpscalerSetting();
    ApplyFrameRateSetting();   // [euro2008]
    ApplyTextureFiltering();
    ApplyLiveRender();
    OverlayPresent(queue, back_buffer);
}
}  // namespace

ReGpuGraphicsSystem::~ReGpuGraphicsSystem() { Shutdown(); }

X_STATUS ReGpuGraphicsSystem::SetupPresentation(rex::ui::WindowedAppContext*)
{
    // ReGPU creates its device in regpu::Start(), which needs Host filled (SetupGuestGpu).
    presentation_ = true;
    return X_STATUS_SUCCESS;
}

void ReGpuGraphicsSystem::FillHost()
{
    regpu::Host& host = regpu::GetHost();
    host.base = g_memory->virtual_membase();
    host.physicalSection = nullptr;
    host.alloc = Alloc;
    host.createThread = CreateThread;
    host.currentPcr = CurrentPcr;
    host.guestCall = GuestCall;
    host.interruptLockAcquire = InterruptLockAcquire;
    host.interruptLockRelease = InterruptLockRelease;
    host.logThreadStacks = LogThreadStacks;
    host.resolveWriteback = ResolveWriteback;
    host.onSwap = [](uint64_t frame) { g_swapCount.store(frame, std::memory_order_relaxed); };
    host.presentOverlay = PresentOverlayFifa; // ReXGlue's ImGui dialogs (overlay.cpp), after the upscaling setting
    // Pipelines seen on other PCs: built as soon as their shaders exist (REGPU_NO_SEED_PIPELINES=1: off).
    // Built behind the first start's progress screen, not in the background: the arena waited about a minute for them on a still picture
    //. ~170 pipelines; later starts load them from the player's cache.
    if (!std::getenv("REGPU_SEED_BLOCKING"))
        _putenv_s("REGPU_SEED_BLOCKING", "1");
    if (kFifaPipelineSeed[0])
        host.pipelineSeed = [] { return kFifaPipelineSeed; };
    // Every shader of the game compiled on the first start, behind a progress screen
    // (REGPU_NO_STATIC_SHADERS=1: as before, compiled as the game makes them).
    host.staticShaders = FifaStaticShaders;
    host.staticShadersSaved = FifaStaticShadersSaved;
    host.bootScreen = FifaBootScreen;
    // DLSS 5 NR on the graded picture: 2746c5bc... or 5a8a2485... is the last full-screen step (bloom, colour cube, vignette), before the HUD
    host.neuralAfterDraw = [](uint64_t, uint64_t ps) { return ps == 0x2746c5bc8f08f301ull || ps == 0x5a8a2485430c3a30ull; };
    // [wide] the menus, the score and the names: fills, pictures, letters
    host.wideHud = [](uint64_t vs, uint64_t) { return vs == 0xc8d8fe9212aec12cull || vs == 0xf7cea1cddd6b21e8ull || vs == 0xf40b5d508ebf5126ull; };
    host.wideFlat = [](uint64_t vs, uint64_t) { return Fifa09Mark(vs) != 0; };
    host.onDraw = [](uint64_t vs, uint64_t, uint32_t, uint32_t, const float (*)[4], float user[4][4]) {
        const float by = g_wide.load(std::memory_order_relaxed);
        if (const int mark = by > 1.0f ? Fifa09Mark(vs) : 0) user[0][0] = 1.0f / by, user[0][1] = float(mark - 1);
    };
    host.rewriteShader = Fifa09RewriteShader; // the stadium screens without stripes (fifa09_shader_fixes.cpp)
    FifaBootArtStart();
}

X_STATUS ReGpuGraphicsSystem::SetupGuestGpu(rex::runtime::FunctionDispatcher* dispatcher,
                                            rex::system::KernelState* kernel_state)
{
    g_dispatcher = dispatcher;
    g_memory = dispatcher->memory();
    g_kernel = kernel_state;
    FillHost();

    for (const char* name : { "vsync", "anisotropic_override", "resolution_scale" })
        if (const std::string v = StartingFlag(name); !v.empty())
            rex::cvar::SetFlagByName(name, v);

    regpu::Config& config = regpu::GetConfig();
    // MK9's game logic runs once per frame: 60 fps with vsync. vsync=false is the launcher's
    // "unlock FPS" test mode (the game then also runs faster): no cap.
    config.vsync = rex::cvar::GetFlagByName("vsync") != "false";
    config.maxFps = config.vsync ? 60 : 1000;
    const int scale = std::clamp(std::atoi(rex::cvar::GetFlagByName("resolution_scale").c_str()), 1, 3);
    config.width = 1280 * uint32_t(scale);
    config.height = 720 * uint32_t(scale);
    if (const char* res = std::getenv("GLUE2GPU_RES"))
        std::sscanf(res, "%ux%u", &config.width, &config.height);
    if (const char* up = std::getenv("GLUE2GPU_UPSCALER"))
    {
        const std::string u = up;
        config.upscaler = u == "fsr1" ? regpu::Config::Upscaler::Fsr1 : regpu::Config::Upscaler::Off;
    }
    config.windowTitle = L"FIFA 09";
    // Present in ReXGlue's window (input, focus, fullscreen stay ReXGlue's).
    if (!std::getenv("GLUE2GPU_OWN_WINDOW"))
        if (auto* runtime = rex::Runtime::instance(); runtime && runtime->display_window())
            config.hostWindow = runtime->display_window()->GetNativeWindowHandle();
    g_fit_window = HWND(config.hostWindow);
    config.wideTilePitch = 640;     // [wide] the scene is drawn in MSAA columns of 640
    g_base_height = config.height;
    if (RECT c{}; g_fit_window && GetClientRect(g_fit_window, &c))
        REXLOG_INFO("glue2gpu: the game window is {}x{}", c.right, c.bottom);
    if (const char* res = std::getenv("GLUE2GPU_RES"); !res || std::string(res) == "1920x1080") // [wide] (1080p is given that way: it fits the window like the others)
        FitToWindow(config.width, config.height);
    if (cacheRoot_.empty())
        if (const std::string root = rex::cvar::GetFlagByName("cache_root"); !root.empty())
            cacheRoot_ = PathFromUtf8(root);
    // Not beside mk9.exe: testers replace bin\ with every update. The launcher's userdata\cache.
    if (cacheRoot_.empty())
        if (const std::string user = rex::cvar::GetFlagByName("user_data_root"); !user.empty())
            cacheRoot_ = PathFromUtf8(user) / "cache";
    if (!cacheRoot_.empty())
        config.userDir = cacheRoot_ / "regpu_d3d12";
    {
        const std::string aniso = rex::cvar::GetFlagByName("anisotropic_override");
        const int level = aniso.empty() ? -1 : std::atoi(aniso.c_str());
        regpu::SetAnisotropy(level <= 0 ? level : 1 << (level - 1));
    }
    {
        // Anti-aliasing (mk9.exe's setting mk9_msaa: 1 off, 2, 4, 8): ReGPU draws the game's render targets
        // multisampled and resolves them; it drops to the most the graphics card supports.
        const int samples = std::atoi(rex::cvar::GetFlagByName("fifa09_msaa").c_str());
        config.msaa = (samples == 2 || samples == 4 || samples == 8) ? uint32_t(samples) : 1u;
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        if (nt && GetProcAddress(nt, "wine_get_version") && config.msaa != 1) // [deckmsaa]
        {
            REXLOG_INFO("glue2gpu: anti-aliasing off under Wine (setting {})", samples);
            config.msaa = 1;
        }
    }

    g_memory->AddVirtualMappedRange(kRegisterBase, 0xFFFF0000, 0x0000FFFF, this,
                                    reinterpret_cast<rex::runtime::MMIOReadCallback>(ReadRegisterThunk),
                                    reinterpret_cast<rex::runtime::MMIOWriteCallback>(WriteRegisterThunk));

    // ReGPU switches Glue2GPU turns on for ReXGlue ports (each can be set to 0 in the environment).
    // Console behaviour: resolves into the image's own base, gamma-encoded fetches and resolves of
    // k_8_8_8_8_GAMMA, vertex fetches not bounded by the fetch constant's size, filtering from the
    // fetch constant, fences written when the command processor reaches them.
    SetSwitchDefault("REGPU_RESOLVE_IMAGE_BASE", true);
    SetSwitchDefault("REGPU_TEXTURE_GAMMA", true);
    SetSwitchDefault("REGPU_RESOLVE_GAMMA", false);
    SetSwitchDefault("REGPU_NO_FETCH_BOUNDS", false);
    SetSwitchDefault("REGPU_ANISO_FROM_FETCH", false);
    SetSwitchDefault("REGPU_EARLY_FENCES", true);
    // Performance: draws translated on a thread of their own; one sample per 2D fetch.
    // [euro2008] [pieces] (BF:BC, GRAPHICS.md 9-10): with 8+ hardware threads the draws are cut into pieces translated
    // on 4 workers (REGPU_DRAW_WORKERS) instead of one draw thread; GLUE2GPU_DRAW_THREAD=1 forces the draw thread.
    // Measured 1 Dec: the pool never went parallel in Euro 2008 ("segments ... (0 parallel)") and the cutscene limit
    // was the game's own 40 fps wait, so the draw thread stays the default; FIFA09_PIECES=1 turns the pool on.
    const bool pieces = std::getenv("FIFA09_PIECES") && std::thread::hardware_concurrency() >= 8 &&
                        !std::getenv("GLUE2GPU_DRAW_THREAD") && !std::getenv("REGPU_DRAW_THREAD");
    if (pieces)
    {
        if (!std::getenv("REGPU_DRAW_WORKERS"))
            _putenv_s("REGPU_DRAW_WORKERS", "4");
        REXLOG_INFO("glue2gpu: draw pieces on {} workers", std::getenv("REGPU_DRAW_WORKERS"));
    }
    else if (!std::getenv("GLUE2GPU_NO_DRAW_THREAD") && !std::getenv("REGPU_DRAW_THREAD"))
        _putenv_s("REGPU_DRAW_THREAD", "1");
    if (!std::getenv("GLUE2GPU_NO_LEAN_FETCH") && !std::getenv("REGPU_LEAN_FETCH"))
        _putenv_s("REGPU_LEAN_FETCH", "1");
    // The scene is two 640-wide 2x MSAA tiles. The first one's clearing resolve (alpha 0x40, the scene's brightness scale) must reach
    // the second one's columns too: without it the right half's alpha was 0 now and then, the game took that half for black in its
    // average brightness, and the exposure went up and down from frame to frame (the whole picture flickered; keeper views).
    if (!std::getenv("REGPU_CLEAR_EXTEND_COLUMNS"))
        _putenv_s("REGPU_CLEAR_EXTEND_COLUMNS", "1");
    // Shaders and pipelines build in the background; a draw whose pipeline isn't ready yet is
    // skipped until the game has settled, then waited for (no lost one-time draws).
    SetSwitchDefault("REGPU_ASYNC_SHADERS", false);
    SetSwitchDefault("REGPU_ASYNC_PIPELINES", false);
    if (!std::getenv("GLUE2GPU_SETTLED_SKIP"))
        SetSwitchDefault("REGPU_NO_SETTLED_SKIP", false);
    SetSwitchDefault("REGPU_NO_TILE_MERGE", false);
    // [vblankonwait] The game waits for the next vblank on top of our own cap: the vblank comes when it waits for one
    // (GRAPHICS.md 59; the game keeps time by its clock, only the number of pictures changes).
    SetSwitchDefault("REGPU_VBLANK_ON_WAIT", false);
    // [crowd8] FIFA 09 draws the crowd into a 1024x1024 atlas once per stadium and resolves its mips one by one: with a whole-number
    // scale for the tall pass only (2x) and 1.5x for the mips the chain did not fit and most of the stands stayed empty.
    SetSwitchDefault("REGPU_FRACTIONAL_TALL_SCALE", true);
    // [deckperf] Under Wine / Proton (the Steam Deck) or with REGPU_PERF: every 5 s the busiest threads in the log
    // ("perf: busy threads"), to see which one holds the frame rate back (30-45 fps in the menus on the Deck).
    {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        const bool wine = nt && GetProcAddress(nt, "wine_get_version") != nullptr;
        if (wine || std::getenv("REGPU_PERF"))
            std::thread([] {
                LogBusyThreads(1.0); // (the first call only takes the starting times)
                for (;;)
                {
                    std::this_thread::sleep_for(std::chrono::seconds(5));
                    LogBusyThreads(5.0);
                }
            }).detach();
    }

    REXLOG_INFO("glue2gpu: ReGPU {}x{}, vsync {}, cache {}", config.width, config.height, config.vsync,
                reinterpret_cast<const char*>(config.userDir.u8string().c_str())); // [utf8] run.log is UTF-8
#ifdef PORT_PGO_GENERATE
    // [pgo] Profile-guided build, first stage: counters reset PORT_PGO_START s in (past boot and menus) and
    // written PORT_PGO_SECONDS later, since a profiled run usually ends with the game closed by force.
    std::thread([] {
        const auto secs = [](const char* name, int fallback) {
            const char* v = std::getenv(name);
            return std::chrono::seconds(v ? std::atoi(v) : fallback);
        };
        std::this_thread::sleep_for(secs("PORT_PGO_START", 70));
        __llvm_profile_reset_counters();
        REXLOG_INFO("pgo: counting from now");
        std::this_thread::sleep_for(secs("PORT_PGO_SECONDS", 60));
        REXLOG_INFO("pgo: profile written ({})", __llvm_profile_write_file());
    }).detach();
#endif
    regpu::Start();
    started_ = true;
    g_running = true;
    std::thread(RefreshRateLoop).detach();
    return X_STATUS_SUCCESS;
}

uint32_t ReGpuGraphicsSystem::ReadRegisterThunk(void*, ReGpuGraphicsSystem*, uint32_t addr)
{
    return regpu::driver::ReadRegister((addr & 0xFFFF) >> 2);
}

void ReGpuGraphicsSystem::WriteRegisterThunk(void*, ReGpuGraphicsSystem*, uint32_t addr, uint32_t value)
{
    regpu::driver::WriteRegister((addr & 0xFFFF) >> 2, value);
}

void ReGpuGraphicsSystem::SetInterruptCallback(uint32_t callback, uint32_t user_data)
{
    regpu::driver::SetInterruptCallback(callback, user_data);
}

void ReGpuGraphicsSystem::InitializeRingBuffer(uint32_t ptr, uint32_t size_log2)
{
    regpu::driver::InitializeRingBuffer(ptr, size_log2);
}

void ReGpuGraphicsSystem::EnableReadPointerWriteBack(uint32_t ptr, uint32_t block_size_log2)
{
    regpu::driver::EnableReadPointerWriteBack(ptr, block_size_log2);
}

void ReGpuGraphicsSystem::InitializeShaderStorage(const std::filesystem::path& cache_root, uint32_t, bool)
{
    cacheRoot_ = cache_root;
}

void ReGpuGraphicsSystem::Shutdown()
{
    if (!started_)
        return;
    started_ = false;
    g_running = false;
    regpu::SaveCaches();
}
}  // namespace glue2gpu

// [wide] for the match camera's hook (src/fifa09_wide.cpp)
extern "C" __declspec(dllexport) float port_regpu_game_wide()
{
    glue2gpu::g_wide_asked.store(GetTickCount64(), std::memory_order_relaxed);
    return glue2gpu::g_wide.load(std::memory_order_relaxed);
}

// [fencewait] for the port's hook in the game's fence wait loop (src/fifa09_waits.cpp, GRAPHICS.md 60)
extern "C" __declspec(dllexport) void port_regpu_wait_write(const volatile uint32_t* word, uint32_t raw, uint32_t ms)
{
    regpu::driver::WaitForGpuWrite(word, raw, ms);
}

// [cmdwait] For the port's hooks: every command queued so far has been read (driver.h).
extern "C" __declspec(dllexport) bool port_regpu_wait_commands(uint32_t ms)
{
    return regpu::driver::WaitForCommands(ms);
}
