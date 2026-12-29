#pragma once
// ReGPU: the Xbox 360 GPU (Xenos) for XenonRecomp ports, on Direct3D 12.
//
// The game fills in Config and Host before calling Start, and implements nothing else of the GPU:
// ReGPU provides the console's Vd* video exports (PPC_FUNC __imp__Vd...), runs the command processor
// and the graphics interrupt, translates shaders, emulates EDRAM and resolves, and presents the frames.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct PPCContext; // XenonRecomp (ppc_context.h)

namespace regpu
{
// Display and quality settings. Read at start and, for most fields, again each frame.
struct Config
{
    uint32_t width = 1280, height = 720; // output resolution
    uint32_t aspectW = 0, aspectH = 0;   // forced aspect ratio (0 = from the resolution)
    // [wide] Outputs wider than 16:9 only, set by the port at start: the scene is drawn in MSAA columns side by side of this surface pitch (640: two 1280x720 halves). They are parts of the full-width picture and are drawn at its
    // width; 0 (not told): at 16:9 and stretched by the title's next pass, which is softer and gives the upscalers a wrong size.
    uint32_t wideTilePitch = 0;
    bool fullscreen = false;             // borderless fullscreen on the primary display
    bool vsync = true;
    uint32_t maxFps = 60;                // frame cap
    bool enhance = false;                // enhanced lighting post pass (experimental)
    uint32_t msaa = 1;                   // samples per pixel: 1 (off), 2, 4 or 8
    // Upscaling: the 3D scene renders smaller and is upscaled before post-processing and the
    // HUD, which stay at full resolution. Fsr3, Fsr4 and Dlss need REGPU_FSR3 / REGPU_DLSS builds.
    // Fsr4: the FidelityFX ML upscaler where the GPU lists it, and only with REGPU_FSR4=1 (it hung some
    // RDNA 2/3 devices in the FM4 port); FSR 3 otherwise. The temporal ones (Fsr3, Fsr4, Dlss) run only on
    // frames with a 3D scene of their own, and need MSAA off: with one chosen the scene draws at 1x.
    enum class Upscaler : uint32_t { Off, Fsr1, Fsr3, Dlss, Fsr4 };
    Upscaler upscaler = Upscaler::Off;
    uint32_t quality = 1;   // 0 native (anti-aliasing only), 1 quality, 2 balanced, 3 performance, 4 ultra performance
    float sharpness = 0.5f; // 0-1
    // [mk9] Neural rendering by the optional regpu-nr.dll (include/regpu/nr_plugin.h) on the scene after the temporal
    // upscaler (DLSS / DLAA / FSR 3 must be on: it needs ReGPU's motion vectors). Read every frame.
    uint32_t neural = 0;        // 0 off, 1 on
    float neuralStrength = 1.0f; // 0-1, passed to the plugin
    // [mk9] AMD FSR frame generation (src/gpu/fsr3_fg.cpp, in regpu-upscalers.dll + AMD's
    // amd_fidelityfx_framegeneration_dx12.dll): a generated picture between two of the game's. Needs DLSS / DLAA /
    // FSR 3 (their depth and motion vectors). Read every frame; turning it on or off changes the swap chain.
    // 2 = NVIDIA DLSS frame generation (src/gpu/dlssg.cpp, Streamline; RTX 40/50).
    uint32_t frameGeneration = 0; // 0 off, 1 AMD FSR, 2 NVIDIA DLSS
    std::filesystem::path userDir = "."; // shader and pipeline caches, dumps, regpu.log, regpu-bad-pipelines.txt
    std::wstring windowTitle = L"ReGPU";
    // A window the host already owns (an HWND): ReGPU presents into it instead of opening its own.
    // The host then handles closing, resizing and fullscreen; windowTitle and fullscreen are unused.
    void* hostWindow = nullptr;
    // A Direct3D 12 device and its direct command queue the host already has (ID3D12Device*,
    // ID3D12CommandQueue*): ReGPU renders on them instead of creating its own, and chooses no adapter.
    // Both or neither (one alone ends the process at Start with a FATAL line in regpu.log). ReGPU takes
    // its own reference to each in Start: the host keeps both alive until Start has returned.
    void* hostDevice = nullptr;
    void* hostQueue = nullptr;
    // Upload ring per frame (constants, vertices, textures), in MB; 0 is ReGPU's default (64 with
    // direct fetch). About 11 KB a draw goes to constants alone: titles with thousands of draws need
    // more, or their last draws are dropped. REGPU_RING_MB overrides it.
    uint32_t uploadRingMB = 0;
    // Old CPUs: renderer optimisations that help fast PCs but cost slow ones are off (the staged draw
    // constants: an FX-8350 lost time copying them).
    bool lowPerformance = false;

    // The scene's resolution as a fraction of the output (1 when upscaling is off).
    float SceneScale() const;
    // The size the game renders at: the resolution, narrowed or shortened to the forced aspect
    // ratio (the rest of the screen is black bars).
    void RenderSize(uint32_t& w, uint32_t& h) const;
};

// A shader found in the game's files or memory: its microcode as in guest memory (big endian).
struct ScannedShader
{
    bool pixel;
    std::vector<uint32_t> code;
};

// A resolve (an EDRAM copy to memory), as offered to Host::resolveWriteback.
struct ResolveCopy
{
    uint32_t base;          // physical address of the image (its top-left; tiles land in one image)
    uint32_t width, height; // the whole image, in game pixels
    uint32_t format;        // the Xenos colour format it is stored as (6: 8888)
    bool depth;             // a depth copy (written as the console stores D24FS8 in 32-bit words)
    uint32_t samples;       // the EDRAM surface's MSAA: 1, 2 or 4
    int32_t top, bottom;    // the rows this resolve covers (a tile of the image)
};

// Resolved images stay on the GPU; one the game reads on the CPU must also be written to memory.
struct Writeback
{
    enum class Mode { None, Now, Deferred };
    // Now: written before the game continues (a stall). Deferred: written when this frame's slot comes
    // round again, a frame or two late, without a stall (for something read every frame).
    Mode mode = Mode::None;
    // Deferred only: the part of the image to write (game pixels); the default is all of it.
    uint32_t x0 = 0, y0 = 0, x1 = ~0u, y1 = ~0u;
    // [wbpoint] The image holds numbers, not a picture (an id per pixel, read back to pick what is under a cursor): each
    // game pixel is the host texel at its centre. Off: the average of the texels it covers above 1x, which for two ids
    // side by side is a third one. REGPU_NO_WRITEBACK_POINT_REQUESTS=1 (live): the average, as before.
    bool point = false;
};

// A finished picture, as handed to Host::presentImage.
struct PresentImage
{
    enum class Kind : uint32_t { Frame, Hold, Boot };
    Kind kind;              // Frame: a guest swap. Hold: the last picture again, while ReGPU waits. Boot: the first-boot screen.
    uint64_t frame;         // ReGPU's frame number
    void* image;            // ID3D12Resource*, R8G8B8A8_UNORM, already encoded for display; null: a Frame with nothing presentable
    uint32_t width, height; // the image's size
    uint32_t imageState;    // the D3D12_RESOURCE_STATES it is in
    void* overlay;          // optional ID3D12Resource*, R8G8B8A8_UNORM: ReGPU's progress text
    uint32_t overlayWidth, overlayHeight;
    uint32_t overlayX, overlayY; // where it goes on the image (its top left)
    uint32_t overlayState;
};

// What ReGPU needs from the game's runtime. Required unless marked optional.
struct Host
{
    // The guest's 4 GB address space: guest address A is at base + A.
    uint8_t* base = nullptr;
    // Optional: the file mapping of the 512 MB physical memory, if the game maps it from one
    // (D3D12 then reads vertex buffers in place instead of copying them).
    void* physicalSection = nullptr;
    // Guest memory: physical (GPU-visible) or virtual, at least `align` aligned. Returns the guest address.
    uint32_t (*alloc)(bool physical, uint32_t size, uint32_t align) = nullptr;
    // Runs body on a new thread that can call guest code (a host-created guest thread).
    void (*createThread)(const char* name, void (*body)(PPCContext&)) = nullptr;
    // The calling guest thread's processor control region (KPCR) guest address.
    uint32_t (*currentPcr)() = nullptr;
    // Calls guest code at address with ctx's registers (the graphics interrupt callback).
    void (*guestCall)(PPCContext& ctx, uint32_t address) = nullptr;
    // The guest's interrupt lock for one CPU: interrupt callbacks run holding it.
    void (*interruptLockAcquire)(int cpu) = nullptr;
    void (*interruptLockRelease)() = nullptr;

    // Optional: guest thread CPU use since the last call (" t3:85% t7:40%"), for the perf log.
    std::string (*cpuUsage)(double wallSeconds) = nullptr;
    // Optional: every shader in the game's files, for compiling them all ahead of time on first boot.
    std::vector<ScannedShader> (*staticShaders)() = nullptr;
    // Optional: whether staticShaders' list is already saved (a fast call: no search).
    bool (*staticShadersSaved)() = nullptr;
    // Optional: the title's shipped pipeline list, as pipelines.manifest text ("P vs ps blend depth
    // stencilMaskMode flags [biasScale biasOffset]" in hex, one a line: hashes and render state, no game
    // data), typically merged from players' manifests. Those not built yet are built once, after the static
    // shaders, with the boot screen up; those needing a shader the game makes at run time are built in the
    // background once it exists. Built ones join pipelines.manifest. REGPU_NO_SEED_PIPELINES=1 skips it.
    const char* (*pipelineSeed)() = nullptr;
    // Optional: a 1280x720 RGBA8 screen for the first-boot shader compile (title, progress done/total;
    // total 0 while searching). False: ReGPU's plain progress overlay is shown instead.
    bool (*bootScreen)(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba) = nullptr;
    // [mk9] Optional: called once when the first-boot work behind the boot screen is over (the host stops what
    // it started for the screen, e.g. music). Also called on starts that never showed the screen.
    void (*bootScreenEnd)() = nullptr;
    // [mk9] Optional, preferred over bootScreen: the same screen drawn at width x height (16:9, the output's height
    // up to 2160), so text and pictures are sharp on a big screen instead of a stretched 1280x720.
    bool (*bootScreenSized)(const wchar_t* title, uint32_t done, uint32_t total, uint32_t width, uint32_t height,
                            std::vector<uint8_t>& rgba) = nullptr;
    // [mk9] Optional: called just before each Present with ReGPU's ID3D12CommandQueue* and the swap
    // chain's current back buffer (ID3D12Resource*, in PRESENT state, where it must be left). The
    // host draws its own UI over the frame with command lists of its own on that queue.
    void (*presentOverlay)(void* queue, void* backBuffer) = nullptr;
    // Optional: the game's own fix to a shader, made to its translated HLSL before it compiles (a
    // game-specific workaround: the translation stays generic). `hash` identifies the shader (the
    // debug tools print it); patched copies the title makes of it reuse the result. Returns a tag of
    // the game's choosing (0: none); draws using a tagged shader go to onDraw.
    uint32_t (*rewriteShader)(uint64_t hash, std::string& hlsl, bool pixel) = nullptr;
    // Optional: which resolves to write back to memory, and how. Without it, the 8888 colour resolves
    // whose size is listed in REGPU_RESOLVE_WRITEBACK ("WxH,WxH") are written at once.
    Writeback (*resolveWriteback)(const ResolveCopy& copy) = nullptr;
    // Optional: a draw with a tagged shader (rewriteShader), before it is recorded. `c` is the vertex
    // shader's constants (as the title set them); `user` is four float4 the rewritten shaders can read
    // as vuser[0..3] (zero unless set here).
    void (*onDraw)(uint64_t vs, uint64_t ps, uint32_t vsTag, uint32_t psTag, const float c[256][4], float user[4][4]) = nullptr;
    // Optional: a draw with a tagged shader, before it is recorded: true clears the bound colour target
    // over the draw's scissor to `colour` first. For pixels a title leaves unwritten and reads back, which
    // on the console hold whatever another view of the same EDRAM left there (a depth surface, say), and
    // here hold the colour surface's previous contents.
    bool (*clearBeforeDraw)(uint64_t vs, uint64_t ps, uint32_t vsTag, uint32_t psTag, float colour[4]) = nullptr;
    // Optional: true for the draw after which DLSS 5 neural rendering should run: the title's last post-processing
    // step over the whole picture (colour grading), before its HUD. Without it (or in a frame without that draw) NR
    // runs right after the upscaler, on the scene before the title's own grading, which can be too flat for the model
    // to change faces (FIFA 08: a rectangle list; PES 2009: a fan). Compare hashes only: it is asked for every draw after the
    // scene while NR is on. REGPU_NO_NR_LATE=1 (live): off.
    bool (*neuralAfterDraw)(uint64_t vs, uint64_t ps) = nullptr;
    // [wide] Optional: true for a draw of the HUD in 3D, with a 16:9 camera of its own: it is kept at 16:9 on wider outputs while SetGameWidescreen is on. Asked (from several
    // threads, not in order: decide by the hashes alone) for draws without a depth test into the full-width 1x picture; effects on the world can be among them (shadow masks).
    bool (*wideHud)(uint64_t vs, uint64_t ps) = nullptr;
    // [wide] Optional: true for a 2D draw the port has laid out for the whole width itself (marks over the players, placed with the widened camera): it is not moved into the
    // 16:9 middle. Asked while SetGameWidescreen is on, from several threads; DrawRegister works in it.
    bool (*wideFlat)(uint64_t vs, uint64_t ps) = nullptr;
    // Optional: each frame the game finishes (VdSwap), on the renderer's thread.
    void (*onSwap)(uint64_t frame) = nullptr;
    // Optional: the host presents. ReGPU then opens no window and no swap chain, and calls this instead of
    // presenting: once for every guest swap once the renderer has started (from the first draw on; not
    // with the REGPU_TEXVIEW debug view; Kind::Frame), after the swap's command list was submitted to
    // the queue (ExecuteCommandLists; not waited for), and for each hold or boot screen. Frames and boot
    // screens come on the renderer's thread
    // (the command processor's, or the draw thread's with REGPU_DRAW_THREAD); a hold comes on whichever
    // thread waits for a shader or pipeline, which with REGPU_DRAW_WORKERS can be a draw piece worker.
    // The host may transition image and overlay on its own command list and must return them to the
    // states given before it returns.
    // That work on image and overlay is submitted on Config::hostQueue (the queue ReGPU renders on) before
    // this returns: ReGPU hands over no fence, so that queue is what orders the host's reads after ReGPU's
    // writes and ReGPU's next writes after the host's reads. The host keeps neither pointer past the
    // call: ReGPU writes both again for the next picture. presentImage therefore needs
    // Config::hostDevice and hostQueue; without them the process ends at Start with a FATAL line in
    // regpu.log (not with REGPU_HEADLESS or REGPU_NO_HOST_PRESENT=1, which never call it). The pointer
    // is read at each call: a host that clears it (at its shutdown) is not called again. SetFullscreen
    // does nothing then (the window and its presentation are the host's), and the picture's size follows
    // SetOutputSize.
    // REGPU_NO_HOST_PRESENT=1 (read at Start; flipping it later does nothing): the callback is ignored and
    // ReGPU presents itself, creating its own swap chain on Config::hostWindow (or its own window), which
    // fails if the host already has a swap chain on that window.
    void (*presentImage)(const PresentImage& picture) = nullptr;
    // Optional: a character typed into the game window (WM_CHAR), e.g. for cheat codes.
    void (*onChar)(wchar_t c) = nullptr;
    // Optional diagnostics: log every host thread's stack (a wait that looks hung); the calling
    // thread's stack as text (a crash); a frame that took `ms` (a spike profiler's dump).
    void (*logThreadStacks)(const char* why) = nullptr;
    std::string (*currentStack)(int maxFrames) = nullptr;
    void (*slowFrame)(double ms) = nullptr;
};

Config& GetConfig();
Host& GetHost();

// Opens the window and the D3D12 device, and starts the command processor. Call once, after filling
// in Config and Host, before the game calls VdInitializeRingBuffer.
void Start();
// The debug server's controller (REGPU_DEBUG=1; tools/regpuctl.py press/hold/stick/trigger): the game
// merges it into player 1's pad where it reads XInput (XInputGetState / XamInputGetState). False when
// nothing is held. Buttons use the XInput bits.
struct DebugPad
{
    uint16_t buttons = 0;
    uint8_t leftTrigger = 0, rightTrigger = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    bool sticks = false, triggers = false; // replace the pad's sticks / triggers instead of adding to them
};
bool DebugPadState(DebugPad& pad);

// Whether the game window has keyboard focus (read keyboard input only then).
bool WindowHasFocus();
// Logs the command processor's state (ring pointers, what it waits on, interrupts, swaps): for a
// watchdog when the game looks hung.
void LogState();
// Call from the game's crash handler, on the crashing thread: if it crashed inside the graphics driver's
// pipeline compiler (some drivers fault on a few pipelines), the pipeline is logged and refused from the
// next start on (regpu-bad-pipelines.txt in Config::userDir), so its draws are dropped instead.
// It also writes out the log lines still queued (REGPU_LOG_ASYNC).
void LogCrashContext();

// The game draws its 3D view wider than 16:9 itself (a widescreen patch): ReGPU then leaves its
// field of view alone instead of widening it (Hor+) at wide resolutions.
void SetGameWidescreen(bool on);
// Call when the game has stopped drawing (the window is closing): flushes the shader and pipeline caches.
void SaveCaches();
// The output (drawing) resolution while the game runs: Config's width and height at start. Taken at
// the start of the next frame (the host GPU idle; surfaces, upscaler and swap chain rebuilt). The
// upscaler and its quality (Config::upscaler, quality) are read every frame and change without it.
void SetOutputSize(uint32_t width, uint32_t height);
// Windowed: the game window's client area to exactly width x height pixels (a resolution change
// from a host's options screen; ReGPU's own window opens at Config's width and height this way).
// Not shrunk to fit the screen; kept with its title bar on it. Maximised or fullscreen: unchanged.
// Works on Config::hostWindow too.
void SetWindowSize(uint32_t width, uint32_t height);
// Borderless fullscreen on the window's display, or a window again (at the output size), while the game
// runs. Config::fullscreen is the starting mode. Not with Config::hostWindow (the host owns its window),
// nor with Host::presentImage (ReGPU has no swap chain then): the call then does nothing.
void SetFullscreen(bool on);
// The anti-aliasing sample count while the game runs (Config's msaa at start): taken at the start of the
// next frame with the host GPU idle; the surfaces are rebuilt and every pipeline is built again for the
// new count (a hitch while they compile). Lowered to what the device supports.
void SetMsaa(uint32_t samples);
// Changes the frame cap and vsync while the game runs (a host's options screen); Config's maxFps
// and vsync are the starting values.
void SetFrameLimit(uint32_t maxFps, bool vsync);
// Texture filtering while the game runs: -1 the fetch's own anisotropy (the default), 0 none, else
// that many samples at most (2-16) for every wrapping linear fetch. Applies to the 2D pixel fetches of
// REGPU_LEAN_FETCH (its sampler table); others keep their samplers.
void SetAnisotropy(int maxAnisotropy);
// From Host::onDraw only: the bindless index (gtex[] in the shaders, D32 as R32_FLOAT) of the depth image the
// title resolved last this frame that is at least minWidth game pixels wide; 0 when there is none. For a
// rewritten shader that needs the scene's depth where the title only had the depth test (soft edges of light
// shafts and smoke): pass it on in `user`, read it with gtex[i].Load(int3(input.pos.xy, 0)).
// REGPU_NO_RESOLVED_DEPTH=1 (live): always 0.
uint32_t ResolvedDepthIndex(uint32_t minWidth);
// From the per-draw hooks (onDraw, clearBeforeDraw) only: a GPU register (dword index) as this draw sees it.
// driver::ReadRegister reads the command processor's newest value, which can be many draws ahead.
uint32_t DrawRegister(uint32_t index);
} // namespace regpu
