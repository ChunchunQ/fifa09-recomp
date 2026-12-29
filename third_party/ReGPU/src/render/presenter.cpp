// Native output: a window with a D3D12 flip-model swap chain. The guest's
// VdSwap hands a frame over; a render thread presents it without blocking
// the guest. Until the D3D hooks draw real content the frame is a clear
// whose shade pulses with the frame count, proving the path end to end.
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include <regpu/regpu.h>

#include "gpu/fg.h"
#include "live_switch.h"
#include "log.h"
#include "render/presenter.h"
#include "settings.h"

using Microsoft::WRL::ComPtr;


namespace
{
constexpr UINT kBuffers = 3;
constexpr UINT kWidth = 1280, kHeight = 720;

struct Presenter
{
    HWND window = nullptr;
    HWND surface = nullptr; // the child window holding the swap chain (not with Config::hostWindow)
    std::atomic<bool> fullscreen{ false };
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain3> swapChain;
    // [mk9] what the swap chain is made from again (frame generation on / off)
    ComPtr<IDXGIFactory4> factory;
    HWND target = nullptr;
    int fg = 0;                  // 0 DXGI, 1 FidelityFX, 2 Streamline (DLSS-G)
    bool fgFailed[3] = {};       // per mode, for the rest of the run
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    UINT rtvStride = 0;
    ComPtr<ID3D12Resource> backBuffers[kBuffers];
    ComPtr<ID3D12CommandAllocator> allocators[kBuffers];
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 fenceValues[kBuffers] = {};
    UINT64 nextFence = 1;
    HANDLE fenceEvent = nullptr;

    std::mutex mutex;
    std::condition_variable cv;
    uint64_t pendingFrame = 0;
    std::vector<uint8_t> image; // latest submitted RGBA8, kWidth x kHeight
    ComPtr<ID3D12Resource> upload[kBuffers];
    uint64_t presentedFrame = 0;
    std::atomic<bool> ready{ false };
};

Presenter g_p;
}

// The size the game renders at (settings: resolution and forced aspect ratio).
void RenderSize(uint32_t& width, uint32_t& height)
{
    GetSettings().RenderSize(width, height);
}

namespace
{

void LayoutSurface();

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SIZE && hwnd == g_p.window)
        LayoutSurface();
    if (msg == WM_CLOSE)
    {
        Log("presenter: window closed, exiting");
        std::_Exit(0);
    }
    if (msg == WM_CHAR)
    {
        if (regpu::GetHost().onChar)
            regpu::GetHost().onChar(wchar_t(wp));
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Check(HRESULT hr, const char* what)
{
    if (FAILED(hr))
        Fatal("presenter: %s failed (%08lX)", what, hr);
}

std::mutex g_deviceMutex;
ComPtr<ID3D12Device> g_device;
ComPtr<ID3D12CommandQueue> g_queue;
std::atomic<bool> g_rendererActive{ false };
bool g_hostPresents = false; // Host::presentImage in use (PresenterInit, before the renderer's thread starts)

// The GPU to draw on: the high-performance one. On a laptop with two (NVIDIA Optimus, AMD switchable
// graphics) Direct3D's default adapter is the integrated GPU unless the executable exports
// NvOptimusEnablement / AmdPowerXpressRequestHighPerformance, which a plugin DLL cannot do for its host.
// REGPU_ADAPTER=<n> picks the n-th adapter in that order instead (0 is the first). Null when none
// makes a feature level 12.0 device: D3D12CreateDevice then takes the default.
ComPtr<IDXGIAdapter1> PickAdapter()
{
    ComPtr<IDXGIFactory6> factory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
        return nullptr;
    const char* wanted = getenv("REGPU_ADAPTER");
    const int pick = wanted && *wanted ? atoi(wanted) : -1;
    ComPtr<IDXGIAdapter1> chosen;
    for (UINT i = 0;; i++)
    {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))))
            break;
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        char name[128] = {};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
        const bool software = desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE;
        // (a software adapter, WARP, only when REGPU_ADAPTER names it: tests)
        const bool usable = (!software || int(i) == pick) && SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), nullptr));
        Log("presenter: adapter %u: %s (vendor %04X, %llu MB dedicated)%s", i, name, desc.VendorId,
            (unsigned long long)(desc.DedicatedVideoMemory >> 20), software ? ", software" : usable ? "" : ", no feature level 12.0");
        if (usable && !chosen && (pick < 0 || int(i) == pick))
            chosen = adapter;
    }
    return chosen;
}

void EnsureDevice()
{
    std::lock_guard lock(g_deviceMutex);
    if (g_device)
        return;
    // The host's device and queue (Config::hostDevice, hostQueue): ReGPU renders on them and holds its
    // own reference. No adapter is chosen (the host chose it), and the debug layer, GPU-based validation
    // and DRED below act only before a device exists, so they are the host's to turn on.
    const Settings& settings = GetSettings();
    if (settings.hostDevice || settings.hostQueue)
    {
        if (!settings.hostDevice || !settings.hostQueue)
            Fatal("presenter: Config::hostDevice and hostQueue are set together or not at all (only %s is set)",
                settings.hostDevice ? "hostDevice" : "hostQueue");
        g_device = static_cast<ID3D12Device*>(settings.hostDevice);
        g_queue = static_cast<ID3D12CommandQueue*>(settings.hostQueue);
        Log("presenter: using the host's device and queue");
        if (getenv("REGPU_D3D12_DEBUG") || getenv("REGPU_DRED") || getenv("REGPU_ADAPTER"))
            Log("presenter: REGPU_D3D12_DEBUG, REGPU_DRED and REGPU_ADAPTER do nothing (the host made the device)");
        return;
    }
    if (getenv("REGPU_D3D12_DEBUG"))
    {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            debug->EnableDebugLayer();
            Log("presenter: D3D12 debug layer on");
            // REGPU_D3D12_GBV=1 (with the debug layer): GPU-based validation and synchronized command
            // queue validation, which report resource state and barrier hazards as the GPU meets them
            // (slow). From the FM4 port.
            ComPtr<ID3D12Debug1> debug1;
            if (getenv("REGPU_D3D12_GBV") && SUCCEEDED(debug.As(&debug1)))
            {
                debug1->SetEnableGPUBasedValidation(TRUE);
                debug1->SetEnableSynchronizedCommandQueueValidation(TRUE);
                Log("presenter: D3D12 GPU-based validation on (REGPU_D3D12_GBV)");
            }
        }
        else
            Log("presenter: D3D12 debug layer not available (Graphics Tools not installed?)");
    }
    // REGPU_DRED=1: device-removed breadcrumbs and page-fault reporting, so a removed device logs the
    // command list and operation the GPU stopped at (renderer.cpp, LogDebugMessages). From the FM4 port.
    if (getenv("REGPU_DRED"))
    {
        ComPtr<ID3D12DeviceRemovedExtendedDataSettings> dred;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred))))
        {
            dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
            dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
            Log("presenter: device-removed breadcrumbs and page-fault reporting on (REGPU_DRED)");
        }
    }
    ComPtr<IDXGIAdapter1> adapter = PickAdapter();
    Check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g_device)), "D3D12CreateDevice");
    if (adapter)
    {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        char name[128] = {};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
        Log("presenter: drawing on %s", name);
    }
    else
        Log("presenter: drawing on the default adapter");
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    Check(g_device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_queue)), "CreateCommandQueue");
}

// A windowed game's client area at exactly `width` x `height` pixels (the output resolution), as a
// game's windowed mode does: not shrunk to fit the screen (the shrink gave 2369x1333 for 2560x1440
// on a 1440-row display, so the picture was never the size chosen). When it is bigger than the work
// area the window is placed at its top left, title bar on screen. Pixels are physical: the process is
// made per-monitor DPI aware before ReGPU opens a window (a host's window has its own awareness).
// Maximised or borderless (fullscreen) windows are left alone. Asynchronous: safe off the window's thread.
void SizeWindow(HWND hwnd, uint32_t width, uint32_t height)
{
    if (!hwnd || !width || !height || IsZoomed(hwnd))
        return;
    const DWORD style = DWORD(GetWindowLongW(hwnd, GWL_STYLE)), exStyle = DWORD(GetWindowLongW(hwnd, GWL_EXSTYLE));
    if (!(style & WS_CAPTION))
        return;
    RECT r{ 0, 0, LONG(width), LONG(height) };
    AdjustWindowRectExForDpi(&r, style, FALSE, exStyle, GetDpiForWindow(hwnd));
    const int w = r.right - r.left, h = r.bottom - r.top;
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    RECT now{};
    GetWindowRect(hwnd, &now);
    // Kept on the work area as far as it fits; its top left (the title bar) always is.
    const int x = std::max<int>(mi.rcWork.left, std::min<int>(now.left, mi.rcWork.right - w));
    const int y = std::max<int>(mi.rcWork.top, std::min<int>(now.top, mi.rcWork.bottom - h));
    const bool own = GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId();
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | (own ? 0u : UINT(SWP_ASYNCWINDOWPOS)));
    Log("presenter: window client %ux%u", width, height);
}

// The swap chain and its back buffers' views. [mk9] fg: made by FidelityFX for frame generation (gpu/fg.h); when
// that fails, by DXGI as before (and frame generation stays off).
void CreateSwapChain(UINT width, UINT height, int mode)
{
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = width;
    sd.Height = height;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = kBuffers;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    g_p.fg = 0;
    if (mode == 1 || mode == 2)
    {
        IDXGISwapChain4* sc = nullptr;
        const bool made = mode == 2 ? DlssgCreateSwapChain(g_p.factory.Get(), g_p.queue.Get(), g_p.target, &sd, &sc)
                                    : FgCreateSwapChain(g_p.factory.Get(), g_p.queue.Get(), g_p.target, &sd, &sc);
        if (made && sc)
        {
            g_p.swapChain.Attach(sc);
            g_p.fg = mode;
        }
        else
        {
            g_p.fgFailed[mode] = true;
            Log("presenter: %s frame generation unavailable: the normal swap chain", mode == 2 ? "DLSS" : "FSR");
        }
    }
    if (!g_p.fg)
    {
        ComPtr<IDXGISwapChain1> sc1;
        Check(g_p.factory->CreateSwapChainForHwnd(g_p.queue.Get(), g_p.target, &sd, nullptr, nullptr, &sc1), "CreateSwapChainForHwnd");
        Check(sc1.As(&g_p.swapChain), "IDXGISwapChain3");
    }
    g_p.factory->MakeWindowAssociation(g_p.window, DXGI_MWA_NO_ALT_ENTER);
    for (UINT i = 0; i < kBuffers; i++)
    {
        Check(g_p.swapChain->GetBuffer(i, IID_PPV_ARGS(&g_p.backBuffers[i])), "GetBuffer");
        D3D12_CPU_DESCRIPTOR_HANDLE h = g_p.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(i) * g_p.rtvStride;
        g_p.device->CreateRenderTargetView(g_p.backBuffers[i].Get(), nullptr, h);
    }
}

// Drops the swap chain (host GPU idle) so another can be made for the window.
void ReleaseSwapChain()
{
    for (auto& b : g_p.backBuffers)
        b.Reset();
    const int mode = g_p.fg;
    if (mode == 1)
        FgDestroySwapChain();
    if (mode == 2)
        DlssgDestroySwapChain();
    g_p.swapChain.Reset();
    if (mode == 2)
        DlssgUnload(); // after the proxy is gone (NVIDIA's guide)
    g_p.fg = 0;
}

// The swap chain's child window in its parent: fullscreen, the largest rectangle of the output's aspect
// ratio, centred (the parent's black background shows around it, and other windows cannot cover the
// bars); windowed, the whole client area (the picture stretches with the window).
void LayoutSurface()
{
    if (!g_p.surface)
        return;
    RECT c{};
    GetClientRect(g_p.window, &c);
    LONG cw = c.right, ch = c.bottom, w = cw, h = ch;
    const Settings& st = GetSettings();
    if (g_p.fullscreen && st.width && st.height)
    {
        if (int64_t(cw) * st.height > int64_t(ch) * st.width)
            w = LONG(int64_t(ch) * st.width / st.height);
        else
            h = LONG(int64_t(cw) * st.height / st.width);
    }
    const bool own = GetWindowThreadProcessId(g_p.surface, nullptr) == GetCurrentThreadId();
    SetWindowPos(g_p.surface, nullptr, (cw - w) / 2, (ch - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE | (own ? 0u : UINT(SWP_ASYNCWINDOWPOS)));
}

void CreateWindowAndDevice()
{
    // Physical pixels for the window ReGPU opens (an unaware window at 125% scaling would be stretched).
    if (!GetSettings().hostWindow)
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"regpu";
    wc.hbrBackground = HBRUSH(GetStockObject(BLACK_BRUSH));
    wc.hIcon = HICON(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    RegisterClassW(&wc);
    // The swap chain is the chosen resolution (the game's image is centred in it with black
    // bars when an aspect ratio is forced). Windowed: the client area is exactly that size
    // (SizeWindow). Fullscreen: a borderless window over the primary display. Either way the
    // swap chain stretches to the window.
    const Settings& settings = GetSettings();
    const uint32_t outW = settings.width, outH = settings.height;
    if (settings.hostWindow)
    {
        // The host's window (Config::hostWindow): the swap chain goes straight onto it, and it
        // stretches with it. The host owns its messages (close, resize, fullscreen).
        g_p.window = HWND(settings.hostWindow);
        Log("presenter: presenting into the host's window %p", settings.hostWindow);
    }
    else if (settings.fullscreen)
    {
        // Borderless window over the whole display; the picture is its child window (LayoutSurface).
        const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
        g_p.fullscreen = true;
        g_p.window = CreateWindowExW(0, L"regpu", GetSettings().windowTitle.c_str(), WS_POPUP | WS_VISIBLE, 0, 0, sw, sh, nullptr, nullptr, wc.hInstance, nullptr);
    }
    else
    {
        g_p.window = CreateWindowW(L"regpu", GetSettings().windowTitle.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
            CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, wc.hInstance, nullptr);
        SetWindowPos(g_p.window, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER); // (sized from the work area's corner)
        SizeWindow(g_p.window, outW, outH);
        ShowWindow(g_p.window, SW_SHOW);
    }
    // The swap chain goes on the window itself, except fullscreen at an aspect ratio other than the display's:
    // there the picture is a child window between black bars (LayoutSurface). A child covering the whole window
    // showed black in fullscreen while focused on an AMD card (FM2 report #59). Switching live (SetFullscreen)
    // into fullscreen at another aspect ratio stretches the picture until the next start.
    if (!settings.hostWindow && settings.fullscreen)
    {
        RECT client{};
        GetClientRect(g_p.window, &client);
        if (int64_t(client.right) * outH != int64_t(client.bottom) * outW)
        {
            g_p.surface = CreateWindowExW(0, L"regpu", nullptr, WS_CHILD | WS_VISIBLE, 0, 0, 1, 1, g_p.window, nullptr, wc.hInstance, nullptr);
            LayoutSurface();
        }
    }
    Log("presenter: picture in %s", g_p.surface ? "a child window (black bars)" : "the game window");

    Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&g_p.factory)), "CreateDXGIFactory2");
    EnsureDevice();
    g_p.device = g_device;
    g_p.queue = g_queue;
    g_p.target = g_p.surface ? g_p.surface : g_p.window;

    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = kBuffers;
    Check(g_p.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_p.rtvHeap)), "CreateDescriptorHeap");
    g_p.rtvStride = g_p.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    CreateSwapChain(outW, outH, false);
    for (UINT i = 0; i < kBuffers; i++)
        Check(g_p.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_p.allocators[i])), "CreateCommandAllocator");
    Check(g_p.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_p.allocators[0].Get(), nullptr, IID_PPV_ARGS(&g_p.list)),
        "CreateCommandList");
    g_p.list->Close();
    Check(g_p.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_p.fence)), "CreateFence");
    g_p.fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = UINT64(kWidth) * kHeight * 4;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (UINT i = 0; i < kBuffers; i++)
        Check(g_p.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                  IID_PPV_ARGS(&g_p.upload[i])),
            "CreateCommittedResource(upload)");
}

void Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    g_p.list->ResourceBarrier(1, &b);
}

void DrawFrame(uint64_t frame)
{
    const UINT i = g_p.swapChain->GetCurrentBackBufferIndex();
    if (g_p.fence->GetCompletedValue() < g_p.fenceValues[i])
    {
        g_p.fence->SetEventOnCompletion(g_p.fenceValues[i], g_p.fenceEvent);
        WaitForSingleObject(g_p.fenceEvent, INFINITE);
    }
    g_p.allocators[i]->Reset();
    g_p.list->Reset(g_p.allocators[i].Get(), nullptr);
    ID3D12Resource* backBuffer = g_p.backBuffers[i].Get();

    bool copied = false;
    {
        std::lock_guard lock(g_p.mutex);
        if (g_p.image.size() == size_t(kWidth) * kHeight * 4)
        {
            void* mapped = nullptr;
            g_p.upload[i]->Map(0, nullptr, &mapped);
            memcpy(mapped, g_p.image.data(), g_p.image.size());
            g_p.upload[i]->Unmap(0, nullptr);
            copied = true;
        }
    }

    if (copied)
    {
        Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = backBuffer;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = g_p.upload[i].Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint = { DXGI_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight, 1, kWidth * 4 };
        g_p.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        Transition(backBuffer, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    }
    else
    {
        Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_p.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += SIZE_T(i) * g_p.rtvStride;
        const float pulse = 0.15f + 0.1f * float((frame % 120) < 60 ? frame % 60 : 60 - frame % 60) / 60.0f;
        const float color[4] = { 0.05f, pulse, 0.12f, 1.0f };
        g_p.list->ClearRenderTargetView(rtv, color, 0, nullptr);
        Transition(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    }

    g_p.list->Close();
    ID3D12CommandList* lists[] = { g_p.list.Get() };
    g_p.queue->ExecuteCommandLists(1, lists);
    g_p.swapChain->Present(0, DXGI_PRESENT_ALLOW_TEARING);
    g_p.fenceValues[i] = g_p.nextFence++;
    g_p.queue->Signal(g_p.fence.Get(), g_p.fenceValues[i]);
}

void RenderThread()
{
    SetThreadDescription(GetCurrentThread(), L"presenter");
    CreateWindowAndDevice();
    g_p.ready = true;
    Log("presenter: window and D3D12 swap chain ready");
    for (;;)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        uint64_t frame;
        {
            std::unique_lock lock(g_p.mutex);
            g_p.cv.wait_for(lock, std::chrono::milliseconds(16), [] { return g_p.pendingFrame != g_p.presentedFrame; });
            frame = g_p.pendingFrame;
            if (frame == g_p.presentedFrame || g_rendererActive)
                continue;
            g_p.presentedFrame = frame;
        }
        DrawFrame(frame);
    }
}
}

void PresenterInit()
{
    // ReGPU's own references to the host's device and queue (Config::hostDevice, hostQueue), taken
    // now, with or without a host presenter and headless too: the host need keep them alive only until
    // Start has returned. A pair set by half stops here. Without a host device nothing happens here
    // (ReGPU's own device is created on first use, as before).
    if (GetSettings().hostDevice || GetSettings().hostQueue)
        EnsureDevice();
    if (getenv("REGPU_HEADLESS"))
        return;
    // Host::presentImage: the host presents, so no thread, window or swap chain here. Its window
    // (Config::hostWindow) still answers PresenterHasFocus and SetWindowSize. Decided once, here:
    // REGPU_NO_HOST_PRESENT is read at Start only.
    if (regpu::GetHost().presentImage)
    {
        static LiveSwitch off("REGPU_NO_HOST_PRESENT");
        if (!off)
        {
            // The host's present is ordered against ReGPU's writes only by going on the queue ReGPU
            // renders on (no fence is handed over), so that queue must be the host's.
            if (!GetSettings().hostDevice || !GetSettings().hostQueue)
                Fatal("presenter: Host::presentImage needs Config::hostDevice and Config::hostQueue (the host presents on the queue ReGPU renders on)");
            g_hostPresents = true;
            g_p.window = HWND(GetSettings().hostWindow);
            Log("presenter: the host presents (no swap chain)");
            return;
        }
    }
    std::thread(RenderThread).detach();
}

bool PresenterHostPresents()
{
    return g_hostPresents;
}

void PresenterSubmitFrame(uint64_t frame)
{
    {
        std::lock_guard lock(g_p.mutex);
        g_p.pendingFrame = frame;
    }
    g_p.cv.notify_one();
}

bool PresenterHasFocus()
{
    return !g_p.window || GetForegroundWindow() == g_p.window;
}

// The swap chain to a new output size (the renderer's ApplyOutputSize, the host GPU idle).
void PresenterResize(uint32_t width, uint32_t height)
{
    if (!g_p.swapChain)
        return;
    if (g_p.fg) // [mk9] frame generation's swap chain and context are made again at the new size
    {
        const int mode = g_p.fg;
        ReleaseSwapChain();
        CreateSwapChain(width, height, mode);
        Log("presenter: swap chain %ux%u", width, height);
        LayoutSurface();
        return;
    }
    for (auto& b : g_p.backBuffers)
        b.Reset();
    if (FAILED(g_p.swapChain->ResizeBuffers(kBuffers, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)))
    {
        Log("presenter: swap chain resize to %ux%u failed", width, height);
        return;
    }
    for (UINT i = 0; i < kBuffers; i++)
    {
        Check(g_p.swapChain->GetBuffer(i, IID_PPV_ARGS(&g_p.backBuffers[i])), "GetBuffer");
        D3D12_CPU_DESCRIPTOR_HANDLE h = g_p.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(i) * g_p.rtvStride;
        g_p.device->CreateRenderTargetView(g_p.backBuffers[i].Get(), nullptr, h);
    }
    Log("presenter: swap chain %ux%u", width, height);
    LayoutSurface(); // (fullscreen: the bars follow the new aspect ratio)
}

void regpu::SetFullscreen(bool on)
{
    // The host presents: ReGPU has no swap chain or window of its own to change. The early return below
    // already makes the call do nothing then (the window is null or the host's); this one is here for its
    // log line, so a host can see why nothing happened. Config::fullscreen is left as it is.
    if (g_hostPresents)
    {
        Log("presenter: SetFullscreen(%s) ignored: the host presents", on ? "true" : "false");
        return;
    }
    if (!g_p.window || GetSettings().hostWindow || g_p.fullscreen == on)
        return;
    g_p.fullscreen = on;
    GetSettings().fullscreen = on;
    if (on)
    {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(g_p.window, MONITOR_DEFAULTTONEAREST), &mi);
        if (IsZoomed(g_p.window))
            ShowWindowAsync(g_p.window, SW_RESTORE);
        SetWindowLongW(g_p.window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(g_p.window, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_ASYNCWINDOWPOS);
    }
    else
    {
        SetWindowLongW(g_p.window, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(g_p.window, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_ASYNCWINDOWPOS);
        SizeWindow(g_p.window, GetSettings().width, GetSettings().height);
    }
    Log("presenter: %s (live)", on ? "fullscreen" : "windowed");
}

void regpu::SetWindowSize(uint32_t width, uint32_t height)
{
    SizeWindow(g_p.window, width, height);
}

void PresenterSubmitImage(uint32_t width, uint32_t height, std::vector<uint8_t> rgba)
{
    if (width != kWidth || height != kHeight)
        return;
    {
        std::lock_guard lock(g_p.mutex);
        g_p.image = std::move(rgba);
        g_p.pendingFrame++;
    }
    g_p.cv.notify_one();
}

ID3D12Device* RenderDevice()
{
    EnsureDevice();
    return g_device.Get();
}

uint32_t PresenterAdapterVendor()
{
    EnsureDevice();
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 desc{};
    if (g_device && SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->EnumAdapterByLuid(g_device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) && SUCCEEDED(adapter->GetDesc1(&desc)))
        return desc.VendorId;
    return 0;
}

ID3D12CommandQueue* RenderQueue()
{
    EnsureDevice();
    return g_queue.Get();
}

void PresenterSetFrameGeneration(int mode)
{
    if (mode < 0 || mode > 2 || !g_p.ready || mode == g_p.fg || (mode && g_p.fgFailed[mode]))
        return;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    g_p.swapChain->GetDesc1(&sd);
    ReleaseSwapChain();
    CreateSwapChain(sd.Width, sd.Height, mode);
    static const char* const names[] = { "off", "AMD FSR", "NVIDIA DLSS" };
    Log("presenter: frame generation %s", names[g_p.fg]);
}

int PresenterFrameGeneration()
{
    return g_p.fg;
}

bool PresenterFrameGenerationFailed(int mode)
{
    return mode > 0 && mode < 3 && g_p.fgFailed[mode];
}

void PresenterSize(uint32_t& width, uint32_t& height)
{
    width = height = 0;
    if (!g_p.ready)
        return;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    g_p.swapChain->GetDesc1(&sd);
    width = sd.Width;
    height = sd.Height;
}

void PresenterUseRenderer()
{
    g_rendererActive = true;
}

bool PresenterRecordCopy(ID3D12GraphicsCommandList* list, ID3D12Resource* src, ID3D12Resource* overlay, uint32_t overlayW, uint32_t overlayH)
{
    if (!g_p.ready)
        return false;
    const UINT i = g_p.swapChain->GetCurrentBackBufferIndex();
    ID3D12Resource* backBuffer = g_p.backBuffers[i].Get();
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = backBuffer;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    // The image is the render size; with a forced aspect ratio it is smaller than the back
    // buffer and goes in the middle, on black.
    const D3D12_RESOURCE_DESC sd = src->GetDesc(), bd = backBuffer->GetDesc();
    const UINT offsetX = UINT((bd.Width - std::min(sd.Width, bd.Width)) / 2), offsetY = (bd.Height - std::min(sd.Height, bd.Height)) / 2;
    if (offsetX || offsetY)
    {
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &b);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_p.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += SIZE_T(i) * g_p.rtvStride;
        const float black[4] = { 0, 0, 0, 1 };
        list->ClearRenderTargetView(rtv, black, 0, nullptr);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    }
    list->ResourceBarrier(1, &b);
    if (!offsetX && !offsetY && sd.Width == bd.Width && sd.Height == bd.Height)
        list->CopyResource(backBuffer, src);
    else
    {
        D3D12_TEXTURE_COPY_LOCATION dst{}, from{};
        dst.pResource = backBuffer;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.pResource = src;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX box{ 0, 0, 0, UINT(std::min(sd.Width, bd.Width)), std::min(sd.Height, bd.Height), 1 };
        list->CopyTextureRegion(&dst, offsetX, offsetY, 0, &from, &box);
    }
    if (overlay)
    {
        D3D12_TEXTURE_COPY_LOCATION dst{}, from{};
        dst.pResource = backBuffer;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.pResource = overlay;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&dst, offsetX + 24, offsetY + 24, 0, &from, nullptr);
    }
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    list->ResourceBarrier(1, &b);
    return true;
}

void PresenterPresent()
{
    // Vsync: wait for the display's refresh; off: present at once (tearing allowed).
    if (g_p.ready)
    {
        // [mk9] The host's UI overlay (Host::presentOverlay), after this frame's lists on the queue.
        if (auto overlay = regpu::GetHost().presentOverlay)
            overlay(RenderQueue(), g_p.backBuffers[g_p.swapChain->GetCurrentBackBufferIndex()].Get());
        if (g_p.fg == 1)
            FgBeforePresent(); // [mk9] a frame without frame generation's preparation goes out alone
        if (g_p.fg == 2)
            DlssgBeforePresent(); // [mk9] DLSS-G on for prepared frames; Reflex present markers
        if (GetSettings().vsync)
            g_p.swapChain->Present(1, 0);
        else
            g_p.swapChain->Present(0, DXGI_PRESENT_ALLOW_TEARING);
        if (g_p.fg == 2)
            DlssgAfterPresent();
    }
}

uint32_t DisplayRefreshHz()
{
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
        return mode.dmDisplayFrequency;
    return 60;
}
