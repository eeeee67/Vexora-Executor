// Vexora process injection helper.
// Supports thread hijacking (no new remote thread), NtCreateThreadEx and
// CreateRemoteThread based LoadLibraryW injection. The hijack shellcode is
// written to a RX page and only its private data/stack page stays writable,
// so the target never sees an RWX payload page.
//
// A Roblox-specific path follows "The SKID Bible" for RobloxPlayerBeta.exe:
// locate Hyperion's CFG bitmap by pattern scan, mark the shellcode page as a
// valid indirect-call target, find the task scheduler's Heartbeat job through
// its vtable, swap the vtable for a read-only shadow copy whose run slot
// points at the shellcode, and let the game call it on its own thread. No
// remote thread is created, so Hyperion's thread-creation monitor is not hit.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
constexpr uint32_t kHijackMagic = 0x56455831; // "VEX1"
constexpr size_t kPageSize = 0x1000;
constexpr size_t kHijackRegionSize = 16 * kPageSize; // one RX code page, one RW data page, RW private stack
constexpr size_t kHijackDataOffset = kPageSize;
constexpr size_t kHijackOffOrigRsp = kHijackDataOffset;
constexpr size_t kHijackOffStackTop = kHijackDataOffset + 8;
constexpr size_t kHijackOffOrigRip = kHijackDataOffset + 16;
constexpr size_t kHijackStackTopOffset = 0xFFF0;
constexpr uintptr_t kThreadHideFromDebugger = 0x00000004;
constexpr size_t kRobloxStackTopOffset = kHijackStackTopOffset;
constexpr size_t kRobloxJobRunIndex = 8;             // 9th vtable slot (zero-based 8) as in the Bible

struct Options
{
    enum class Mode { Inject, List, Hold, Help, SelfTest, RobloxSelfTest, ManualMapSelfTest };
    Mode mode = Mode::Help;
    DWORD pid = 0;
    DWORD tid = 0;
    std::wstring process;
    std::wstring dll;
    std::wstring method = L"auto";
    DWORD timeoutMs = 5000;
    DWORD holdMs = 0;
    bool hideThread = false;
    bool debug = false;
};

struct InjectResult
{
    bool ok = false;
    int code = 0;
    std::wstring method;
    uintptr_t module = 0;
    std::wstring detail;
};

struct ThreadCandidate
{
    DWORD tid = 0;
};

void WriteUtf8(HANDLE stream, const std::wstring& text)
{
    if (text.empty())
        return;
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (bytes <= 0)
        return;
    std::string buffer(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        buffer.data(), bytes, nullptr, nullptr);
    DWORD written = 0;
    WriteFile(stream, buffer.data(), static_cast<DWORD>(buffer.size()), &written, nullptr);
}

void PrintLine(const std::wstring& line)
{
    WriteUtf8(GetStdHandle(STD_OUTPUT_HANDLE), line + L"\n");
}

void DebugLine(const Options& options, const std::wstring& line)
{
    if (options.debug)
        PrintLine(L"VEXORA_DEBUG " + line);
}

std::wstring Win32Error(DWORD error)
{
    wchar_t* buffer = nullptr;
    DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring message = length && buffer ? std::wstring(buffer, length) : L"Win32 error " + std::to_wstring(error);
    if (buffer)
        LocalFree(buffer);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n'))
        message.pop_back();
    return message;
}

DWORD FindProcessByName(const std::wstring& name)
{
    std::wstring wanted = name;
    if (wanted.find(L'.') == std::wstring::npos)
        wanted += L".exe";
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD found = 0;
    if (Process32FirstW(snapshot, &entry))
    {
        do
        {
            if (_wcsicmp(entry.szExeFile, wanted.c_str()) == 0)
            {
                found = entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

void ListProcesses()
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=10 message=" + Win32Error(GetLastError()));
        return;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry))
    {
        do
        {
            PrintLine(std::to_wstring(entry.th32ProcessID) + L"\t" + entry.szExeFile);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
}

bool WriteRemote(HANDLE process, void* address, const void* data, size_t size)
{
    SIZE_T written = 0;
    return WriteProcessMemory(process, address, data, size, &written) && written == size;
}

bool ReadRemote(HANDLE process, const void* address, void* data, size_t size)
{
    SIZE_T read = 0;
    return ReadProcessMemory(process, address, data, size, &read) && read == size;
}

bool ModuleLoaded(DWORD pid, const std::wstring& dllPath)
{
    const size_t slash = dllPath.find_last_of(L"\\/");
    const std::wstring fileName = slash == std::wstring::npos ? dllPath : dllPath.substr(slash + 1);
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snapshot != INVALID_HANDLE_VALUE)
        {
            MODULEENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            bool found = false;
            if (Module32FirstW(snapshot, &entry))
            {
                do
                {
                    if (_wcsicmp(entry.szModule, fileName.c_str()) == 0)
                    {
                        found = true;
                        break;
                    }
                } while (Module32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
            if (found)
                return true;
        }
        Sleep(50);
    }
    return false;
}

bool RemoteAlloc(HANDLE process, size_t size, DWORD protection, void** address)
{
    *address = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE, protection);
    return *address != nullptr;
}

uintptr_t ModuleBase(DWORD pid, const std::wstring& dll);
uintptr_t RemoteModuleBase(HANDLE process, const std::wstring& moduleName, std::wstring* fullPath);

struct RemotePath
{
    HANDLE process = nullptr;
    void* address = nullptr;
    uintptr_t remoteAddress() const { return reinterpret_cast<uintptr_t>(address); }
    ~RemotePath()
    {
        if (address)
            VirtualFreeEx(process, address, 0, MEM_RELEASE);
    }
};

bool PrepareRemotePath(HANDLE process, const std::wstring& path, RemotePath& remote)
{
    const size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    if (!RemoteAlloc(process, bytes, PAGE_READWRITE, &remote.address))
        return false;
    remote.process = process;
    return WriteRemote(process, remote.address, path.c_str(), bytes);
}

std::vector<DWORD> EnumerateThreads(DWORD pid)
{
    std::vector<DWORD> threads;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return threads;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry))
    {
        do
        {
            if (entry.th32OwnerProcessID == pid && entry.th32ThreadID != 0)
                threads.push_back(entry.th32ThreadID);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return threads;
}

void AppendByte(std::vector<uint8_t>& code, uint8_t value)
{
    code.push_back(value);
}

void AppendBytes(std::vector<uint8_t>& code, std::initializer_list<uint8_t> values)
{
    code.insert(code.end(), values.begin(), values.end());
}

void AppendUInt32(std::vector<uint8_t>& code, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        code.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xff));
}

void AppendUInt64(std::vector<uint8_t>& code, uint64_t value)
{
    for (int i = 0; i < 8; ++i)
        code.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xff));
}

// Patch the displacement of an instruction whose disp32 follows its opcode.
void PatchRipDisplacement(std::vector<uint8_t>& code, size_t displacementOffset,
    size_t nextInstructionOffset, uint64_t targetOffset)
{
    const int64_t displacement = static_cast<int64_t>(targetOffset) - static_cast<int64_t>(nextInstructionOffset);
    const uint32_t value = static_cast<uint32_t>(static_cast<int32_t>(displacement));
    for (int i = 0; i < 4; ++i)
        code[displacementOffset + static_cast<size_t>(i)] = static_cast<uint8_t>((value >> (8 * i)) & 0xff);
}

// Builds position-independent shellcode for the hijack path. The code saves
// the interrupted thread's stack pointer and registers, switches to a private
// stack, calls LoadLibraryW, publishes the result, then restores the original
// context and jumps back to the interrupted RIP without touching the red zone.
std::vector<uint8_t> BuildHijackShellcode(uintptr_t remoteBase, uintptr_t pathAddress,
    uintptr_t loadLibrary, uintptr_t resultAddress, uintptr_t originalRun = 0)
{
    std::vector<uint8_t> code;
    code.reserve(224);

    // mov [rip+disp], rsp  (save original RSP)
    AppendBytes(code, {0x48, 0x89, 0x25});
    const size_t origRspDisp = code.size();
    AppendUInt32(code, 0);
    PatchRipDisplacement(code, origRspDisp, code.size(), kHijackOffOrigRsp);

    // Stay on the thread's real stack: allocating below RSP keeps the TEB
    // StackLimit/StackBase range valid for _chkstk inside LoadLibraryW. A
    // private VirtualAlloc region can sit below StackLimit and make the
    // loader's stack probe fail.
    AppendBytes(code, {0x48, 0x81, 0xEC, 0x00, 0x04, 0x00, 0x00}); // sub rsp, 0x400
    AppendBytes(code, {0x48, 0x83, 0xE4, 0xF0}); // and rsp, -16

    AppendByte(code, 0x9C); // pushfq
    AppendBytes(code, {0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57}); // rax, rcx, rdx, rbx, rbp, rsi, rdi
    AppendBytes(code, {0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53,
                       0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}); // r8..r15
    if (originalRun)
    {
        // Save `this` (the job object) in the saved r12 slot while we call out.
        AppendBytes(code, {0x4C, 0x8B, 0xE1}); // mov r12, rcx
    }

    AppendBytes(code, {0x48, 0x83, 0xEC, 0x20}); // sub rsp, 0x20 (shadow space)
    AppendBytes(code, {0x48, 0xB9});
    AppendUInt64(code, pathAddress); // mov rcx, path
    AppendBytes(code, {0x48, 0xB8});
    AppendUInt64(code, loadLibrary); // mov rax, LoadLibraryW
    AppendBytes(code, {0xFF, 0xD0}); // call rax

    AppendBytes(code, {0x65, 0x44, 0x8B, 0x14, 0x25, 0x68, 0x00, 0x00, 0x00}); // mov r10d, gs:[0x68] (LastError)
    AppendBytes(code, {0x49, 0xBB});
    AppendUInt64(code, resultAddress); // mov r11, result slot
    AppendBytes(code, {0x49, 0x89, 0x03}); // mov [r11], rax
    AppendBytes(code, {0x45, 0x89, 0x53, 0x0C}); // mov [r11+0xC], r10d
    AppendBytes(code, {0x41, 0xC7, 0x43, 0x08});
    AppendUInt32(code, kHijackMagic); // mov dword ptr [r11+8], magic

    if (originalRun)
    {
        // The vtable shellcode replaces the job's run slot, so it must still
        // invoke the original run method after loading the DLL. Stack is still
        // aligned for the call and the saved nonvolatile register gets popped
        // back below.
        AppendBytes(code, {0x49, 0x8B, 0xCC}); // mov rcx, r12
        AppendBytes(code, {0x48, 0xB8});
        AppendUInt64(code, originalRun); // mov rax, original run method
        AppendBytes(code, {0xFF, 0xD0}); // call rax
    }

    AppendBytes(code, {0x48, 0x83, 0xC4, 0x20}); // add rsp, 0x20
    AppendBytes(code, {0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C,
                       0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58}); // pop r15..r8
    AppendBytes(code, {0x5F, 0x5E, 0x5D, 0x5B, 0x5A, 0x59, 0x58}); // rdi, rsi, rbp, rbx, rdx, rcx, rax
    AppendByte(code, 0x9D); // popfq

    // mov rsp, [rip+disp] (restore original RSP)
    AppendBytes(code, {0x48, 0x8B, 0x25});
    const size_t restoreRspDisp = code.size();
    AppendUInt32(code, 0);
    PatchRipDisplacement(code, restoreRspDisp, code.size(), kHijackOffOrigRsp);

    if (originalRun)
    {
        // Called through the job vtable: return normally to the caller.
        AppendByte(code, 0xC3); // ret
    }
    else
    {
        // push [rip+disp]; ret avoids an indirect jump that Hyperion's CFG
        // would validate against a mid-function interrupted RIP.
        AppendBytes(code, {0xFF, 0x35});
        const size_t jumpDisp = code.size();
        AppendUInt32(code, 0);
        PatchRipDisplacement(code, jumpDisp, code.size(), kHijackOffOrigRip);
        AppendByte(code, 0xC3); // ret
    }

    (void)remoteBase;
    return code;
}

using NtCreateThreadExFn = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, PVOID, HANDLE, PVOID, PVOID,
    ULONG, SIZE_T, SIZE_T, SIZE_T, PVOID);

InjectResult InjectCreateRemoteThread(DWORD pid, HANDLE process, const std::wstring& dll,
    uintptr_t loadLibrary, DWORD timeoutMs)
{
    InjectResult result;
    result.method = L"createremotethread";
    RemotePath remote;
    if (!PrepareRemotePath(process, dll, remote))
    {
        result.code = 11;
        result.detail = L"VirtualAllocEx/WriteProcessMemory for the DLL path failed: " + Win32Error(GetLastError());
        return result;
    }
    HANDLE thread = CreateRemoteThread(process, nullptr, 0,
        reinterpret_cast<LPTHREAD_START_ROUTINE>(loadLibrary), remote.address, 0, nullptr);
    if (!thread)
    {
        result.code = 12;
        result.detail = L"CreateRemoteThread failed: " + Win32Error(GetLastError());
        return result;
    }
    DWORD wait = WaitForSingleObject(thread, timeoutMs);
    if (wait == WAIT_TIMEOUT)
    {
        CloseHandle(thread);
        result.code = 13;
        result.detail = L"CreateRemoteThread did not finish within the timeout.";
        return result;
    }
    if (wait != WAIT_OBJECT_0)
    {
        result.code = 14;
        result.detail = L"Waiting for the remote thread failed: " + Win32Error(GetLastError());
        CloseHandle(thread);
        return result;
    }
    DWORD exitCode = 0;
    GetExitCodeThread(thread, &exitCode);
    CloseHandle(thread);
    if (exitCode == 0 && !ModuleLoaded(pid, dll))
    {
        result.code = 15;
        result.detail = L"LoadLibraryW returned zero inside the target process.";
        return result;
    }
    result.ok = true;
    result.module = ModuleBase(pid, dll);
    if (result.module == 0)
        result.module = exitCode;
    return result;
}

InjectResult InjectNtCreateThreadEx(DWORD pid, HANDLE process, const std::wstring& dll,
    uintptr_t loadLibrary, DWORD timeoutMs, bool hideThread)
{
    InjectResult result;
    result.method = L"ntcreatethreadex";
    const auto createThread = reinterpret_cast<NtCreateThreadExFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateThreadEx"));
    if (!createThread)
    {
        result.code = 20;
        result.detail = L"NtCreateThreadEx is unavailable in ntdll.dll.";
        return result;
    }
    RemotePath remote;
    if (!PrepareRemotePath(process, dll, remote))
    {
        result.code = 21;
        result.detail = L"VirtualAllocEx/WriteProcessMemory for the DLL path failed: " + Win32Error(GetLastError());
        return result;
    }
    HANDLE thread = nullptr;
    const LONG status = createThread(&thread, THREAD_ALL_ACCESS, nullptr, process,
        reinterpret_cast<PVOID>(loadLibrary), remote.address, hideThread ? kThreadHideFromDebugger : 0,
        0, 0, 0, nullptr);
    if (status < 0 || !thread)
    {
        result.code = 22;
        result.detail = L"NtCreateThreadEx failed with status 0x" + std::to_wstring(static_cast<uint32_t>(status)) + L".";
        return result;
    }
    const DWORD wait = WaitForSingleObject(thread, timeoutMs);
    if (wait != WAIT_OBJECT_0)
    {
        CloseHandle(thread);
        result.code = wait == WAIT_TIMEOUT ? 23 : 24;
        result.detail = wait == WAIT_TIMEOUT
            ? L"NtCreateThreadEx thread did not finish within the timeout."
            : L"Waiting for the NtCreateThreadEx thread failed.";
        return result;
    }
    DWORD exitCode = 0;
    GetExitCodeThread(thread, &exitCode);
    CloseHandle(thread);
    if (exitCode == 0 && !ModuleLoaded(pid, dll))
    {
        result.code = 25;
        result.detail = L"LoadLibraryW returned zero inside the target process.";
        return result;
    }
    result.ok = true;
    result.module = ModuleBase(pid, dll);
    if (result.module == 0)
        result.module = exitCode;
    return result;
}

bool WaitForThreadLeftShellcode(HANDLE thread, uintptr_t codeBase)
{
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        if (SuspendThread(thread) == static_cast<DWORD>(-1))
            return true;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_CONTROL;
        bool outside = true;
        if (GetThreadContext(thread, &context))
            outside = context.Rip < codeBase || context.Rip >= codeBase + kPageSize;
        ResumeThread(thread);
        if (outside)
            return true;
        Sleep(3);
    }
    return false;
}

InjectResult InjectThreadHijack(DWORD pid, HANDLE process, const std::wstring& dll,
    uintptr_t loadLibrary, DWORD timeoutMs, DWORD requestedTid, bool debug)
{
    Options debugOptions;
    debugOptions.debug = debug;
    InjectResult result;
    result.method = L"threadhijack";
    std::vector<DWORD> candidates = requestedTid ? std::vector<DWORD>{requestedTid} : EnumerateThreads(pid);
    if (candidates.empty())
    {
        result.code = 30;
        result.detail = L"No suitable thread was found in the target process.";
        return result;
    }

    const size_t pathBytes = (dll.size() + 1) * sizeof(wchar_t);
    struct ParamBlock
    {
        uint64_t module = 0;
        uint32_t magic = 0;
        uint32_t padding = 0;
        wchar_t path[1];
    };
    const size_t paramSize = 16 + pathBytes;
    void* paramRemote = nullptr;
    if (!RemoteAlloc(process, paramSize, PAGE_READWRITE, &paramRemote))
    {
        result.code = 31;
        result.detail = L"VirtualAllocEx for the hijack parameters failed: " + Win32Error(GetLastError());
        return result;
    }
    auto freeParam = [&]() { if (paramRemote) { VirtualFreeEx(process, paramRemote, 0, MEM_RELEASE); paramRemote = nullptr; } };

    std::vector<uint8_t> params(paramSize, 0);
    std::memcpy(params.data() + 16, dll.c_str(), pathBytes);
    if (!WriteRemote(process, paramRemote, params.data(), params.size()))
    {
        result.code = 32;
        result.detail = L"WriteProcessMemory for the hijack parameters failed: " + Win32Error(GetLastError());
        freeParam();
        return result;
    }

    void* codeRemote = nullptr;
    if (!RemoteAlloc(process, kHijackRegionSize, PAGE_READWRITE, &codeRemote))
    {
        result.code = 33;
        result.detail = L"VirtualAllocEx for the hijack shellcode failed: " + Win32Error(GetLastError());
        freeParam();
        return result;
    }
    auto freeCode = [&]() { if (codeRemote) { VirtualFreeEx(process, codeRemote, 0, MEM_RELEASE); codeRemote = nullptr; } };
    const uintptr_t codeBase = reinterpret_cast<uintptr_t>(codeRemote);
    const uintptr_t paramBase = reinterpret_cast<uintptr_t>(paramRemote);

    std::vector<uint8_t> shellcode = BuildHijackShellcode(codeBase, paramBase + 16, loadLibrary, paramBase);
    if (shellcode.size() > kPageSize)
    {
        result.code = 34;
        result.detail = L"Hijack shellcode exceeded its page.";
        freeCode();
        freeParam();
        return result;
    }
    std::vector<uint8_t> region(kHijackRegionSize, 0);
    std::memcpy(region.data(), shellcode.data(), shellcode.size());
    const uint64_t stackTop = static_cast<uint64_t>(codeBase + kHijackStackTopOffset);
    std::memcpy(region.data() + kHijackOffStackTop, &stackTop, sizeof(stackTop));
    if (!WriteRemote(process, codeRemote, region.data(), region.size()))
    {
        result.code = 35;
        result.detail = L"WriteProcessMemory for the hijack shellcode failed: " + Win32Error(GetLastError());
        freeCode();
        freeParam();
        return result;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtectEx(process, codeRemote, kPageSize, PAGE_EXECUTE_READ, &oldProtect))
    {
        result.code = 36;
        result.detail = L"VirtualProtectEx for the RX shellcode page failed: " + Win32Error(GetLastError());
        freeCode();
        freeParam();
        return result;
    }

    int lastError = 0;
    std::wstring lastDetail = L"No thread context could be captured.";
    for (DWORD tid : candidates)
    {
        HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
            THREAD_QUERY_INFORMATION, FALSE, tid);
        if (!thread)
        {
            lastError = 40;
            lastDetail = L"OpenThread failed: " + Win32Error(GetLastError());
            continue;
        }
        if (SuspendThread(thread) == static_cast<DWORD>(-1))
        {
            lastError = 41;
            lastDetail = L"SuspendThread failed: " + Win32Error(GetLastError());
            CloseHandle(thread);
            continue;
        }
        CONTEXT original{};
        original.ContextFlags = CONTEXT_FULL;
        if (!GetThreadContext(thread, &original))
        {
            lastError = 42;
            lastDetail = L"GetThreadContext failed: " + Win32Error(GetLastError());
            ResumeThread(thread);
            CloseHandle(thread);
            continue;
        }
        const uint64_t originalRip = static_cast<uint64_t>(original.Rip);
        if (debug)
        {
            wchar_t line[256];
            swprintf_s(line, L"hijack tid=%lu rip=0x%llX rsp=0x%llX code=0x%llX path=0x%llX loadLibrary=0x%llX",
                tid, static_cast<unsigned long long>(original.Rip), static_cast<unsigned long long>(original.Rsp),
                static_cast<unsigned long long>(codeBase), static_cast<unsigned long long>(paramBase + 16),
                static_cast<unsigned long long>(loadLibrary));
            DebugLine(debugOptions, line);
        }
        // Write only the original RIP slot; the rest of the page keeps its shellcode/stack data.
        if (!WriteRemote(process, reinterpret_cast<void*>(codeBase + kHijackOffOrigRip),
                &originalRip, sizeof(originalRip)))
        {
            lastError = 43;
            lastDetail = L"WriteProcessMemory for the original RIP failed: " + Win32Error(GetLastError());
            ResumeThread(thread);
            CloseHandle(thread);
            continue;
        }
        CONTEXT hijacked = original;
        hijacked.Rip = static_cast<DWORD64>(codeBase);
        if (!SetThreadContext(thread, &hijacked))
        {
            lastError = 44;
            lastDetail = L"SetThreadContext failed: " + Win32Error(GetLastError());
            ResumeThread(thread);
            CloseHandle(thread);
            continue;
        }
        // Clear any stale result before execution.
        uint64_t zero[2] = {0, 0};
        WriteRemote(process, paramRemote, zero, sizeof(zero));
        ResumeThread(thread);

        bool done = false;
        const ULONGLONG start = GetTickCount64();
        while (GetTickCount64() - start < timeoutMs)
        {
            uint8_t resultBytes[16] = {};
            if (ReadRemote(process, paramRemote, resultBytes, sizeof(resultBytes)))
            {
                uint64_t module = 0;
                uint32_t magic = 0;
                std::memcpy(&module, resultBytes, sizeof(module));
                std::memcpy(&magic, resultBytes + 8, sizeof(magic));
                if (magic == kHijackMagic)
                {
                    result.module = static_cast<uintptr_t>(module);
                    done = module != 0 || ModuleLoaded(pid, dll);
                    if (debug)
                    {
                        wchar_t line[128];
                        swprintf_s(line, L"hijack completed tid=%lu module=0x%llX", tid, static_cast<unsigned long long>(module));
                        DebugLine(debugOptions, line);
                    }
                    if (done)
                    {
                        WaitForThreadLeftShellcode(thread, codeBase);
                    }
                    break;
                }
            }
            Sleep(5);
        }
        if (done)
        {
            result.ok = true;
            if (result.module == 0)
                result.module = ModuleBase(pid, dll);
            CloseHandle(thread);
            freeCode();
            freeParam();
            return result;
        }

        // Restore the original thread context so a failed attempt leaves the
        // thread where it was before the hijack.
        SuspendThread(thread);
        SetThreadContext(thread, &original);
        ResumeThread(thread);
        CloseHandle(thread);
        if (GetTickCount64() - start >= timeoutMs)
        {
            lastError = 45;
            lastDetail = L"LoadLibraryW did not complete on the hijacked thread within the timeout.";
            break;
        }
        lastError = 46;
        lastDetail = L"LoadLibraryW returned zero on the hijacked thread.";
    }

    freeCode();
    freeParam();
    result.code = lastError ? lastError : 45;
    result.detail = lastDetail;
    return result;
}

uintptr_t ModuleBase(DWORD pid, const std::wstring& dll)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    const size_t slash = dll.find_last_of(L"\\/");
    const std::wstring fileName = slash == std::wstring::npos ? dll : dll.substr(slash + 1);
    uintptr_t base = 0;
    if (Module32FirstW(snapshot, &entry))
    {
        do
        {
            if (_wcsicmp(entry.szModule, fileName.c_str()) == 0)
            {
                base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return base;
}

bool ParseMethod(const std::wstring& value, std::wstring& normalized)
{
    std::wstring lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    if (lower == L"auto") normalized = L"auto";
    else if (lower == L"roblox" || lower == L"rpb" || lower == L"vtable" || lower == L"threadless") normalized = L"roblox";
    else if (lower == L"threadhijack" || lower == L"hijack" || lower == L"th") normalized = L"threadhijack";
    else if (lower == L"ntcreatethreadex" || lower == L"nt" || lower == L"ntcreate") normalized = L"ntcreatethreadex";
    else if (lower == L"createremotethread" || lower == L"crt" || lower == L"remotethread") normalized = L"createremotethread";
    else return false;
    return true;
}

// ---------- Roblox / Hyperion threadless path (The SKID Bible) ----------

uintptr_t RemoteModuleBase(HANDLE process, const std::wstring& moduleName, std::wstring* fullPath)
{
    DWORD pid = GetProcessId(process);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    uintptr_t base = 0;
    if (Module32FirstW(snapshot, &entry))
    {
        do
        {
            if (_wcsicmp(entry.szModule, moduleName.c_str()) == 0)
            {
                base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                if (fullPath)
                    *fullPath = entry.szExePath;
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return base;
}

bool ReadRemoteString(HANDLE process, uintptr_t address, std::wstring& value, size_t maxBytes = 0x100)
{
    wchar_t buffer[0x100]{};
    if (!ReadRemote(process, reinterpret_cast<const void*>(address), buffer, std::min(maxBytes, sizeof(buffer) - sizeof(wchar_t))))
        return false;
    buffer[(sizeof(buffer) / sizeof(buffer[0])) - 1] = L'\0';
    size_t length = 0;
    while (length < (sizeof(buffer) / sizeof(buffer[0])) - 1 && buffer[length] && buffer[length] < 0x10000)
        ++length;
    if (length == 0)
        return false;
    value.assign(buffer, length);
    return true;
}

// Finds a byte pattern (0xCC wildcard mask) inside a remote module's .text
// section. This mirrors the Bible's pattern scanner: it avoids IAT hooks and
// keeps working across Roblox versions as long as the signature is stable.
struct PatternByte { uint8_t value; bool wildcard; };

std::vector<size_t> FindPattern(uintptr_t base, const std::vector<uint8_t>& image, const std::wstring& pattern)
{
    std::vector<PatternByte> bytes;
    size_t start = 0;
    while (start < pattern.size())
    {
        size_t end = pattern.find(L' ', start);
        if (end == std::wstring::npos)
            end = pattern.size();
        std::wstring token = pattern.substr(start, end - start);
        if (!token.empty())
        {
            if (token == L"??" || token == L"?" || token == L"*")
                bytes.push_back({0, true});
            else
                bytes.push_back({static_cast<uint8_t>(wcstoul(token.c_str(), nullptr, 16)), false});
        }
        start = end + 1;
    }
    std::vector<size_t> hits;
    if (bytes.empty() || bytes.size() > image.size())
        return hits;
    for (size_t i = 0; i + bytes.size() <= image.size(); ++i)
    {
        bool match = true;
        for (size_t j = 0; j < bytes.size(); ++j)
        {
            if (!bytes[j].wildcard && image[i + j] != bytes[j].value) { match = false; break; }
        }
        if (match)
            hits.push_back(i);

    }
    (void)base;
    return hits;
}

// Reads a remote module's PE headers and section layout and copies a section's
// bytes for pattern scanning. Returns false when the headers are unreadable.
struct RemoteModule
{
    uintptr_t base = 0;
    size_t size = 0;
    uintptr_t textBase = 0;
    size_t textSize = 0;
    uintptr_t byfronBase = 0;
    size_t byfronSize = 0;
    std::vector<uint8_t> text;
    std::vector<uint8_t> byfron;
    std::vector<std::pair<uintptr_t, size_t>> dataRanges;
};

bool LoadRemoteModule(HANDLE process, uintptr_t base, RemoteModule& module)
{
    if (!base)
        return false;
    IMAGE_DOS_HEADER dos{};
    if (!ReadRemote(process, reinterpret_cast<const void*>(base), &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    IMAGE_NT_HEADERS64 nt{};
    if (!ReadRemote(process, reinterpret_cast<const void*>(base + dos.e_lfanew), &nt, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
        return false;
    module.base = base;
    module.size = nt.OptionalHeader.SizeOfImage;
    module.textBase = 0;
    module.textSize = 0;
    module.byfronBase = 0;
    module.byfronSize = 0;
    module.dataRanges.clear();
    const uintptr_t ntAddress = base + dos.e_lfanew;
    // Section headers live right after the remote NT headers; they must be
    // addressed in the target process, not relative to our local stack copy.
    const size_t sectionListOffset = offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
        nt.FileHeader.SizeOfOptionalHeader;
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i)
    {
        IMAGE_SECTION_HEADER header{};
        if (!ReadRemote(process, reinterpret_cast<const void*>(ntAddress + sectionListOffset +
                i * sizeof(IMAGE_SECTION_HEADER)), &header, sizeof(header)))
            continue;
        char name[9]{};
        std::memcpy(name, header.Name, 8);
        const size_t virtualSize = header.Misc.VirtualSize ? header.Misc.VirtualSize : header.SizeOfRawData;
        const uintptr_t sectionBase = base + header.VirtualAddress;
        if (_stricmp(name, ".text") == 0)
        {
            module.textBase = sectionBase;
            module.textSize = virtualSize;
        }
        else if (_stricmp(name, ".byfron") == 0)
        {
            module.byfronBase = sectionBase;
            module.byfronSize = virtualSize;
        }
        else if (virtualSize > 0 && (header.Characteristics & IMAGE_SCN_MEM_READ) &&
            !(header.Characteristics & IMAGE_SCN_MEM_EXECUTE))
        {
            // Vtables live in non-executable data/rdata sections, never in the
            // 110 MB .text section (which is why candidates were so slow).
            module.dataRanges.emplace_back(sectionBase, virtualSize);
        }
    }
    auto readSection = [&](uintptr_t sectionBase, size_t sectionSize, std::vector<uint8_t>& out)
    {
        if (!sectionBase || sectionSize == 0 || sectionSize > 0x20000000)
            return;
        out.resize(sectionSize);
        SIZE_T read = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<const void*>(sectionBase), out.data(), out.size(), &read) ||
            read != out.size())
            out.clear();
    };
    readSection(module.textBase, module.textSize, module.text);
    readSection(module.byfronBase, module.byfronSize, module.byfron);
    return true;
}

// Locates the CFG bitmap as described in the Bible: find a movabs of the
// 0x7FFFFFFFFFFF pointer mask, then follow a nearby RIP-relative load to the
// bitmap pointer. Both instructions are tried across the whole .text section.
uintptr_t FindRobloxCfgBitmap(HANDLE process, const RemoteModule& module, uintptr_t& cfgFunction)
{
    cfgFunction = 0;
    auto scan = [&](uintptr_t sectionBase, const std::vector<uint8_t>& text) -> uintptr_t
    {
        if (text.size() < 16)
            return 0;
        for (size_t i = 0; i + 10 <= text.size(); ++i)
        {
            // movabs r64, 0x7FFFFFFFFFFF: 48/49 B8..BF FF FF FF FF FF 7F 00 00
            if ((text[i] != 0x48 && text[i] != 0x49) || text[i + 1] < 0xB8 || text[i + 1] > 0xBF)
                continue;
            if (text[i + 2] != 0xFF || text[i + 3] != 0xFF || text[i + 4] != 0xFF ||
                text[i + 5] != 0xFF || text[i + 6] != 0xFF || text[i + 7] != 0x7F ||
                text[i + 8] != 0x00 || text[i + 9] != 0x00)
                continue;
            if (!cfgFunction)
                cfgFunction = sectionBase + i;
            const size_t stop = std::min(text.size() - 7, i + 0x600);
            for (size_t j = i; j < stop; ++j)
            {
                // Any RIP-relative qword load: 48/4C 8B [modrm with mod=00, rm=101].
                if ((text[j] != 0x48 && text[j] != 0x4C) || text[j + 1] != 0x8B || (text[j + 2] & 0xC7) != 0x05)
                    continue;
                int32_t displacement = 0;
                std::memcpy(&displacement, text.data() + j + 3, sizeof(displacement));
                const uintptr_t target = sectionBase + j + 7 + static_cast<intptr_t>(displacement);
                uintptr_t bitmap = 0;
                if (ReadRemote(process, reinterpret_cast<const void*>(target), &bitmap, sizeof(bitmap)) &&
                    bitmap > 0x10000 && bitmap < 0x00007FFFFFFFFFFFULL)
                    return bitmap;
            }
        }
        return 0;
    };
    // Hyperion's CFG helper lives in RobloxPlayerBeta.dll's .byfron section in
    // current builds (the .exe .text pages are encrypted at rest). Check
    // .byfron first, then .text for older layouts.
    uintptr_t bitmap = scan(module.byfronBase, module.byfron);
    if (!bitmap)
        bitmap = scan(module.textBase, module.text);
    return bitmap;
}

bool IsWritableProtect(DWORD protect)
{
    return (protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// Enumerates committed, readable private memory regions of the target and
// returns candidates for the task scheduler job array. The Bible notes that
// JOB_SIZE and scheduler offsets change per version, so we scan pointer-aligned
// slots for a plausible job: [vtable][self pointer] where vtable[8] is code.
struct JobCandidate
{
    uintptr_t job = 0;
    uintptr_t vtable = 0;
    uintptr_t run = 0;
    int score = 0;
};

std::vector<JobCandidate> FindHeartbeatCandidates(HANDLE process, const RemoteModule& module, bool debug,
    const Options& options)
{
    std::vector<JobCandidate> results;
    std::unordered_map<uintptr_t, uintptr_t> vtableRuns;
    std::unordered_set<uintptr_t> seenJobs;
    auto ResolveVtable = [&](uintptr_t vtable) -> uintptr_t
    {
        auto found = vtableRuns.find(vtable);
        if (found != vtableRuns.end())
            return found->second;
        uint64_t entries[16] = {};
        uintptr_t run = 0;
        if (ReadRemote(process, reinterpret_cast<const void*>(vtable), entries, sizeof(entries)))
        {
            int codeEntries = 0;
            for (int index = 0; index < 16; ++index)
                if (entries[index] >= module.textBase && entries[index] < module.textBase + module.textSize)
                    ++codeEntries;
            run = entries[kRobloxJobRunIndex];
            if (codeEntries < 2 || run < module.textBase || run >= module.textBase + module.textSize)
                run = 0;
        }
        vtableRuns[vtable] = run;
        return run;
    };
    auto IsVtableAddress = [&](uintptr_t vtable) -> bool
    {
        if (vtable < module.base || vtable >= module.base + module.size || (vtable & 7))
            return false;
        if (!module.dataRanges.empty())
        {
            for (const auto& range : module.dataRanges)
                if (vtable >= range.first && vtable < range.first + range.second)
                    return true;
            return false;
        }
        return !(vtable >= module.textBase && vtable < module.textBase + module.textSize);
    };

    // Preferred path: walk the Roblox 0.751 scheduler job list directly and
    // resolve the exact "Heartbeat" job. This is deterministic and avoids
    // relying on heap string patterns (which can be absent while the client is
    // still launching or when the name is heap-allocated).
    constexpr uintptr_t kSchedulerGlobal = 0x9C22AF8;
    constexpr uintptr_t kSchedulerJobsStart = 0xC8;
    constexpr uintptr_t kSchedulerJobsEnd = 0xD0;
    constexpr uintptr_t kJobNameOffset = 0x18;
    uintptr_t scheduler = 0;
    if (ReadRemote(process, reinterpret_cast<const void*>(module.base + kSchedulerGlobal), &scheduler, sizeof(scheduler)) && scheduler)
    {
        uintptr_t jobsStart = 0;
        uintptr_t jobsEnd = 0;
        if (ReadRemote(process, reinterpret_cast<const void*>(scheduler + kSchedulerJobsStart), &jobsStart, sizeof(jobsStart)) &&
            ReadRemote(process, reinterpret_cast<const void*>(scheduler + kSchedulerJobsEnd), &jobsEnd, sizeof(jobsEnd)) &&
            jobsStart && jobsEnd && jobsStart < jobsEnd &&
            ((jobsEnd - jobsStart) % 0x10) == 0 && ((jobsEnd - jobsStart) / 0x10) <= 65536)
        {
            for (uintptr_t current = jobsStart; current < jobsEnd; current += 0x10)
            {
                uintptr_t job = 0;
                if (!ReadRemote(process, reinterpret_cast<const void*>(current), &job, sizeof(job)) || !job)
                    continue;
                const uintptr_t nameAddress = job + kJobNameOffset;
                uint64_t namePtr = 0, nameSize = 0, nameCapacity = 0;
                if (!ReadRemote(process, reinterpret_cast<const void*>(nameAddress), &namePtr, sizeof(namePtr)) ||
                    !ReadRemote(process, reinterpret_cast<const void*>(nameAddress + 0x10), &nameSize, sizeof(nameSize)) ||
                    !ReadRemote(process, reinterpret_cast<const void*>(nameAddress + 0x18), &nameCapacity, sizeof(nameCapacity)) ||
                    nameSize == 0 || nameSize > 128 || nameCapacity < nameSize)
                    continue;
                uintptr_t nameData = nameAddress;
                if (nameCapacity >= 16 &&
                    !ReadRemote(process, reinterpret_cast<const void*>(nameAddress), &nameData, sizeof(nameData)))
                    continue;
                std::string jobName(static_cast<size_t>(nameSize), '\0');
                if (!ReadRemote(process, reinterpret_cast<const void*>(nameData), jobName.data(), jobName.size()))
                    continue;
                uintptr_t vtable = 0;
                if (!ReadRemote(process, reinterpret_cast<const void*>(job), &vtable, sizeof(vtable)) || !vtable)
                    continue;
                const uintptr_t run = ResolveVtable(vtable);
                if (!run || !seenJobs.insert(job).second)
                    continue;
                int score = 200;
                char overrideJob[96]{};
                if (GetEnvironmentVariableA("VEXORA_TARGET_JOB", overrideJob, sizeof(overrideJob)) > 0 &&
                    jobName == overrideJob)
                    score = 9000;
                // Prefer jobs Roblox dispatches forever. Heartbeat was observed
                // to stop being dispatched ~13 s after injection, while the
                // render loop keeps running for the lifetime of the client.
                else if (jobName == "Heartbeat")
                    score = 3000;
                else if (jobName == "RenderJob")
                    score = 2800;
                else if (jobName == "PreRenderJob")
                    score = 2600;
                else if (jobName == "WaitingHybridScriptsJob")
                    score = 1500;
                else if (jobName == "TimerTickerJob")
                    score = 400;
                results.push_back({job, vtable, run, score});
            }
        }
    }

    // Find the ASCII job name instead of testing every qword in ~2 GB of heap.
    // Each "Heartbeat" string is followed backwards up to 0x200 bytes for a
    // self-referential job object whose first field is a data-section vtable.
    const char needle[] = "Heartbeat";
    const size_t needleLength = sizeof(needle) - 1;
    size_t regionsScanned = 0, stringsSeen = 0, objectsSeen = 0, bytesScanned = 0;
    uintptr_t address = 0;
    const uintptr_t end = 0x7FFFFFFFFFFFULL;
    while (address < end)
    {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQueryEx(process, reinterpret_cast<LPCVOID>(address), &info, sizeof(info)))
            break;
        const uintptr_t next = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        const bool readable = info.State == MEM_COMMIT &&
            (info.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) &&
            !(info.Protect & PAGE_GUARD);
        if (readable && info.Type == MEM_PRIVATE && info.RegionSize >= 0x1000 && info.RegionSize <= 0x10000000)
        {
            std::vector<uint8_t> block(info.RegionSize);
            SIZE_T read = 0;
            if (ReadProcessMemory(process, info.BaseAddress, block.data(), block.size(), &read) && read == block.size())
            {
                ++regionsScanned; bytesScanned += block.size();
                const uintptr_t blockBase = reinterpret_cast<uintptr_t>(info.BaseAddress);
                const uint8_t* begin = block.data();
                const uint8_t* finish = block.data() + block.size();
                const uint8_t* cursor = begin;
                while (cursor + needleLength <= finish)
                {
                    const uint8_t* hit = static_cast<const uint8_t*>(std::memchr(cursor, 'H', static_cast<size_t>(finish - cursor)));
                    if (!hit)
                        break;
                    cursor = hit + 1;
                    if (static_cast<size_t>(finish - hit) < needleLength ||
                        std::memcmp(hit, needle, needleLength) != 0)
                        continue;
                    const size_t hitOffset = static_cast<size_t>(hit - begin);
                    ++stringsSeen;
                    for (size_t back = 0; back <= 0x200 && back <= hitOffset; back += 8)
                    {
                        const size_t offset = hitOffset - back;
                        if (offset + 16 > block.size())
                            continue;
                        const uintptr_t slot = blockBase + offset;
                        if (slot & 7)
                            continue;
                        uintptr_t vtable = 0;
                        uint64_t self = 0;
                        std::memcpy(&vtable, block.data() + offset, sizeof(vtable));
                        std::memcpy(&self, block.data() + offset + 8, sizeof(self));
                        if (!IsVtableAddress(vtable) || self != static_cast<uint64_t>(slot))
                            continue;
                        ++objectsSeen;
                        const uintptr_t run = ResolveVtable(vtable);
                        if (!run || !seenJobs.insert(slot).second)
                            continue;
                        // The real scheduler job stores its name as an inline
                        // SSO std::string: "Heartbeat" + 7 padding bytes, then
                        // length 9 and capacity 15. Profiler objects also
                        // contain nearby Heartbeat labels, so reward the exact
                        // SSO name+length and closeness to the object header.
                        bool ssoName = false;
                        if (hitOffset + 0x20 <= block.size())
                        {
                            uint64_t nameLength = 0, nameCapacity = 0;
                            std::memcpy(&nameLength, block.data() + hitOffset + 0x10, sizeof(nameLength));
                            std::memcpy(&nameCapacity, block.data() + hitOffset + 0x18, sizeof(nameCapacity));
                            ssoName = nameLength == needleLength && nameCapacity >= needleLength;
                        }
                        const int score = ssoName
                            ? 1000 - static_cast<int>(std::min<size_t>(back, 0x300))
                            : 100 - static_cast<int>(std::min<size_t>(back, 0x300));
                        results.push_back({slot, vtable, run, score});
                    }
                }
            }
        }
        if (next <= address)
            break;
        address = next;
    }
    std::sort(results.begin(), results.end(), [](const JobCandidate& left, const JobCandidate& right)
    {
        if (left.score != right.score)
            return left.score > right.score;
        return left.job < right.job;
    });
    if (debug)
    {
        wchar_t line[256];
        swprintf_s(line, L"roblox job candidates=%zu vtables=%zu regions=%zu bytes=0x%zX strings=%zu objects=%zu", results.size(), vtableRuns.size(), regionsScanned, bytesScanned, stringsSeen, objectsSeen);
        DebugLine(options, line);
        for (size_t i = 0; i < results.size() && i < 5; ++i)
        {
            swprintf_s(line, L"roblox candidate job=0x%llX vtable=0x%llX run=0x%llX score=%d",
                static_cast<unsigned long long>(results[i].job), static_cast<unsigned long long>(results[i].vtable),
                static_cast<unsigned long long>(results[i].run), results[i].score);
            DebugLine(options, line);
        }
    }
    return results;
}

// Marks a page range in the CFG bitmap as valid indirect-call targets. Windows
// CFG uses one bit per 4 KiB page: pageIndex = address >> 12, byteIndex =
// pageIndex >> 3, bit = 1 << (pageIndex & 7). The Bible's Hyperion snippet
// matches this (shr 0xf = byte index, shr 0xc = page index, and 7 = bit).
bool PatchCfgBitmap(HANDLE process, uintptr_t bitmap, uintptr_t pageBase, size_t size, const Options& options)
{
    if (!bitmap)
        return false;
    const uintptr_t start = pageBase & ~static_cast<uintptr_t>(0xFFF);
    const uintptr_t stop = (pageBase + size + 0xFFF) & ~static_cast<uintptr_t>(0xFFF);
    bool patched = false;
    for (uintptr_t address = start; address < stop; address += 0x1000)
    {
        const uintptr_t pageIndex = address >> 0x0C;
        const uintptr_t byteIndex = pageIndex >> 3;
        const uint8_t bit = static_cast<uint8_t>(1u << (pageIndex & 7));
        // Hyperion reserves the 4 GB CFG bitmap lazily: the byte covering our
        // shellcode range is usually uncommitted until it is needed. Commit
        // just its 4 KB bitmap page before reading/patching the bit.
        const uintptr_t byteAddress = bitmap + byteIndex;
        const uintptr_t bitmapPage = byteAddress & ~static_cast<uintptr_t>(0xFFF);
        MEMORY_BASIC_INFORMATION bitmapInfo{};
        if (VirtualQueryEx(process, reinterpret_cast<LPCVOID>(bitmapPage), &bitmapInfo, sizeof(bitmapInfo)) &&
            bitmapInfo.State != MEM_COMMIT)
        {
            if (!VirtualAllocEx(process, reinterpret_cast<void*>(bitmapPage), 0x1000, MEM_COMMIT, PAGE_READWRITE))
            {
                if (options.debug)
                {
                    wchar_t line[192];
                    swprintf_s(line, L"cfg commit failed page=0x%llX error=%s",
                        static_cast<unsigned long long>(bitmapPage), Win32Error(GetLastError()).c_str());
                    DebugLine(options, line);
                }
                continue;
            }
            if (options.debug)
            {
                wchar_t line[160];
                swprintf_s(line, L"cfg committed bitmap page=0x%llX for byte=0x%llX",
                    static_cast<unsigned long long>(bitmapPage), static_cast<unsigned long long>(byteAddress));
                DebugLine(options, line);
            }
        }
        uint8_t current = 0;
        if (!ReadRemote(process, reinterpret_cast<const void*>(byteAddress), &current, 1))
            continue;
        const uint8_t updated = static_cast<uint8_t>(current | bit);
        if (updated == current)
            continue;
        DWORD oldProtect = 0;
        const bool changedProtect = VirtualProtectEx(process, reinterpret_cast<void*>(bitmap + byteIndex), 1,
            PAGE_READWRITE, &oldProtect) != 0;
        const bool written = WriteRemote(process, reinterpret_cast<void*>(bitmap + byteIndex), &updated, 1);
        if (changedProtect)
            VirtualProtectEx(process, reinterpret_cast<void*>(bitmap + byteIndex), 1, oldProtect, &oldProtect);
        if (written)
            patched = true;
        if (options.debug)
        {
            wchar_t line[192];
            swprintf_s(line, L"cfg patch page=0x%llX byte=0x%llX value=0x%02X",
                static_cast<unsigned long long>(address), static_cast<unsigned long long>(bitmap + byteIndex), updated);
            DebugLine(options, line);
        }
    }
    return patched;
}

// ---------- Manual mapping (bypasses Hyperion's unsigned-image policy) ----------
// Roblox enables ProcessSignaturePolicy, so LoadLibraryW on an unsigned DLL
// fails with ERROR_INVALID_IMAGE_HASH (577). VexoraRuntime.dll is compiled
// with the static CRT and imports only KERNEL32.dll, so a small manual mapper
// can lay it out in the target and let the Heartbeat shellcode call its entry
// point directly (still with no new thread).

struct PeSectionInfo
{
    std::string name;
    uint32_t virtualAddress = 0;
    uint32_t virtualSize = 0;
    uint32_t rawOffset = 0;
    uint32_t rawSize = 0;
    uint32_t characteristics = 0;
};

struct MappedImage
{
    bool ok = false;
    uintptr_t base = 0;
    uintptr_t entry = 0;
    std::wstring error;
};

bool ReadLocalFileBytes(const std::wstring& path, std::vector<uint8_t>& data, std::wstring& error)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        error = L"CreateFile failed: " + Win32Error(GetLastError());
        return false;
    }
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart <= 0 || fileSize.QuadPart > 64LL * 1024 * 1024)
    {
        CloseHandle(file);
        error = L"DLL file size is invalid.";
        return false;
    }
    data.resize(static_cast<size_t>(fileSize.QuadPart));
    size_t completed = 0;
    while (completed < data.size())
    {
        const DWORD wanted = static_cast<DWORD>(std::min<size_t>(data.size() - completed, 1u << 20));
        DWORD read = 0;
        if (!ReadFile(file, data.data() + completed, wanted, &read, nullptr) || read == 0)
        {
            CloseHandle(file);
            error = L"ReadFile failed: " + Win32Error(GetLastError());
            return false;
        }
        completed += read;
    }
    CloseHandle(file);
    return true;
}

bool LocalRvaToOffset(const std::vector<uint8_t>& file, const std::vector<PeSectionInfo>& sections,
    uint32_t headersSize, uint32_t rva, size_t& offset)
{
    if (rva < headersSize)
    {
        offset = rva;
        return offset < file.size();
    }
    for (const auto& section : sections)
    {
        const uint32_t span = std::max(section.virtualSize, section.rawSize);
        if (rva >= section.virtualAddress && rva < section.virtualAddress + span)
        {
            const uint32_t delta = rva - section.virtualAddress;
            if (delta >= section.rawSize)
                return false;
            offset = static_cast<size_t>(section.rawOffset) + delta;
            return offset < file.size();
        }
    }
    return false;
}

bool LocalStringAtRva(const std::vector<uint8_t>& file, const std::vector<PeSectionInfo>& sections,
    uint32_t headersSize, uint32_t rva, std::string& value)
{
    size_t offset = 0;
    if (!LocalRvaToOffset(file, sections, headersSize, rva, offset))
        return false;
    value.clear();
    while (offset < file.size() && value.size() < 512 && file[offset])
        value.push_back(static_cast<char>(file[offset++]));
    return !value.empty();
}

bool ReadRemoteAscii(HANDLE process, uintptr_t address, std::string& value)
{
    char buffer[512]{};
    if (!ReadRemote(process, reinterpret_cast<const void*>(address), buffer, sizeof(buffer) - 1))
        return false;
    value.clear();
    for (size_t i = 0; i < sizeof(buffer) - 1 && buffer[i]; ++i)
        value.push_back(buffer[i]);
    return !value.empty();
}

uintptr_t ResolveRemoteExport(HANDLE process, uintptr_t moduleBase, const char* name,
    WORD ordinal, int depth = 0)
{
    if (!moduleBase || depth > 8)
        return 0;
    IMAGE_DOS_HEADER dos{};
    if (!ReadRemote(process, reinterpret_cast<const void*>(moduleBase), &dos, sizeof(dos)) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    IMAGE_NT_HEADERS64 nt{};
    if (!ReadRemote(process, reinterpret_cast<const void*>(moduleBase + dos.e_lfanew), &nt, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE)
        return 0;
    const IMAGE_DATA_DIRECTORY directory = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!directory.VirtualAddress || !directory.Size)
        return 0;
    IMAGE_EXPORT_DIRECTORY exports{};
    if (!ReadRemote(process, reinterpret_cast<const void*>(moduleBase + directory.VirtualAddress),
            &exports, sizeof(exports)))
        return 0;

    uint32_t functionRva = 0;
    if (name)
    {
        DWORD low = 0;
        DWORD high = exports.NumberOfNames;
        bool found = false;
        while (low < high)
        {
            const DWORD middle = low + (high - low) / 2;
            uint32_t nameRva = 0;
            if (!ReadRemote(process, reinterpret_cast<const void*>(moduleBase + exports.AddressOfNames +
                    middle * sizeof(DWORD)), &nameRva, sizeof(nameRva)))
                return 0;
            std::string candidate;
            if (!ReadRemoteAscii(process, moduleBase + nameRva, candidate))
                return 0;
            const int compare = std::strcmp(candidate.c_str(), name);
            if (compare == 0)
            {
                WORD ordinalIndex = 0;
                if (!ReadRemote(process, reinterpret_cast<const void*>(moduleBase + exports.AddressOfNameOrdinals +
                        middle * sizeof(WORD)), &ordinalIndex, sizeof(ordinalIndex)))
                    return 0;
                if (!ReadRemote(process, reinterpret_cast<const void*>(moduleBase + exports.AddressOfFunctions +
                        ordinalIndex * sizeof(DWORD)), &functionRva, sizeof(functionRva)))
                    return 0;
                found = true;
                break;
            }
            if (compare < 0)
                low = middle + 1;
            else
                high = middle;
        }
        if (!found)
            return 0;
    }
    else
    {
        if (ordinal < exports.Base || ordinal - exports.Base >= exports.NumberOfFunctions)
            return 0;
        if (!ReadRemote(process, reinterpret_cast<const void*>(moduleBase + exports.AddressOfFunctions +
                (ordinal - exports.Base) * sizeof(DWORD)), &functionRva, sizeof(functionRva)))
            return 0;
    }

    if (functionRva >= directory.VirtualAddress && functionRva < directory.VirtualAddress + directory.Size)
    {
        // Forwarded export, e.g. "KERNELBASE.Sleep".
        std::string forwarder;
        if (!ReadRemoteAscii(process, moduleBase + functionRva, forwarder))
            return 0;
        const size_t dot = forwarder.find('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= forwarder.size())
            return 0;
        std::string moduleName = forwarder.substr(0, dot);
        if (moduleName.size() < 4 || _stricmp(moduleName.c_str() + moduleName.size() - 4, ".dll") != 0)
            moduleName += ".dll";
        std::wstring wideModule(moduleName.begin(), moduleName.end());
        uintptr_t targetModule = RemoteModuleBase(process, wideModule, nullptr);
        if (targetModule)
            return ResolveRemoteExport(process, targetModule, forwarder.c_str() + dot + 1, 0, depth + 1);
        // API-set forwarders (api-ms-win-core-*.dll) resolve through the loader's
        // API set schema to KERNELBASE or NTDLL rather than appearing as loaded
        // modules under their contract names.
        if (moduleName.size() >= 11 && _strnicmp(moduleName.c_str(), "api-ms-win-", 11) == 0)
        {
            const wchar_t* fallbacks[] = {L"KERNELBASE.dll", L"ntdll.dll"};
            for (const wchar_t* fallback : fallbacks)
            {
                uintptr_t fallbackModule = RemoteModuleBase(process, fallback, nullptr);
                if (!fallbackModule)
                    continue;
                uintptr_t resolved = ResolveRemoteExport(process, fallbackModule,
                    forwarder.c_str() + dot + 1, 0, depth + 1);
                if (resolved)
                    return resolved;
            }
        }
        return 0;
    }
    return moduleBase + functionRva;
}

// Fallback for forwarded exports that the API-set indirection hides from the
// target's export tables (e.g. KERNEL32!LeaveCriticalSection -> api-ms-win-*).
// Resolve in our own process, find the hosting module and mirror its RVA in
// the same module of the target. Both processes run the same Windows build.
uintptr_t ResolveImportViaLocal(HANDLE process, const std::wstring& moduleName,
    const char* functionName, WORD ordinal)
{
    HMODULE localModule = GetModuleHandleW(moduleName.c_str());
    if (!localModule)
        return 0;
    FARPROC address = functionName
        ? GetProcAddress(localModule, functionName)
        : GetProcAddress(localModule, reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(ordinal)));
    if (!address)
        return 0;
    HMODULE host = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(address), &host) || !host)
        return 0;
    wchar_t hostPath[MAX_PATH]{};
    if (!GetModuleFileNameW(host, hostPath, MAX_PATH))
        return 0;
    const wchar_t* baseName = hostPath;
    for (const wchar_t* cursor = hostPath; *cursor; ++cursor)
        if (*cursor == static_cast<wchar_t>(92) || *cursor == L'/')
            baseName = cursor + 1;
    uintptr_t remoteHost = RemoteModuleBase(process, baseName, nullptr);
    if (!remoteHost)
        return 0;
    const uintptr_t offset = reinterpret_cast<uintptr_t>(address) -
        reinterpret_cast<uintptr_t>(host);
    return remoteHost + offset;
}

MappedImage ManualMapDll(HANDLE process, const std::wstring& dllPath)
{
    MappedImage mapped;
    std::vector<uint8_t> file;
    std::wstring error;
    if (!ReadLocalFileBytes(dllPath, file, error))
    {
        mapped.error = error;
        return mapped;
    }
    if (file.size() < sizeof(IMAGE_DOS_HEADER))
    {
        mapped.error = L"DLL is too small for a DOS header.";
        return mapped;
    }
    IMAGE_DOS_HEADER dos{};
    std::memcpy(&dos, file.data(), sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        static_cast<size_t>(dos.e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > file.size())
    {
        mapped.error = L"DLL has an invalid DOS/NT header.";
        return mapped;
    }
    IMAGE_NT_HEADERS64 nt{};
    std::memcpy(&nt, file.data() + dos.e_lfanew, sizeof(nt));
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        mapped.error = L"DLL is not a 64-bit PE image.";
        return mapped;
    }
    const uint32_t headersSize = nt.OptionalHeader.SizeOfHeaders;
    const uint32_t sizeOfImage = nt.OptionalHeader.SizeOfImage;
    if (sizeOfImage < headersSize || sizeOfImage > 0x10000000)
    {
        mapped.error = L"DLL SizeOfImage is invalid.";
        return mapped;
    }
    std::vector<PeSectionInfo> sections;
    const size_t sectionList = static_cast<size_t>(dos.e_lfanew) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
        nt.FileHeader.SizeOfOptionalHeader;
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i)
    {
        const size_t offset = sectionList + i * sizeof(IMAGE_SECTION_HEADER);
        if (offset + sizeof(IMAGE_SECTION_HEADER) > file.size())
            break;
        IMAGE_SECTION_HEADER header{};
        std::memcpy(&header, file.data() + offset, sizeof(header));
        PeSectionInfo section;
        char name[9]{};
        std::memcpy(name, header.Name, 8);
        section.name = name;
        section.virtualAddress = header.VirtualAddress;
        section.virtualSize = header.Misc.VirtualSize ? header.Misc.VirtualSize : header.SizeOfRawData;
        section.rawOffset = header.PointerToRawData;
        section.rawSize = header.SizeOfRawData;
        section.characteristics = header.Characteristics;
        sections.push_back(section);
    }

    const uintptr_t preferred = static_cast<uintptr_t>(nt.OptionalHeader.ImageBase);
    uintptr_t base = reinterpret_cast<uintptr_t>(VirtualAllocEx(process, reinterpret_cast<void*>(preferred),
        sizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!base)
        base = reinterpret_cast<uintptr_t>(VirtualAllocEx(process, nullptr, sizeOfImage,
            MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!base)
    {
        mapped.error = L"VirtualAllocEx for the mapped image failed: " + Win32Error(GetLastError());
        return mapped;
    }
    auto fail = [&](const std::wstring& message)
    {
        VirtualFreeEx(process, reinterpret_cast<void*>(base), 0, MEM_RELEASE);
        mapped.error = message;
        return mapped;
    };

    if (!WriteRemote(process, reinterpret_cast<void*>(base), file.data(), headersSize))
        return fail(L"WriteProcessMemory for PE headers failed.");
    for (const auto& section : sections)
    {
        if (!section.rawSize || !section.virtualAddress || section.virtualAddress >= sizeOfImage)
            continue;
        const size_t copySize = std::min<size_t>(section.rawSize, sizeOfImage - section.virtualAddress);
        if (section.rawOffset >= file.size() || copySize > file.size() - section.rawOffset)
            return fail(L"DLL section data is truncated.");
        if (!WriteRemote(process, reinterpret_cast<void*>(base + section.virtualAddress),
                file.data() + section.rawOffset, copySize))
            return fail(L"WriteProcessMemory for a DLL section failed.");
    }

    // Apply base relocations when the preferred image base was unavailable.
    const uintptr_t delta = base - preferred;
    if (delta)
    {
        const IMAGE_DATA_DIRECTORY relocations = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        size_t offset = 0;
        if (relocations.VirtualAddress &&
            LocalRvaToOffset(file, sections, headersSize, relocations.VirtualAddress, offset))
        {
            const size_t end = std::min<size_t>(file.size(), offset + relocations.Size);
            while (offset + sizeof(IMAGE_BASE_RELOCATION) <= end)
            {
                IMAGE_BASE_RELOCATION block{};
                std::memcpy(&block, file.data() + offset, sizeof(block));
                if (!block.SizeOfBlock || block.SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION))
                    break;
                const size_t count = (block.SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
                for (size_t i = 0; i < count; ++i)
                {
                    const size_t entryOffset = offset + sizeof(IMAGE_BASE_RELOCATION) + i * sizeof(WORD);
                    if (entryOffset + sizeof(WORD) > end)
                        break;
                    WORD entry = 0;
                    std::memcpy(&entry, file.data() + entryOffset, sizeof(entry));
                    const WORD type = entry >> 12;
                    const size_t target = base + block.VirtualAddress + (entry & 0x0FFF);
                    if (type == IMAGE_REL_BASED_DIR64)
                    {
                        uint64_t value = 0;
                        if (ReadRemote(process, reinterpret_cast<const void*>(target), &value, sizeof(value)))
                        {
                            value += delta;
                            WriteRemote(process, reinterpret_cast<void*>(target), &value, sizeof(value));
                        }
                    }
                    else if (type == IMAGE_REL_BASED_HIGHLOW)
                    {
                        uint32_t value = 0;
                        if (ReadRemote(process, reinterpret_cast<const void*>(target), &value, sizeof(value)))
                        {
                            value += static_cast<uint32_t>(delta);
                            WriteRemote(process, reinterpret_cast<void*>(target), &value, sizeof(value));
                        }
                    }
                }
                offset += block.SizeOfBlock;
            }
        }
    }

    // Resolve the import address table against modules already loaded in the
    // target. VexoraRuntime.dll imports only KERNEL32.dll (static CRT).
    const IMAGE_DATA_DIRECTORY imports = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    size_t importOffset = 0;
    if (imports.VirtualAddress &&
        LocalRvaToOffset(file, sections, headersSize, imports.VirtualAddress, importOffset))
    {
        for (size_t index = 0;; ++index)
        {
            const size_t descriptorOffset = importOffset + index * sizeof(IMAGE_IMPORT_DESCRIPTOR);
            if (descriptorOffset + sizeof(IMAGE_IMPORT_DESCRIPTOR) > file.size())
                return fail(L"DLL import descriptor is truncated.");
            IMAGE_IMPORT_DESCRIPTOR descriptor{};
            std::memcpy(&descriptor, file.data() + descriptorOffset, sizeof(descriptor));
            if (!descriptor.Name)
                break;
            std::string moduleName;
            if (!LocalStringAtRva(file, sections, headersSize, descriptor.Name, moduleName))
                return fail(L"DLL import module name is unreadable.");
            std::wstring wideModule(moduleName.begin(), moduleName.end());
            uintptr_t remoteModule = RemoteModuleBase(process, wideModule, nullptr);
            if (!remoteModule)
                return fail(L"Required import module is not loaded: " + wideModule);
            const uint32_t lookupRva = descriptor.OriginalFirstThunk ? descriptor.OriginalFirstThunk
                                                                      : descriptor.FirstThunk;
            for (size_t thunkIndex = 0;; ++thunkIndex)
            {
                size_t thunkOffset = 0;
                if (!LocalRvaToOffset(file, sections, headersSize,
                        lookupRva + static_cast<uint32_t>(thunkIndex * sizeof(uint64_t)), thunkOffset) ||
                    thunkOffset + sizeof(uint64_t) > file.size())
                    break;
                uint64_t thunk = 0;
                std::memcpy(&thunk, file.data() + thunkOffset, sizeof(thunk));
                if (!thunk)
                    break;
                uintptr_t resolved = 0;
                std::string functionName;
                if (thunk & IMAGE_ORDINAL_FLAG64)
                {
                    functionName = "#" + std::to_string(thunk & 0xFFFF);
                    resolved = ResolveRemoteExport(process, remoteModule, nullptr,
                        static_cast<WORD>(thunk & 0xFFFF));
                }
                else
                {
                    if (!LocalStringAtRva(file, sections, headersSize,
                            static_cast<uint32_t>(thunk) + sizeof(WORD), functionName))
                        return fail(L"DLL import function name is unreadable.");
                    resolved = ResolveRemoteExport(process, remoteModule, functionName.c_str(), 0);
                }
                if (!resolved)
                    resolved = ResolveImportViaLocal(process, wideModule,
                        (thunk & IMAGE_ORDINAL_FLAG64) ? nullptr : functionName.c_str(),
                        static_cast<WORD>(thunk & 0xFFFF));
                if (!resolved)
                {
                    std::wstring wideFunction(functionName.begin(), functionName.end());
                    return fail(L"Could not resolve imported function " + wideFunction + L" from " + wideModule);
                }
                const uintptr_t iatAddress = base + descriptor.FirstThunk +
                    thunkIndex * sizeof(uint64_t);
                if (!WriteRemote(process, reinterpret_cast<void*>(iatAddress), &resolved, sizeof(resolved)))
                    return fail(L"WriteProcessMemory for the DLL import table failed.");
            }
        }
    }

    // Match section protections; avoid leaving the whole image RWX.
    DWORD ignored = 0;
    if (headersSize)
        VirtualProtectEx(process, reinterpret_cast<void*>(base), std::min<uint32_t>(headersSize, 0x1000),
            PAGE_READONLY, &ignored);
    for (const auto& section : sections)
    {
        const size_t sectionSize = section.virtualSize ? section.virtualSize : section.rawSize;
        if (!sectionSize || section.virtualAddress + sectionSize > sizeOfImage)
            continue;
        DWORD protection = PAGE_READONLY;
        if (section.characteristics & IMAGE_SCN_MEM_EXECUTE)
            protection = (section.characteristics & IMAGE_SCN_MEM_WRITE) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
        else if (section.characteristics & IMAGE_SCN_MEM_WRITE)
            protection = PAGE_READWRITE;
        VirtualProtectEx(process, reinterpret_cast<void*>(base + section.virtualAddress),
            sectionSize, protection, &ignored);
    }

    mapped.ok = true;
    mapped.base = base;
    mapped.entry = base + nt.OptionalHeader.AddressOfEntryPoint;
    return mapped;
}

// Shellcode used by the Roblox vtable path when the DLL is manual-mapped:
// calls the DLL entry point once with DllMain's (module, PROCESS_ATTACH, 0)
// arguments, publishes completion, then restores every argument register and
// XMM register before calling the original job run method.
std::vector<uint8_t> BuildRobloxEntryShellcode(uintptr_t resultAddress, uintptr_t entryPoint,
    uintptr_t moduleBase, uintptr_t heartbeatPoint, uintptr_t originalRun)
{
    // Compact, position-independent entry stub. Only the four Windows x64
    // argument registers have to be preserved across our C++ calls; all other
    // registers (including XMM6-XMM15 and RBP/RBX/RSI/RDI/R12-R15) are
    // non-volatile and preserved by the ABI of the called runtime functions.
    // The stub runs on a 0x48-byte local frame (shadow space + saved args) and
    // tail-jumps to the original job method with the scheduler's original RSP,
    // so it is thread-safe and completely transparent to the original method.
    std::vector<uint8_t> code;
    code.reserve(256);
    auto emit = [&](std::initializer_list<uint8_t> bytes) { code.insert(code.end(), bytes.begin(), bytes.end()); };
    auto emit64 = [&](uint64_t value) { for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xff)); };

    emit({0x48, 0x83, 0xEC, 0x48}); // sub rsp, 0x48 (align + shadow + saved args)
    emit({0x48, 0x89, 0x4C, 0x24, 0x20}); // mov [rsp+0x20], rcx
    emit({0x48, 0x89, 0x54, 0x24, 0x28}); // mov [rsp+0x28], rdx
    emit({0x4C, 0x89, 0x44, 0x24, 0x30}); // mov [rsp+0x30], r8
    emit({0x4C, 0x89, 0x4C, 0x24, 0x38}); // mov [rsp+0x38], r9

    // One-time entry call guarded by the magic word in the param block.
    emit({0x49, 0xBB}); emit64(resultAddress);          // mov r11, resultAddress
    emit({0x41, 0x8B, 0x43, 0x08});                      // mov eax, [r11+8]
    emit({0x3D}); for (int i = 0; i < 4; ++i) code.push_back(static_cast<uint8_t>((kHijackMagic >> (8 * i)) & 0xff));
    emit({0x0F, 0x84});
    const size_t skipEntryDisp = code.size();
    emit({0, 0, 0, 0});

    if (entryPoint)
    {
        emit({0x48, 0xB9}); emit64(moduleBase); // mov rcx, module
        emit({0x48, 0xBA}); emit64(1);          // mov rdx, 1
        emit({0x45, 0x31, 0xC0});               // xor r8d, r8d
        emit({0x48, 0xB8}); emit64(entryPoint); // mov rax, entryPoint
        emit({0xFF, 0xD0});                     // call rax
        emit({0x49, 0x89, 0xC2});               // mov r10, rax
    }
    emit({0x49, 0xBB}); emit64(resultAddress);          // mov r11, resultAddress
    emit({0x48, 0xB8}); emit64(moduleBase);             // mov rax, moduleBase
    emit({0x49, 0x89, 0x03});                           // mov [r11], rax
    if (entryPoint)
        emit({0x45, 0x89, 0x53, 0x0C});                 // mov [r11+0xC], r10d
    emit({0x41, 0xC7, 0x43, 0x08});
    for (int i = 0; i < 4; ++i) code.push_back(static_cast<uint8_t>((kHijackMagic >> (8 * i)) & 0xff));

    const size_t afterEntry = code.size();
    int32_t skipDelta = static_cast<int32_t>(afterEntry - (skipEntryDisp + 4));
    std::memcpy(code.data() + skipEntryDisp, &skipDelta, sizeof(skipDelta));

    if (heartbeatPoint)
    {
        emit({0x48, 0xB8}); emit64(heartbeatPoint);     // mov rax, heartbeat
        emit({0x48, 0x85, 0xC0});                       // test rax, rax
        emit({0x74, 0x02});                             // jz +2
        emit({0xFF, 0xD0});                             // call rax
    }

    emit({0x48, 0x8B, 0x4C, 0x24, 0x20}); // mov rcx, [rsp+0x20]
    emit({0x48, 0x8B, 0x54, 0x24, 0x28}); // mov rdx, [rsp+0x28]
    emit({0x4C, 0x8B, 0x44, 0x24, 0x30}); // mov r8,  [rsp+0x30]
    emit({0x4C, 0x8B, 0x4C, 0x24, 0x38}); // mov r9,  [rsp+0x38]
    emit({0x48, 0x83, 0xC4, 0x48}); // add rsp, 0x48
    emit({0x48, 0xB8}); emit64(originalRun); // mov rax, originalRun
    emit({0xFF, 0xE0}); // jmp rax
    return code;
}

struct CfgCave
{
    uintptr_t address = 0;
    std::wstring module;
};

bool FindCfgValidCodeCave(HANDLE process, uintptr_t cfgBitmap, size_t required, CfgCave& out)
{
    if (!cfgBitmap || !required || required > kPageSize)
        return false;
    const DWORD pid = GetProcessId(process);
    if (!pid)
        return false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Module32FirstW(snapshot, &entry))
    {
        do
        {
            const std::wstring name = entry.szModule;
            if (_wcsicmp(name.c_str(), L"RobloxPlayerBeta.exe") == 0 ||
                _wcsicmp(name.c_str(), L"RobloxPlayerBeta.dll") == 0 ||
                _wcsicmp(name.c_str(), L"ntdll.dll") == 0 ||
                _wcsicmp(name.c_str(), L"kernel32.dll") == 0 ||
                _wcsicmp(name.c_str(), L"kernelbase.dll") == 0 ||
                _wcsicmp(name.c_str(), L"user32.dll") == 0)
                continue;
            const uintptr_t base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
            if (!base)
                continue;
            IMAGE_DOS_HEADER dos{};
            if (!ReadRemote(process, reinterpret_cast<const void*>(base), &dos, sizeof(dos)) ||
                dos.e_magic != IMAGE_DOS_SIGNATURE)
                continue;
            IMAGE_NT_HEADERS64 nt{};
            const uintptr_t ntAddress = base + dos.e_lfanew;
            if (!ReadRemote(process, reinterpret_cast<const void*>(ntAddress), &nt, sizeof(nt)) ||
                nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
                continue;
            const size_t sectionListOffset = offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                nt.FileHeader.SizeOfOptionalHeader;
            for (WORD i = 0; i < nt.FileHeader.NumberOfSections && !found; ++i)
            {
                IMAGE_SECTION_HEADER section{};
                if (!ReadRemote(process, reinterpret_cast<const void*>(ntAddress + sectionListOffset +
                        i * sizeof(IMAGE_SECTION_HEADER)), &section, sizeof(section)))
                    continue;
                if (!(section.Characteristics & IMAGE_SCN_MEM_EXECUTE) ||
                    !(section.Characteristics & IMAGE_SCN_MEM_READ))
                    continue;
                const size_t size = section.Misc.VirtualSize ? section.Misc.VirtualSize : section.SizeOfRawData;
                if (size < required + 0x20 || size > 2 * 1024 * 1024)
                    continue;
                std::vector<uint8_t> bytes(size);
                if (!ReadRemote(process, reinterpret_cast<const void*>(base + section.VirtualAddress),
                        bytes.data(), bytes.size()))
                    continue;
                for (size_t pos = 0; pos + required <= bytes.size(); )
                {
                    const uint8_t byte = bytes[pos];
                    if (byte != 0xCC && byte != 0x90 && byte != 0x00)
                    {
                        ++pos;
                        continue;
                    }
                    size_t end = pos + 1;
                    while (end < bytes.size() && bytes[end] == byte)
                        ++end;
                    if (end - pos >= required)
                    {
                        uintptr_t candidate = (base + section.VirtualAddress + pos + 0xF) & ~static_cast<uintptr_t>(0xF);
                        if (candidate + required <= base + section.VirtualAddress + end &&
                            ((candidate & 0xFFF) + required <= kPageSize))
                        {
                            const uintptr_t byteIndex = candidate >> 15;
                            uint8_t bitmapByte = 0;
                            if (ReadRemote(process, reinterpret_cast<const void*>(cfgBitmap + byteIndex),
                                    &bitmapByte, 1) &&
                                ((bitmapByte >> ((candidate >> 12) & 7)) & 1u))
                            {
                                MEMORY_BASIC_INFORMATION info{};
                                if (VirtualQueryEx(process, reinterpret_cast<LPCVOID>(candidate), &info,
                                        sizeof(info)) && info.State == MEM_COMMIT &&
                                    (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                        PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
                                {
                                    out.address = candidate;
                                    out.module = name;
                                    found = true;
                                    break;
                                }
                            }
                        }
                    }
                    pos = end;
                }
            }
        } while (!found && Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

int SuspendHyperionThreads(HANDLE process, uintptr_t dllBase, size_t dllSize, int mode)
{
    using NtQueryInformationThreadFn = LONG (NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto queryThread = ntdll ? reinterpret_cast<NtQueryInformationThreadFn>(
        GetProcAddress(ntdll, "NtQueryInformationThread")) : nullptr;
    if (!queryThread)
        return 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    const DWORD currentPid = GetProcessId(process);
    int suspended = 0;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry))
    {
        do
        {
            if (entry.th32OwnerProcessID != currentPid)
                continue;
            HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION | THREAD_SUSPEND_RESUME, FALSE,
                entry.th32ThreadID);
            if (!thread)
                continue;
            uintptr_t startAddress = 0;
            const LONG status = queryThread(thread, 9 /* ThreadQuerySetWin32StartAddress */,
                &startAddress, sizeof(startAddress), nullptr);
            bool match = false;
            if (status == 0 && dllBase && dllSize && startAddress >= dllBase && startAddress < dllBase + dllSize)
                match = (mode & 1) != 0;
            const uintptr_t ntdllBase = reinterpret_cast<uintptr_t>(ntdll);
            if (status == 0 && (mode & 2) && ntdllBase && startAddress >= ntdllBase + 0x24000 &&
                startAddress < ntdllBase + 0x26000)
                match = true;
            if (match)
            {
                if (SuspendThread(thread) != static_cast<DWORD>(-1))
                    ++suspended;
            }
            CloseHandle(thread);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return suspended;
}

InjectResult InjectRobloxVtable(DWORD pid, HANDLE process, const std::wstring& dll,
    uintptr_t loadLibrary, DWORD timeoutMs, bool debug)
{
    Options debugOptions;
    debugOptions.debug = debug;
    InjectResult result;
    result.method = L"roblox";
    const bool testNoDll = GetEnvironmentVariableW(L"VEXORA_TEST_NO_DLL", nullptr, 0) != 0;
    const bool testNoSwap = GetEnvironmentVariableW(L"VEXORA_TEST_NO_SWAP", nullptr, 0) != 0;
    const bool testNoCfg = GetEnvironmentVariableW(L"VEXORA_TEST_NO_CFG", nullptr, 0) != 0;
    const bool testShellJmp = GetEnvironmentVariableW(L"VEXORA_TEST_SHELL_JMP", nullptr, 0) != 0;
    const bool testRestoreVtable = GetEnvironmentVariableW(L"VEXORA_TEST_RESTORE_VTABLE", nullptr, 0) != 0;
    const bool testNoEntry = GetEnvironmentVariableW(L"VEXORA_TEST_NO_ENTRY", nullptr, 0) != 0;
    const bool testNoHeartbeat = GetEnvironmentVariableW(L"VEXORA_TEST_NO_HEARTBEAT", nullptr, 0) != 0;
    const bool testNoCave = GetEnvironmentVariableW(L"VEXORA_TEST_NO_CAVE", nullptr, 0) != 0;
    const bool testInitOnly = GetEnvironmentVariableW(L"VEXORA_TEST_INIT_ONLY", nullptr, 0) != 0;
    const bool testShadowOrig = GetEnvironmentVariableW(L"VEXORA_TEST_SHADOW_ORIG", nullptr, 0) != 0;
    const bool testShadowRo = GetEnvironmentVariableW(L"VEXORA_TEST_SHADOW_RO", nullptr, 0) != 0;

    std::wstring modulePath;
    const uintptr_t exeBase = RemoteModuleBase(process, L"RobloxPlayerBeta.exe", &modulePath);
    if (!exeBase)
    {
        result.code = 60;
        result.detail = L"RobloxPlayerBeta.exe is not loaded in the target process.";
        return result;
    }
    const uintptr_t dllBase = RemoteModuleBase(process, L"RobloxPlayerBeta.dll", &modulePath);
    RemoteModule exeModule;
    RemoteModule dllModule;
    if (!LoadRemoteModule(process, exeBase, exeModule))
    {
        result.code = 61;
        result.detail = L"Could not read the RobloxPlayerBeta.exe PE headers.";
        return result;
    }
    if (dllBase)
        LoadRemoteModule(process, dllBase, dllModule);
    if (debug)
    {
        wchar_t line[256];
        swprintf_s(line, L"roblox exe=0x%llX text=0x%llX size=0x%llX dll=0x%llX byfron=0x%llX size=0x%llX",
            static_cast<unsigned long long>(exeBase), static_cast<unsigned long long>(exeModule.textBase),
            static_cast<unsigned long long>(exeModule.textSize), static_cast<unsigned long long>(dllBase),
            static_cast<unsigned long long>(dllModule.byfronBase), static_cast<unsigned long long>(dllModule.byfronSize));
        DebugLine(debugOptions, line);
    }

    uintptr_t cfgFunction = 0;
    // Hyperion's CFG bitmap helper is in RobloxPlayerBeta.dll's .byfron bytes.
    uintptr_t cfgBitmap = dllModule.byfron.size() ? FindRobloxCfgBitmap(process, dllModule, cfgFunction) : 0;
    if (!cfgBitmap)
        cfgBitmap = FindRobloxCfgBitmap(process, exeModule, cfgFunction);
    if (debug)
    {
        wchar_t line[192];
        swprintf_s(line, L"roblox cfgFunction=0x%llX cfgBitmap=0x%llX", static_cast<unsigned long long>(cfgFunction),
            static_cast<unsigned long long>(cfgBitmap));
        DebugLine(debugOptions, line);
    }

    // Jobs and their vtables live in RobloxPlayerBeta.exe's code and data
    // sections; use the DLL only as a fallback for unusual layouts.
    // The .exe .text is ~110 MB and may fail a single bulk read, so only its
    // address range is needed for vtable validation; the bytes are not scanned.
    const RemoteModule& jobModule = (exeModule.textBase && exeModule.textSize) ? exeModule : dllModule;
    if (!jobModule.textBase || !jobModule.textSize)
    {
        result.code = 61;
        result.detail = L"Could not read the Roblox code section.";
        return result;
    }

    // Locate the Heartbeat job before allocating anything so a failure leaves
    // the target untouched.
    std::vector<JobCandidate> candidates = FindHeartbeatCandidates(process, jobModule, debug, debugOptions);
    if (candidates.empty())
    {
        result.code = 62;
        result.detail = L"No task scheduler job with a valid vtable was found in the target.";
        return result;
    }

    // Hyperion enforces an unsigned-image load policy, so LoadLibraryW returns
    // ERROR_INVALID_IMAGE_HASH (577) for VexoraRuntime.dll. Manual-map it and
    // let the Heartbeat shellcode call its entry point (DllMain) directly.
    MappedImage mapped;
    if (testNoDll)
    {
        mapped.ok = true;
        mapped.base = 0;
        mapped.entry = 0;
        if (debug)
            DebugLine(debugOptions, L"roblox TEST no-dll mode (shellcode only)");
    }
    else
    {
        mapped = ManualMapDll(process, dll);
        if (!mapped.ok)
        {
            result.code = 71;
            result.detail = L"Manual mapping the runtime DLL failed: " + mapped.error;
            return result;
        }
        if (debug)
        {
            wchar_t line[192];
            swprintf_s(line, L"roblox manual map base=0x%llX entry=0x%llX",
                static_cast<unsigned long long>(mapped.base), static_cast<unsigned long long>(mapped.entry));
            DebugLine(debugOptions, line);
        }
    }

    const uintptr_t heartbeatPoint = mapped.base ? ResolveRemoteExport(process, mapped.base,
        "VexoraRuntime_Heartbeat", 0) : 0;
    if (debug)
    {
        wchar_t line[192];
        swprintf_s(line, L"roblox runtime heartbeat=0x%llX",
            static_cast<unsigned long long>(heartbeatPoint));
        DebugLine(debugOptions, line);
    }

    const size_t pathBytes = (dll.size() + 1) * sizeof(wchar_t);
    struct RobloxParamBlock
    {
        uint64_t module = 0;
        uint32_t magic = 0;
        uint32_t padding = 0;
        wchar_t path[1];
    };
    const size_t paramSize = 16 + pathBytes;
    void* paramRemote = nullptr;
    if (!RemoteAlloc(process, paramSize, PAGE_READWRITE, &paramRemote))
    {
        result.code = 63;
        result.detail = L"VirtualAllocEx for the Roblox parameters failed: " + Win32Error(GetLastError());
        return result;
    }
    auto freeParam = [&]() { if (paramRemote) { VirtualFreeEx(process, paramRemote, 0, MEM_RELEASE); paramRemote = nullptr; } };
    std::vector<uint8_t> params(paramSize, 0);
    std::memcpy(params.data() + 16, dll.c_str(), pathBytes);
    if (!WriteRemote(process, paramRemote, params.data(), params.size()))
    {
        result.code = 64;
        result.detail = L"WriteProcessMemory for the Roblox parameters failed.";
        freeParam();
        return result;
    }
    if (debug)
    {
        wchar_t remotePath[520]{};
        SIZE_T pathRead = 0;
        if (ReadProcessMemory(process, reinterpret_cast<const uint8_t*>(paramRemote) + 16, remotePath,
                pathBytes, &pathRead))
        {
            wchar_t line[640];
            swprintf_s(line, L"roblox remote path bytes=%zu text=%ls", pathRead, remotePath);
            DebugLine(debugOptions, line);
        }
    }
    // Pre-fill the magic so we can recognise the shellcode's completion.
    const uint32_t initialMagic = 0;
    WriteRemote(process, paramRemote, &initialMagic, sizeof(initialMagic));

    int suspendMode = 3;
    {
        wchar_t value[32]{};
        if (GetEnvironmentVariableW(L"VEXORA_SUSPEND_MODE", value, 32) > 0)
        {
            if (_wcsicmp(value, L"none") == 0) suspendMode = 0;
            else if (_wcsicmp(value, L"dll") == 0) suspendMode = 1;
            else if (_wcsicmp(value, L"workers") == 0) suspendMode = 2;
            else if (_wcsicmp(value, L"all") == 0) suspendMode = 3;
        }
    }
    if (suspendMode && !testNoEntry && !testNoSwap)
    {
        const int suspendedCount = SuspendHyperionThreads(process, dllBase, dllModule.size, suspendMode);
        if (debug)
        {
            wchar_t line[160];
            swprintf_s(line, L"roblox suspended Hyperion threads=%d mode=%d", suspendedCount, suspendMode);
            DebugLine(debugOptions, line);
        }
    }
    void* region = nullptr;
    if (!RemoteAlloc(process, kHijackRegionSize, PAGE_READWRITE, &region))
    {
        result.code = 65;
        result.detail = L"VirtualAllocEx for the Roblox shadow vtable region failed: " + Win32Error(GetLastError());
        freeParam();
        return result;
    }
    auto freeRegion = [&]() { if (region) { VirtualFreeEx(process, region, 0, MEM_RELEASE); region = nullptr; } };
    const uintptr_t regionBase = reinterpret_cast<uintptr_t>(region);
    const uintptr_t paramBase = reinterpret_cast<uintptr_t>(paramRemote);
    const uintptr_t caveAddress = regionBase;
    const uintptr_t cavePage = regionBase;

    CfgCave cfgCave;
    const bool useCfgCave = !testNoCave && cfgBitmap && FindCfgValidCodeCave(process, cfgBitmap, 0x400, cfgCave);
    const uintptr_t shellcodeAddress = useCfgCave ? cfgCave.address : caveAddress;
    if (debug)
    {
        wchar_t line[224];
        if (useCfgCave)
            swprintf_s(line, L"roblox cfg-valid cave=0x%llX module=%ls",
                static_cast<unsigned long long>(cfgCave.address), cfgCave.module.c_str());
        else
            swprintf_s(line, L"roblox cfg-valid cave not found; using region CFG patch");
        DebugLine(debugOptions, line);
    }

    // Layout: [0] RX code page (hijack shellcode), [1] RW data page (orig RSP,
    // stack top, shadow vtable), [2..] RW private stack. The shadow vtable is
    // copied into page 1 and its run slot redirected to the shellcode.
    // Publish the shellcode page so the injected runtime can whitelist it from
    // inside Roblox (external VirtualProtectEx is invisible to Hyperion's hook).
    if (mapped.base) if (uintptr_t shellPageSlot = ResolveRemoteExport(process, mapped.base, "g_vexoraShellcodePage", 0))
    {
        uintptr_t pageBase = shellcodeAddress;
        WriteRemote(process, reinterpret_cast<void*>(shellPageSlot), &pageBase, sizeof(pageBase));
        if (debug)
        {
            wchar_t line[192];
            swprintf_s(line, L"roblox shellcode page slot=0x%llX value=0x%llX",
                static_cast<unsigned long long>(shellPageSlot), static_cast<unsigned long long>(pageBase));
            DebugLine(debugOptions, line);
        }
    }
    const size_t shadowVtableOffset = testShadowRo ? 0x2000 : (kHijackDataOffset + 0x100);
    std::vector<uint8_t> image(kHijackRegionSize, 0);
    const uint64_t stackTop = static_cast<uint64_t>(regionBase + kHijackStackTopOffset);
    std::memcpy(image.data() + kRobloxStackTopOffset, &stackTop, sizeof(stackTop));

    // Build the shadow vtable in the data page: copy the original job's vtable
    // entries, replace index 8 with the shellcode address.
    const JobCandidate* chosen = nullptr;
    for (const JobCandidate& candidate : candidates)
    {
        std::vector<uint64_t> vtable(64, 0);
        if (!ReadRemote(process, reinterpret_cast<const void*>(candidate.vtable), vtable.data(),
                vtable.size() * sizeof(uint64_t)))
            continue;
        vtable[kRobloxJobRunIndex] = testShadowOrig ? candidate.run : shellcodeAddress;
        const size_t shadowBytes = vtable.size() * sizeof(uint64_t);
        if (shadowVtableOffset + shadowBytes > kHijackRegionSize)
            continue;
        std::memcpy(image.data() + shadowVtableOffset, vtable.data(), shadowBytes);
        chosen = &candidate;
        break;
    }
    if (!chosen)
    {
        result.code = 67;
        result.detail = L"Could not copy a candidate job vtable.";
        freeRegion(); freeParam();
        return result;
    }
    // Roblox can keep more than one job object carrying the same Heartbeat
    // name/vtable while a DataModel is loading. Swap every matching object so
    // the currently ticking Heartbeat is guaranteed to hit the shellcode.
    std::vector<const JobCandidate*> swapTargets;
    for (const JobCandidate& candidate : candidates)
        if (candidate.score == chosen->score && candidate.vtable == chosen->vtable)
            swapTargets.push_back(&candidate);
    if (swapTargets.empty())
        swapTargets.push_back(chosen);
    if (debug)
    {
        wchar_t line[192];
        swprintf_s(line, L"roblox selected job=0x%llX run=0x%llX targets=%zu",
            static_cast<unsigned long long>(chosen->job), static_cast<unsigned long long>(chosen->run),
            swapTargets.size());
        DebugLine(debugOptions, line);
    }

    // Skip CRT startup (_DllMainCRTStartup) in the manual-mapped Roblox path;
    // call the runtime's exported Initialize directly. This avoids CRT global
    // initializer side effects in the protected process.
    uintptr_t initExport = mapped.base ? ResolveRemoteExport(process, mapped.base, "VexoraRuntime_Initialize", 0) : 0;
    uintptr_t entryPointToCall = testNoEntry ? 0 : (initExport ? initExport : mapped.entry);
    if (testInitOnly && mapped.base && initExport)
        entryPointToCall = initExport;
    std::vector<uint8_t> shellcode = BuildRobloxEntryShellcode(paramBase,
        entryPointToCall, mapped.base,
        (testNoEntry || testNoHeartbeat || testInitOnly) ? 0 : heartbeatPoint, chosen->run);
    if (testShellJmp)
    {
        // Isolation-only shellcode: jump straight to the original run method.
        shellcode.clear();
        AppendBytes(shellcode, {0x48, 0xB8});
        AppendUInt64(shellcode, chosen->run);
        AppendBytes(shellcode, {0xFF, 0xE0});
    }
    if (shellcode.size() > kPageSize)
    {
        result.code = 66;
        result.detail = L"Roblox shellcode exceeded its page.";
        freeRegion(); freeParam();
        return result;
    }
    std::memcpy(image.data(), shellcode.data(), shellcode.size());
    if (useCfgCave)
    {
        DWORD caveProtect = 0;
        if (!VirtualProtectEx(process, reinterpret_cast<void*>(cfgCave.address), shellcode.size(),
                PAGE_EXECUTE_READWRITE, &caveProtect) ||
            !WriteRemote(process, reinterpret_cast<void*>(cfgCave.address), shellcode.data(), shellcode.size()))
        {
            result.code = 68;
            result.detail = L"Writing the shellcode into the CFG-valid code cave failed: " + Win32Error(GetLastError());
            freeRegion(); freeParam();
            return result;
        }
        DWORD ignoredProtect = 0;
        VirtualProtectEx(process, reinterpret_cast<void*>(cfgCave.address), shellcode.size(), caveProtect, &ignoredProtect);
    }
    if (!WriteRemote(process, region, image.data(), image.size()))
    {
        result.code = 68;
        result.detail = L"WriteProcessMemory for the Roblox region failed.";
        freeRegion(); freeParam();
        return result;
    }
    DWORD oldProtect = 0;
    if (!VirtualProtectEx(process, region, kPageSize, PAGE_EXECUTE_READ, &oldProtect))
    {
        result.code = 69;
        result.detail = L"VirtualProtectEx for the Roblox code page failed.";
        freeRegion(); freeParam();
        return result;
    }
    if (testShadowRo)
    {
        DWORD shadowOld = 0;
        VirtualProtectEx(process, reinterpret_cast<void*>(regionBase + shadowVtableOffset),
            kPageSize, PAGE_READONLY, &shadowOld);
    }
    const bool cfgPatched = (!useCfgCave && !testNoCfg && cfgBitmap) ?
        PatchCfgBitmap(process, cfgBitmap, regionBase, kPageSize, debugOptions) : false;
    if (!cfgPatched && cfgBitmap == 0 && debug)
        DebugLine(debugOptions, L"roblox cfg bitmap not found; continuing without CFG patch");
    if (debug)
    {
        wchar_t line[192];
        swprintf_s(line, L"roblox compact shellcode=0x%llX size=%zu",
            static_cast<unsigned long long>(regionBase), shellcode.size());
        DebugLine(debugOptions, line);
    }

    // Swap the job's vtable pointer to the read-only shadow copy.
    const uintptr_t shadowVtableAddress = regionBase + shadowVtableOffset;
    auto writeJobVtable = [&](uintptr_t job, uintptr_t value)
    {
        DWORD vtableProtect = 0;
        if (VirtualProtectEx(process, reinterpret_cast<void*>(job), sizeof(uintptr_t),
                PAGE_READWRITE, &vtableProtect))
        {
            WriteRemote(process, reinterpret_cast<void*>(job), &value, sizeof(value));
            VirtualProtectEx(process, reinterpret_cast<void*>(job), sizeof(uintptr_t), vtableProtect, &vtableProtect);
        }
        else
        {
            WriteRemote(process, reinterpret_cast<void*>(job), &value, sizeof(value));
        }
    };
    if (!testNoSwap)
        for (const JobCandidate* target : swapTargets)
            writeJobVtable(target->job, shadowVtableAddress);
    if (debug)
    {
        uintptr_t verify = 0;
        ReadRemote(process, reinterpret_cast<const void*>(chosen->job), &verify, sizeof(verify));
        wchar_t line[192];
        swprintf_s(line, L"roblox vtable swapped job=0x%llX shadow=0x%llX readback=0x%llX targets=%zu",
            static_cast<unsigned long long>(chosen->job), static_cast<unsigned long long>(shadowVtableAddress),
            static_cast<unsigned long long>(verify), swapTargets.size());
        DebugLine(debugOptions, line);
    }

    // Wait for the shellcode to publish LoadLibraryW's result.
    bool ok = false;
    bool shellcodeRan = false;
    uint64_t shellcodeModule = 0;
    // Heartbeat runs every frame; if the entry call has not completed within
    // three seconds the selected object is not an active job. Capping the wait
    // keeps the whole helper well inside the desktop's process deadline.
    const DWORD waitMs = std::min<DWORD>(timeoutMs, 3000);
    const ULONGLONG start = GetTickCount64();
    const bool skipWait = testShellJmp || testShadowOrig;
    while (!skipWait && GetTickCount64() - start < waitMs)
    {
        uint8_t resultBytes[16] = {};
        if (ReadRemote(process, paramRemote, resultBytes, sizeof(resultBytes)))
        {
            uint64_t module = 0;
            uint32_t magic = 0;
            uint32_t lastError = 0;
            std::memcpy(&module, resultBytes, sizeof(module));
            std::memcpy(&magic, resultBytes + 8, sizeof(magic));
            std::memcpy(&lastError, resultBytes + 12, sizeof(lastError));
            if (magic == kHijackMagic)
            {
                shellcodeRan = true;
                shellcodeModule = module;
                if (debug)
                {
                    wchar_t line[192];
                    swprintf_s(line, L"roblox shellcode result module=0x%llX lastError=%lu",
                        static_cast<unsigned long long>(module), static_cast<unsigned long>(lastError));
                    DebugLine(debugOptions, line);
                }
                result.module = static_cast<uintptr_t>(module);
                ok = testNoDll ? true : (module != 0 || ModuleLoaded(pid, dll));
                break;
            }
        }
        Sleep(5);
    }
    if (skipWait)
    {
        ok = true;
        shellcodeRan = !testShadowOrig;
        result.module = mapped.base;
    }
    if (debug)
    {
        wchar_t line[192];
        swprintf_s(line, L"roblox shellcode ran=%d module=0x%llX loaded=%d elapsed=%llu",
            shellcodeRan ? 1 : 0, static_cast<unsigned long long>(shellcodeModule),
            ModuleLoaded(pid, dll) ? 1 : 0, static_cast<unsigned long long>(GetTickCount64() - start));
        DebugLine(debugOptions, line);
    }
    if (ok)
    {
        if (result.module == 0)
            result.module = mapped.base;
        result.ok = true;
        // Keep the shadow vtable installed so every Heartbeat tick calls
        // VexoraRuntime_Heartbeat and drains the script queue on the game
        // thread. The shadow vtable, shellcode page, and parameter block stay
        // allocated for the lifetime of the injected runtime.
        if (testRestoreVtable)
            for (const JobCandidate* target : swapTargets)
                writeJobVtable(target->job, target->vtable);
        if (debug)
            DebugLine(debugOptions, testRestoreVtable
                ? L"roblox entry point completed; original vtable restored (test)"
                : L"roblox entry point completed; shadow vtable left installed");
        return result;
    }

    result.code = 70;
    result.detail = L"Roblox vtable hijack did not complete within the timeout.";
    // Best effort: restore the original vtable pointer, protecting the page
    // again if the job object lives in read-only memory.
    for (const JobCandidate* target : swapTargets)
    {
        uintptr_t value = target->vtable;
        DWORD restoreProtect = 0;
        if (VirtualProtectEx(process, reinterpret_cast<void*>(target->job), sizeof(uintptr_t),
                PAGE_READWRITE, &restoreProtect))
        {
            WriteRemote(process, reinterpret_cast<void*>(target->job), &value, sizeof(value));
            VirtualProtectEx(process, reinterpret_cast<void*>(target->job), sizeof(uintptr_t), restoreProtect, &restoreProtect);
        }
        else
        {
            WriteRemote(process, reinterpret_cast<void*>(target->job), &value, sizeof(value));
        }
    }
    freeRegion();
    freeParam();
    return result;
}

int RunInjection(const Options& options)
{
    const DWORD pid = options.pid ? options.pid : FindProcessByName(options.process);
    if (!pid)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=1 pid=0 method= message=Target process was not found.");
        return 1;
    }
    if (options.dll.empty())
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=2 pid=" + std::to_wstring(pid) + L" method= message=No DLL path was supplied.");
        return 2;
    }
    wchar_t fullPath[MAX_PATH * 4];
    DWORD fullLength = GetFullPathNameW(options.dll.c_str(), static_cast<DWORD>(std::size(fullPath)), fullPath, nullptr);
    if (!fullLength || fullLength >= std::size(fullPath) || GetFileAttributesW(fullPath) == INVALID_FILE_ATTRIBUTES)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=3 pid=" + std::to_wstring(pid) + L" method= message=DLL file not found: " + options.dll);
        return 3;
    }
    const std::wstring dllPath(fullPath, fullLength);
    std::wstring method;
    if (!ParseMethod(options.method, method))
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=4 pid=" + std::to_wstring(pid) + L" method=" + options.method + L" message=Unknown injection method.");
        return 4;
    }

    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
        PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE, FALSE, pid);
    if (!process)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=5 pid=" + std::to_wstring(pid) + L" method=" + method +
            L" message=OpenProcess failed: " + Win32Error(GetLastError()));
        return 5;
    }
    const uintptr_t localKernel32 = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"kernel32.dll"));
    uintptr_t loadLibrary = reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    if (loadLibrary && localKernel32)
    {
        const uintptr_t targetKernel32 = RemoteModuleBase(process, L"kernel32.dll", nullptr);
        if (targetKernel32 && targetKernel32 != localKernel32)
            loadLibrary = targetKernel32 + (loadLibrary - localKernel32);
    }
    if (!loadLibrary)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=6 pid=" + std::to_wstring(pid) + L" method=" + method +
            L" message=LoadLibraryW could not be resolved.");
        CloseHandle(process);
        return 6;
    }

    InjectResult result;
    if (method == L"roblox")
    {
        result = InjectRobloxVtable(pid, process, dllPath, loadLibrary, options.timeoutMs, options.debug);
    }
    else if (method == L"threadhijack")
    {
        result = InjectThreadHijack(pid, process, dllPath, loadLibrary, options.timeoutMs, options.tid, options.debug);
    }
    else if (method == L"ntcreatethreadex")
    {
        result = InjectNtCreateThreadEx(pid, process, dllPath, loadLibrary, options.timeoutMs, options.hideThread);
    }
    else if (method == L"createremotethread")
    {
        result = InjectCreateRemoteThread(pid, process, dllPath, loadLibrary, options.timeoutMs);
    }
    else
    {
        // Auto: for a Roblox target (or when Roblox is injected), prefer the
        // threadless vtable path first since CreateRemoteThread is flagged by
        // Hyperion; fall back to the generic methods when it cannot run. The
        // target PID is checked for RobloxPlayerBeta even when --process was
        // not passed, because the desktop UI injects by PID.
        std::wstring targetName = options.process;
        if (targetName.empty())
        {
            wchar_t imagePath[MAX_PATH] = {};
            DWORD imageLength = static_cast<DWORD>(std::size(imagePath));
            if (QueryFullProcessImageNameW(process, 0, imagePath, &imageLength))
            {
                const wchar_t* slash = wcsrchr(imagePath, L'\\');
                targetName = slash ? slash + 1 : imagePath;
            }
        }
        bool nearRoblox = _wcsicmp(targetName.c_str(), L"RobloxPlayerBeta.exe") == 0 ||
            _wcsicmp(targetName.c_str(), L"RobloxPlayerBeta") == 0;
        if (nearRoblox)
        {
            result = InjectRobloxVtable(pid, process, dllPath, loadLibrary, options.timeoutMs, options.debug);
            if (!result.ok && result.code >= 60 && result.code <= 69)
                result = InjectThreadHijack(pid, process, dllPath, loadLibrary, options.timeoutMs, options.tid, options.debug);
            if (!result.ok)
                result = InjectNtCreateThreadEx(pid, process, dllPath, loadLibrary, options.timeoutMs, options.hideThread);
            if (!result.ok)
                result = InjectCreateRemoteThread(pid, process, dllPath, loadLibrary, options.timeoutMs);
        }
        else
        {
            result = InjectThreadHijack(pid, process, dllPath, loadLibrary, options.timeoutMs, options.tid, options.debug);
            if (!result.ok && result.code >= 30 && result.code <= 34)
            {
                // Hijack setup failed before touching a thread; try a native thread.
                result = InjectNtCreateThreadEx(pid, process, dllPath, loadLibrary, options.timeoutMs, options.hideThread);
                if (!result.ok)
                    result = InjectCreateRemoteThread(pid, process, dllPath, loadLibrary, options.timeoutMs);
            }
            else if (!result.ok && result.code >= 40 && result.code <= 44)
            {
                // No thread could be opened or switched; the target was not modified.
                result = InjectNtCreateThreadEx(pid, process, dllPath, loadLibrary, options.timeoutMs, options.hideThread);
                if (!result.ok)
                    result = InjectCreateRemoteThread(pid, process, dllPath, loadLibrary, options.timeoutMs);
            }
        }
    }
    CloseHandle(process);
    if (result.ok)
    {
        wchar_t buffer[256];
        swprintf_s(buffer, L"VEXORA_INJECT_OK pid=%lu method=%s module=0x%llX",
            pid, result.method.c_str(), static_cast<unsigned long long>(result.module));
        PrintLine(buffer);
        return 0;
    }
    PrintLine(L"VEXORA_INJECT_ERROR code=" + std::to_wstring(result.code) + L" pid=" + std::to_wstring(pid) +
        L" method=" + result.method + L" message=" + result.detail);
    return result.code ? result.code : 1;
}

void PrintHelp()
{
    PrintLine(L"VexoraInjector - standalone x64 DLL injection helper");
    PrintLine(L"Usage:");
    PrintLine(L"  VexoraInjector.exe --pid <pid> --dll <path> [--method auto|roblox|threadhijack|ntcreatethreadex|createremotethread]");
    PrintLine(L"                     [--timeout-ms 5000] [--tid <thread id>] [--hide-thread]");
    PrintLine(L"  VexoraInjector.exe --process <name> --dll <path> [options]");
    PrintLine(L"  VexoraInjector.exe --list");
    PrintLine(L"  VexoraInjector.exe --selftest <dll>");
    PrintLine(L"  VexoraInjector.exe --selftest-roblox");
    PrintLine(L"  VexoraInjector.exe --hold <milliseconds>");
    PrintLine(L"");
    PrintLine(L"Roblox (--method roblox) uses the threadless vtable path from The SKID Bible:");
    PrintLine(L"  CFG bitmap pattern scan and patch, Heartbeat job vtable shadow swap, RX shellcode page.");
    PrintLine(L"  --method auto uses the Roblox path first when --process RobloxPlayerBeta.exe is given.");
}

int RunSelfTest(const Options& options)
{
    wchar_t fullPath[MAX_PATH * 4];
    DWORD fullLength = GetFullPathNameW(options.dll.c_str(), static_cast<DWORD>(std::size(fullPath)), fullPath, nullptr);
    if (!fullLength || fullLength >= std::size(fullPath) || GetFileAttributesW(fullPath) == INVALID_FILE_ATTRIBUTES)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=3 pid=0 method=selftest message=DLL file not found.");
        return 3;
    }
    const std::wstring dllPath(fullPath, fullLength);
    void* region = VirtualAlloc(nullptr, kHijackRegionSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!region)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=50 pid=0 method=selftest message=VirtualAlloc failed.");
        return 50;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(region);
    struct LocalResult { uint64_t module = 0; uint32_t magic = 0; uint32_t padding = 0; };
    LocalResult result{};
    std::vector<uint8_t> code = BuildHijackShellcode(base, reinterpret_cast<uintptr_t>(dllPath.c_str()),
        reinterpret_cast<uintptr_t>(&LoadLibraryW), reinterpret_cast<uintptr_t>(&result));
    if (options.debug)
    {
        std::wstring hex;
        wchar_t byte[8];
        for (uint8_t value : code)
        {
            swprintf_s(byte, L"%02X ", value);
            hex += byte;
        }
        DebugLine(options, L"shellcode " + hex);
    }
    if (code.size() >= 0x800)
    {
        VirtualFree(region, 0, MEM_RELEASE);
        PrintLine(L"VEXORA_INJECT_ERROR code=51 pid=0 method=selftest message=Shellcode was unexpectedly large.");
        return 51;
    }
    std::vector<uint8_t> image(kHijackRegionSize, 0);
    std::memcpy(image.data(), code.data(), code.size());
    image[0x800] = 0xC3; // ret trampoline used as the original RIP
    const uint64_t stackTop = static_cast<uint64_t>(base + kHijackStackTopOffset);
    std::memcpy(image.data() + kHijackOffStackTop, &stackTop, sizeof(stackTop));
    const uint64_t returnRip = static_cast<uint64_t>(base + 0x800);
    std::memcpy(image.data() + kHijackOffOrigRip, &returnRip, sizeof(returnRip));
    std::memcpy(region, image.data(), image.size());
    DWORD oldProtect = 0;
    if (!VirtualProtect(region, kPageSize, PAGE_EXECUTE_READ, &oldProtect))
    {
        VirtualFree(region, 0, MEM_RELEASE);
        PrintLine(L"VEXORA_INJECT_ERROR code=52 pid=0 method=selftest message=VirtualProtect failed.");
        return 52;
    }
    auto shellcode = reinterpret_cast<void(*)()>(region);
    shellcode();
    const bool ok = result.magic == kHijackMagic && result.module != 0;
    wchar_t buffer[256];
    swprintf_s(buffer, ok ? L"VEXORA_INJECT_OK pid=0 method=selftest module=0x%llX"
                          : L"VEXORA_INJECT_ERROR code=53 pid=0 method=selftest message=Shellcode did not publish LoadLibraryW result.",
        static_cast<unsigned long long>(result.module));
    PrintLine(buffer);
    VirtualFree(region, 0, MEM_RELEASE);
    return ok ? 0 : 53;
}

struct ShellcodeProbe
{
    uint64_t module = 0;
    uint32_t magic = 0;
    uint32_t dllResult = 0;
};

static uintptr_t g_manualMapExpectedModule = 0;
static uintptr_t g_manualMapEntryModule = 0;
static DWORD g_manualMapEntryReason = 0;
static uintptr_t g_manualMapEntryReserved = 1;
static int g_manualMapEntryCalls = 0;
static uint64_t g_manualMapRunArgs[4] = {};
static int g_manualMapRunCalls = 0;

BOOL WINAPI ManualMapTestEntry(HMODULE module, DWORD reason, LPVOID reserved)
{
    ++g_manualMapEntryCalls;
    g_manualMapEntryModule = reinterpret_cast<uintptr_t>(module);
    g_manualMapEntryReason = reason;
    g_manualMapEntryReserved = reinterpret_cast<uintptr_t>(reserved);
    return reinterpret_cast<uintptr_t>(module) == g_manualMapExpectedModule && reason == 1 && reserved == nullptr;
}

void ManualMapTestRun(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    ++g_manualMapRunCalls;
    g_manualMapRunArgs[0] = a;
    g_manualMapRunArgs[1] = b;
    g_manualMapRunArgs[2] = c;
    g_manualMapRunArgs[3] = d;
}

// Local selftest for manual mapping: maps the runtime into this process, runs
// its entry point (DllMain), and calls exported functions to verify imports,
// relocations, the static CRT and the Roblox vtable shellcode.
int RunManualMapSelfTest(const Options& options)
{
    wchar_t fullPath[MAX_PATH * 4]{};
    const DWORD length = GetFullPathNameW(options.dll.c_str(), static_cast<DWORD>(std::size(fullPath)), fullPath, nullptr);
    if (!length || length >= std::size(fullPath) || GetFileAttributesW(fullPath) == INVALID_FILE_ATTRIBUTES)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=3 pid=0 method=manualmap-selftest message=DLL file not found.");
        return 3;
    }
    MappedImage mapped = ManualMapDll(GetCurrentProcess(), std::wstring(fullPath, length));
    if (!mapped.ok)
    {
        PrintLine(L"VEXORA_INJECT_FAIL method=manualmap-selftest message=" + mapped.error);
        return 84;
    }
    using EntryFn = BOOL(WINAPI*)(HMODULE, DWORD, LPVOID);
    using VersionFn = int(*)(int*, int*, int*);
    const BOOL attached = reinterpret_cast<EntryFn>(mapped.entry)(reinterpret_cast<HMODULE>(mapped.base),
        DLL_PROCESS_ATTACH, nullptr);
    int major = 0, minor = 0, patch = 0;
    const auto versionFn = reinterpret_cast<VersionFn>(ResolveRemoteExport(GetCurrentProcess(), mapped.base,
        "VexoraRuntime_GetVersion", 0));
    const int versionResult = versionFn ? versionFn(&major, &minor, &patch) : -1;
    using InitFn = int(*)();
    using ExecuteFn = int(*)(const char*, const char*, char*, int);
    const auto initializeFn = reinterpret_cast<InitFn>(ResolveRemoteExport(GetCurrentProcess(), mapped.base,
        "VexoraRuntime_Initialize", 0));
    const auto executeFn = reinterpret_cast<ExecuteFn>(ResolveRemoteExport(GetCurrentProcess(), mapped.base,
        "VexoraRuntime_ExecuteScript", 0));
    const int initResult = initializeFn ? initializeFn() : -1;
    if (options.debug) DebugLine(options, L"manualmap selftest: initialize returned " + std::to_wstring(initResult));
    char scriptError[256] = {};
    const int executeResult = executeFn ? executeFn("local x = 1 + 2\nassert(x == 3)\n", "=selftest",
        scriptError, static_cast<int>(sizeof(scriptError))) : -1;
    if (options.debug) DebugLine(options, L"manualmap selftest: execute returned " + std::to_wstring(executeResult));
    bool ok = attached && versionResult == 0 && major > 0 && initResult == 0 && executeResult == 0;

    // Exercise BuildRobloxEntryShellcode: it must call the entry point with
    // DllMain arguments, publish the magic, restore the original argument
    // registers, call the original run method, and skip the entry point on a
    // second invocation after the magic is set.
    bool shellcodeOk = false;
    auto* testRegion = static_cast<uint8_t*>(VirtualAlloc(nullptr, kHijackRegionSize,
        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (testRegion)
    {
        auto* probe = reinterpret_cast<ShellcodeProbe*>(testRegion + kHijackDataOffset + 0x200);
        g_manualMapExpectedModule = 0x123456780000ULL;
        g_manualMapEntryCalls = 0;
        g_manualMapRunCalls = 0;
        std::vector<uint8_t> testCode = BuildRobloxEntryShellcode(reinterpret_cast<uintptr_t>(probe),
            reinterpret_cast<uintptr_t>(&ManualMapTestEntry), g_manualMapExpectedModule, 0,
            reinterpret_cast<uintptr_t>(&ManualMapTestRun));
        std::memcpy(testRegion, testCode.data(), testCode.size());
        DWORD previous = 0;
        if (VirtualProtect(testRegion, kPageSize, PAGE_EXECUTE_READ, &previous))
        {
            using VtableFn = void(*)(uint64_t, uint64_t, uint64_t, uint64_t);
            auto invoke = reinterpret_cast<VtableFn>(testRegion);
            if (options.debug) DebugLine(options, L"manualmap selftest: invoking shellcode once");
            invoke(0x1111222233334444ULL, 0x5555666677778888ULL, 0x9999AAAABBBBCCCCULL, 0xDDDDEEEEFFFF0001ULL);
            if (options.debug) DebugLine(options, L"manualmap selftest: invoking shellcode twice");
            invoke(0x1111222233334444ULL, 0x5555666677778888ULL, 0x9999AAAABBBBCCCCULL, 0xDDDDEEEEFFFF0001ULL);
            shellcodeOk = probe->magic == kHijackMagic && probe->module == g_manualMapExpectedModule &&
                probe->dllResult == 1 && g_manualMapEntryCalls == 1 &&
                g_manualMapEntryModule == g_manualMapExpectedModule && g_manualMapEntryReason == 1 &&
                g_manualMapEntryReserved == 0 && g_manualMapRunCalls == 2 &&
                g_manualMapRunArgs[0] == 0x1111222233334444ULL && g_manualMapRunArgs[1] == 0x5555666677778888ULL &&
                g_manualMapRunArgs[2] == 0x9999AAAABBBBCCCCULL && g_manualMapRunArgs[3] == 0xDDDDEEEEFFFF0001ULL;
        }
        VirtualFree(testRegion, 0, MEM_RELEASE);
    }
    ok = ok && shellcodeOk;

    wchar_t buffer[512];
    swprintf_s(buffer, L"%ls base=0x%llX entry=0x%llX attached=%d version=%d (%d.%d.%d) init=%d exec=%d shellcode=%d %ls",
        ok ? L"VEXORA_INJECT_OK pid=0 method=manualmap-selftest" : L"VEXORA_INJECT_ERROR code=85 pid=0 method=manualmap-selftest message=Manual map entry/export/shellcode failed",
        static_cast<unsigned long long>(mapped.base), static_cast<unsigned long long>(mapped.entry),
        attached ? 1 : 0, versionResult, major, minor, patch, initResult, executeResult, shellcodeOk ? 1 : 0,
        scriptError[0] ? std::wstring(scriptError, scriptError + std::strlen(scriptError)).c_str() : L"");
    PrintLine(buffer);
    return ok ? 0 : 85;
}

// Local selftest for the Roblox path. Builds a fake PE64 module image carrying
// the CFG mask pattern and a fake CFG bitmap, a fake Heartbeat job pointing at
// a read-only vtable whose run slot goes through a shadow copy, then runs the
// same pattern scan, CFG patch and indirect call Hyperion would see.
int RunRobloxSelfTest(const Options& options)
{
    const size_t moduleSize = 0x10000;
    auto* module = static_cast<uint8_t*>(VirtualAlloc(nullptr, moduleSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!module)
    {
        PrintLine(L"VEXORA_INJECT_ERROR code=80 pid=0 method=roblox-selftest message=VirtualAlloc for module failed.");
        return 80;
    }
    // Build a minimal PE64 header so LoadRemoteModule and the CFG pattern scan
    // accept the synthetic module exactly as they would a real Roblox image.
    IMAGE_DOS_HEADER* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(module);
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;
    IMAGE_NT_HEADERS64* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(module + 0x80);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->FileHeader.NumberOfSections = 1;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.SizeOfImage = static_cast<DWORD>(moduleSize);
    IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    std::memcpy(section->Name, ".text", 5);
    section->VirtualAddress = 0x1000;
    section->Misc.VirtualSize = static_cast<DWORD>(moduleSize - 0x1000);

    // Place the CFG check mask inside .text, then a RIP-relative bitmap load.
    const size_t textStart = 0x1000;
    const size_t maskOffset = textStart + 0x100;
    const uint8_t mask[] = {0x49, 0xBB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 0x00, 0x00};
    std::memcpy(module + maskOffset, mask, sizeof(mask));
    const size_t loadOffset = maskOffset + 0x20;
    module[loadOffset] = 0x4C; module[loadOffset + 1] = 0x8B; module[loadOffset + 2] = 0x1D;
    // The RIP-relative load must land on a slot inside the module that holds
    // the bitmap pointer, so compute the displacement from the instruction end.
    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(module);
    const size_t slotOffset = 0x3000;
    const int32_t disp = static_cast<int32_t>(static_cast<intptr_t>(moduleBase + slotOffset) -
        static_cast<intptr_t>(moduleBase + loadOffset + 7));
    std::memcpy(module + loadOffset + 3, &disp, sizeof(disp));

    // A shadow vtable copy whose run slot points at a ret stub, then an
    // indirect call through it exactly like the job run slot.
    auto* code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!code)
    {
        VirtualFree(module, 0, MEM_RELEASE);
        PrintLine(L"VEXORA_INJECT_ERROR code=82 pid=0 method=roblox-selftest message=VirtualAlloc for code failed.");
        return 82;
    }
    code[0] = 0xC3;
    // The CFG bitmap is indexed by address >> 15 (one bit per 64 KiB region),
    // so it must be large enough to cover the code address being marked.
    const size_t bitmapSize = (((reinterpret_cast<uintptr_t>(code) + kPageSize) >> 0x0C) >> 3) + 0x100;
    const uintptr_t bitmap = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, bitmapSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!bitmap)
    {
        VirtualFree(code, 0, MEM_RELEASE);
        VirtualFree(module, 0, MEM_RELEASE);
        PrintLine(L"VEXORA_INJECT_ERROR code=81 pid=0 method=roblox-selftest message=VirtualAlloc for bitmap failed.");
        return 81;
    }
    std::memcpy(module + slotOffset, &bitmap, sizeof(bitmap));

    RemoteModule remote;
    const bool loaded = LoadRemoteModule(GetCurrentProcess(), moduleBase, remote);
    uintptr_t cfgFunction = 0;
    const uintptr_t foundBitmap = loaded ? FindRobloxCfgBitmap(GetCurrentProcess(), remote, cfgFunction) : 0;
    const bool scanOk = loaded && cfgFunction == moduleBase + maskOffset && foundBitmap == bitmap;

    std::vector<uintptr_t> shadow(16, 0);
    shadow[kRobloxJobRunIndex] = reinterpret_cast<uintptr_t>(code);
    using RunFn = void(*)(void*);
    reinterpret_cast<RunFn>(shadow[kRobloxJobRunIndex])(module);

    const size_t pageBase = reinterpret_cast<size_t>(code);
    const bool patched = PatchCfgBitmap(GetCurrentProcess(), foundBitmap ? foundBitmap : bitmap, pageBase, kPageSize, options);
    const uintptr_t index = (pageBase >> 0x0C);
    const uint8_t byteValue = *reinterpret_cast<uint8_t*>(bitmap + (index >> 3));
    const bool bitSet = (byteValue & (1u << (index & 7))) != 0;

    const bool ok = scanOk && patched && bitSet;
    wchar_t buffer[256];
    swprintf_s(buffer, ok ? L"VEXORA_INJECT_OK pid=0 method=roblox-selftest module=0x%llX bitmap=0x%llX"
                          : L"VEXORA_INJECT_ERROR code=83 pid=0 method=roblox-selftest message=Roblox CFG scan/patch or vtable dispatch failed.",
        static_cast<unsigned long long>(moduleBase), static_cast<unsigned long long>(bitmap));
    PrintLine(buffer);
    VirtualFree(code, 0, MEM_RELEASE);
    VirtualFree(reinterpret_cast<void*>(bitmap), 0, MEM_RELEASE);
    VirtualFree(module, 0, MEM_RELEASE);
    return ok ? 0 : 83;
}

bool NextValue(int argc, wchar_t** argv, int& index, std::wstring& value)
{
    if (index + 1 >= argc)
        return false;
    value = argv[++index];
    return true;
}
}

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    Options options;
    if (argc <= 1)
    {
        PrintHelp();
        return 0;
    }
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring arg = argv[i];
        std::wstring value;
        if (arg == L"--help" || arg == L"-h" || arg == L"/?")
        {
            options.mode = Options::Mode::Help;
        }
        else if (arg == L"--list")
        {
            options.mode = Options::Mode::List;
        }
        else if (arg == L"--hold")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.mode = Options::Mode::Hold;
            options.holdMs = static_cast<DWORD>(_wtoi(value.c_str()));
        }
        else if (arg == L"--pid")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.mode = Options::Mode::Inject;
            options.pid = static_cast<DWORD>(_wtoi(value.c_str()));
        }
        else if (arg == L"--tid")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.tid = static_cast<DWORD>(_wtoi(value.c_str()));
        }
        else if (arg == L"--process")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.mode = Options::Mode::Inject;
            options.process = value;
        }
        else if (arg == L"--dll")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.mode = Options::Mode::Inject;
            options.dll = value;
        }
        else if (arg == L"--method")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.method = value;
        }
        else if (arg == L"--timeout-ms")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.timeoutMs = static_cast<DWORD>(std::max(250, _wtoi(value.c_str())));
        }
        else if (arg == L"--hide-thread")
        {
            options.hideThread = true;
        }
        else if (arg == L"--debug")
        {
            options.debug = true;
        }
        else if (arg == L"--selftest")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.mode = Options::Mode::SelfTest;
            options.dll = value;
        }
        else if (arg == L"--selftest-roblox")
        {
            options.mode = Options::Mode::RobloxSelfTest;
        }
        else if (arg == L"--selftest-map")
        {
            if (!NextValue(argc, argv, i, value))
                return 2;
            options.mode = Options::Mode::ManualMapSelfTest;
            options.dll = value;
        }
    }

    switch (options.mode)
    {
        case Options::Mode::List:
            ListProcesses();
            return 0;
        case Options::Mode::Hold:
        {
            const ULONGLONG end = GetTickCount64() + options.holdMs;
            while (GetTickCount64() < end)
                SwitchToThread();
            return 0;
        }
        case Options::Mode::SelfTest:
            return RunSelfTest(options);
        case Options::Mode::RobloxSelfTest:
            return RunRobloxSelfTest(options);
        case Options::Mode::ManualMapSelfTest:
            return RunManualMapSelfTest(options);
        case Options::Mode::Help:
            PrintHelp();
            return 0;
        case Options::Mode::Inject:
            return RunInjection(options);
    }
    return 0;
}
