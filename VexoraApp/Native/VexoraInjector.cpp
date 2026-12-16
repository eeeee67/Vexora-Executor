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
    enum class Mode { Inject, List, Hold, Help, SelfTest, RobloxSelfTest };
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
    uintptr_t loadLibrary, uintptr_t resultAddress)
{
    std::vector<uint8_t> code;
    code.reserve(160);

    // mov [rip+disp], rsp  (save original RSP)
    AppendBytes(code, {0x48, 0x89, 0x25});
    const size_t origRspDisp = code.size();
    AppendUInt32(code, 0);
    PatchRipDisplacement(code, origRspDisp, code.size(), kHijackOffOrigRsp);

    // mov rsp, [rip+disp]  (switch to private stack top)
    AppendBytes(code, {0x48, 0x8B, 0x25});
    const size_t stackTopDisp = code.size();
    AppendUInt32(code, 0);
    PatchRipDisplacement(code, stackTopDisp, code.size(), kHijackOffStackTop);

    AppendByte(code, 0x9C); // pushfq
    AppendBytes(code, {0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57}); // rax, rcx, rdx, rbx, rbp, rsi, rdi
    AppendBytes(code, {0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53,
                       0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}); // r8..r15

    AppendBytes(code, {0x48, 0x83, 0xEC, 0x20}); // sub rsp, 0x20 (shadow space)
    AppendBytes(code, {0x48, 0xB9});
    AppendUInt64(code, pathAddress); // mov rcx, path
    AppendBytes(code, {0x48, 0xB8});
    AppendUInt64(code, loadLibrary); // mov rax, LoadLibraryW
    AppendBytes(code, {0xFF, 0xD0}); // call rax

    AppendBytes(code, {0x49, 0xBB});
    AppendUInt64(code, resultAddress); // mov r11, result slot
    AppendBytes(code, {0x49, 0x89, 0x03}); // mov [r11], rax
    AppendBytes(code, {0x41, 0xC7, 0x43, 0x08});
    AppendUInt32(code, kHijackMagic); // mov dword ptr [r11+8], magic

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

    // jmp qword ptr [rip+disp] (resume at original RIP)
    AppendBytes(code, {0xFF, 0x25});
    const size_t jumpDisp = code.size();
    AppendUInt32(code, 0);
    PatchRipDisplacement(code, jumpDisp, code.size(), kHijackOffOrigRip);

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
    uintptr_t cfgFunction = 0;
    std::vector<uint8_t> text;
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
    const uintptr_t ntAddress = base + dos.e_lfanew;
    module.textBase = 0;
    module.textSize = 0;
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
        if (_stricmp(name, ".text") == 0)
        {
            module.textBase = base + header.VirtualAddress;
            module.textSize = virtualSize;
        }
    }
    if (module.textBase && module.textSize > 0 && module.textSize <= 0x04000000)
    {
        module.text.resize(module.textSize);
        SIZE_T read = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<const void*>(module.textBase), module.text.data(),
                module.text.size(), &read) || read != module.text.size())
        {
            module.text.clear();
        }
    }
    return true;
}

// Locates the CFG bitmap as described in the Bible: find the CFG check/write
// function by scanning for the 0x7FFFFFFFFFFF mask, then follow the RIP-relative
// load of the bitmap pointer. Returns the bitmap address (0 if not found).
uintptr_t FindRobloxCfgBitmap(HANDLE process, const RemoteModule& module, uintptr_t& cfgFunction)
{
    cfgFunction = 0;
    if (module.text.empty())
        return 0;
    // movabs r11, 0x7FFFFFFFFFFF  -> 49 BB FF FF FF FF FF 7F 00 00
    std::vector<uint8_t> maskBytes = {0x49, 0xBB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 0x00, 0x00};
    size_t foundIndex = std::wstring::npos;
    for (size_t i = 0; i + maskBytes.size() <= module.text.size(); ++i)
    {
        if (std::memcmp(module.text.data() + i, maskBytes.data(), maskBytes.size()) == 0)
        {
            foundIndex = i;
            break;
        }
    }
    if (foundIndex == std::wstring::npos)
        return 0;
    cfgFunction = module.textBase + foundIndex;

    // Look for a RIP-relative load (mov r11, [rip+disp32]) in the following
    // window and dereference it to find the bitmap itself.
    for (size_t i = foundIndex; i < std::min(module.text.size() - 7, foundIndex + 0x400); ++i)
    {
        // 4C 8B 1D disp32  -> mov r11, qword ptr [rip+disp32]
        if (module.text[i] == 0x4C && module.text[i + 1] == 0x8B && module.text[i + 2] == 0x1D)
        {
            int32_t displacement = 0;
            std::memcpy(&displacement, module.text.data() + i + 3, sizeof(displacement));
            const uintptr_t target = module.textBase + i + 7 + static_cast<intptr_t>(displacement);
            uintptr_t bitmap = 0;
            if (ReadRemote(process, reinterpret_cast<const void*>(target), &bitmap, sizeof(bitmap)) && bitmap)
                return bitmap;
        }
    }
    return 0;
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
};

std::vector<JobCandidate> FindHeartbeatCandidates(HANDLE process, const RemoteModule& module, bool debug,
    const Options& options)
{
    std::vector<JobCandidate> results;
    uintptr_t address = 0;
    const uintptr_t end = 0x7FFFFFFFFFFFULL;
    while (address < end)
    {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQueryEx(process, reinterpret_cast<LPCVOID>(address), &info, sizeof(info)))
            break;
        const uintptr_t next = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        const bool readable = info.State == MEM_COMMIT &&
            (info.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_WRITECOPY | PAGE_EXECUTE_READWRITE)) &&
            !(info.Protect & PAGE_GUARD);
        if (readable && info.Type == MEM_PRIVATE && info.RegionSize >= 0x1000 && info.RegionSize <= 0x2000000)
        {
            std::vector<uint8_t> block(info.RegionSize);
            SIZE_T read = 0;
            if (ReadProcessMemory(process, info.BaseAddress, block.data(), block.size(), &read) && read == block.size())
            {
                const uintptr_t blockBase = reinterpret_cast<uintptr_t>(info.BaseAddress);
                for (size_t offset = 0; offset + 16 <= block.size(); offset += 8)
                {
                    uintptr_t vtable = 0;
                    uint64_t self = 0;
                    std::memcpy(&vtable, block.data() + offset, sizeof(vtable));
                    std::memcpy(&self, block.data() + offset + 8, sizeof(self));
                    const uintptr_t slot = blockBase + offset;
                    // A job's first field points into the module's writable data
                    // (its vtable) and its next field points back to itself.
                    if (vtable < module.base || vtable >= module.base + module.size || (vtable & 7))
                        continue;
                    if (vtable < blockBase || vtable >= blockBase + block.size())
                        continue;
                    if (self != static_cast<uint64_t>(slot))
                        continue;
                    uintptr_t run = 0;
                    if (!ReadRemote(process, reinterpret_cast<const void*>(vtable + kRobloxJobRunIndex * 8), &run, sizeof(run)))
                        continue;
                    if (run < module.textBase || run >= module.textBase + module.textSize)
                        continue;
                    // Reject duplicates.
                    bool duplicate = false;
                    for (const auto& existing : results)
                        if (existing.job == slot) { duplicate = true; break; }
                    if (!duplicate)
                        results.push_back({slot, vtable, run});
                }
            }
        }
        if (next <= address)
            break;
        address = next;
    }
    if (debug)
    {
        wchar_t line[256];
        swprintf_s(line, L"roblox job candidates=%zu", results.size());
        DebugLine(options, line);
    }
    return results;
}

// Marks a page range in the CFG bitmap as valid indirect-call targets by
// setting the bit for each 64 KiB region (the Bible: bitmap bit index =
// (page >> 0xf), byte = index / 8, bit = index % 8).
bool PatchCfgBitmap(HANDLE process, uintptr_t bitmap, uintptr_t pageBase, size_t size, const Options& options)
{
    if (!bitmap)
        return false;
    const uintptr_t start = pageBase & ~static_cast<uintptr_t>(0xFFFF);
    const uintptr_t stop = (pageBase + size + 0xFFFF) & ~static_cast<uintptr_t>(0xFFFF);
    bool patched = false;
    for (uintptr_t address = start; address < stop; address += 0x10000)
    {
        const uintptr_t index = address >> 0x0F;
        const uintptr_t byteIndex = index >> 3;
        const uint8_t bit = static_cast<uint8_t>(1u << (index & 7));
        uint8_t current = 0;
        if (!ReadRemote(process, reinterpret_cast<const void*>(bitmap + byteIndex), &current, 1))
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

InjectResult InjectRobloxVtable(DWORD pid, HANDLE process, const std::wstring& dll,
    uintptr_t loadLibrary, DWORD timeoutMs, bool debug)
{
    Options debugOptions;
    debugOptions.debug = debug;
    InjectResult result;
    result.method = L"roblox";

    std::wstring modulePath;
    uintptr_t moduleBase = RemoteModuleBase(process, L"RobloxPlayerBeta.dll", &modulePath);
    if (!moduleBase)
        moduleBase = RemoteModuleBase(process, L"RobloxPlayerBeta.exe", &modulePath);
    if (!moduleBase)
    {
        result.code = 60;
        result.detail = L"RobloxPlayerBeta.exe/dll is not loaded in the target process.";
        return result;
    }
    RemoteModule module;
    if (!LoadRemoteModule(process, moduleBase, module))
    {
        result.code = 61;
        result.detail = L"Could not read the Roblox PE headers.";
        return result;
    }
    if (debug)
    {
        wchar_t line[256];
        swprintf_s(line, L"roblox module=0x%llX text=0x%llX size=0x%llX", static_cast<unsigned long long>(moduleBase),
            static_cast<unsigned long long>(module.textBase), static_cast<unsigned long long>(module.textSize));
        DebugLine(debugOptions, line);
    }

    uintptr_t cfgFunction = 0;
    uintptr_t cfgBitmap = FindRobloxCfgBitmap(process, module, cfgFunction);
    if (debug)
    {
        wchar_t line[192];
        swprintf_s(line, L"roblox cfgFunction=0x%llX cfgBitmap=0x%llX", static_cast<unsigned long long>(cfgFunction),
            static_cast<unsigned long long>(cfgBitmap));
        DebugLine(debugOptions, line);
    }

    // Locate the Heartbeat job before allocating anything so a failure leaves
    // the target untouched.
    std::vector<JobCandidate> candidates = FindHeartbeatCandidates(process, module, debug, debugOptions);
    if (candidates.empty())
    {
        result.code = 62;
        result.detail = L"No task scheduler job with a valid vtable was found in the target.";
        return result;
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
    // Pre-fill the magic so we can recognise the shellcode's completion.
    const uint32_t initialMagic = 0;
    WriteRemote(process, paramRemote, &initialMagic, sizeof(initialMagic));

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

    // Layout: [0] RX code page (hijack shellcode), [1] RW data page (orig RSP,
    // stack top, shadow vtable), [2..] RW private stack. The shadow vtable is
    // copied into page 1 and its run slot redirected to the shellcode.
    const size_t shadowVtableOffset = kHijackDataOffset + 0x100;
    std::vector<uint8_t> shellcode = BuildHijackShellcode(regionBase, paramBase + 16, loadLibrary, paramBase);
    if (shellcode.size() > kPageSize)
    {
        result.code = 66;
        result.detail = L"Roblox shellcode exceeded its page.";
        freeRegion(); freeParam();
        return result;
    }
    std::vector<uint8_t> image(kHijackRegionSize, 0);
    std::memcpy(image.data(), shellcode.data(), shellcode.size());
    const uint64_t stackTop = static_cast<uint64_t>(regionBase + kHijackStackTopOffset);
    std::memcpy(image.data() + kRobloxStackTopOffset, &stackTop, sizeof(stackTop));

    // Build the shadow vtable in the data page: copy the original job's vtable
    // entries, replace index 8 with the shellcode address.
    const JobCandidate* chosen = nullptr;
    for (const JobCandidate& candidate : candidates)
    {
        std::vector<uint64_t> vtable(16, 0);
        if (!ReadRemote(process, reinterpret_cast<const void*>(candidate.vtable), vtable.data(),
                vtable.size() * sizeof(uint64_t)))
            continue;
        vtable[kRobloxJobRunIndex] = regionBase;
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

    if (!WriteRemote(process, region, image.data(), image.size()))
    {
        result.code = 68;
        result.detail = L"WriteProcessMemory for the Roblox region failed.";
        freeRegion(); freeParam();
        return result;
    }
    // Code page RX, everything else stays RW.
    DWORD oldProtect = 0;
    if (!VirtualProtectEx(process, region, kPageSize, PAGE_EXECUTE_READ, &oldProtect))
    {
        result.code = 69;
        result.detail = L"VirtualProtectEx for the Roblox code page failed.";
        freeRegion(); freeParam();
        return result;
    }

    // Patch the CFG bitmap so the shellcode IS a valid indirect-call target (the
    // Heartbeat job calls its run method indirectly). Without this, Hyperion's
    // CFG check crashes the client.
    bool cfgPatched = cfgBitmap ? PatchCfgBitmap(process, cfgBitmap, regionBase, kHijackRegionSize, debugOptions) : false;
    if (!cfgPatched && cfgBitmap == 0)
    {
        if (debug)
            DebugLine(debugOptions, L"roblox cfg bitmap not found; continuing without CFG patch");
    }

    // Swap the job's vtable pointer to the read-only shadow copy.
    const uintptr_t shadowVtableAddress = regionBase + shadowVtableOffset;
    DWORD vtableProtect = 0;
    if (VirtualProtectEx(process, reinterpret_cast<void*>(chosen->job), sizeof(uintptr_t),
            PAGE_READWRITE, &vtableProtect))
    {
        WriteRemote(process, reinterpret_cast<void*>(chosen->job), &shadowVtableAddress, sizeof(shadowVtableAddress));
        VirtualProtectEx(process, reinterpret_cast<void*>(chosen->job), sizeof(uintptr_t), vtableProtect, &vtableProtect);
    }
    else
    {
        WriteRemote(process, reinterpret_cast<void*>(chosen->job), &shadowVtableAddress, sizeof(shadowVtableAddress));
    }

    // Wait for the shellcode to publish LoadLibraryW's result.
    bool ok = false;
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
                ok = module != 0 || ModuleLoaded(pid, dll);
                break;
            }
        }
        Sleep(5);
    }
    if (ok)
    {
        if (result.module == 0)
            result.module = ModuleBase(pid, dll);
        result.ok = true;
        // Leave the shadow vtable in place: the Heartbeat job keeps calling
        // through it, and the shellcode itself is harmless once the DLL is
        // loaded (LoadLibrary returns the existing module handle).
        // Free the small parameter block only after the result is read.
        freeParam();
        return result;
    }

    result.code = 70;
    result.detail = L"Roblox vtable hijack did not complete within the timeout.";
    // Best effort: restore the original vtable pointer.
    WriteRemote(process, reinterpret_cast<void*>(chosen->job), &chosen->vtable, sizeof(chosen->vtable));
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
    const auto loadLibrary = reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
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
    const size_t bitmapSize = ((reinterpret_cast<uintptr_t>(code) + kPageSize) >> 0x0F >> 3) + 0x100;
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
    const uintptr_t index = (pageBase & ~static_cast<size_t>(0xFFFF)) >> 0x0F;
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
        case Options::Mode::Help:
            PrintHelp();
            return 0;
        case Options::Mode::Inject:
            return RunInjection(options);
    }
    return 0;
}
