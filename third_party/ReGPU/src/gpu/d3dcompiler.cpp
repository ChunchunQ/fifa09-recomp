// The HLSL compiler, from d3dcompiler_47.dll beside the game executable when there is one (we ship Microsoft's, from the
// Windows SDK's Redist folder), else the system's. Under Wine and Proton the system copy is Wine's own
// reimplementation, which fails on our translated shaders (large SM 5.1 programs with unbounded texture
// arrays): no game shader compiled, a black screen with the game running behind it. ReGPU defines the two
// functions it uses here instead of linking d3dcompiler.lib, so every call goes to the copy loaded below.
#include <windows.h>
#include <d3dcompiler.h>
#include <string>
#include <vector>
#include "log.h"

namespace
{
HMODULE Library()
{
    static const HMODULE module = [] {
        wchar_t path[MAX_PATH];
        const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        HMODULE m = nullptr;
        if (n && n < MAX_PATH)
        {
            std::wstring local(path, n);
            local = local.substr(0, local.find_last_of(L"\\/") + 1) + L"d3dcompiler_47.dll";
            // A full path loads that file even where Wine would substitute its builtin for the bare name.
            m = LoadLibraryExW(local.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
        Log("d3dcompiler: %s", m ? "using d3dcompiler_47.dll beside the executable" : "using the system's d3dcompiler_47.dll");
        if (!m)
            m = LoadLibraryW(L"d3dcompiler_47.dll");
        if (!m)
            Log("d3dcompiler: d3dcompiler_47.dll not found: no shader can be compiled");
        return m;
    }();
    return module;
}

template <typename F>
F Function(const char* name)
{
    HMODULE m = Library();
    return m ? reinterpret_cast<F>(GetProcAddress(m, name)) : nullptr;
}
} // namespace

HRESULT WINAPI D3DCompile(LPCVOID src, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* defines, ID3DInclude* include, LPCSTR entry,
    LPCSTR target, UINT flags1, UINT flags2, ID3DBlob** code, ID3DBlob** errors)
{
    static const auto f = Function<pD3DCompile>("D3DCompile");
    if (errors)
        *errors = nullptr;
    return f ? f(src, size, name, defines, include, entry, target, flags1, flags2, code, errors) : E_NOTIMPL;
}

HRESULT WINAPI D3DCreateBlob(SIZE_T size, ID3DBlob** blob)
{
    using CreateBlob = HRESULT(WINAPI*)(SIZE_T, ID3DBlob**);
    static const auto f = Function<CreateBlob>("D3DCreateBlob");
    return f ? f(size, blob) : E_NOTIMPL;
}

// [mk9] DXC: the translated shaders compiled to DXIL (SM 6.0) by dxcompiler.dll beside the executable (shipped with
// dxil.dll, which signs the result). About 10x faster than fxc on MK9's shaders (an MK9 first start compiles ~1,250
// of them), and it runs under Proton as it is (no Wine compiler involved). REGPU_FXC=1, or no dxcompiler.dll beside
// the executable: fxc as before.
#include <atomic>
#include <cstdio>
#include <mutex>
#include <wrl/client.h>
#include "dxcapi.h"

namespace
{
DxcCreateInstanceProc DxcCreate()
{
    static const DxcCreateInstanceProc create = []() -> DxcCreateInstanceProc {
        if (getenv("REGPU_FXC"))
            return nullptr;
        wchar_t path[MAX_PATH];
        const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (!n || n >= MAX_PATH)
            return nullptr;
        std::wstring dir(path, n);
        dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
        // dxil.dll first, from the same folder: dxcompiler.dll looks for it by name to sign the DXIL.
        LoadLibraryExW((dir + L"dxil.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        HMODULE m = LoadLibraryExW((dir + L"dxcompiler.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        auto f = m ? reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(m, "DxcCreateInstance")) : nullptr;
        Log("dxc: %s", f ? "compiling shaders with dxcompiler.dll beside the executable (DXIL, SM 6.0)" : "not found: fxc compiles the shaders");
        return f;
    }();
    return create;
}

// [dxcseh] DXC's Compile under SEH. A player's first start (28 Nov, MK9 0352) died with an access violation inside
// dxcompiler.dll (read of 0xFFFFFFFFFFFFFFFF) while six workers compiled; the same shader compiles fine everywhere
// else, so it is not one bad shader. Caught here, the compile is retried on a new compiler instead of ending the game.
// No C++ objects in this function (SEH rule).
// A fault in a called function, as one inside dxcompiler.dll is (clang's __try covers calls, not the
// function's own instructions).
__declspec(noinline) void TestFault()
{
    *static_cast<volatile int*>(nullptr) = 1;
}
HRESULT GuardedCompile(IDxcCompiler3* compiler, const DxcBuffer* source, LPCWSTR* args, UINT32 count, IDxcResult** result,
    DWORD* fault)
{
    __try
    {
        // REGPU_TEST_DXC_FAULT=n: the n-th compile of the run faults here once (tests this guard).
        static LONG countdown = [] { const char* v = getenv("REGPU_TEST_DXC_FAULT"); return v ? atol(v) : 0L; }();
        if (countdown > 0 && InterlockedDecrement(&countdown) == 0)
            TestFault();
        return compiler->Compile(source, args, count, nullptr, __uuidof(IDxcResult), reinterpret_cast<void**>(result));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        *fault = GetExceptionCode();
        return E_UNEXPECTED;
    }
}
std::atomic<int> g_dxcFaults{ 0 };
// [dxcseh] After a fault the rest of the run compiles one shader at a time (less load on a PC that may be unstable
// under all cores, and no other DXC instance running beside one that crashed).
std::mutex g_dxcSerial;
} // namespace

bool DxcAvailable()
{
    return DxcCreate() != nullptr;
}

// [dxcproc] DXC in a process of its own (dxc.exe from the same DXC release, beside the executable). A player's PC
// (28 Nov: Ryzen 5 7500F) faulted inside dxcompiler.dll twice, at random places, while the first start compiled on all
// cores: in the game's process that ended the game or left it in an unknown state. In a child process a fault costs
// that one compile, which is tried again; the game never sees it. Same arguments, same DXIL (dxil.dll signs it).
// REGPU_DXC_INPROC=1: compile in the game's process as before.
namespace
{
class BytesBlob final : public ID3DBlob
{
public:
    explicit BytesBlob(std::string bytes) : m_bytes(std::move(bytes)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D10Blob))
        {
            *out = static_cast<ID3DBlob*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG n = --m_refs;
        if (!n)
            delete this;
        return n;
    }
    LPVOID STDMETHODCALLTYPE GetBufferPointer() override { return m_bytes.data(); }
    SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return m_bytes.size(); }

private:
    std::atomic<ULONG> m_refs{ 1 };
    std::string m_bytes;
};

std::wstring ExeDir()
{
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir(path, n < MAX_PATH ? n : 0);
    return dir.substr(0, dir.find_last_of(L"\\/") + 1);
}

const std::wstring& DxcExe()
{
    static const std::wstring exe = [] {
        std::wstring e = getenv("REGPU_DXC_INPROC") || getenv("REGPU_FXC") ? L"" : ExeDir() + L"dxc.exe";
        if (!e.empty() && GetFileAttributesW(e.c_str()) == INVALID_FILE_ATTRIBUTES)
            e.clear();
        Log("dxc: %s", e.empty() ? "compiling in the game's process (dxcompiler.dll)" : "compiling in a separate process (dxc.exe): a compiler crash costs one retry, not the game");
        return e;
    }();
    return exe;
}

// The children die with the game (a compile still running when the game is closed or killed).
HANDLE ChildJob()
{
    static const HANDLE job = [] {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (j)
            SetInformationJobObject(j, JobObjectExtendedLimitInformation, &info, sizeof(info));
        return j;
    }();
    return job;
}

bool ReadAll(const std::wstring& path, std::string& out)
{
    out.clear();
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f)
        return false;
    char buffer[65536];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0)
        out.append(buffer, n);
    fclose(f);
    return true;
}

std::atomic<int> g_childFaults{ 0 };

HRESULT DxcCompileInChild(const std::string& hlsl, bool pixel, ID3DBlob** code, ID3DBlob** errors)
{
    static const std::wstring dir = [] {
        wchar_t temp[MAX_PATH + 1];
        const DWORD n = GetTempPathW(MAX_PATH + 1, temp);
        std::wstring d = std::wstring(temp, n < MAX_PATH + 1 ? n : 0) + L"regpu-dxc\\";
        CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }();
    static std::atomic<unsigned> counter{ 0 };
    const std::wstring base = dir + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(counter++);
    const std::wstring src = base + L".hlsl", obj = base + L".dxil", err = base + L".err";
    if (FILE* f = _wfopen(src.c_str(), L"wb"))
    {
        fwrite(hlsl.data(), 1, hlsl.size(), f);
        fclose(f);
    }
    else
        return E_FAIL;
    std::wstring cmd = L"\"" + DxcExe() + L"\" -nologo -E main -T " + (pixel ? L"ps_6_0" : L"vs_6_0") +
        L" -HV 2018 -O3 -Qstrip_reflect" + (pixel ? L"" : L" -D REGPU_VERTEX_STAGE=1") + L" -Fo \"" + obj + L"\" -Fe \"" +
        err + L"\" \"" + src + L"\"";
    HRESULT hr = E_FAIL;
    for (int attempt = 0; attempt < 3; attempt++)
    {
        DeleteFileW(obj.c_str());
        STARTUPINFOW si{ sizeof(si) };
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> line(cmd.begin(), cmd.end());
        line.push_back(L'\0');
        if (!CreateProcessW(DxcExe().c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                nullptr, nullptr, &si, &pi))
        {
            Log("dxc: dxc.exe did not start (error %lu)", GetLastError());
            break;
        }
        if (HANDLE job = ChildJob())
            AssignProcessToJobObject(job, pi.hProcess);
        // REGPU_TEST_DXC_FAULT=n: the n-th child is ended as if it had crashed (tests the retry).
        static LONG testFault = [] { const char* v = getenv("REGPU_TEST_DXC_FAULT"); return v ? atol(v) : 0L; }();
        if (testFault > 0 && InterlockedDecrement(&testFault) == 0)
            TerminateProcess(pi.hProcess, 0xC0000005);
        ResumeThread(pi.hThread);
        DWORD exit = 0;
        if (WaitForSingleObject(pi.hProcess, 180000) != WAIT_OBJECT_0)
        {
            TerminateProcess(pi.hProcess, 0xDEAD);
            WaitForSingleObject(pi.hProcess, 5000);
            exit = 0xDEAD;
        }
        else
            GetExitCodeProcess(pi.hProcess, &exit);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (exit == 0)
        {
            std::string bytes;
            if (ReadAll(obj, bytes) && !bytes.empty())
            {
                *code = new BytesBlob(std::move(bytes));
                hr = S_OK;
            }
            break;
        }
        if (exit < 0xC0000000u && exit != 0xDEAD)
        {
            // A compile error (exit 1): the message as D3DCompile gives it.
            std::string text;
            if (errors && ReadAll(err, text) && !text.empty())
                *errors = new BytesBlob(text + '\0');
            break;
        }
        const int n = ++g_childFaults;
        Log("dxc: dxc.exe crashed (exit %08lX) on a %s shader, %s (fault %d this run)", exit, pixel ? "pixel" : "vertex",
            attempt < 2 ? "trying again" : "giving up on it", n);
    }
    DeleteFileW(src.c_str());
    DeleteFileW(obj.c_str());
    DeleteFileW(err.c_str());
    return hr;
}

// [dxcworker] Faster than a dxc.exe per shader (a process start each, first start 47 -> 72 s): one regpu-dxc.exe per
// compile thread, kept running and fed shader after shader over pipes (dxc_worker.cpp). Same isolation: a crash in it
// closes its pipe, a new worker starts and the shader is tried again.
const std::wstring& WorkerExe()
{
    static const std::wstring exe = [] {
        std::wstring e = getenv("REGPU_DXC_INPROC") || getenv("REGPU_FXC") ? L"" : ExeDir() + L"regpu-dxc.exe";
        if (!e.empty() && GetFileAttributesW(e.c_str()) == INVALID_FILE_ATTRIBUTES)
            e.clear();
        if (!e.empty())
            Log("dxc: compiling in worker processes (regpu-dxc.exe): a compiler crash costs one retry, not the game");
        return e;
    }();
    return exe;
}

constexpr uint32_t kWorkerMagic = 0x43584452; // "RDXC"

struct Worker
{
    HANDLE process = nullptr, toChild = nullptr, fromChild = nullptr;
    ~Worker() { Close(); }
    void Close()
    {
        for (HANDLE* h : { &toChild, &fromChild, &process })
            if (*h)
            {
                CloseHandle(*h);
                *h = nullptr;
            }
    }
    bool Start()
    {
        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        HANDLE childIn = nullptr, childOut = nullptr;
        if (!CreatePipe(&childIn, &toChild, &sa, 1 << 20))
            return false;
        if (!CreatePipe(&fromChild, &childOut, &sa, 1 << 20))
        {
            CloseHandle(childIn);
            Close();
            return false;
        }
        SetHandleInformation(toChild, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(fromChild, HANDLE_FLAG_INHERIT, 0);
        // Only these two handles go to the child: with several workers started at once, one inheriting another's pipe
        // would keep that pipe open after its worker died (no end-of-file, the compile thread would wait forever).
        HANDLE inherit[2] = { childIn, childOut };
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<uint8_t> list(size);
        auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
        bool ok = InitializeProcThreadAttributeList(attrs, 1, 0, &size) &&
            UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr);
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = childIn;
        si.StartupInfo.hStdOutput = childOut;
        si.StartupInfo.hStdError = childOut;
        si.lpAttributeList = attrs;
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + WorkerExe() + L"\"";
        std::vector<wchar_t> line(cmd.begin(), cmd.end());
        line.push_back(L'\0');
        ok = ok && CreateProcessW(WorkerExe().c_str(), line.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                       &si.StartupInfo, &pi);
        DeleteProcThreadAttributeList(attrs);
        CloseHandle(childIn);
        CloseHandle(childOut);
        if (!ok)
        {
            Log("dxc: regpu-dxc.exe did not start (error %lu)", GetLastError());
            Close();
            return false;
        }
        if (HANDLE job = ChildJob())
            AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        return true;
    }
    bool Write(const void* data, DWORD size)
    {
        auto* p = static_cast<const uint8_t*>(data);
        while (size)
        {
            DWORD put = 0;
            if (!WriteFile(toChild, p, size, &put, nullptr) || !put)
                return false;
            p += put;
            size -= put;
        }
        return true;
    }
    bool Read(void* data, DWORD size)
    {
        auto* p = static_cast<uint8_t*>(data);
        while (size)
        {
            DWORD got = 0;
            if (!ReadFile(fromChild, p, size, &got, nullptr) || !got)
                return false;
            p += got;
            size -= got;
        }
        return true;
    }
};

std::atomic<int> g_workerFaults{ 0 };

HRESULT DxcCompileInWorker(const std::string& hlsl, bool pixel, ID3DBlob** code, ID3DBlob** errors)
{
    thread_local Worker worker;
    for (int attempt = 0; attempt < 3; attempt++)
    {
        if (!worker.process && !worker.Start())
            return E_FAIL;
        // REGPU_TEST_DXC_FAULT=n: the worker is ended as if crashed before the n-th compile (tests the retry).
        static LONG testFault = [] { const char* v = getenv("REGPU_TEST_DXC_FAULT"); return v ? atol(v) : 0L; }();
        if (testFault > 0 && InterlockedDecrement(&testFault) == 0)
        {
            TerminateProcess(worker.process, 0xC0000005);
            WaitForSingleObject(worker.process, 5000);
        }
        const uint32_t head[3] = { kWorkerMagic, pixel ? 1u : 0u, uint32_t(hlsl.size()) };
        uint32_t reply[3] = {}, errorSize = 0;
        std::string object, text;
        bool ok = worker.Write(head, sizeof(head)) && worker.Write(hlsl.data(), DWORD(hlsl.size())) &&
            worker.Read(reply, sizeof(reply)) && reply[0] == kWorkerMagic;
        if (ok)
        {
            object.resize(reply[2]);
            ok = (!reply[2] || worker.Read(object.data(), reply[2])) && worker.Read(&errorSize, 4);
        }
        if (ok)
        {
            text.resize(errorSize);
            ok = !errorSize || worker.Read(text.data(), errorSize);
        }
        if (ok)
        {
            const HRESULT hr = HRESULT(reply[1]);
            if (errors && !text.empty())
                *errors = new BytesBlob(text + '\0');
            if (FAILED(hr) || object.empty())
                return FAILED(hr) ? hr : E_FAIL;
            *code = new BytesBlob(std::move(object));
            return S_OK;
        }
        DWORD exit = 0;
        WaitForSingleObject(worker.process, 5000);
        GetExitCodeProcess(worker.process, &exit);
        worker.Close();
        const int n = ++g_workerFaults;
        Log("dxc: regpu-dxc.exe ended (exit %08lX) during a %s shader, %s (fault %d this run)", exit,
            pixel ? "pixel" : "vertex", attempt < 2 ? "a new worker tries again" : "giving up on it", n);
    }
    return E_FAIL;
}
} // namespace

// The same entry point, stage macro and result as D3DCompile; code/errors are ID3DBlob-compatible (IDxcBlob shares
// ID3D10Blob's interface).
HRESULT DxcCompileHlsl(const std::string& hlsl, bool pixel, ID3DBlob** code, ID3DBlob** errors)
{
    using Microsoft::WRL::ComPtr;
    *code = nullptr;
    if (errors)
        *errors = nullptr;
    const DxcCreateInstanceProc create = DxcCreate();
    if (!create)
        return E_NOTIMPL;
    if (!WorkerExe().empty()) // [dxcworker]
        return DxcCompileInWorker(hlsl, pixel, code, errors);
    if (!DxcExe().empty()) // [dxcproc]
        return DxcCompileInChild(hlsl, pixel, code, errors);
    // One compiler per thread (the compile workers run in parallel).
    thread_local ComPtr<IDxcCompiler3> compiler;
    thread_local ComPtr<IDxcUtils> utils;
    if (!compiler && FAILED(create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))))
        return E_FAIL;
    if (!utils && FAILED(create(CLSID_DxcUtils, IID_PPV_ARGS(&utils))))
        return E_FAIL;
    // HLSL 2018: the translator's vector || and ?: (2021 wants or() / select()).
    std::vector<LPCWSTR> args = { L"-E", L"main", L"-T", pixel ? L"ps_6_0" : L"vs_6_0", L"-HV", L"2018", L"-O3", L"-Qstrip_reflect" };
    if (!pixel)
    {
        args.push_back(L"-D");
        args.push_back(L"REGPU_VERTEX_STAGE=1");
    }
    DxcBuffer source{ hlsl.data(), hlsl.size(), DXC_CP_UTF8 };
    ComPtr<IDxcResult> result;
    HRESULT hr = E_FAIL;
    for (int attempt = 0;; attempt++)
    {
        DWORD fault = 0;
        IDxcResult* raw = nullptr;
        std::unique_lock<std::mutex> serial(g_dxcSerial, std::defer_lock);
        if (g_dxcFaults.load(std::memory_order_relaxed))
            serial.lock();
        hr = GuardedCompile(compiler.Get(), &source, args.data(), UINT32(args.size()), &raw, &fault);
        if (!fault)
        {
            result.Attach(raw);
            break;
        }
        // [dxcseh] The crashed compiler is left alone (not released: its state is unknown); a new one per retry.
        const int n = ++g_dxcFaults;
        Log("dxc: compiler crashed (exception %08lX) on a %s shader, %s (fault %d this run)", fault, pixel ? "pixel" : "vertex",
            attempt < 2 ? "trying again on a new compiler, one shader at a time from now" : "giving up on it", n);
        compiler.Detach();
        utils.Detach();
        if (attempt >= 2 || FAILED(create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))) ||
            FAILED(create(CLSID_DxcUtils, IID_PPV_ARGS(&utils))))
            return E_FAIL;
    }
    if (FAILED(hr))
        return hr;
    result->GetStatus(&hr);
    if (errors)
    {
        ComPtr<IDxcBlobUtf8> text;
        if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&text), nullptr)) && text && text->GetStringLength())
        {
            ComPtr<IDxcBlob> blob;
            if (SUCCEEDED(text.As(&blob)))
                *errors = reinterpret_cast<ID3DBlob*>(blob.Detach());
        }
    }
    if (FAILED(hr))
        return hr;
    ComPtr<IDxcBlob> object;
    if (FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr)) || !object || !object->GetBufferSize())
        return E_FAIL;
    *code = reinterpret_cast<ID3DBlob*>(object.Detach());
    return S_OK;
}
