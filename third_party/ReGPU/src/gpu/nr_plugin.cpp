// [mk9] Loads regpu-nr.dll (include/regpu/nr_plugin.h) from this module's folder, the first time it is needed.
#include "gpu/nr_plugin_host.h"

#include <windows.h>

#include "log.h"

namespace
{
struct NrPlugin
{
    bool tried = false, ready = false;
    bool (*init)(const RegpuNrInit*) = nullptr;
    bool (*evaluate)(const RegpuNrFrame*) = nullptr;
    void (*shutdown)() = nullptr;
} g_nr;

void LogLine(const char* line) { Log("nr: %s", line); }
}

bool NrPluginReady(ID3D12Device* device, ID3D12CommandQueue* queue)
{
    if (g_nr.tried)
        return g_nr.ready;
    g_nr.tried = true;
    wchar_t path[MAX_PATH] = {};
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&LogLine), &self);
    GetModuleFileNameW(self, path, MAX_PATH);
    if (wchar_t* slash = wcsrchr(path, L'\\'))
        slash[1] = 0;
    wcscat_s(path, L"regpu-nr.dll");
    HMODULE h = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h)
    {
        const DWORD error = GetLastError();
        if (error == ERROR_MOD_NOT_FOUND && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
            Log("nr: regpu-nr.dll not found beside the renderer: neural rendering off");
        else
            Log("nr: regpu-nr.dll could not be loaded (Windows error %lu%s): neural rendering off", error,
                error == ERROR_MOD_NOT_FOUND ? ": a DLL it needs is missing" : "");
        return false;
    }
    auto version = reinterpret_cast<int (*)()>(GetProcAddress(h, "RegpuNrVersion"));
    g_nr.init = reinterpret_cast<decltype(g_nr.init)>(GetProcAddress(h, "RegpuNrInit"));
    g_nr.evaluate = reinterpret_cast<decltype(g_nr.evaluate)>(GetProcAddress(h, "RegpuNrEvaluate"));
    g_nr.shutdown = reinterpret_cast<decltype(g_nr.shutdown)>(GetProcAddress(h, "RegpuNrShutdown"));
    if (!version || !g_nr.init || !g_nr.evaluate)
    {
        Log("nr: regpu-nr.dll does not export RegpuNrVersion / RegpuNrInit / RegpuNrEvaluate: ignored");
        return false;
    }
    if (version() != REGPU_NR_PLUGIN_VERSION)
    {
        Log("nr: regpu-nr.dll is for plugin version %d, this renderer has %d: ignored", version(), REGPU_NR_PLUGIN_VERSION);
        return false;
    }
    const RegpuNrInit init{ REGPU_NR_PLUGIN_VERSION, device, queue, &LogLine };
    if (!g_nr.init(&init))
    {
        Log("nr: regpu-nr.dll could not start (see its lines above): neural rendering off");
        return false;
    }
    g_nr.ready = true;
    Log("nr: regpu-nr.dll ready");
    return true;
}

bool NrPluginEvaluate(const RegpuNrFrame& frame)
{
    if (!g_nr.ready)
        return false;
    const bool ok = g_nr.evaluate(&frame);
    if (!ok)
    {
        static int logged = 0;
        if (logged++ < 3)
            Log("nr: the plugin's pass failed this frame (frame kept as it was)");
    }
    return ok;
}

void NrPluginShutdown()
{
    if (g_nr.ready && g_nr.shutdown)
        g_nr.shutdown();
    g_nr.ready = false;
}
