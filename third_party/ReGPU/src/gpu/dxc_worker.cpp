// [dxcworker] regpu-dxc.exe: compiles ReGPU's translated shaders with dxcompiler.dll (beside it) for the game, in a
// process of its own, kept running for many shaders. The game (d3dcompiler.cpp) starts one per compile thread and
// talks to it over its standard input / output; if DXC crashes here, the game sees the pipe close, starts a new
// worker and tries that shader again. A player's PC faulted inside dxcompiler.dll at random places (28 Nov).
//
// Request:  u32 magic 'RDXC', u32 stage (1 pixel, 0 vertex), u32 size, size bytes of HLSL.
// Reply:    u32 magic, i32 HRESULT, u32 object size, object bytes, u32 error-text size, error-text bytes.
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <wrl/client.h>
#include "dxcapi.h"

using Microsoft::WRL::ComPtr;

namespace
{
constexpr uint32_t kMagic = 0x43584452; // "RDXC"

bool ReadExact(HANDLE h, void* data, DWORD size)
{
    auto* p = static_cast<uint8_t*>(data);
    while (size)
    {
        DWORD got = 0;
        if (!ReadFile(h, p, size, &got, nullptr) || !got)
            return false;
        p += got;
        size -= got;
    }
    return true;
}

bool WriteExact(HANDLE h, const void* data, DWORD size)
{
    auto* p = static_cast<const uint8_t*>(data);
    while (size)
    {
        DWORD put = 0;
        if (!WriteFile(h, p, size, &put, nullptr) || !put)
            return false;
        p += put;
        size -= put;
    }
    return true;
}
} // namespace

int wmain()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // a crash ends this process, no dialog
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir(path, n < MAX_PATH ? n : 0);
    dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
    LoadLibraryExW((dir + L"dxil.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    HMODULE m = LoadLibraryExW((dir + L"dxcompiler.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    auto create = m ? reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(m, "DxcCreateInstance")) : nullptr;
    ComPtr<IDxcCompiler3> compiler;
    if (!create || FAILED(create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))))
        return 2;
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    std::string hlsl;
    for (;;)
    {
        uint32_t head[3];
        if (!ReadExact(in, head, sizeof(head)) || head[0] != kMagic)
            return 0; // the game closed the pipe
        hlsl.resize(head[2]);
        if (head[2] && !ReadExact(in, hlsl.data(), head[2]))
            return 0;
        const bool pixel = head[1] == 1;
        // The same arguments as the in-process path (d3dcompiler.cpp DxcCompileHlsl).
        std::vector<LPCWSTR> args = { L"-E", L"main", L"-T", pixel ? L"ps_6_0" : L"vs_6_0", L"-HV", L"2018", L"-O3", L"-Qstrip_reflect" };
        if (!pixel)
        {
            args.push_back(L"-D");
            args.push_back(L"REGPU_VERTEX_STAGE=1");
        }
        DxcBuffer source{ hlsl.data(), hlsl.size(), DXC_CP_UTF8 };
        ComPtr<IDxcResult> result;
        HRESULT hr = compiler->Compile(&source, args.data(), UINT32(args.size()), nullptr, IID_PPV_ARGS(&result));
        std::string object, errors;
        if (SUCCEEDED(hr))
        {
            result->GetStatus(&hr);
            ComPtr<IDxcBlobUtf8> text;
            if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&text), nullptr)) && text && text->GetStringLength())
                errors.assign(text->GetStringPointer(), text->GetStringLength());
            ComPtr<IDxcBlob> blob;
            if (SUCCEEDED(hr) && SUCCEEDED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&blob), nullptr)) && blob)
                object.assign(static_cast<const char*>(blob->GetBufferPointer()), blob->GetBufferSize());
        }
        const uint32_t reply[3] = { kMagic, uint32_t(hr), uint32_t(object.size()) };
        const uint32_t errorSize = uint32_t(errors.size());
        if (!WriteExact(out, reply, sizeof(reply)) || !WriteExact(out, object.data(), DWORD(object.size())) ||
            !WriteExact(out, &errorSize, 4) || !WriteExact(out, errors.data(), errorSize))
            return 0;
    }
}
