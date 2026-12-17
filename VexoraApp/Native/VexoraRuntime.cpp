#include "VexoraRuntime.h"
#include "Luau/Compiler.h"
#include "Luau/Bytecode.h"
#include "Luau/BytecodeBuilder.h"
#include "lua.h"
#include "lualib.h"
#include "lstate.h"
#include "lapi.h"
#include "lobject.h"
#include "lfunc.h"
#include "lstring.h"
#include "lmem.h"
#include "lgc.h"
#include "ldebug.h"
#include "ldo.h"
#include <deque>

#include <chrono>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include <unordered_map>
#include <cmath>
#include <cctype>
#include <algorithm>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>
#include <bcrypt.h>
#endif

using Clock = std::chrono::steady_clock;

#ifdef _WIN32
// The runtime is manually mapped into Roblox without running _DllMainCRTStartup,
// so the statically linked CRT heap is never initialized. Route all C++ heap
// allocations through the process heap instead of malloc.
void* operator new(size_t size)
{
    if (size == 0)
        size = 1;
    void* pointer = HeapAlloc(GetProcessHeap(), 0, size);
    if (!pointer)
        throw std::bad_alloc();
    return pointer;
}
void* operator new[](size_t size) { return operator new(size); }
void operator delete(void* pointer) noexcept
{
    if (pointer)
        HeapFree(GetProcessHeap(), 0, pointer);
}
void operator delete[](void* pointer) noexcept { operator delete(pointer); }
void operator delete(void* pointer, size_t) noexcept { operator delete(pointer); }
void operator delete[](void* pointer, size_t) noexcept { operator delete(pointer); }
void* operator new(size_t size, std::align_val_t alignment)
{
    const size_t align = static_cast<size_t>(alignment);
    if (align <= 16)
        return operator new(size);
    void* base = HeapAlloc(GetProcessHeap(), 0, size + align + sizeof(void*));
    if (!base)
        throw std::bad_alloc();
    const uintptr_t aligned = (reinterpret_cast<uintptr_t>(base) + sizeof(void*) + align - 1) & ~(align - 1);
    reinterpret_cast<void**>(aligned)[-1] = base;
    return reinterpret_cast<void*>(aligned);
}
void operator delete(void* pointer, std::align_val_t alignment) noexcept
{
    if (!pointer)
        return;
    if (static_cast<size_t>(alignment) <= 16)
        operator delete(pointer);
    else
        HeapFree(GetProcessHeap(), 0, reinterpret_cast<void**>(pointer)[-1]);
}
void* operator new[](size_t size, std::align_val_t alignment) { return operator new(size, alignment); }
void operator delete[](void* pointer, std::align_val_t alignment) noexcept { operator delete(pointer, alignment); }
void operator delete(void* pointer, size_t, std::align_val_t alignment) noexcept { operator delete(pointer, alignment); }
void operator delete[](void* pointer, size_t, std::align_val_t alignment) noexcept { operator delete(pointer, alignment); }
#endif

#ifdef _WIN32
extern "C" VEXORA_API uintptr_t g_vexoraShellcodePage = 0;
static uintptr_t g_vexoraModuleBase = 0;
static bool g_vexoraDllMainCalled = false;
#endif

// Luau VM fast flags mirrored from the live Roblox client (0.751). The client
// enables salted string interning; without mirroring it, table lookups on the
// client's globals fail from Vexora's statically linked Luau helpers.
LUAU_FASTFLAG(LuauSaltedInterningTable)
LUAU_FASTFLAG(LuauBufferCage)
LUAU_FASTFLAG(LuauIsYieldableSimplify)
LUAU_FASTFLAG(LuauLoadExplicitGcDisable)
LUAU_FASTFLAG(LuauGcTraceUdata)
LUAU_FASTFLAG(LuauRuntimeFeedback)
LUAU_DYNAMIC_FASTFLAG(LuauGcHeapShrinkFix)
LUAU_FASTFLAG(LuauExperimentalIfLocalSyntax)
LUAU_FASTFLAG(LuauExperimentalWhileLocalSyntax)

#ifdef _WIN32
void RtTrace(const char* message)
{
    static volatile LONG enabled = -1;
    LONG state = enabled;
    if (state < 0)
    {
        char value[16]{};
        const DWORD length = GetEnvironmentVariableA("VEXORA_TRACE", value, sizeof(value));
        state = (length > 0 && value[0] != '0') ? 1 : 0;
        InterlockedExchange(&enabled, state);
    }
    if (!state)
        return;
    char path[MAX_PATH]{};
    const DWORD length = GetTempPathA(MAX_PATH, path);
    if (!length || length >= MAX_PATH)
        return;
    std::snprintf(path + length, MAX_PATH - length, "vexora_runtime_trace.log");
    HANDLE file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    char stamped[512]{};
    int n = std::snprintf(stamped, sizeof(stamped), "[%llu] %s\r\n",
        static_cast<unsigned long long>(GetTickCount64()), message);
    if (n < 0)
        n = 0;
    if (n > static_cast<int>(sizeof(stamped)))
        n = static_cast<int>(sizeof(stamped));
    DWORD written = 0;
    WriteFile(file, stamped, static_cast<DWORD>(n), &written, nullptr);
    CloseHandle(file);
}
#define VTRACE(text) RtTrace(text)
#else
#define VTRACE(text) ((void)0)
#endif

#ifdef _WIN32
static volatile LONG g_vehLogCount = 0;
void VexoraCrashTrace(const char* message)
{
    char path[MAX_PATH]{};
    const DWORD length = GetTempPathA(MAX_PATH, path);
    if (!length || length >= MAX_PATH)
        return;
    std::snprintf(path + length, MAX_PATH - length, "vexora_crash_trace_%lu.log",
        static_cast<unsigned long>(GetCurrentProcessId()));
    HANDLE file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    char stamped[512]{};
    int n = std::snprintf(stamped, sizeof(stamped), "[%llu] %s\r\n",
        static_cast<unsigned long long>(GetTickCount64()), message);
    if (n > 0)
    {
        if (n > static_cast<int>(sizeof(stamped)))
            n = static_cast<int>(sizeof(stamped));
        DWORD written = 0;
        WriteFile(file, stamped, static_cast<DWORD>(n), &written, nullptr);
    }
    CloseHandle(file);
}
extern "C" void VexoraLuaThrowTrace(lua_State* L, int errcode)
{
    char line[768];
    const char* message = nullptr;
    if (L && L->top > L->base)
    {
        const TValue* value = L->top - 1;
        if (ttisstring(value))
            message = svalue(value);
    }
    std::snprintf(line, sizeof(line), "lua: throw code=%d msg=%.500s", errcode, message ? message : "(non-string)");
    VexoraCrashTrace(line);
}
uintptr_t VexoraModuleBaseForAddress(uintptr_t address, size_t* outSize)
{
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<LPCVOID>(address), &info, sizeof(info)))
        return 0;
    const uintptr_t base = reinterpret_cast<uintptr_t>(info.AllocationBase);
    if (outSize)
    {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        *outSize = 0;
        if (dos && dos->e_magic == IMAGE_DOS_SIGNATURE)
        {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            if (nt && nt->Signature == IMAGE_NT_SIGNATURE)
                *outSize = nt->OptionalHeader.SizeOfImage;
        }
    }
    return base;
}
LONG CALLBACK VexoraVeh(PEXCEPTION_POINTERS info)
{
    if (!info || !info->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    // Ignore routine non-fatal codes unless they are memory/stack related.
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_IN_PAGE_ERROR && code != STATUS_HEAP_CORRUPTION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION &&
        code != STATUS_STACK_BUFFER_OVERRUN && code != 0xE06D7363)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&g_vehLogCount) > 2000)
        return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t rip = info->ContextRecord ? static_cast<uintptr_t>(info->ContextRecord->Rip) : 0;
    size_t regionSize = 0;
    const uintptr_t regionBase = VexoraModuleBaseForAddress(rip, &regionSize);
    char line[384]{};
    std::snprintf(line, sizeof(line),
        "VEH code=0x%08lx addr=0x%llx rip=0x%llx (base=0x%llx+0x%llx size=0x%zx) thread=%lu",
        static_cast<unsigned long>(code),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress)),
        static_cast<unsigned long long>(rip), static_cast<unsigned long long>(regionBase),
        static_cast<unsigned long long>(rip - regionBase), regionSize, GetCurrentThreadId());
    VexoraCrashTrace(line);
    if (g_vexoraModuleBase)
    {
        const auto* selfDos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_vexoraModuleBase);
        size_t selfSize = 0;
        if (selfDos->e_magic == IMAGE_DOS_SIGNATURE)
        {
            const auto* selfNt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
                g_vexoraModuleBase + selfDos->e_lfanew);
            if (selfNt->Signature == IMAGE_NT_SIGNATURE)
                selfSize = selfNt->OptionalHeader.SizeOfImage;
        }
        if (rip >= g_vexoraModuleBase && rip < g_vexoraModuleBase + selfSize)
        {
            std::snprintf(line, sizeof(line), "VEH vx base=0x%llx rip=+0x%llx ripabs=0x%llx",
                static_cast<unsigned long long>(g_vexoraModuleBase),
                static_cast<unsigned long long>(rip - g_vexoraModuleBase),
                static_cast<unsigned long long>(rip));
            VexoraCrashTrace(line);
        }
    }
    if (info->ExceptionRecord->NumberParameters >= 2 && code == EXCEPTION_ACCESS_VIOLATION)
    {
        std::snprintf(line, sizeof(line), "VEH av op=%llu target=0x%llx",
            static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[0]),
            static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]));
        VexoraCrashTrace(line);
    }
    if (code == 0xE06D7363)
    {
        const ULONG_PTR count = info->ExceptionRecord->NumberParameters;
        std::snprintf(line, sizeof(line), "VEH cpp params=%lu p0=0x%llx p1=0x%llx p2=0x%llx p3=0x%llx",
            static_cast<unsigned long>(count),
            count > 0 ? static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[0]) : 0ULL,
            count > 1 ? static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]) : 0ULL,
            count > 2 ? static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[2]) : 0ULL,
            count > 3 ? static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[3]) : 0ULL);
        VexoraCrashTrace(line);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

#ifndef VEXORA_RUNTIME_VERSION_MAJOR
#define VEXORA_RUNTIME_VERSION_MAJOR 2
#endif
#ifndef VEXORA_RUNTIME_VERSION_MINOR
#define VEXORA_RUNTIME_VERSION_MINOR 0
#endif
#ifndef VEXORA_RUNTIME_VERSION_PATCH
#define VEXORA_RUNTIME_VERSION_PATCH 0
#endif

namespace
{
struct RunState
{
    size_t memory = 0;
    size_t output = 0;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(3);
};

VexoraLogCallback logger = nullptr;
bool initialized = false;

void* Allocate(void* context, void* pointer, size_t oldSize, size_t newSize)
{
    auto& state = *static_cast<RunState*>(context);
    const size_t previous = pointer ? oldSize : 0;
    if (!newSize)
    {
        std::free(pointer);
        state.memory -= previous;
        return nullptr;
    }

    if (newSize > 32 * 1024 * 1024 - (state.memory - previous))
        return nullptr;

    void* result = std::realloc(pointer, newSize);
    if (result)
        state.memory = state.memory - previous + newSize;
    return result;
}

void Interrupt(lua_State* vm, int gc)
{
    auto& state = *static_cast<RunState*>(lua_callbacks(vm)->userdata);
    if (gc < 0 && Clock::now() >= state.deadline)
        luaL_error(vm, "Script time limit exceeded");
}

int Emit(lua_State* vm, int severity)
{
    auto& state = *static_cast<RunState*>(lua_callbacks(vm)->userdata);
    const int count = lua_gettop(vm);
    char buffer[65537];
    size_t used = 0;
    for (int i = 1; i <= count; ++i)
    {
        size_t length;
        const char* value = luaL_tolstring(vm, i, &length);
        if (length > 65536 - state.output)
            luaL_error(vm, "Script output limit exceeded");
        state.output += length;
        if (i > 1)
        {
            if (state.output == 65536)
                luaL_error(vm, "Script output limit exceeded");
            ++state.output;
            buffer[used++] = '\t';
        }
        for (size_t j = 0; j < length; ++j)
            buffer[used++] = value[j] ? value[j] : '?';
        lua_pop(vm, 1);
    }
    if (state.output == 65536)
        luaL_error(vm, "Script output limit exceeded");
    ++state.output;
    buffer[used] = '\0';
    if (logger)
        logger(buffer, severity);
    return 0;
}

int Print(lua_State* vm)
{
    return Emit(vm, 0);
}

int Warn(lua_State* vm)
{
    return Emit(vm, 1);
}

int GetGenv(lua_State* vm)
{
    lua_pushvalue(vm, lua_upvalueindex(1));
    return 1;
}

int ErrorHandler(lua_State* vm)
{
    const char* message = lua_tostring(vm, 1);
    if (!message)
        message = "(error object is not a string)";
    luaL_traceback(vm, vm, message, 1);
    return 1;
}

int MissingRobloxApi(lua_State* vm)
{
    luaL_error(vm, "Roblox APIs require an authorized Roblox Studio session");
    return 0;
}

int Setup(lua_State* vm)
{
    luaL_openlibs(vm);
    for (const char* name : {"debug", "getfenv", "setfenv", "os", "loadstring"})
    {
        lua_pushnil(vm);
        lua_setglobal(vm, name);
    }

    lua_pushcfunction(vm, Print, "print");
    lua_setglobal(vm, "print");
    lua_pushcfunction(vm, Warn, "warn");
    lua_setglobal(vm, "warn");

    lua_newtable(vm);
    lua_pushcclosure(vm, GetGenv, "getgenv", 1);
    lua_setglobal(vm, "getgenv");

    for (const char* name : {"game", "workspace", "script", "task", "Instance", "Vector3", "CFrame", "Color3"})
    {
        lua_newtable(vm);
        lua_newtable(vm);
        lua_pushcfunction(vm, MissingRobloxApi, "__index");
        lua_setfield(vm, -2, "__index");
        lua_pushcfunction(vm, MissingRobloxApi, "__newindex");
        lua_setfield(vm, -2, "__newindex");
        lua_pushboolean(vm, false);
        lua_setfield(vm, -2, "__metatable");
        lua_setmetatable(vm, -2);
        lua_setreadonly(vm, -1, true);
        lua_setglobal(vm, name);
    }
    lua_pushcfunction(vm, MissingRobloxApi, "require");
    lua_setglobal(vm, "require");
    luaL_sandbox(vm);
    return 0;
}

// ---------- Roblox bridge (The SKID Bible, Chapter 4) ----------
// When this DLL is loaded into RobloxPlayerBeta.exe by VexoraInjector's
// threadless vtable path, it locates Roblox's luaL_loadstring through a
// pattern scan of the module's .text section (not an IAT hook, which is
// detectable), captures the lua_State* it is called with, and installs the
// executor's UNC globals into every script environment before Roblox runs it.

struct RobloxBridge
{
    std::mutex lock;
    bool attempted = false;
    bool active = false;
    bool hooked = false;
    uintptr_t moduleBase = 0;
    uintptr_t loadString = 0;
    uintptr_t hookTrampoline = 0;
    uintptr_t hookTarget = 0;
    lua_State* capturedState = nullptr;
    std::string detail;
};

RobloxBridge g_roblox;

#ifdef _WIN32
uintptr_t FindModuleBase(const wchar_t* name)
{
    HMODULE module = GetModuleHandleW(name);
    return reinterpret_cast<uintptr_t>(module);
}

struct CodePages
{
    uintptr_t base = 0;
    std::vector<uint8_t> bytes;
};

// Hyperion keeps most of RobloxPlayerBeta's executable pages encrypted or
// PAGE_NOACCESS at rest, and the executable code lives in the .text section of
// the EXE (the loader DLL only has .byfron). Walk every executable section and
// collect the committed, readable pages instead of assuming a single .text
// block can be read in one shot.
bool ReadExecutablePages(uintptr_t base, std::vector<CodePages>& pages)
{
    if (!base)
        return false;
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base), &dos, sizeof(dos), nullptr) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + dos.e_lfanew), &nt, sizeof(nt), nullptr) ||
        nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
        return false;
    const uintptr_t sectionList = base + dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
        nt.FileHeader.SizeOfOptionalHeader;
    HANDLE process = GetCurrentProcess();
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i)
    {
        IMAGE_SECTION_HEADER header{};
        if (!ReadProcessMemory(process, reinterpret_cast<const void*>(sectionList + i * sizeof(header)),
                &header, sizeof(header), nullptr))
            continue;
        if (!(header.Characteristics & IMAGE_SCN_MEM_EXECUTE))
            continue;
        const size_t sectionSize = header.Misc.VirtualSize ? header.Misc.VirtualSize : header.SizeOfRawData;
        if (!sectionSize || sectionSize > 0x20000000)
            continue;
        const uintptr_t sectionBase = base + header.VirtualAddress;
        uintptr_t cursor = sectionBase;
        const uintptr_t limit = sectionBase + sectionSize;
        while (cursor < limit)
        {
            MEMORY_BASIC_INFORMATION info{};
            if (!VirtualQueryEx(process, reinterpret_cast<LPCVOID>(cursor), &info, sizeof(info)))
                break;
            const uintptr_t regionBase = reinterpret_cast<uintptr_t>(info.BaseAddress);
            const uintptr_t next = regionBase + info.RegionSize;
            if (next <= cursor)
                break;
            const bool readable = info.State == MEM_COMMIT &&
                (info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                    PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) &&
                !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS));
            if (readable)
            {
                const uintptr_t readBase = cursor > regionBase ? cursor : regionBase;
                const uintptr_t readEnd = next < limit ? next : limit;
                if (readEnd > readBase)
                {
                    CodePages page;
                    page.base = readBase;
                    page.bytes.resize(static_cast<size_t>(readEnd - readBase));
                    SIZE_T read = 0;
                    if (ReadProcessMemory(process, reinterpret_cast<const void*>(readBase), page.bytes.data(),
                            page.bytes.size(), &read) && read > 0)
                    {
                        page.bytes.resize(read);
                        pages.push_back(std::move(page));
                    }
                }
            }
            cursor = next < limit ? next : limit;
        }
    }
    return !pages.empty();
}

// Scans for the MSVC luaL_loadstring prologue used by modern RobloxPlayerBeta
// builds (the SKID Bible signature): eight callee-saved pushes, a large stack
// frame, the __security_cookie check, and the security cookie store.
//
//   40 55 53 56 57 41 54 41 55 41 56 41 57
//   48 8D AC 24 ?? ?? ?? ??   48 81 EC ?? ?? ?? ??
//   48 8B 05 ?? ?? ?? ??      48 33 C4   48 89 85 ?? ?? ?? ??
//
// Hyperion encrypts code pages at rest, so multiple readable prologues can
// match; callers only hook when the match is unique.
void FindLuaLoadStringCandidates(const std::vector<CodePages>& pages, std::vector<uintptr_t>& candidates)
{
    static const uint8_t prefix[] = {
        0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
        0x48, 0x8D, 0xAC, 0x24};
    for (const auto& page : pages)
    {
        const uint8_t* data = page.bytes.data();
        const size_t size = page.bytes.size();
        for (size_t i = 0; i + 45 <= size; ++i)
        {
            if (std::memcmp(data + i, prefix, sizeof(prefix)) != 0)
                continue;
            size_t at = i + sizeof(prefix) + 4;
            if (std::memcmp(data + at, "\x48\x81\xEC", 3) != 0) continue;
            at += 7;
            if (std::memcmp(data + at, "\x48\x8B\x05", 3) != 0) continue;
            at += 7;
            if (std::memcmp(data + at, "\x48\x33\xC4", 3) != 0) continue;
            at += 3;
            if (std::memcmp(data + at, "\x48\x89\x85", 3) != 0) continue;
            candidates.push_back(page.base + i);
        }
    }
}

using LuaLoadStringFn = int(__cdecl*)(lua_State*, const char*);
LuaLoadStringFn g_originalLoadString = nullptr;

// Our replacement: capture the state, then call the original function so
// Roblox's own chunk still loads normally. UNC globals are installed by the
// runtime's Setup when Vexora executes a script in this process.
int __cdecl RobloxLoadStringHook(lua_State* L, const char* source)
{
    if (L && !g_roblox.capturedState)
        g_roblox.capturedState = L;
    return g_originalLoadString ? g_originalLoadString(L, source) : 0;
}

// Writes a 14-byte absolute jump (FF 25 00 00 00 00 + 8-byte target) into the
// target function's prologue and returns the trampoline that runs the saved
// prologue bytes then jumps to target+14.
bool InstallDetour(uintptr_t target, uintptr_t replacement, uintptr_t& trampoline)
{
    if (!target || !replacement)
        return false;
    const size_t patchSize = 14;
    if (!trampoline)
    {
        trampoline = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, 0x100, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!trampoline)
            return false;
        std::memcpy(reinterpret_cast<void*>(trampoline), reinterpret_cast<const void*>(target), patchSize);
        uint8_t* jump = reinterpret_cast<uint8_t*>(trampoline + patchSize);
        jump[0] = 0xFF; jump[1] = 0x25; jump[2] = jump[3] = jump[4] = jump[5] = 0;
        const uint64_t resume = static_cast<uint64_t>(target + patchSize);
        std::memcpy(jump + 6, &resume, sizeof(resume));
    }
    DWORD oldProtect = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(target), patchSize, PAGE_EXECUTE_READWRITE, &oldProtect))
        return false;
    uint8_t patch[patchSize] = {0xFF, 0x25, 0, 0, 0, 0};
    const uint64_t dest = static_cast<uint64_t>(replacement);
    std::memcpy(patch + 6, &dest, sizeof(dest));
    std::memcpy(reinterpret_cast<void*>(target), patch, patchSize);
    DWORD ignored = 0;
    VirtualProtect(reinterpret_cast<void*>(target), patchSize, oldProtect, &ignored);
    return true;
}

void InitializeRobloxBridge()
{
    std::lock_guard<std::mutex> guard(g_roblox.lock);
    if (g_roblox.attempted)
        return;
    g_roblox.attempted = true;
    uintptr_t module = FindModuleBase(L"RobloxPlayerBeta.exe");
    if (!module)
        module = FindModuleBase(L"RobloxPlayerBeta.dll");
    if (!module)
    {
        g_roblox.detail = "RobloxPlayerBeta is not loaded in this process.";
        return;
    }
    g_roblox.moduleBase = module;
    std::vector<CodePages> pages;
    if (!ReadExecutablePages(module, pages))
    {
        if (module == FindModuleBase(L"RobloxPlayerBeta.exe"))
        {
            const uintptr_t loader = FindModuleBase(L"RobloxPlayerBeta.dll");
            if (loader && ReadExecutablePages(loader, pages))
                g_roblox.moduleBase = loader;
        }
    }
    if (pages.empty())
    {
        g_roblox.detail = "Could not read any committed RobloxPlayerBeta executable pages.";
        return;
    }
    std::vector<uintptr_t> candidates;
    FindLuaLoadStringCandidates(pages, candidates);
    if (candidates.empty())
    {
        g_roblox.detail = "luaL_loadstring pattern was not found in the readable Roblox code pages.";
        return;
    }
    g_roblox.loadString = candidates.front();
    g_roblox.active = true;
    if (candidates.size() != 1)
    {
        char message[192] = {};
        std::snprintf(message, sizeof(message),
            "luaL_loadstring pattern matched %zu readable prologues; hook skipped to avoid patching the wrong function.",
            candidates.size());
        g_roblox.detail = message;
        return;
    }
    uintptr_t trampoline = 0;
    if (InstallDetour(g_roblox.loadString, reinterpret_cast<uintptr_t>(&RobloxLoadStringHook), trampoline))
    {
        g_originalLoadString = reinterpret_cast<LuaLoadStringFn>(trampoline);
        g_roblox.hookTrampoline = trampoline;
        g_roblox.hookTarget = g_roblox.loadString;
        g_roblox.hooked = true;
        g_roblox.detail = "luaL_loadstring hook installed; UNC globals are registered per script.";
    }
    else
    {
        g_roblox.detail = "Found luaL_loadstring but could not patch its prologue.";
    }
}
#else
void InitializeRobloxBridge() {}
#endif

#ifdef _WIN32
constexpr uintptr_t kRobloxSchedulerJobsStart = 0xC8;
constexpr uintptr_t kRobloxSchedulerJobsEnd = 0xD0;
constexpr uintptr_t kRobloxJobNameOffset = 0x18;
constexpr uintptr_t kRobloxJobScriptContextOffset = 0x1C0;

struct RobloxProfile
{
    uintptr_t imageSize = 0;
    uintptr_t schedulerGlobal = 0x9C22AF8;
    uintptr_t getScriptVMState = 0x2018B00;
    uintptr_t nilObject = 0x6C1B2C8;
    uintptr_t dummyNode = 0x6C1B180;
    uintptr_t luauExecute = 0x24F7560;
    uintptr_t opcodeTable = 0x77E8880;
    uintptr_t freeProto = 0x2552440;
    uintptr_t flagSalted = 0x872A960;
    uintptr_t flagBufferCage = 0;
    uintptr_t flagGcTraceUdata = 0;
    bool fullFlagSync = false;
};
RobloxProfile g_robloxProfile;

void SelectRobloxProfile(uintptr_t moduleBase)
{
    uintptr_t imageSize = 0;
    __try
    {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE)
        {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE)
                imageSize = nt->OptionalHeader.SizeOfImage;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        imageSize = 0;
    }
    if (imageSize == 0x9127000u)
    {
        // Roblox 0.742.0.7421053 (version-cec3ad5889b447cf), emulator build.
        g_robloxProfile = RobloxProfile{};
        g_robloxProfile.imageSize = imageSize;
        g_robloxProfile.schedulerGlobal = 0x8B79128;
        g_robloxProfile.getScriptVMState = 0x41921C0;
        g_robloxProfile.nilObject = 0x6504708;
        g_robloxProfile.dummyNode = 0x6500E48;
        g_robloxProfile.luauExecute = 0x25CB0D0;
        g_robloxProfile.opcodeTable = 0x6F7FC40;
        g_robloxProfile.freeProto = 0;
        g_robloxProfile.flagSalted = 0;
        g_robloxProfile.flagBufferCage = 0x7deb720;
        g_robloxProfile.flagGcTraceUdata = 0x7deb780;
        g_robloxProfile.fullFlagSync = true;
    }
    else
    {
        // Roblox 0.751 (version-dd5930ab197f4590), Hyperion fallback.
        g_robloxProfile = RobloxProfile{};
        g_robloxProfile.imageSize = imageSize;
    }
    char line[192]{};
    std::snprintf(line, sizeof(line), "profile: image=0x%llx sched=0x%llx vm=0x%llx exec=0x%llx table=0x%llx",
        static_cast<unsigned long long>(imageSize),
        static_cast<unsigned long long>(g_robloxProfile.schedulerGlobal),
        static_cast<unsigned long long>(g_robloxProfile.getScriptVMState),
        static_cast<unsigned long long>(g_robloxProfile.luauExecute),
        static_cast<unsigned long long>(g_robloxProfile.opcodeTable));
    VTRACE(line);
}
constexpr size_t kRobloxJobStride = 0x10;
constexpr size_t kRobloxMaxJobs = 65536;

struct RobloxScriptRequest
{
    std::string source;
    bool validateOnly = false;
    HANDLE done = nullptr;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::mutex sendLock;
    int result = 1;
    std::string error;
    std::vector<std::string> logs;
};

struct RobloxExecutor
{
    std::mutex lock;
    enum class PipeState { NeedCreate, Connecting, ReadHeader, ReadBody };
    HANDLE pipe = INVALID_HANDLE_VALUE;
    PipeState pipeState = PipeState::NeedCreate;
    OVERLAPPED pipeOverlap{};
    bool pipeIoPending = false;
    bool pipeConnected = false;
    bool pipeStarted = false;
    bool pipeReadingHeader = true;
    uint32_t pipeHeader = 0;
    std::string pipeReadBuffer;
    size_t pipeReadOffset = 0;
    size_t pipeReadTarget = 0;
    uintptr_t moduleBase = 0;
    uintptr_t scriptContext = 0;
    lua_State* mainState = nullptr;
    int sharedEnvRef = -1;
    int mainGlobalRef = -1;
    Clock::time_point deadline = Clock::now();
    bool stateReady = false;
    bool pollLoopStarted = false;
    bool inHeartbeat = false;
    std::string detail;
    RobloxScriptRequest* activeRequest = nullptr;
    uint64_t maxCapabilities = ~0ULL;
};

RobloxExecutor g_robloxExec;

bool IsReadableRange(uintptr_t address, size_t size)
{
    if (address < 0x10000 || !size)
        return false;
    const uintptr_t end = address + size;
    if (end < address)
        return false;
    uintptr_t cursor = address;
    while (cursor < end)
    {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &info, sizeof(info)))
            return false;
        if (info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            !(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return false;
        const uintptr_t next = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        if (next <= cursor)
            return false;
        cursor = next;
    }
    return true;
}

template <typename T> bool ReadMemoryValue(uintptr_t address, T& value)
{
    if (!IsReadableRange(address, sizeof(T)))
        return false;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address),
               &value, sizeof(T), nullptr) != FALSE;
}

using GetScriptVMStateFn = lua_State* (__fastcall*)(uintptr_t, uint64_t*, uint64_t*);

__declspec(noinline) lua_State* CallGetScriptVMState(uintptr_t moduleBase, uintptr_t scriptContext)
{
    __try
    {
        uint64_t identity = 2;
        uint64_t script = 0;
        auto fn = reinterpret_cast<GetScriptVMStateFn>(moduleBase + g_robloxProfile.getScriptVMState);
        return fn(scriptContext, &identity, &script);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}

uintptr_t FindWaitingHybridScriptsJob(uintptr_t moduleBase, uintptr_t* outContext)
{
    uintptr_t scheduler = 0;
    if (!ReadMemoryValue(moduleBase + g_robloxProfile.schedulerGlobal, scheduler) || !scheduler)
    {
        g_robloxExec.detail = "RawScheduler pointer is unavailable.";
        return 0;
    }
    uintptr_t jobsStart = 0;
    uintptr_t jobsEnd = 0;
    if (!ReadMemoryValue(scheduler + kRobloxSchedulerJobsStart, jobsStart) ||
        !ReadMemoryValue(scheduler + kRobloxSchedulerJobsEnd, jobsEnd) ||
        !jobsStart || !jobsEnd || jobsStart >= jobsEnd ||
        ((jobsEnd - jobsStart) % kRobloxJobStride) != 0 ||
        ((jobsEnd - jobsStart) / kRobloxJobStride) > kRobloxMaxJobs)
    {
        g_robloxExec.detail = "Scheduler job list is unavailable.";
        return 0;
    }

    static constexpr const char kTargetName[] = "WaitingHybridScriptsJob";
    const size_t targetLength = sizeof(kTargetName) - 1;
    for (uintptr_t current = jobsStart; current < jobsEnd; current += kRobloxJobStride)
    {
        uintptr_t job = 0;
        if (!ReadMemoryValue(current, job) || !job)
            continue;
        const uintptr_t nameAddress = job + kRobloxJobNameOffset;
        size_t size = 0;
        size_t capacity = 0;
        if (!ReadMemoryValue(nameAddress + 0x10, size) ||
            !ReadMemoryValue(nameAddress + 0x18, capacity) ||
            size != targetLength || capacity < size)
            continue;
        uintptr_t candidate = nameAddress;
        if (capacity >= 16 && !ReadMemoryValue(nameAddress, candidate))
            continue;
        if (!IsReadableRange(candidate, targetLength))
            continue;
        if (std::memcmp(reinterpret_cast<const void*>(candidate), kTargetName, targetLength) != 0)
            continue;
        uintptr_t context = 0;
        if (!ReadMemoryValue(job + kRobloxJobScriptContextOffset, context) || !context)
            continue;
        if (outContext)
            *outContext = context;
        return job;
    }
    g_robloxExec.detail = "WaitingHybridScriptsJob was not found in the scheduler.";
    return 0;
}

void InstallRobloxHttpMethods(lua_State* vm);

bool EnsureRobloxState()
{
    if (!g_robloxExec.moduleBase)
        g_robloxExec.moduleBase = FindModuleBase(L"RobloxPlayerBeta.exe");
    if (!g_robloxExec.moduleBase)
    {
        g_robloxExec.detail = "RobloxPlayerBeta.exe is not loaded.";
        return false;
    }

    VTRACE("ensure: find job");
    uintptr_t scriptContext = 0;
    if (!FindWaitingHybridScriptsJob(g_robloxExec.moduleBase, &scriptContext))
    {
        VTRACE("ensure: job not found");
        return false;
    }
    VTRACE("ensure: job found");

    if (g_robloxExec.stateReady && g_robloxExec.mainState && g_robloxExec.scriptContext == scriptContext)
    {
        const lua_State* main = g_robloxExec.mainState;
        if (IsReadableRange(reinterpret_cast<uintptr_t>(main), sizeof(lua_State)) &&
            main->tt == LUA_TTHREAD && main->global)
            return true;
        g_robloxExec.stateReady = false;
        g_robloxExec.mainState = nullptr;
    }

    VTRACE("ensure: call GetScriptVMState");
    g_robloxExec.scriptContext = scriptContext;
    lua_State* main = CallGetScriptVMState(g_robloxExec.moduleBase, scriptContext);
    VTRACE("ensure: GetScriptVMState returned");
    {
        char dbg[192]{};
        const bool readable = main && IsReadableRange(reinterpret_cast<uintptr_t>(main), sizeof(lua_State));
        std::snprintf(dbg, sizeof(dbg), "ensure: scriptContext=0x%llx main=%p readable=%d tt=%d global=%p",
            static_cast<unsigned long long>(scriptContext), static_cast<void*>(main), readable ? 1 : 0,
            readable ? static_cast<int>(main->tt) : -1,
            readable ? static_cast<void*>(main->global) : nullptr);
        VTRACE(dbg);
    }
    if (!main || !IsReadableRange(reinterpret_cast<uintptr_t>(main), sizeof(lua_State)) ||
        main->tt != LUA_TTHREAD || !main->global)
    {
        g_robloxExec.detail = "GetScriptVMState returned no valid main Lua state.";
        g_robloxExec.mainState = nullptr;
        g_robloxExec.stateReady = false;
        return false;
    }

    VTRACE("ensure: validating state done, setup refs");
    g_robloxExec.mainState = main;
    lua_newtable(main);
    lua_newtable(main);
    lua_pushvalue(main, LUA_GLOBALSINDEX);
    lua_setfield(main, -2, "__index");
    lua_setreadonly(main, -1, true);
    lua_setmetatable(main, -2);
    g_robloxExec.sharedEnvRef = lua_ref(main, -1);
    lua_pop(main, 1);
    lua_pushvalue(main, LUA_GLOBALSINDEX);
    g_robloxExec.mainGlobalRef = lua_ref(main, -1);
    lua_pop(main, 1);
    InstallRobloxHttpMethods(main);
    g_robloxExec.stateReady = true;
    g_robloxExec.detail = "Roblox Lua state ready.";
    return true;
}

void SetProtoCapabilities(Proto* root)
{
    if (!root)
        return;
    std::vector<Proto*> pending{root};
    size_t guard = 0;
    while (!pending.empty() && guard++ < 100000)
    {
        Proto* current = pending.back();
        pending.pop_back();
        if (!current)
            continue;
        current->userdata = &g_robloxExec.maxCapabilities;
        if (current->sizep < 0 || current->sizep > 100000 || (!current->p && current->sizep != 0))
            continue;
        for (int index = 0; index < current->sizep; ++index)
            if (current->p[index])
                pending.push_back(current->p[index]);
    }
}

bool SendPipeFrame(HANDLE pipe, int type, const std::string& message);

void AppendRobloxLog(int severity, const std::string& line)
{
    RobloxScriptRequest* request = g_robloxExec.activeRequest;
    if (!request || request->logs.size() >= 4096)
        return;
    std::string entry;
    if (severity == 1 && line.rfind("Warning:", 0) != 0)
        entry = "Warning: " + line;
    else if (severity == 2 && line.rfind("Error:", 0) != 0)
        entry = "Error: " + line;
    else
        entry = line;
    if (request->pipe != INVALID_HANDLE_VALUE)
    {
        std::lock_guard<std::mutex> guard(request->sendLock);
        SendPipeFrame(request->pipe, 1, entry);
    }
    else
    {
        request->logs.push_back(std::move(entry));
    }
}

int RobloxEmit(lua_State* vm, int severity)
{
    const int count = lua_gettop(vm);
    std::string line;
    for (int i = 1; i <= count; ++i)
    {
        size_t length = 0;
        const char* value = luaL_tolstring(vm, i, &length);
        if (i > 1)
            line.push_back('\t');
        if (value)
            line.append(value, length);
        lua_pop(vm, 1);
        if (line.size() > 65536)
            break;
    }
    AppendRobloxLog(severity, line);
    return 0;
}

int RobloxPrint(lua_State* vm) { return RobloxEmit(vm, 0); }
int RobloxWarn(lua_State* vm) { return RobloxEmit(vm, 1); }

int RobloxGetGenv(lua_State* vm)
{
    lua_pushvalue(vm, lua_upvalueindex(1));
    return 1;
}

int RobloxGetRenv(lua_State* vm)
{
    lua_getfield(vm, LUA_REGISTRYINDEX, "VexoraRenvProxy");
    if (lua_istable(vm, -1))
        return 1;
    lua_pop(vm, 1);
    lua_pushvalue(vm, lua_upvalueindex(1));
    return 1;
}

int RobloxIdentifyExecutor(lua_State* vm)
{
    lua_pushliteral(vm, "Vexora");
    char version[32]{};
    std::snprintf(version, sizeof(version), "%d.%d.%d",
        VEXORA_RUNTIME_VERSION_MAJOR, VEXORA_RUNTIME_VERSION_MINOR, VEXORA_RUNTIME_VERSION_PATCH);
    lua_pushstring(vm, version);
    return 2;
}

// ---------- game:HttpGet / HttpPost / request (WinHTTP) ----------
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cstdlib>

struct VexoraHttpResponse
{
    DWORD status = 0;
    std::string body;
    std::string rawHeaders;
    std::string statusText;
    std::string error;
};

struct VexoraWinsockApi
{
    HMODULE module = nullptr;
    decltype(&WSAStartup) wsaStartup = nullptr;
    decltype(&getaddrinfo) getAddrInfo = nullptr;
    decltype(&freeaddrinfo) freeAddrInfo = nullptr;
    decltype(&socket) socketFn = nullptr;
    decltype(&connect) connectFn = nullptr;
    decltype(&send) sendFn = nullptr;
    decltype(&recv) recvFn = nullptr;
    decltype(&closesocket) closeSocket = nullptr;
    decltype(&setsockopt) setSockOpt = nullptr;
    decltype(&getsockopt) getSockOpt = nullptr;
    decltype(&ioctlsocket) ioctlSocket = nullptr;
    decltype(&select) selectFn = nullptr;
    decltype(&htons) htonsFn = nullptr;
    decltype(&WSAGetLastError) getLastError = nullptr;
};

VexoraWinsockApi& VexoraWinsock()
{
    static VexoraWinsockApi api{};
    if (!api.module)
    {
        HMODULE module = LoadLibraryW(L"ws2_32.dll");
        if (module)
        {
            api.wsaStartup = reinterpret_cast<decltype(&WSAStartup)>(GetProcAddress(module, "WSAStartup"));
            api.getAddrInfo = reinterpret_cast<decltype(&getaddrinfo)>(GetProcAddress(module, "getaddrinfo"));
            api.freeAddrInfo = reinterpret_cast<decltype(&freeaddrinfo)>(GetProcAddress(module, "freeaddrinfo"));
            api.socketFn = reinterpret_cast<decltype(&socket)>(GetProcAddress(module, "socket"));
            api.connectFn = reinterpret_cast<decltype(&connect)>(GetProcAddress(module, "connect"));
            api.sendFn = reinterpret_cast<decltype(&send)>(GetProcAddress(module, "send"));
            api.recvFn = reinterpret_cast<decltype(&recv)>(GetProcAddress(module, "recv"));
            api.closeSocket = reinterpret_cast<decltype(&closesocket)>(GetProcAddress(module, "closesocket"));
            api.setSockOpt = reinterpret_cast<decltype(&setsockopt)>(GetProcAddress(module, "setsockopt"));
            api.getSockOpt = reinterpret_cast<decltype(&getsockopt)>(GetProcAddress(module, "getsockopt"));
            api.ioctlSocket = reinterpret_cast<decltype(&ioctlsocket)>(GetProcAddress(module, "ioctlsocket"));
            api.selectFn = reinterpret_cast<decltype(&select)>(GetProcAddress(module, "select"));
            api.htonsFn = reinterpret_cast<decltype(&htons)>(GetProcAddress(module, "htons"));
            api.getLastError = reinterpret_cast<decltype(&WSAGetLastError)>(GetProcAddress(module, "WSAGetLastError"));
            if (api.wsaStartup && api.getAddrInfo && api.freeAddrInfo && api.socketFn && api.connectFn &&
                api.sendFn && api.recvFn && api.closeSocket && api.setSockOpt && api.getSockOpt &&
                api.ioctlSocket && api.selectFn && api.htonsFn && api.getLastError)
            {
                WSADATA data{};
                if (api.wsaStartup(MAKEWORD(2, 2), &data) == 0)
                    api.module = module;
                else
                    FreeLibrary(module);
            }
            else
                FreeLibrary(module);
        }
    }
    return api;
}

struct VexoraSChannelApi
{
    HMODULE module = nullptr;
    decltype(&AcquireCredentialsHandleW) acquireCredentials = nullptr;
    decltype(&FreeCredentialsHandle) freeCredentials = nullptr;
    decltype(&InitializeSecurityContextW) initSecurityContext = nullptr;
    decltype(&DeleteSecurityContext) deleteSecurityContext = nullptr;
    decltype(&EncryptMessage) encryptMessage = nullptr;
    decltype(&DecryptMessage) decryptMessage = nullptr;
    decltype(&QueryContextAttributesW) queryContextAttributes = nullptr;
    decltype(&FreeContextBuffer) freeContextBuffer = nullptr;
};

VexoraSChannelApi& VexoraSChannel()
{
    static VexoraSChannelApi api{};
    if (!api.module)
    {
        HMODULE module = LoadLibraryW(L"secur32.dll");
        if (module)
        {
            api.acquireCredentials = reinterpret_cast<decltype(&AcquireCredentialsHandleW)>(GetProcAddress(module, "AcquireCredentialsHandleW"));
            api.freeCredentials = reinterpret_cast<decltype(&FreeCredentialsHandle)>(GetProcAddress(module, "FreeCredentialsHandle"));
            api.initSecurityContext = reinterpret_cast<decltype(&InitializeSecurityContextW)>(GetProcAddress(module, "InitializeSecurityContextW"));
            api.deleteSecurityContext = reinterpret_cast<decltype(&DeleteSecurityContext)>(GetProcAddress(module, "DeleteSecurityContext"));
            api.encryptMessage = reinterpret_cast<decltype(&EncryptMessage)>(GetProcAddress(module, "EncryptMessage"));
            api.decryptMessage = reinterpret_cast<decltype(&DecryptMessage)>(GetProcAddress(module, "DecryptMessage"));
            api.queryContextAttributes = reinterpret_cast<decltype(&QueryContextAttributesW)>(GetProcAddress(module, "QueryContextAttributesW"));
            api.freeContextBuffer = reinterpret_cast<decltype(&FreeContextBuffer)>(GetProcAddress(module, "FreeContextBuffer"));
            if (api.acquireCredentials && api.freeCredentials && api.initSecurityContext &&
                api.deleteSecurityContext && api.encryptMessage && api.decryptMessage &&
                api.queryContextAttributes && api.freeContextBuffer)
                api.module = module;
            else
                FreeLibrary(module);
        }
    }
    return api;
}

bool VexoraSendAll(VexoraWinsockApi& net, SOCKET sock, const char* data, size_t size)
{
    size_t offset = 0;
    while (offset < size)
    {
        const int chunk = static_cast<int>((size - offset) > 65536 ? 65536 : (size - offset));
        const int sent = net.sendFn(sock, data + offset, chunk, 0);
        if (sent <= 0)
            return false;
        offset += static_cast<size_t>(sent);
    }
    return true;
}

static bool VexoraFdIsSet(const fd_set& set, SOCKET socketValue)
{
    for (u_int index = 0; index < set.fd_count; ++index)
        if (set.fd_array[index] == socketValue)
            return true;
    return false;
}

SOCKET VexoraTcpConnect(VexoraWinsockApi& net, const std::string& host, int port, DWORD timeoutMs, std::string& error)
{
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    char portText[16]{};
    std::snprintf(portText, sizeof(portText), "%d", port);
    addrinfo* result = nullptr;
    if (net.getAddrInfo(host.c_str(), portText, &hints, &result) != 0 || !result)
    {
        error = "DNS lookup failed for " + host;
        return INVALID_SOCKET;
    }
    SOCKET connected = INVALID_SOCKET;
    for (addrinfo* ai = result; ai && connected == INVALID_SOCKET; ai = ai->ai_next)
    {
        SOCKET candidate = net.socketFn(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (candidate == INVALID_SOCKET)
            continue;
        u_long nonblocking = 1;
        net.ioctlSocket(candidate, FIONBIO, &nonblocking);
        int rc = net.connectFn(candidate, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        bool ok = rc == 0;
        if (!ok && net.getLastError() == WSAEWOULDBLOCK)
        {
            fd_set writeSet;
            fd_set errorSet;
            FD_ZERO(&writeSet);
            FD_ZERO(&errorSet);
            FD_SET(candidate, &writeSet);
            FD_SET(candidate, &errorSet);
            timeval tv{ static_cast<long>(timeoutMs / 1000), static_cast<long>((timeoutMs % 1000) * 1000) };
            const int selected = net.selectFn(0, nullptr, &writeSet, &errorSet, &tv);
            if (selected > 0 && VexoraFdIsSet(writeSet, candidate) && !VexoraFdIsSet(errorSet, candidate))
            {
                int soError = 0;
                int soLength = sizeof(soError);
                if (net.getSockOpt(candidate, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &soLength) == 0 && soError == 0)
                    ok = true;
            }
        }
        if (ok)
        {
            nonblocking = 0;
            net.ioctlSocket(candidate, FIONBIO, &nonblocking);
            DWORD ioTimeout = 30000;
            net.setSockOpt(candidate, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ioTimeout), sizeof(ioTimeout));
            net.setSockOpt(candidate, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ioTimeout), sizeof(ioTimeout));
            connected = candidate;
        }
        else
            net.closeSocket(candidate);
    }
    net.freeAddrInfo(result);
    if (connected == INVALID_SOCKET)
        error = "TCP connect failed for " + host;
    return connected;
}

struct VexoraTlsState
{
    CredHandle credentials{};
    CtxtHandle context{};
    bool haveCredentials = false;
    bool haveContext = false;
    std::vector<char> leftover;
};

bool VexoraTlsHandshake(VexoraWinsockApi& net, VexoraSChannelApi& tls, SOCKET sock,
    const std::string& host, VexoraTlsState& state, std::string& error)
{
    const std::wstring wideHost(host.begin(), host.end());
    SCHANNEL_CRED credData{};
    credData.dwVersion = SCHANNEL_CRED_VERSION;
    credData.dwFlags = SCH_CRED_AUTO_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
    TimeStamp expiry{};
    SECURITY_STATUS status = tls.acquireCredentials(nullptr, UNISP_NAME_W, SECPKG_CRED_OUTBOUND,
        nullptr, &credData, nullptr, nullptr, &state.credentials, &expiry);
    if (status != SEC_E_OK)
    {
        error = "AcquireCredentialsHandle failed";
        return false;
    }
    state.haveCredentials = true;
    const DWORD requestFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
        ISC_REQ_STREAM | ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_MANUAL_CRED_VALIDATION;
    bool first = true;
    std::vector<char> incoming;
    for (;;)
    {
        SecBuffer inBuffers[2]{};
        DWORD inCount = 0;
        if (!incoming.empty())
        {
            inBuffers[0].BufferType = SECBUFFER_TOKEN;
            inBuffers[0].pvBuffer = incoming.data();
            inBuffers[0].cbBuffer = static_cast<unsigned long>(incoming.size());
            inBuffers[1].BufferType = SECBUFFER_EMPTY;
            inCount = 2;
        }
        SecBuffer outBuffer{};
        outBuffer.BufferType = SECBUFFER_TOKEN;
        SecBufferDesc outDesc{ SECBUFFER_VERSION, 1, &outBuffer };
        SecBufferDesc inDesc{ SECBUFFER_VERSION, inCount, inBuffers };
        CtxtHandle newContext{};
        DWORD outFlags = 0;
        status = tls.initSecurityContext(&state.credentials, first ? nullptr : &state.context,
            const_cast<wchar_t*>(wideHost.c_str()), requestFlags, 0, SECURITY_NATIVE_DREP,
            inCount ? &inDesc : nullptr, 0, &newContext, &outDesc, &outFlags, &expiry);
        if (status == SEC_I_CONTINUE_NEEDED || status == SEC_E_OK)
        {
            state.context = newContext;
            state.haveContext = true;
            first = false;
        }
        if (outBuffer.cbBuffer && outBuffer.pvBuffer)
        {
            const bool sent = VexoraSendAll(net, sock, static_cast<const char*>(outBuffer.pvBuffer), outBuffer.cbBuffer);
            tls.freeContextBuffer(outBuffer.pvBuffer);
            if (!sent)
            {
                error = "TLS handshake send failed";
                return false;
            }
        }
        if (status != SEC_E_INCOMPLETE_MESSAGE)
        {
            if (inCount == 2 && inBuffers[1].BufferType == SECBUFFER_EXTRA && inBuffers[1].cbBuffer > 0 &&
                inBuffers[1].cbBuffer <= incoming.size())
            {
                const size_t extra = inBuffers[1].cbBuffer;
                std::vector<char> remainder(incoming.end() - extra, incoming.end());
                incoming.swap(remainder);
            }
            else
                incoming.clear();
        }
        if (status == SEC_E_OK)
        {
            state.leftover = incoming;
            return true;
        }
        if (status != SEC_I_CONTINUE_NEEDED && status != SEC_E_INCOMPLETE_MESSAGE)
        {
            char code[64];
            std::snprintf(code, sizeof(code), "TLS handshake failed (0x%08lx)", static_cast<unsigned long>(status));
            error = code;
            return false;
        }
        char buffer[8192];
        const int received = net.recvFn(sock, buffer, sizeof(buffer), 0);
        if (received <= 0)
        {
            error = "TLS handshake receive failed";
            return false;
        }
        incoming.insert(incoming.end(), buffer, buffer + received);
    }
}

bool VexoraTlsSend(VexoraWinsockApi& net, VexoraSChannelApi& tls, SOCKET sock, VexoraTlsState& state,
    const std::string& data, std::string& error)
{
    SecPkgContext_StreamSizes sizes{};
    if (tls.queryContextAttributes(&state.context, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK)
    {
        error = "TLS stream sizes unavailable";
        return false;
    }
    size_t offset = 0;
    while (offset < data.size())
    {
        const size_t chunk = (data.size() - offset) > sizes.cbMaximumMessage ? sizes.cbMaximumMessage : (data.size() - offset);
        std::vector<char> message(sizes.cbHeader + chunk + sizes.cbTrailer);
        std::memcpy(message.data() + sizes.cbHeader, data.data() + offset, chunk);
        SecBuffer buffers[3]{};
        buffers[0].BufferType = SECBUFFER_STREAM_HEADER;
        buffers[0].pvBuffer = message.data();
        buffers[0].cbBuffer = sizes.cbHeader;
        buffers[1].BufferType = SECBUFFER_DATA;
        buffers[1].pvBuffer = message.data() + sizes.cbHeader;
        buffers[1].cbBuffer = static_cast<unsigned long>(chunk);
        buffers[2].BufferType = SECBUFFER_STREAM_TRAILER;
        buffers[2].pvBuffer = message.data() + sizes.cbHeader + chunk;
        buffers[2].cbBuffer = sizes.cbTrailer;
        SecBufferDesc desc{ SECBUFFER_VERSION, 3, buffers };
        if (tls.encryptMessage(&state.context, 0, &desc, 0) != SEC_E_OK)
        {
            error = "TLS encrypt failed";
            return false;
        }
        const size_t total = buffers[0].cbBuffer + buffers[1].cbBuffer + buffers[2].cbBuffer;
        if (!VexoraSendAll(net, sock, message.data(), total))
        {
            error = "TLS send failed";
            return false;
        }
        offset += chunk;
    }
    return true;
}

bool VexoraResponseComplete(const std::string& raw)
{
    const size_t headerEnd = raw.find("\r\n\r\n");
    if (headerEnd == std::string::npos)
        return false;
    std::string headers = raw.substr(0, headerEnd);
    for (auto& c : headers)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const size_t bodyStart = headerEnd + 4;
    size_t pos = headers.find("\r\ncontent-length:");
    if (pos != std::string::npos)
    {
        size_t valueAt = pos + 17;
        while (valueAt < headers.size() && (headers[valueAt] == ' ' || headers[valueAt] == '\t'))
            ++valueAt;
        unsigned long long length = 0;
        while (valueAt < headers.size() && headers[valueAt] >= '0' && headers[valueAt] <= '9')
        {
            length = length * 10 + static_cast<unsigned long long>(headers[valueAt] - '0');
            ++valueAt;
        }
        return raw.size() - bodyStart >= length;
    }
    if (headers.find("transfer-encoding: chunked") != std::string::npos)
    {
        if (raw.find("\r\n0\r\n\r\n", bodyStart) != std::string::npos)
            return true;
        return raw.size() >= bodyStart + 5 && raw.compare(raw.size() - 5, 5, "0\r\n\r\n") == 0;
    }
    return false;
}
bool VexoraTlsReadAll(VexoraWinsockApi& net, VexoraSChannelApi& tls, SOCKET sock, VexoraTlsState& state,
    std::string& output, std::string& error)
{
    std::vector<char> buffer = state.leftover;
    state.leftover.clear();
    const ULONGLONG deadline = GetTickCount64() + 35000;
    for (;;)
    {
        if (VexoraResponseComplete(output))
            return true;
        if (!buffer.empty())
        {
            SecBuffer buffers[4]{};
            buffers[0].BufferType = SECBUFFER_DATA;
            buffers[0].pvBuffer = buffer.data();
            buffers[0].cbBuffer = static_cast<unsigned long>(buffer.size());
            buffers[1].BufferType = SECBUFFER_EMPTY;
            buffers[2].BufferType = SECBUFFER_EMPTY;
            buffers[3].BufferType = SECBUFFER_EMPTY;
            SecBufferDesc desc{ SECBUFFER_VERSION, 4, buffers };
            unsigned long qop = 0;
            const SECURITY_STATUS status = tls.decryptMessage(&state.context, &desc, 0, &qop);
            if (status == SEC_E_OK || status == SEC_I_RENEGOTIATE)
            {
                std::vector<char> extra;
                for (int i = 0; i < 4; ++i)
                {
                    if (buffers[i].BufferType == SECBUFFER_DATA && buffers[i].cbBuffer && buffers[i].pvBuffer)
                        output.append(static_cast<const char*>(buffers[i].pvBuffer), buffers[i].cbBuffer);
                    else if (buffers[i].BufferType == SECBUFFER_EXTRA && buffers[i].cbBuffer && buffers[i].pvBuffer)
                        extra.assign(static_cast<const char*>(buffers[i].pvBuffer),
                            static_cast<const char*>(buffers[i].pvBuffer) + buffers[i].cbBuffer);
                }
                buffer.swap(extra);
                if (!buffer.empty())
                    continue;
            }
            else if (status == SEC_E_INCOMPLETE_MESSAGE)
            {
                // read more and retry
            }
            else if (status == SEC_I_CONTEXT_EXPIRED)
                break;
            else
            {
                char code[64];
                std::snprintf(code, sizeof(code), "TLS decrypt failed (0x%08lx)", static_cast<unsigned long>(status));
                error = code;
                return false;
            }
        }
        char chunk[16384];
        const int received = net.recvFn(sock, chunk, sizeof(chunk), 0);
        if (received <= 0)
            break;
        buffer.insert(buffer.end(), chunk, chunk + received);
        if (GetTickCount64() > deadline)
            break;
    }
    return true;
}

std::string VexoraLowerCase(std::string text)
{
    for (auto& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string VexoraDecodeChunked(const std::string& input)
{
    std::string output;
    size_t position = 0;
    while (position < input.size())
    {
        const size_t lineEnd = input.find("\r\n", position);
        if (lineEnd == std::string::npos)
            break;
        std::string sizeLine = input.substr(position, lineEnd - position);
        const size_t semicolon = sizeLine.find(';');
        if (semicolon != std::string::npos)
            sizeLine.resize(semicolon);
        char* end = nullptr;
        const unsigned long chunkSize = std::strtoul(sizeLine.c_str(), &end, 16);
        position = lineEnd + 2;
        if (chunkSize == 0)
            break;
        if (position + chunkSize > input.size())
            break;
        output.append(input, position, chunkSize);
        position += chunkSize;
        if (input.compare(position, 2, "\r\n") == 0)
            position += 2;
    }
    return output;
}

bool VexoraWinsockRequest(const std::string& method, const std::string& url,
    const std::string& body, const std::string& contentType, const std::string& extraHeaders,
    VexoraHttpResponse& out)
{
    std::string currentUrl = url;
    std::string currentMethod = method;
    std::string currentBody = body;
    VexoraWinsockApi& net = VexoraWinsock();
    if (!net.module)
    {
        out.error = "ws2_32.dll unavailable";
        return false;
    }
    for (int redirect = 0; redirect < 6; ++redirect)
    {
        const bool https = currentUrl.rfind("https://", 0) == 0;
        const bool http = currentUrl.rfind("http://", 0) == 0;
        if (!https && !http)
        {
            out.error = "only http:// and https:// URLs are supported";
            return false;
        }
        const size_t schemeLength = https ? 8 : 7;
        const size_t hostStart = schemeLength;
        size_t hostEnd = currentUrl.find_first_of("/?#", hostStart);
        if (hostEnd == std::string::npos)
            hostEnd = currentUrl.size();
        std::string authority = currentUrl.substr(hostStart, hostEnd - hostStart);
        std::string host = authority;
        int port = https ? 443 : 80;
        const size_t colon = authority.rfind(':');
        if (colon != std::string::npos)
        {
            host = authority.substr(0, colon);
            port = std::atoi(authority.c_str() + colon + 1);
            if (port <= 0 || port > 65535)
                port = https ? 443 : 80;
        }
        if (host.empty())
        {
            out.error = "invalid URL";
            return false;
        }
        std::string path = hostEnd < currentUrl.size() ? currentUrl.substr(hostEnd) : std::string("/");
        if (path.empty() || path[0] == '?')
            path = "/" + path;
        const size_t hash = path.find('#');
        if (hash != std::string::npos)
            path.resize(hash);
        std::string error;
        SOCKET sock = VexoraTcpConnect(net, host, port, 8000, error);
        if (sock == INVALID_SOCKET)
        {
            out.error = error;
            return false;
        }
        VexoraTlsState tlsState;
        VexoraSChannelApi* tls = nullptr;
        if (https)
        {
            VexoraSChannelApi& api = VexoraSChannel();
            if (!api.module)
            {
                net.closeSocket(sock);
                out.error = "secur32.dll unavailable";
                return false;
            }
            tls = &api;
            if (!VexoraTlsHandshake(net, api, sock, host, tlsState, error))
            {
                if (tlsState.haveContext) api.deleteSecurityContext(&tlsState.context);
                if (tlsState.haveCredentials) api.freeCredentials(&tlsState.credentials);
                net.closeSocket(sock);
                out.error = error;
                return false;
            }
        }
        std::string request;
        request += currentMethod;
        request += " ";
        request += path;
        request += " HTTP/1.1\r\nHost: ";
        request += host;
        if (port != (https ? 443 : 80))
        {
            request += ":";
            request += std::to_string(port);
        }
        request += "\r\nUser-Agent: Vexora/2.1\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
        request += extraHeaders;
        bool hasContentType = VexoraLowerCase(extraHeaders).find("content-type:") != std::string::npos;
        if (!contentType.empty() && !hasContentType)
        {
            request += "Content-Type: ";
            request += contentType;
            request += "\r\n";
        }
        if (!currentBody.empty())
        {
            request += "Content-Length: ";
            request += std::to_string(currentBody.size());
            request += "\r\n";
        }
        request += "\r\n";
        request += currentBody;

        bool ok = true;
        if (https)
            ok = VexoraTlsSend(net, *tls, sock, tlsState, request, error);
        else
            ok = VexoraSendAll(net, sock, request.data(), request.size());
        std::string raw;
        if (ok)
        {
            if (https)
                ok = VexoraTlsReadAll(net, *tls, sock, tlsState, raw, error);
            else
            {
                char buffer[16384];
                const ULONGLONG deadline = GetTickCount64() + 35000;
                for (;;)
                {
                    const int received = net.recvFn(sock, buffer, sizeof(buffer), 0);
                    if (received <= 0)
                        break;
                    raw.append(buffer, received);
                    if (VexoraResponseComplete(raw) || GetTickCount64() > deadline)
                        break;
                }
            }
        }
        if (https)
        {
            tls->deleteSecurityContext(&tlsState.context);
            tls->freeCredentials(&tlsState.credentials);
        }
        net.closeSocket(sock);
        if (!ok)
        {
            out.error = error;
            return false;
        }
        const size_t headerEnd = raw.find("\r\n\r\n");
        if (headerEnd == std::string::npos)
        {
            out.error = "malformed HTTP response";
            return false;
        }
        out.rawHeaders = raw.substr(0, headerEnd + 4);
        std::string bodyText = raw.substr(headerEnd + 4);
        const size_t firstLineEnd = raw.find("\r\n");
        const std::string statusLine = raw.substr(0, firstLineEnd == std::string::npos ? raw.size() : firstLineEnd);
        out.status = 0;
        out.statusText.clear();
        const size_t space = statusLine.find(' ');
        if (space != std::string::npos)
        {
            out.status = static_cast<DWORD>(std::strtoul(statusLine.c_str() + space + 1, nullptr, 10));
            const size_t nextSpace = statusLine.find(' ', space + 1);
            if (nextSpace != std::string::npos)
                out.statusText = statusLine.substr(nextSpace + 1);
        }
        if (VexoraLowerCase(out.rawHeaders).find("transfer-encoding: chunked") != std::string::npos)
            bodyText = VexoraDecodeChunked(bodyText);
        std::string location;
        {
            size_t pos = 0;
            while (pos < out.rawHeaders.size())
            {
                size_t lineEnd = out.rawHeaders.find("\r\n", pos);
                if (lineEnd == std::string::npos)
                    lineEnd = out.rawHeaders.size();
                const std::string line = out.rawHeaders.substr(pos, lineEnd - pos);
                pos = lineEnd + 2;
                const size_t colonPos = line.find(':');
                if (colonPos == std::string::npos)
                    continue;
                const std::string name = VexoraLowerCase(line.substr(0, colonPos));
                std::string value = line.substr(colonPos + 1);
                while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
                    value.erase(value.begin());
                if (name == "location")
                    location = value;
            }
        }
        const bool redirectStatus = out.status == 301 || out.status == 302 || out.status == 303 ||
            out.status == 307 || out.status == 308;
        if (redirectStatus && !location.empty() && (location.rfind("http://", 0) == 0 || location.rfind("https://", 0) == 0))
        {
            currentUrl = location;
            if (out.status != 307 && out.status != 308)
            {
                currentMethod = "GET";
                currentBody.clear();
            }
            continue;
        }
        out.body = bodyText;
        return true;
    }
    out.error = "too many redirects";
    return false;
}

bool VexoraPerformHttp(const std::string& method, const std::string& url,
    const std::string& body, const std::string& contentType, const std::string& extraHeaders,
    VexoraHttpResponse& out)
{
    try
    {
        const bool ok = VexoraWinsockRequest(method, url, body, contentType, extraHeaders, out);
        char line[1024];
        std::snprintf(line, sizeof(line), "http: ok=%d status=%lu len=%zu err=%.200s url=%.400s",
            ok ? 1 : 0, static_cast<unsigned long>(out.status), out.body.size(),
            out.error.c_str(), url.c_str());
        VexoraCrashTrace(line);
        return ok;
    }
    catch (const std::exception& exception)
    {
        char line[768];
        std::snprintf(line, sizeof(line), "http: std exception method=%s url=%s what=%s",
            method.c_str(), url.c_str(), exception.what());
        VexoraCrashTrace(line);
        out.error = std::string("HTTP error: ") + exception.what();
        return false;
    }
    catch (...)
    {
        char line[768];
        std::snprintf(line, sizeof(line), "http: unknown exception method=%s url=%s",
            method.c_str(), url.c_str());
        VexoraCrashTrace(line);
        out.error = "HTTP error: unknown C++ exception";
        return false;
    }
}

void VexoraAppendLuaHeaders(lua_State* vm, int index, std::string& out, bool& hasContentType)
{
    if (!lua_istable(vm, index))
        return;
    lua_pushnil(vm);
    while (lua_next(vm, index) != 0)
    {
        if (lua_type(vm, -2) == LUA_TSTRING && lua_isstring(vm, -1))
        {
            size_t keyLength = 0;
            size_t valueLength = 0;
            const char* key = lua_tolstring(vm, -2, &keyLength);
            const char* value = lua_tolstring(vm, -1, &valueLength);
            if (key && value)
            {
                std::string keyText(key, keyLength);
                if (_stricmp(keyText.c_str(), "Content-Type") == 0)
                    hasContentType = true;
                out += keyText;
                out += ": ";
                out.append(value, valueLength);
                out += "\r\n";
            }
        }
        lua_pop(vm, 1);
    }
}

void VexoraPushHeaderTable(lua_State* vm, const std::string& rawHeaders)
{
    lua_newtable(vm);
    size_t start = 0;
    while (start < rawHeaders.size())
    {
        size_t end = rawHeaders.find("\r\n", start);
        if (end == std::string::npos)
            end = rawHeaders.size();
        std::string line = rawHeaders.substr(start, end - start);
        start = end + 2;
        if (line.empty() || line.rfind("HTTP/", 0) == 0)
            continue;
        const size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        std::string name = line.substr(0, colon);
        std::string value = line.substr(colon + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
            value.erase(value.begin());
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
            value.pop_back();
        lua_pushlstring(vm, name.data(), name.size());
        lua_pushlstring(vm, value.data(), value.size());
        lua_rawset(vm, -3);
        std::string lowered = name;
        for (auto& c : lowered)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lowered != name)
        {
            lua_pushlstring(vm, lowered.data(), lowered.size());
            lua_pushlstring(vm, value.data(), value.size());
            lua_rawset(vm, -3);
        }
    }
}

void VexoraPushHttpResponseTable(lua_State* vm, const VexoraHttpResponse& response)
{
    lua_newtable(vm);
    lua_pushboolean(vm, response.status >= 200 && response.status < 300);
    lua_setfield(vm, -2, "Success");
    lua_pushinteger(vm, static_cast<int>(response.status));
    lua_setfield(vm, -2, "StatusCode");
    lua_pushlstring(vm, response.statusText.data(), response.statusText.size());
    lua_setfield(vm, -2, "StatusMessage");
    VexoraPushHeaderTable(vm, response.rawHeaders);
    lua_setfield(vm, -2, "Headers");
    lua_pushlstring(vm, response.body.data(), response.body.size());
    lua_setfield(vm, -2, "Body");
}

int RobloxHttpGetAt(lua_State* vm, int urlIndex, int optionIndex)
{
    size_t urlLength = 0;
    const char* urlText = luaL_checklstring(vm, urlIndex, &urlLength);
    std::string headers;
    bool hasContentType = false;
    if (lua_istable(vm, optionIndex))
        VexoraAppendLuaHeaders(vm, optionIndex, headers, hasContentType);
    else if (lua_isboolean(vm, optionIndex) && lua_toboolean(vm, optionIndex))
        headers += "Cache-Control: no-cache\r\nPragma: no-cache\r\n";
    VexoraHttpResponse response;
    if (!VexoraPerformHttp("GET", std::string(urlText, urlLength), std::string(), std::string(), headers, response))
    {
        lua_pushlstring(vm, response.error.data(), response.error.size());
        lua_error(vm);
        return 0;
    }
    lua_pushlstring(vm, response.body.data(), response.body.size());
    return 1;
}

int RobloxHttpGet(lua_State* vm) { return RobloxHttpGetAt(vm, 2, 3); }
int RobloxHttpGetAsync(lua_State* vm) { return RobloxHttpGetAt(vm, 2, 3); }
int RobloxGlobalHttpGet(lua_State* vm) { return RobloxHttpGetAt(vm, 1, 2); }

int RobloxHttpPostAt(lua_State* vm, int urlIndex, int bodyIndex, int typeIndex, int headersIndex)
{
    size_t urlLength = 0;
    const char* urlText = luaL_checklstring(vm, urlIndex, &urlLength);
    size_t bodyLength = 0;
    const char* bodyText = luaL_optlstring(vm, bodyIndex, "", &bodyLength);
    std::string contentType;
    int headersAt = headersIndex;
    if (lua_type(vm, typeIndex) == LUA_TSTRING)
    {
        size_t typeLength = 0;
        const char* typeText = lua_tolstring(vm, typeIndex, &typeLength);
        contentType.assign(typeText, typeLength);
    }
    else if (lua_istable(vm, typeIndex))
        headersAt = typeIndex;
    std::string headers;
    bool hasContentType = false;
    if (lua_istable(vm, headersAt))
        VexoraAppendLuaHeaders(vm, headersAt, headers, hasContentType);
    if (contentType.empty() && !hasContentType)
        contentType = "text/plain";
    VexoraHttpResponse response;
    if (!VexoraPerformHttp("POST", std::string(urlText, urlLength), std::string(bodyText, bodyLength),
            contentType, headers, response))
    {
        lua_pushlstring(vm, response.error.data(), response.error.size());
        lua_error(vm);
        return 0;
    }
    lua_pushlstring(vm, response.body.data(), response.body.size());
    return 1;
}

int RobloxHttpPost(lua_State* vm) { return RobloxHttpPostAt(vm, 2, 3, 4, 5); }
int RobloxGlobalHttpPost(lua_State* vm) { return RobloxHttpPostAt(vm, 1, 2, 3, 4); }

int RobloxRequestAt(lua_State* vm, int index)
{
    if (lua_type(vm, index) == LUA_TSTRING)
    {
        size_t urlLength = 0;
        const char* urlText = lua_tolstring(vm, index, &urlLength);
        VexoraHttpResponse response;
        if (!VexoraPerformHttp("GET", std::string(urlText, urlLength), std::string(), std::string(), std::string(), response))
        {
            lua_pushlstring(vm, response.error.data(), response.error.size());
            lua_error(vm);
            return 0;
        }
        VexoraPushHttpResponseTable(vm, response);
        return 1;
    }
    if (!lua_istable(vm, index))
    {
        luaL_error(vm, "request expects a table");
        return 0;
    }

    lua_getfield(vm, index, "Url");
    if (!lua_isstring(vm, -1))
    {
        lua_pop(vm, 1);
        luaL_error(vm, "request: Url must be a string");
        return 0;
    }
    size_t urlLength = 0;
    const char* urlText = lua_tolstring(vm, -1, &urlLength);
    const std::string url(urlText, urlLength);
    lua_pop(vm, 1);

    std::string method = "GET";
    lua_getfield(vm, index, "Method");
    if (lua_isstring(vm, -1))
    {
        size_t length = 0;
        const char* text = lua_tolstring(vm, -1, &length);
        method.assign(text, length);
        for (auto& c : method)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    lua_pop(vm, 1);

    std::string body;
    lua_getfield(vm, index, "Body");
    if (lua_isstring(vm, -1))
    {
        size_t length = 0;
        const char* text = lua_tolstring(vm, -1, &length);
        body.assign(text, length);
    }
    lua_pop(vm, 1);

    std::string headers;
    bool hasContentType = false;
    lua_getfield(vm, index, "Headers");
    if (lua_istable(vm, -1))
        VexoraAppendLuaHeaders(vm, lua_gettop(vm), headers, hasContentType);
    lua_pop(vm, 1);

    std::string contentType;
    lua_getfield(vm, index, "ContentType");
    if (lua_isstring(vm, -1))
    {
        size_t length = 0;
        const char* text = lua_tolstring(vm, -1, &length);
        contentType.assign(text, length);
    }
    lua_pop(vm, 1);
    if (contentType.empty() && !hasContentType && !body.empty())
        contentType = "text/plain";

    VexoraHttpResponse response;
    if (!VexoraPerformHttp(method, url, body, contentType, headers, response))
    {
        lua_pushlstring(vm, response.error.data(), response.error.size());
        lua_error(vm);
        return 0;
    }
    VexoraPushHttpResponseTable(vm, response);
    return 1;
}

int RobloxRequest(lua_State* vm) { return RobloxRequestAt(vm, 1); }
int RobloxHttpRequestMethod(lua_State* vm) { return RobloxRequestAt(vm, 2); }

int RobloxInstanceHttpIndex(lua_State* vm)
{
    if (lua_type(vm, 2) == LUA_TSTRING)
    {
        size_t keyLength = 0;
        const char* key = lua_tolstring(vm, 2, &keyLength);
        if (key)
        {
            if (keyLength == 7 && std::memcmp(key, "HttpGet", 7) == 0)
                { lua_pushcfunction(vm, RobloxHttpGet, "HttpGet"); return 1; }
            if (keyLength == 12 && std::memcmp(key, "HttpGetAsync", 12) == 0)
                { lua_pushcfunction(vm, RobloxHttpGetAsync, "HttpGetAsync"); return 1; }
            if (keyLength == 8 && std::memcmp(key, "HttpPost", 8) == 0)
                { lua_pushcfunction(vm, RobloxHttpPost, "HttpPost"); return 1; }
            if (keyLength == 13 && std::memcmp(key, "HttpPostAsync", 13) == 0)
                { lua_pushcfunction(vm, RobloxHttpPost, "HttpPostAsync"); return 1; }
            if (keyLength == 11 && std::memcmp(key, "HttpRequest", 11) == 0)
                { lua_pushcfunction(vm, RobloxHttpRequestMethod, "HttpRequest"); return 1; }
        }
    }
    const int originalType = lua_type(vm, lua_upvalueindex(1));
    if (originalType == LUA_TFUNCTION)
    {
        lua_pushvalue(vm, lua_upvalueindex(1));
        lua_pushvalue(vm, 1);
        lua_pushvalue(vm, 2);
        lua_call(vm, 2, 1);
        return 1;
    }
    if (originalType == LUA_TTABLE)
    {
        lua_pushvalue(vm, lua_upvalueindex(1));
        lua_pushvalue(vm, 2);
        lua_gettable(vm, -2);
        return 1;
    }
    lua_pushnil(vm);
    return 1;
}

int RobloxInstanceHttpNamecall(lua_State* vm)
{
    const char* method = lua_namecallatom(vm, nullptr);
    if (method)
    {
        if (std::strcmp(method, "HttpGet") == 0 || std::strcmp(method, "HttpGetAsync") == 0)
            return RobloxHttpGetAt(vm, 2, 3);
        if (std::strcmp(method, "HttpPost") == 0 || std::strcmp(method, "HttpPostAsync") == 0)
            return RobloxHttpPostAt(vm, 2, 3, 4, 5);
        if (std::strcmp(method, "HttpRequest") == 0)
            return RobloxRequestAt(vm, 2);
    }
    const int nargs = lua_gettop(vm);
    lua_pushvalue(vm, lua_upvalueindex(1));
    for (int i = 1; i <= nargs; ++i)
        lua_pushvalue(vm, i);
    lua_call(vm, nargs, LUA_MULTRET);
    return lua_gettop(vm) - nargs;
}

void InstallRobloxHttpMethods(lua_State* vm)
{
    const int top = lua_gettop(vm);
    lua_getglobal(vm, "game");
    if (!lua_isuserdata(vm, -1) && !lua_istable(vm, -1))
    {
        VTRACE("http: game missing");
        lua_settop(vm, top);
        return;
    }
    if (!lua_getmetatable(vm, -1))
    {
        VTRACE("http: game metatable missing");
        lua_settop(vm, top);
        return;
    }
    const int metatableIndex = lua_gettop(vm);
    lua_pushliteral(vm, "__vexoraHttp");
    lua_rawget(vm, metatableIndex);
    const bool alreadyPatched = lua_toboolean(vm, -1) != 0;
    lua_pop(vm, 1);
    if (!alreadyPatched)
    {
        const int originalReadonly = lua_getreadonly(vm, metatableIndex);
        lua_setreadonly(vm, metatableIndex, 0);
        lua_pushliteral(vm, "__index");
        lua_rawget(vm, metatableIndex);
        if (lua_istable(vm, -1))
        {
            const int indexTable = lua_gettop(vm);
            const int indexReadonly = lua_getreadonly(vm, indexTable);
            lua_setreadonly(vm, indexTable, 0);
            struct Method { const char* name; lua_CFunction function; };
            static const Method methods[] = {
                {"HttpGet", RobloxHttpGet}, {"HttpGetAsync", RobloxHttpGetAsync},
                {"HttpPost", RobloxHttpPost}, {"HttpPostAsync", RobloxHttpPost},
                {"HttpRequest", RobloxHttpRequestMethod},
            };
            for (const auto& entry : methods)
            {
                lua_pushstring(vm, entry.name);
                lua_pushcfunction(vm, entry.function, entry.name);
                lua_rawset(vm, indexTable);
            }
            if (indexReadonly) lua_setreadonly(vm, indexTable, 1);
        }
        else if (lua_isfunction(vm, -1))
        {
            lua_pushvalue(vm, -1);
            lua_pushcclosure(vm, RobloxInstanceHttpIndex, "vexora_http_index", 1);
            lua_pushliteral(vm, "__index");
            lua_insert(vm, -2);
            lua_rawset(vm, metatableIndex);
        }
        lua_pop(vm, 1);

        lua_pushliteral(vm, "__namecall");
        lua_rawget(vm, metatableIndex);
        if (lua_isfunction(vm, -1))
        {
            lua_pushvalue(vm, -1);
            lua_pushcclosure(vm, RobloxInstanceHttpNamecall, "vexora_http_namecall", 1);
            lua_pushliteral(vm, "__namecall");
            lua_insert(vm, -2);
            lua_rawset(vm, metatableIndex);
        }
        lua_pop(vm, 1);

        lua_pushliteral(vm, "__vexoraHttp");
        lua_pushboolean(vm, 1);
        lua_rawset(vm, metatableIndex);
        if (originalReadonly) lua_setreadonly(vm, metatableIndex, 1);
        VTRACE("http: installed");
    }
    lua_settop(vm, top);
}

// ---------- Executor task scheduler ----------
// Roblox scripts run on the Heartbeat thread, which cannot yield into Roblox's
// own scheduler. Keep task.spawn/delay/wait cooperative inside our VM: the
// root script pumps due coroutines from task.wait while spawned threads yield
// with lua_yield and are resumed by the same pump.
struct VexoraTask
{
    int ref = -1;
    lua_State* thread = nullptr;
    double wake = 0.0;
    bool started = false;
    bool cancelled = false;
    bool dead = false;
    int nargs = 0;
};

struct VexoraScheduler
{
    bool active = false;
    lua_State* root = nullptr;
    lua_State* main = nullptr;
    Clock::time_point start{};
    std::vector<VexoraTask> tasks;
    std::unordered_map<lua_State*, double> waits;
    bool pumping = false;
};

VexoraScheduler g_sched;

double SchedNow()
{
    return std::chrono::duration<double>(Clock::now() - g_sched.start).count();
}

void CleanupRobloxScheduler()
{
    if (g_sched.main)
    {
        for (auto& task : g_sched.tasks)
            if (task.ref > 0)
                lua_unref(g_sched.main, task.ref);
    }
    g_sched = VexoraScheduler{};
}

void ResetRobloxScheduler(lua_State* root)
{
    CleanupRobloxScheduler();
    g_sched.active = true;
    g_sched.root = root;
    g_sched.main = g_robloxExec.mainState ? g_robloxExec.mainState : root;
    g_sched.start = Clock::now();
}

void ResumeVexoraTask(size_t index, double resumeValue = 0.0)
{
    if (index >= g_sched.tasks.size())
        return;
    // Never hold a VexoraTask reference across lua_resume: the resumed
    // coroutine may call task.spawn/task.delay, which push_back into
    // g_sched.tasks and reallocate the vector (dangling reference -> heap
    // corruption / SEH memory exception).
    lua_State* co = g_sched.tasks[index].thread;
    if (g_sched.tasks[index].dead || g_sched.tasks[index].cancelled || !co)
        return;
    const bool wasStarted = g_sched.tasks[index].started;
    if (wasStarted)
        lua_pushnumber(co, resumeValue);
    const int nargs = wasStarted ? 1 : g_sched.tasks[index].nargs;
    g_sched.tasks[index].started = true;
    g_sched.tasks[index].nargs = 0;
    VTRACE("task: resume enter");
    int status = lua_resume(co, g_sched.root ? g_sched.root : g_sched.main, nargs);
    VTRACE(status == 0 ? "task: resume done 0" : status == LUA_YIELD ? "task: resume yielded" : "task: resume error");
    if (index >= g_sched.tasks.size())
        return;
    VexoraTask& task = g_sched.tasks[index];
    if (status == 0)
    {
        task.dead = true;
    }
    else if (status == LUA_YIELD)
    {
        auto it = g_sched.waits.find(co);
        double delay = it == g_sched.waits.end() ? 0.0 : it->second;
        if (it != g_sched.waits.end())
            g_sched.waits.erase(it);
        task.wake = SchedNow() + delay;
    }
    else
    {
        const char* message = lua_tostring(co, -1);
        std::string line = message ? message : "task error";
        AppendRobloxLog(2, line);
        task.dead = true;
    }
}

void PumpVexoraTasks()
{
    if (g_sched.pumping)
        return;
    g_sched.pumping = true;
    const double now = SchedNow();
    for (size_t index = 0; index < g_sched.tasks.size(); ++index)
    {
        if (index >= g_sched.tasks.size())
            break;
        if (g_sched.tasks[index].dead || g_sched.tasks[index].cancelled || g_sched.tasks[index].wake > now)
            continue;
        ResumeVexoraTask(index, 0.0);
    }
    g_sched.pumping = false;
}

int VexoraTaskWait(lua_State* L)
{
    double seconds = luaL_optnumber(L, 1, 1.0 / 60.0);
    if (!(seconds >= 0.0)) seconds = 0.0;
    if (seconds > 3600.0) seconds = 3600.0;
    if (g_sched.active && L != g_sched.root)
    {
        g_sched.waits[L] = seconds;
        return lua_yield(L, 0);
    }
    const double start = SchedNow();
    const double target = start + seconds;
    VTRACE("taskwait: root enter");
    do
    {
        PumpVexoraTasks();
        if (SchedNow() >= target)
            break;
        if (g_robloxExec.deadline.time_since_epoch().count() &&
            Clock::now() >= g_robloxExec.deadline)
            luaL_error(L, "Script time limit exceeded");
        Sleep(1);
    } while (true);
    VTRACE("taskwait: root return");
    lua_pushnumber(L, SchedNow() - start);
    return 1;
}

int CreateVexoraTask(lua_State* L, int nargs, double delay, bool defer)
{
    VTRACE("task: create enter");
    lua_State* co = lua_newthread(L);
    VTRACE("task: newthread done");
    if (!co)
        return -1;
    if (co->userdata && L->userdata)
    {
        co->userdata->Identity = L->userdata->Identity;
        co->userdata->Capabilities = L->userdata->Capabilities;
    }
    const int ref = lua_ref(L, -1);
    lua_pop(L, 1);
    lua_xmove(L, co, nargs);
    VTRACE("task: moved args");
    VexoraTask task;
    task.ref = ref;
    task.thread = co;
    task.nargs = nargs > 0 ? nargs - 1 : 0;
    task.started = false;
    task.wake = SchedNow() + (delay > 0.0 ? delay : 0.0);
    if (defer)
        task.wake = SchedNow();
    g_sched.tasks.push_back(task);
    return static_cast<int>(g_sched.tasks.size()) - 1;
}

void PushTaskThread(lua_State* L, int index)
{
    if (index >= 0 && static_cast<size_t>(index) < g_sched.tasks.size())
    {
        VexoraTask& task = g_sched.tasks[index];
        if (task.ref > 0)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, task.ref);
            return;
        }
    }
    lua_pushnil(L);
}

int VexoraTaskSpawn(lua_State* L)
{
    int nargs = lua_gettop(L);
    if (nargs < 1 || !(lua_isfunction(L, 1) || lua_isthread(L, 1)))
    {
        lua_pushnil(L);
        return 1;
    }
    int index = CreateVexoraTask(L, nargs, 0.0, false);
    if (index < 0) { lua_pushnil(L); return 1; }
    ResumeVexoraTask(static_cast<size_t>(index), 0.0);
    PushTaskThread(L, index);
    return 1;
}

int VexoraTaskDelay(lua_State* L)
{
    const int total = lua_gettop(L);
    double delay = luaL_optnumber(L, 1, 0.0);
    if (!(delay >= 0.0)) delay = 0.0;
    const int nargs = total - 1;
    if (nargs < 1 || !(lua_isfunction(L, 2) || lua_isthread(L, 2)))
    {
        lua_pushnil(L);
        return 1;
    }
    for (int i = 2; i <= total; ++i)
        lua_pushvalue(L, i);
    int index = CreateVexoraTask(L, nargs, delay, false);
    for (int i = 0; i < nargs; ++i) lua_pop(L, 1);
    PushTaskThread(L, index);
    return 1;
}

int VexoraTaskDefer(lua_State* L)
{
    int nargs = lua_gettop(L);
    if (nargs < 1 || !(lua_isfunction(L, 1) || lua_isthread(L, 1)))
    {
        lua_pushnil(L);
        return 1;
    }
    int index = CreateVexoraTask(L, nargs, 0.0, true);
    PushTaskThread(L, index);
    return 1;
}

int VexoraTaskCancel(lua_State* L)
{
    if (!lua_isthread(L, 1))
    {
        lua_pushboolean(L, false);
        return 1;
    }
    lua_State* target = lua_tothread(L, 1);
    for (auto& task : g_sched.tasks)
    {
        if (task.thread == target && !task.dead && !task.cancelled)
        {
            task.cancelled = true;
            lua_pushboolean(L, true);
            return 1;
        }
    }
    lua_pushboolean(L, false);
    return 1;
}

int VexoraExecutorVersion(lua_State* L)
{
    char version[32]{};
    std::snprintf(version, sizeof(version), "%d.%d.%d",
        VEXORA_RUNTIME_VERSION_MAJOR, VEXORA_RUNTIME_VERSION_MINOR, VEXORA_RUNTIME_VERSION_PATCH);
    lua_pushstring(L, version);
    return 1;
}

Clock::time_point g_wallTimeBase{};
bool g_wallTimeBaseReady = false;

double WallSeconds()
{
    if (!g_wallTimeBaseReady)
    {
        g_wallTimeBase = Clock::now();
        g_wallTimeBaseReady = true;
    }
    return std::chrono::duration<double>(Clock::now() - g_wallTimeBase).count();
}

int VexoraOsClock(lua_State* L)
{
    lua_pushnumber(L, WallSeconds());
    return 1;
}

void RobloxInterrupt(lua_State* vm, int gc)
{
    if (gc < 0 && Clock::now() >= g_robloxExec.deadline)
        luaL_error(vm, "Script time limit exceeded");
}

std::string CompileRobloxSource(const std::string& source)
{
    static const char* mutableGlobals[] = {"Game", "Workspace", "game", "plugin", "script",
        "shared", "workspace", "_G", "_ENV", nullptr};
    Luau::CompileOptions options;
    options.debugLevel = source.size() >= 65536 ? 1 : 2;
    options.optimizationLevel = 1;
    options.mutableGlobals = mutableGlobals;
    options.vectorLib = "Vector3";
    options.vectorCtor = "new";
    options.vectorType = "Vector3";
    VTRACE("compile: enter");
    // Vexora executes the chunk in its own statically linked Luau VM, so use
    // standard opcode numbering; Roblox's wire encoding only applies when the
    // client's own Luau_Execute/VM consumes the bytecode.
    std::string result = Luau::compile(source, options);
    VTRACE("compile: returned");
    return result;
}

int RobloxLoadString(lua_State* vm)
{
    size_t length = 0;
    const char* source = luaL_checklstring(vm, 1, &length);
    {
        size_t nameLength = 0;
        const char* chunkName = luaL_optlstring(vm, 2, "=loadstring", &nameLength);
        char line[256];
        std::snprintf(line, sizeof(line), "loadstring: name=%.120s len=%zu", chunkName ? chunkName : "", length);
        VexoraCrashTrace(line);
    }
    const char* loadChunkName = nullptr;
    {
        size_t ignored = 0;
        loadChunkName = luaL_optlstring(vm, 2, "=loadstring", &ignored);
    }
    std::string bytecode = CompileRobloxSource(std::string(source, length));
    if (bytecode.empty() || static_cast<unsigned char>(bytecode[0]) == 0)
    {
        const std::string message = bytecode.size() > 1 ? bytecode.substr(1) : "Compilation failed";
        lua_pushnil(vm);
        lua_pushlstring(vm, message.data(), message.size());
        return 2;
    }
    if (luau_load(vm, loadChunkName ? loadChunkName : "=loadstring", bytecode.data(), bytecode.size(), 0) != 0)
    {
        lua_pushnil(vm);
        lua_insert(vm, -2);
        return 2;
    }
    const TValue* object = luaA_toobject(vm, -1);
    if (object && ttisfunction(object))
        SetProtoCapabilities(clvalue(object)->l.p);
    return 1;
}

// ---------- Filesystem / clipboard / encoding executor APIs ----------
std::wstring Utf8ToWide(const char* text, int length = -1)
{
    if (!text) return L"";
    if (length < 0) length = static_cast<int>(std::strlen(text));
    if (!length) return L"";
    int count = MultiByteToWideChar(CP_UTF8, 0, text, length, nullptr, 0);
    if (count <= 0) return L"";
    std::wstring out(static_cast<size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, length, &out[0], count);
    return out;
}

std::string WideToUtf8(const std::wstring& text)
{
    if (text.empty()) return {};
    int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string out(static_cast<size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &out[0], count, nullptr, nullptr);
    return out;
}

void EnsureDirectoryW(const std::wstring& path)
{
    if (path.empty()) return;
    std::wstring current;
    for (size_t i = 0; i < path.size(); ++i)
    {
        wchar_t ch = path[i];
        current.push_back(ch);
        if ((ch == L'\\' || ch == L'/') && current.size() > 3)
            CreateDirectoryW(current.c_str(), nullptr);
    }
    CreateDirectoryW(current.c_str(), nullptr);
}

std::wstring WorkspaceRootW()
{
    static std::wstring root;
    if (!root.empty()) return root;
    wchar_t buffer[MAX_PATH]{};
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (!length || length >= MAX_PATH)
        length = GetEnvironmentVariableW(L"TEMP", buffer, MAX_PATH);
    std::wstring base = length && length < MAX_PATH ? std::wstring(buffer, length) : L".";
    root = base + L"\\Vexora\\ExecutorWorkspace";
    EnsureDirectoryW(root);
    return root;
}

std::wstring ResolveWorkspacePath(const char* raw)
{
    std::wstring path = Utf8ToWide(raw);
    if (path.empty()) return WorkspaceRootW();
    for (auto& ch : path)
        if (ch == L'/') ch = L'\\';
    if (path.size() >= 2 && path[1] == L':')
        return path;
    while (!path.empty() && path.front() == L'\\')
        path.erase(path.begin());
    return WorkspaceRootW() + L"\\" + path;
}

bool FileExistsW(const std::wstring& path)
{
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool FolderExistsW(const std::wstring& path)
{
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

void EnsureParentW(const std::wstring& path)
{
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 2)
        EnsureDirectoryW(path.substr(0, slash));
}

bool ReadFileString(const std::wstring& path, std::string& out)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) { CloseHandle(file); return false; }
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD total = 0;
    while (total < out.size())
    {
        DWORD chunk = 0;
        if (!ReadFile(file, &out[total], static_cast<DWORD>(out.size() - total), &chunk, nullptr) || !chunk)
            break;
        total += chunk;
    }
    out.resize(total);
    CloseHandle(file);
    return true;
}

bool WriteFileString(const std::wstring& path, const char* data, size_t size, bool append)
{
    EnsureParentW(path);
    HANDLE file = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, append ? OPEN_ALWAYS : CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = size == 0 || (WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) && written == size);
    CloseHandle(file);
    return ok;
}

void DeleteTreeW(const std::wstring& path)
{
    if (!FolderExistsW(path)) { DeleteFileW(path.c_str()); return; }
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
            std::wstring child = path + L"\\" + data.cFileName;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteTreeW(child);
            else DeleteFileW(child.c_str());
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    RemoveDirectoryW(path.c_str());
}

int VexoraMakeFolder(lua_State* L)
{
    EnsureDirectoryW(ResolveWorkspacePath(luaL_checkstring(L, 1)));
    return 0;
}

int VexoraIsFolder(lua_State* L)
{
    lua_pushboolean(L, FolderExistsW(ResolveWorkspacePath(luaL_checkstring(L, 1))) ? 1 : 0);
    return 1;
}

int VexoraIsFile(lua_State* L)
{
    lua_pushboolean(L, FileExistsW(ResolveWorkspacePath(luaL_checkstring(L, 1))) ? 1 : 0);
    return 1;
}

int VexoraWriteFile(lua_State* L)
{
    const char* path = luaL_checkstring(L, 1);
    size_t length = 0;
    const char* data = luaL_checklstring(L, 2, &length);
    if (!WriteFileString(ResolveWorkspacePath(path), data, length, false))
        luaL_error(L, "writefile failed");
    return 0;
}

int VexoraAppendFile(lua_State* L)
{
    const char* path = luaL_checkstring(L, 1);
    size_t length = 0;
    const char* data = luaL_checklstring(L, 2, &length);
    if (!WriteFileString(ResolveWorkspacePath(path), data, length, true))
        luaL_error(L, "appendfile failed");
    return 0;
}

int VexoraReadFile(lua_State* L)
{
    std::string out;
    if (!ReadFileString(ResolveWorkspacePath(luaL_checkstring(L, 1)), out))
        luaL_error(L, "readfile failed: file does not exist");
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

int VexoraDeleteFile(lua_State* L)
{
    if (!DeleteFileW(ResolveWorkspacePath(luaL_checkstring(L, 1)).c_str()))
        luaL_error(L, "delfile failed");
    return 0;
}

int VexoraDeleteFolder(lua_State* L)
{
    DeleteTreeW(ResolveWorkspacePath(luaL_checkstring(L, 1)));
    return 0;
}

int VexoraListFiles(lua_State* L)
{
    std::wstring directory = ResolveWorkspacePath(luaL_checkstring(L, 1));
    lua_newtable(L);
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((directory + L"\\*").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE)
    {
        int index = 1;
        do
        {
            if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
            std::wstring full = directory + L"\\" + data.cFileName;
            for (auto& ch : full)
                if (ch == L'\\') ch = L'/';
            std::string utf8 = WideToUtf8(full);
            lua_pushlstring(L, utf8.data(), utf8.size());
            lua_rawseti(L, -2, index++);
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    return 1;
}

int VexoraLoadFile(lua_State* L)
{
    std::string source;
    if (!ReadFileString(ResolveWorkspacePath(luaL_checkstring(L, 1)), source))
    {
        lua_pushnil(L); lua_pushliteral(L, "file does not exist"); return 2;
    }
    std::string bytecode = CompileRobloxSource(source);
    if (bytecode.empty() || static_cast<unsigned char>(bytecode[0]) == 0)
    {
        lua_pushnil(L);
        std::string message = bytecode.size() > 1 ? bytecode.substr(1) : "Compilation failed";
        lua_pushlstring(L, message.data(), message.size());
        return 2;
    }
    if (luau_load(L, "=loadfile", bytecode.data(), bytecode.size(), 0) != 0)
    {
        lua_pushnil(L); lua_insert(L, -2); return 2;
    }
    const TValue* object = luaA_toobject(L, -1);
    if (object && ttisfunction(object)) SetProtoCapabilities(clvalue(object)->l.p);
    return 1;
}

int VexoraDoFile(lua_State* L)
{
    std::string source;
    if (!ReadFileString(ResolveWorkspacePath(luaL_checkstring(L, 1)), source))
        luaL_error(L, "dofile failed: file does not exist");
    std::string bytecode = CompileRobloxSource(source);
    if (bytecode.empty() || static_cast<unsigned char>(bytecode[0]) == 0)
        luaL_error(L, "dofile failed: %s", bytecode.size() > 1 ? bytecode.substr(1).c_str() : "Compilation failed");
    if (luau_load(L, "=dofile", bytecode.data(), bytecode.size(), 0) != 0)
        luaL_error(L, "dofile failed");
    const TValue* object = luaA_toobject(L, -1);
    if (object && ttisfunction(object)) SetProtoCapabilities(clvalue(object)->l.p);
    const int base = lua_gettop(L) - 1;
    lua_call(L, 0, LUA_MULTRET);
    return lua_gettop(L) - base;
}

int VexoraSetClipboard(lua_State* L)
{
    size_t length = 0;
    const char* text = luaL_checklstring(L, 1, &length);
    std::wstring wide = Utf8ToWide(text, static_cast<int>(length));
    if (!OpenClipboard(nullptr)) return 0;
    EmptyClipboard();
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (handle)
    {
        void* memory = GlobalLock(handle);
        if (memory)
        {
            std::memcpy(memory, wide.c_str(), bytes);
            GlobalUnlock(handle);
            SetClipboardData(CF_UNICODETEXT, handle);
        }
        else GlobalFree(handle);
    }
    CloseClipboard();
    return 0;
}

int VexoraGetClipboard(lua_State* L)
{
    std::wstring wide;
    if (OpenClipboard(nullptr))
    {
        HANDLE data = GetClipboardData(CF_UNICODETEXT);
        if (data)
        {
            const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(data));
            if (text) { wide = text; GlobalUnlock(data); }
        }
        CloseClipboard();
    }
    std::string utf8 = WideToUtf8(wide);
    lua_pushlstring(L, utf8.data(), utf8.size());
    return 1;
}

int VexoraGetCustomAsset(lua_State* L)
{
    std::wstring full = ResolveWorkspacePath(luaL_checkstring(L, 1));
    std::string utf8 = WideToUtf8(full);
    for (auto& ch : utf8) if (ch == '\\') ch = '/';
    std::string asset = "rbxasset://" + utf8;
    lua_pushlstring(L, asset.data(), asset.size());
    return 1;
}

std::string Base64Encode(const std::string& input)
{
    static const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    for (size_t i = 0; i < input.size(); i += 3)
    {
        unsigned value = static_cast<unsigned char>(input[i]) << 16;
        if (i + 1 < input.size()) value |= static_cast<unsigned char>(input[i + 1]) << 8;
        if (i + 2 < input.size()) value |= static_cast<unsigned char>(input[i + 2]);
        out.push_back(alphabet[(value >> 18) & 63]);
        out.push_back(alphabet[(value >> 12) & 63]);
        out.push_back(i + 1 < input.size() ? alphabet[(value >> 6) & 63] : '=');
        out.push_back(i + 2 < input.size() ? alphabet[value & 63] : '=');
    }
    return out;
}

bool Base64Decode(const std::string& input, std::string& out)
{
    static const int8_t table[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63, 52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14, 15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40, 41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    int accum = 0, bits = 0;
    out.clear();
    for (unsigned char ch : input)
    {
        if (ch == '=') break;
        if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') continue;
        int value = table[ch];
        if (value < 0) return false;
        accum = (accum << 6) | value;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out.push_back(static_cast<char>((accum >> bits) & 0xFF));
        }
    }
    return true;
}

int VexoraBase64Encode(lua_State* L)
{
    size_t length = 0;
    const char* data = luaL_checklstring(L, 1, &length);
    std::string out = Base64Encode(std::string(data, length));
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

int VexoraBase64Decode(lua_State* L)
{
    size_t length = 0;
    const char* data = luaL_checklstring(L, 1, &length);
    std::string out;
    if (!Base64Decode(std::string(data, length), out))
    {
        lua_pushnil(L); lua_pushliteral(L, "invalid base64"); return 2;
    }
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

// ---------- lz4 raw block ----------
static std::string VxLz4CompressData(const std::string& in)
{
    const int n = static_cast<int>(in.size());
    if (n <= 0) return std::string();
    std::string out;
    out.reserve(in.size() / 2 + 32);
    int table[4096];
    for (int& v : table) v = -1;
    auto appendLen = [&out](int len)
    {
        while (len >= 255) { out.push_back(static_cast<char>(255)); len -= 255; }
        out.push_back(static_cast<char>(len));
    };
    auto emit = [&](int anchor, int litLen, int offset, int matchLen, bool hasMatch)
    {
        int tokenLit = litLen < 15 ? litLen : 15;
        int tokenMatch = hasMatch ? (matchLen - 4 < 15 ? matchLen - 4 : 15) : 0;
        out.push_back(static_cast<char>((tokenLit << 4) | tokenMatch));
        if (litLen >= 15) appendLen(litLen - 15);
        out.append(in, anchor, litLen);
        if (hasMatch)
        {
            out.push_back(static_cast<char>(offset & 0xFF));
            out.push_back(static_cast<char>((offset >> 8) & 0xFF));
            if (matchLen - 4 >= 15) appendLen(matchLen - 4 - 15);
        }
    };
    int anchor = 0;
    int i = 0;
    while (i + 4 <= n - 12)
    {
        uint32_t seq = 0;
        std::memcpy(&seq, in.data() + i, 4);
        int h = static_cast<int>(((seq * 2654435761u) >> 20) & 4095u);
        int ref = table[h];
        table[h] = i;
        if (ref >= 0 && i - ref > 0 && i - ref <= 65535 && std::memcmp(in.data() + ref, in.data() + i, 4) == 0)
        {
            int len = 4;
            while (i + len < n && ref + len < i && in[ref + len] == in[i + len])
                ++len;
            emit(anchor, i - anchor, i - ref, len, true);
            i += len;
            anchor = i;
        }
        else
            ++i;
    }
    emit(anchor, n - anchor, 0, 0, false);
    return out;
}

static bool VxLz4DecompressData(const std::string& in, std::string& out)
{
    out.clear();
    size_t ip = 0;
    const size_t n = in.size();
    while (ip < n)
    {
        unsigned token = static_cast<unsigned char>(in[ip++]);
        size_t litLen = token >> 4;
        if (litLen == 15)
        {
            unsigned b;
            do { if (ip >= n) return false; b = static_cast<unsigned char>(in[ip++]); litLen += b; } while (b == 255);
        }
        if (ip + litLen > n) return false;
        out.append(in, ip, litLen);
        ip += litLen;
        if (ip >= n) break;
        if (ip + 2 > n) return false;
        const int offset = static_cast<unsigned char>(in[ip]) | (static_cast<unsigned char>(in[ip + 1]) << 8);
        ip += 2;
        if (offset <= 0 || static_cast<size_t>(offset) > out.size()) return false;
        size_t matchLen = token & 15;
        if (matchLen == 15)
        {
            unsigned b;
            do { if (ip >= n) return false; b = static_cast<unsigned char>(in[ip++]); matchLen += b; } while (b == 255);
        }
        matchLen += 4;
        for (size_t j = 0; j < matchLen; ++j)
            out.push_back(out[out.size() - static_cast<size_t>(offset)]);
    }
    return true;
}

static int VxLz4Compress(lua_State* L)
{
    size_t len = 0;
    const char* data = luaL_checklstring(L, 1, &len);
    std::string out = VxLz4CompressData(std::string(data, len));
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

static int VxLz4Decompress(lua_State* L)
{
    size_t len = 0;
    const char* data = luaL_checklstring(L, 1, &len);
    (void)luaL_optinteger(L, 2, 0);
    std::string out;
    if (!VxLz4DecompressData(std::string(data, len), out))
        { luaL_error(L, "lz4decompress: invalid LZ4 block"); return 0; }
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

// ---------- BCrypt based crypt.* ----------
struct VexoraBCryptApi
{
    HMODULE module = nullptr;
    decltype(&BCryptOpenAlgorithmProvider) openAlgorithm = nullptr;
    decltype(&BCryptCloseAlgorithmProvider) closeAlgorithm = nullptr;
    decltype(&BCryptGetProperty) getProperty = nullptr;
    decltype(&BCryptCreateHash) createHash = nullptr;
    decltype(&BCryptHashData) hashData = nullptr;
    decltype(&BCryptFinishHash) finishHash = nullptr;
    decltype(&BCryptDestroyHash) destroyHash = nullptr;
    decltype(&BCryptSetProperty) setProperty = nullptr;
    decltype(&BCryptGenerateSymmetricKey) generateKey = nullptr;
    decltype(&BCryptDestroyKey) destroyKey = nullptr;
    decltype(&BCryptEncrypt) encrypt = nullptr;
    decltype(&BCryptDecrypt) decrypt = nullptr;
    decltype(&BCryptGenRandom) genRandom = nullptr;
};

static VexoraBCryptApi& VexoraBCrypt()
{
    static VexoraBCryptApi api{};
    if (!api.module)
    {
        HMODULE module = LoadLibraryW(L"bcrypt.dll");
        if (module)
        {
            api.openAlgorithm = reinterpret_cast<decltype(&BCryptOpenAlgorithmProvider)>(GetProcAddress(module, "BCryptOpenAlgorithmProvider"));
            api.closeAlgorithm = reinterpret_cast<decltype(&BCryptCloseAlgorithmProvider)>(GetProcAddress(module, "BCryptCloseAlgorithmProvider"));
            api.getProperty = reinterpret_cast<decltype(&BCryptGetProperty)>(GetProcAddress(module, "BCryptGetProperty"));
            api.createHash = reinterpret_cast<decltype(&BCryptCreateHash)>(GetProcAddress(module, "BCryptCreateHash"));
            api.hashData = reinterpret_cast<decltype(&BCryptHashData)>(GetProcAddress(module, "BCryptHashData"));
            api.finishHash = reinterpret_cast<decltype(&BCryptFinishHash)>(GetProcAddress(module, "BCryptFinishHash"));
            api.destroyHash = reinterpret_cast<decltype(&BCryptDestroyHash)>(GetProcAddress(module, "BCryptDestroyHash"));
            api.setProperty = reinterpret_cast<decltype(&BCryptSetProperty)>(GetProcAddress(module, "BCryptSetProperty"));
            api.generateKey = reinterpret_cast<decltype(&BCryptGenerateSymmetricKey)>(GetProcAddress(module, "BCryptGenerateSymmetricKey"));
            api.destroyKey = reinterpret_cast<decltype(&BCryptDestroyKey)>(GetProcAddress(module, "BCryptDestroyKey"));
            api.encrypt = reinterpret_cast<decltype(&BCryptEncrypt)>(GetProcAddress(module, "BCryptEncrypt"));
            api.decrypt = reinterpret_cast<decltype(&BCryptDecrypt)>(GetProcAddress(module, "BCryptDecrypt"));
            api.genRandom = reinterpret_cast<decltype(&BCryptGenRandom)>(GetProcAddress(module, "BCryptGenRandom"));
            if (api.openAlgorithm && api.closeAlgorithm && api.getProperty && api.createHash && api.hashData &&
                api.finishHash && api.destroyHash && api.setProperty && api.generateKey && api.destroyKey &&
                api.encrypt && api.decrypt && api.genRandom)
                api.module = module;
            else
                FreeLibrary(module);
        }
    }
    return api;
}

static void VxFallbackRandom(void* data, size_t size)
{
    static unsigned long long state = 0;
    if (!state)
    {
        LARGE_INTEGER pc{};
        QueryPerformanceCounter(&pc);
        state = static_cast<unsigned long long>(pc.QuadPart) ^ GetTickCount64() ^ static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(data));
    }
    unsigned char* out = static_cast<unsigned char*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        out[i] = static_cast<unsigned char>(state & 0xFF);
    }
}

static bool VxRandomBytes(void* data, size_t size)
{
    VexoraBCryptApi& api = VexoraBCrypt();
    if (api.module && size <= 0xFFFFFFFFu)
    {
        if (api.genRandom(nullptr, static_cast<PUCHAR>(data), static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0)
            return true;
    }
    VxFallbackRandom(data, size);
    return true;
}

static std::string VxHex(const std::string& bytes)
{
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char c : bytes)
    {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

static bool VxBcryptHash(const std::string& data, const std::string& algorithm, const std::string* secret, std::string& digest)
{
    VexoraBCryptApi& api = VexoraBCrypt();
    if (!api.module) return false;
    const std::string alg = VexoraLowerCase(algorithm);
    const wchar_t* id = nullptr;
    if (alg == "md5") id = BCRYPT_MD5_ALGORITHM;
    else if (alg == "sha1" || alg == "sha-1") id = BCRYPT_SHA1_ALGORITHM;
    else if (alg == "sha224" || alg == "sha-224") id = L"SHA224";
    else if (alg == "sha256" || alg == "sha-256") id = BCRYPT_SHA256_ALGORITHM;
    else if (alg == "sha384" || alg == "sha-384") id = BCRYPT_SHA384_ALGORITHM;
    else if (alg == "sha512" || alg == "sha-512") id = BCRYPT_SHA512_ALGORITHM;
    else if (alg == "sha3-224" || alg == "sha3_224") id = L"SHA3-224";
    else if (alg == "sha3-256" || alg == "sha3_256") id = L"SHA3-256";
    else if (alg == "sha3-384" || alg == "sha3_384") id = L"SHA3-384";
    else if (alg == "sha3-512" || alg == "sha3_512") id = L"SHA3-512";
    else return false;
    BCRYPT_ALG_HANDLE algHandle = nullptr;
    ULONG flags = secret ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0;
    if (api.openAlgorithm(&algHandle, id, nullptr, flags) < 0 || !algHandle)
        return false;
    DWORD hashLength = 0, objectLength = 0, resultLength = 0;
    api.getProperty(algHandle, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLength), sizeof(hashLength), &resultLength, 0);
    api.getProperty(algHandle, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength), sizeof(objectLength), &resultLength, 0);
    if (!hashLength) { api.closeAlgorithm(algHandle, 0); return false; }
    std::vector<unsigned char> object(objectLength ? objectLength : 1024);
    BCRYPT_HASH_HANDLE hashHandle = nullptr;
    NTSTATUS status = api.createHash(algHandle, &hashHandle, object.data(), static_cast<ULONG>(object.size()),
        secret ? reinterpret_cast<PUCHAR>(const_cast<char*>(secret->data())) : nullptr,
        secret ? static_cast<ULONG>(secret->size()) : 0, 0);
    if (status < 0 || !hashHandle) { api.closeAlgorithm(algHandle, 0); return false; }
    bool ok = api.hashData(hashHandle, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), static_cast<ULONG>(data.size()), 0) >= 0;
    if (ok)
    {
        std::string raw(hashLength, '\0');
        ok = api.finishHash(hashHandle, reinterpret_cast<PUCHAR>(&raw[0]), hashLength, 0) >= 0;
        if (ok) digest = raw;
    }
    api.destroyHash(hashHandle);
    api.closeAlgorithm(algHandle, 0);
    return ok;
}

static bool VxAesCrypt(bool encrypting, const std::string& input, const std::string& key, const std::string& iv, std::string& out)
{
    VexoraBCryptApi& api = VexoraBCrypt();
    if (!api.module || iv.size() != 16) return false;
    BCRYPT_ALG_HANDLE algHandle = nullptr;
    if (api.openAlgorithm(&algHandle, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0 || !algHandle) return false;
    api.setProperty(algHandle, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
        sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
    BCRYPT_KEY_HANDLE keyHandle = nullptr;
    if (api.generateKey(algHandle, &keyHandle, nullptr, 0,
            reinterpret_cast<PUCHAR>(const_cast<char*>(key.data())), static_cast<ULONG>(key.size()), 0) < 0 || !keyHandle)
    {
        api.closeAlgorithm(algHandle, 0);
        return false;
    }
    std::vector<unsigned char> ivCopy(iv.begin(), iv.end());
    std::vector<unsigned char> buffer(input.size() + 32);
    ULONG written = 0;
    NTSTATUS status;
    if (encrypting)
        status = api.encrypt(keyHandle, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())), static_cast<ULONG>(input.size()),
            nullptr, ivCopy.data(), static_cast<ULONG>(ivCopy.size()), buffer.data(), static_cast<ULONG>(buffer.size()), &written, BCRYPT_BLOCK_PADDING);
    else
        status = api.decrypt(keyHandle, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())), static_cast<ULONG>(input.size()),
            nullptr, ivCopy.data(), static_cast<ULONG>(ivCopy.size()), buffer.data(), static_cast<ULONG>(buffer.size()), &written, BCRYPT_BLOCK_PADDING);
    api.destroyKey(keyHandle);
    api.closeAlgorithm(algHandle, 0);
    if (status < 0) return false;
    out.assign(reinterpret_cast<char*>(buffer.data()), written);
    return true;
}

static bool VxDecodeCryptBytes(const char* data, size_t len, std::string& out)
{
    std::string text(data, len);
    if (Base64Decode(text, out) && !out.empty()) return true;
    out.assign(data, len);
    return true;
}

static int VexoraCryptEncrypt(lua_State* L)
{
    size_t plainLen = 0, keyLen = 0;
    const char* plain = luaL_checklstring(L, 1, &plainLen);
    const char* keyText = luaL_checklstring(L, 2, &keyLen);
    std::string key;
    VxDecodeCryptBytes(keyText, keyLen, key);
    std::string iv;
    if (lua_isstring(L, 3))
    {
        size_t ivLen = 0;
        const char* ivText = luaL_checklstring(L, 3, &ivLen);
        VxDecodeCryptBytes(ivText, ivLen, iv);
    }
    else
    {
        iv.resize(16);
        VxRandomBytes(&iv[0], 16);
    }
    std::string cipher;
    if (!VxAesCrypt(true, std::string(plain, plainLen), key, iv, cipher))
        { luaL_error(L, "crypt.encrypt: AES encryption failed"); return 0; }
    std::string cipherB64 = Base64Encode(cipher);
    lua_pushlstring(L, cipherB64.data(), cipherB64.size());
    std::string ivB64 = Base64Encode(iv);
    lua_pushlstring(L, ivB64.data(), ivB64.size());
    return 2;
}

static int VexoraCryptDecrypt(lua_State* L)
{
    size_t dataLen = 0, keyLen = 0, ivLen = 0;
    const char* dataText = luaL_checklstring(L, 1, &dataLen);
    const char* keyText = luaL_checklstring(L, 2, &keyLen);
    const char* ivText = luaL_checklstring(L, 3, &ivLen);
    std::string data, key, iv;
    Base64Decode(std::string(dataText, dataLen), data);
    VxDecodeCryptBytes(keyText, keyLen, key);
    VxDecodeCryptBytes(ivText, ivLen, iv);
    std::string plain;
    if (!VxAesCrypt(false, data, key, iv, plain))
        { luaL_error(L, "crypt.decrypt: AES decryption failed"); return 0; }
    lua_pushlstring(L, plain.data(), plain.size());
    return 1;
}

static int VexoraCryptGenerateKey(lua_State* L)
{
    std::string bytes(32, '\0');
    VxRandomBytes(&bytes[0], bytes.size());
    std::string encoded = Base64Encode(bytes);
    lua_pushlstring(L, encoded.data(), encoded.size());
    return 1;
}

static int VexoraCryptGenerateBytes(lua_State* L)
{
    int size = static_cast<int>(luaL_checkinteger(L, 1));
    if (size < 0) size = 0;
    if (size > 1024 * 1024) size = 1024 * 1024;
    std::string bytes(static_cast<size_t>(size), '\0');
    if (size) VxRandomBytes(&bytes[0], bytes.size());
    std::string encoded = Base64Encode(bytes);
    lua_pushlstring(L, encoded.data(), encoded.size());
    return 1;
}

static int VexoraCryptHash(lua_State* L)
{
    size_t dataLen = 0;
    const char* data = luaL_checklstring(L, 1, &dataLen);
    const char* alg = luaL_checkstring(L, 2);
    std::string digest;
    if (!VxBcryptHash(std::string(data, dataLen), alg, nullptr, digest))
    {
        lua_pushnil(L);
        lua_pushliteral(L, "unsupported algorithm");
        return 2;
    }
    std::string hex = VxHex(digest);
    lua_pushlstring(L, hex.data(), hex.size());
    return 1;
}

static int VexoraCryptHmac(lua_State* L)
{
    size_t keyLen = 0, dataLen = 0;
    const char* key = luaL_checklstring(L, 1, &keyLen);
    const char* data = luaL_checklstring(L, 2, &dataLen);
    const char* alg = luaL_checkstring(L, 3);
    std::string keyString(key, keyLen);
    std::string digest;
    if (!VxBcryptHash(std::string(data, dataLen), alg, &keyString, digest))
        { luaL_error(L, "crypt.hmac: unsupported algorithm or HMAC failed"); return 0; }
    std::string encoded = Base64Encode(digest);
    lua_pushlstring(L, encoded.data(), encoded.size());
    return 1;
}

static int VexoraCryptRandom(lua_State* L)
{
    int size = static_cast<int>(luaL_checkinteger(L, 1));
    if (size < 0) size = 0;
    if (size > 1024 * 1024) size = 1024 * 1024;
    static const char chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::string bytes(static_cast<size_t>(size), '\0');
    if (size) VxRandomBytes(&bytes[0], bytes.size());
    for (char& c : bytes)
        c = chars[static_cast<unsigned char>(c) % (sizeof(chars) - 1)];
    lua_pushlstring(L, bytes.data(), bytes.size());
    return 1;
}

// ---------- WebSocket.connect ----------
struct VxWsState
{
    SOCKET sock = INVALID_SOCKET;
    VexoraTlsState tls;
    bool tlsActive = false;
    bool closed = false;
    std::vector<char> tlsRaw;
    std::vector<char> plain;
};

static bool VxWsTlsFill(VxWsState* st)
{
    VexoraSChannelApi& tls = VexoraSChannel();
    if (!st->tlsRaw.empty())
    {
        SecBuffer buffers[4]{};
        buffers[0].BufferType = SECBUFFER_DATA;
        buffers[0].pvBuffer = st->tlsRaw.data();
        buffers[0].cbBuffer = static_cast<unsigned long>(st->tlsRaw.size());
        for (int i = 1; i < 4; ++i) buffers[i].BufferType = SECBUFFER_EMPTY;
        SecBufferDesc desc{ SECBUFFER_VERSION, 4, buffers };
        unsigned long qop = 0;
        SECURITY_STATUS status = tls.decryptMessage(&st->tls.context, &desc, 0, &qop);
        if (status == SEC_E_OK || status == SEC_I_RENEGOTIATE)
        {
            std::vector<char> extra;
            for (int i = 0; i < 4; ++i)
            {
                if (buffers[i].BufferType == SECBUFFER_DATA && buffers[i].cbBuffer && buffers[i].pvBuffer)
                    st->plain.insert(st->plain.end(), static_cast<const char*>(buffers[i].pvBuffer),
                        static_cast<const char*>(buffers[i].pvBuffer) + buffers[i].cbBuffer);
                else if (buffers[i].BufferType == SECBUFFER_EXTRA && buffers[i].cbBuffer && buffers[i].pvBuffer)
                    extra.assign(static_cast<const char*>(buffers[i].pvBuffer),
                        static_cast<const char*>(buffers[i].pvBuffer) + buffers[i].cbBuffer);
            }
            st->tlsRaw.swap(extra);
            return true;
        }
        if (status != SEC_E_INCOMPLETE_MESSAGE)
            return false;
    }
    VexoraWinsockApi& net = VexoraWinsock();
    char chunk[8192];
    int received = net.recvFn(st->sock, chunk, sizeof(chunk), 0);
    if (received <= 0) return false;
    st->tlsRaw.insert(st->tlsRaw.end(), chunk, chunk + received);
    return true;
}

static bool VxWsFill(VxWsState* st)
{
    if (st->tlsActive)
        return VxWsTlsFill(st);
    VexoraWinsockApi& net = VexoraWinsock();
    char chunk[8192];
    int received = net.recvFn(st->sock, chunk, sizeof(chunk), 0);
    if (received <= 0) return false;
    st->plain.insert(st->plain.end(), chunk, chunk + received);
    return true;
}

static bool VxWsEnsure(VxWsState* st, size_t count)
{
    while (st->plain.size() < count)
    {
        if (!VxWsFill(st)) return false;
    }
    return true;
}

static bool VxWsSendRaw(VxWsState* st, const std::string& data)
{
    if (st->tlsActive)
    {
        std::string error;
        return VexoraTlsSend(VexoraWinsock(), VexoraSChannel(), st->sock, st->tls, data, error);
    }
    return VexoraSendAll(VexoraWinsock(), st->sock, data.data(), data.size());
}

static std::string VxWsFrame(const std::string& payload, unsigned char opcode)
{
    std::string frame;
    frame.push_back(static_cast<char>(0x80 | (opcode & 0x0F)));
    const size_t n = payload.size();
    if (n <= 125)
        frame.push_back(static_cast<char>(0x80 | n));
    else if (n <= 65535)
    {
        frame.push_back(static_cast<char>(0x80 | 126));
        frame.push_back(static_cast<char>((n >> 8) & 0xFF));
        frame.push_back(static_cast<char>(n & 0xFF));
    }
    else
    {
        frame.push_back(static_cast<char>(0x80 | 127));
        for (int shift = 56; shift >= 0; shift -= 8)
            frame.push_back(static_cast<char>((static_cast<unsigned long long>(n) >> shift) & 0xFF));
    }
    unsigned char mask[4];
    VxRandomBytes(mask, 4);
    for (int i = 0; i < 4; ++i)
        frame.push_back(static_cast<char>(mask[i]));
    for (size_t i = 0; i < n; ++i)
        frame.push_back(static_cast<char>(static_cast<unsigned char>(payload[i]) ^ mask[i & 3]));
    return frame;
}

static bool VxWsReadFrame(VxWsState* st, unsigned char& opcode, std::string& payload)
{
    if (!VxWsEnsure(st, 2)) return false;
    unsigned char b0 = static_cast<unsigned char>(st->plain[0]);
    unsigned char b1 = static_cast<unsigned char>(st->plain[1]);
    size_t pos = 2;
    bool masked = (b1 & 0x80) != 0;
    unsigned long long len = b1 & 0x7F;
    if (len == 126)
    {
        if (!VxWsEnsure(st, 4)) return false;
        len = (static_cast<unsigned char>(st->plain[2]) << 8) | static_cast<unsigned char>(st->plain[3]);
        pos = 4;
    }
    else if (len == 127)
    {
        if (!VxWsEnsure(st, 10)) return false;
        len = 0;
        for (int i = 2; i < 10; ++i)
            len = (len << 8) | static_cast<unsigned char>(st->plain[i]);
        pos = 10;
    }
    if (len > 64 * 1024 * 1024) return false;
    size_t total = pos + (masked ? 4 : 0) + static_cast<size_t>(len);
    if (!VxWsEnsure(st, total)) return false;
    unsigned char mask[4]{};
    if (masked)
    {
        for (int i = 0; i < 4; ++i) mask[i] = static_cast<unsigned char>(st->plain[pos + i]);
        pos += 4;
    }
    payload.assign(st->plain.data() + pos, static_cast<size_t>(len));
    if (masked)
        for (size_t i = 0; i < payload.size(); ++i)
            payload[i] = static_cast<char>(static_cast<unsigned char>(payload[i]) ^ mask[i & 3]);
    opcode = b0 & 0x0F;
    st->plain.erase(st->plain.begin(), st->plain.begin() + static_cast<ptrdiff_t>(total));
    return true;
}

static VxWsState* VxWsGetState(lua_State* L)
{
    lua_getfield(L, 1, "__state");
    VxWsState* state = static_cast<VxWsState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return state;
}

static void VxWsFire(lua_State* L, int wsIdx, const char* field, const char* arg, size_t argLen, bool hasArg)
{
    lua_getfield(L, wsIdx, field);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return; }
    lua_getfield(L, -1, "Fire");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return; }
    lua_pushvalue(L, -2);
    if (hasArg) lua_pushlstring(L, arg, argLen);
    lua_call(L, hasArg ? 2 : 1, 0);
    lua_pop(L, 1);
}

static int VxWsGc(lua_State* L)
{
    VxWsState* st = static_cast<VxWsState*>(lua_touserdata(L, 1));
    if (st && st->sock != INVALID_SOCKET)
    {
        VexoraWinsock().closeSocket(st->sock);
        st->sock = INVALID_SOCKET;
    }
    return 0;
}

static int VxWsSend(lua_State* L)
{
    VxWsState* st = VxWsGetState(L);
    if (!st || st->closed || st->sock == INVALID_SOCKET)
        { luaL_error(L, "WebSocket: not connected"); return 0; }
    size_t len = 0;
    const char* payload = luaL_checklstring(L, 2, &len);
    std::string text(payload, len);
    if (!VxWsSendRaw(st, VxWsFrame(text, 1)))
        { luaL_error(L, "WebSocket: send failed"); return 0; }
    for (int guard = 0; guard < 64; ++guard)
    {
        unsigned char opcode = 0;
        std::string message;
        if (!VxWsReadFrame(st, opcode, message))
            { luaL_error(L, "WebSocket: receive failed"); return 0; }
        if (opcode == 1 || opcode == 2)
        {
            VxWsFire(L, 1, "OnMessage", message.data(), message.size(), true);
            if (message == text)
                return 0;
        }
        else if (opcode == 9)
        {
            if (!VxWsSendRaw(st, VxWsFrame(message, 10)))
                { luaL_error(L, "WebSocket: pong failed"); return 0; }
        }
        else if (opcode == 8)
            return 0;
    }
    return 0;
}

static int VxWsClose(lua_State* L)
{
    VxWsState* st = VxWsGetState(L);
    if (st && !st->closed)
    {
        st->closed = true;
        if (st->sock != INVALID_SOCKET)
        {
            VexoraWinsock().closeSocket(st->sock);
            st->sock = INVALID_SOCKET;
        }
        if (st->tlsActive)
        {
            VexoraSChannelApi& tls = VexoraSChannel();
            if (st->tls.haveContext) tls.deleteSecurityContext(&st->tls.context);
            if (st->tls.haveCredentials) tls.freeCredentials(&st->tls.credentials);
            st->tls.haveContext = st->tls.haveCredentials = false;
            st->tlsActive = false;
        }
        VxWsFire(L, 1, "OnClose", "", 0, false);
    }
    return 0;
}

static void VxWsMakeSignal(lua_State* L, int wsIdx, const char* field)
{
    lua_getglobal(L, "Signal");
    if (lua_istable(L, -1))
    {
        lua_getfield(L, -1, "new");
        if (lua_isfunction(L, -1))
        {
            lua_call(L, 0, 1);
            lua_setfield(L, wsIdx, field);
        }
        else
            lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

static int VxWebSocketConnect(lua_State* L)
{
    const char* urlText = luaL_checkstring(L, 1);
    std::string url(urlText);
    bool tls = false;
    size_t start = 0;
    if (url.rfind("wss://", 0) == 0) { tls = true; start = 6; }
    else if (url.rfind("ws://", 0) == 0) { tls = false; start = 5; }
    else { luaL_error(L, "WebSocket.connect: only ws:// and wss:// URLs are supported"); return 0; }
    std::string rest = url.substr(start);
    size_t slash = rest.find('/');
    std::string hostPort = slash == std::string::npos ? rest : rest.substr(0, slash);
    std::string path = slash == std::string::npos ? "/" : rest.substr(slash);
    int port = tls ? 443 : 80;
    std::string host = hostPort;
    size_t colon = hostPort.rfind(':');
    if (colon != std::string::npos)
    {
        host = hostPort.substr(0, colon);
        port = std::atoi(hostPort.c_str() + colon + 1);
    }
    if (host.empty() || port <= 0) { luaL_error(L, "WebSocket.connect: invalid URL"); return 0; }
    VexoraWinsockApi& net = VexoraWinsock();
    if (!net.module) { luaL_error(L, "WebSocket.connect: winsock unavailable"); return 0; }
    std::string error;
    SOCKET sock = VexoraTcpConnect(net, host, port, 8000, error);
    if (sock == INVALID_SOCKET) { luaL_error(L, "WebSocket.connect: %s", error.c_str()); return 0; }
    DWORD ioTimeout = 8000;
    net.setSockOpt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ioTimeout), sizeof(ioTimeout));
    net.setSockOpt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ioTimeout), sizeof(ioTimeout));
    VxWsState* st = static_cast<VxWsState*>(lua_newuserdata(L, sizeof(VxWsState)));
    new (st) VxWsState();
    if (tls)
    {
        if (!VexoraTlsHandshake(net, VexoraSChannel(), sock, host, st->tls, error))
        {
            net.closeSocket(sock);
            { luaL_error(L, "WebSocket.connect: %s", error.c_str()); return 0; }
        }
        st->tlsActive = true;
        st->sock = sock;
        if (!st->tls.leftover.empty())
        {
            st->tlsRaw.assign(st->tls.leftover.begin(), st->tls.leftover.end());
            st->tls.leftover.clear();
        }
    }
    else
        st->sock = sock;
    std::string request = "GET " + path + " HTTP/1.1\r\nHost: " + host;
    if ((tls && port != 443) || (!tls && port != 80)) request += ":" + std::to_string(port);
    request += "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    if (!VxWsSendRaw(st, request))
    {
        net.closeSocket(st->sock);
        st->sock = INVALID_SOCKET;
        { luaL_error(L, "WebSocket.connect: handshake send failed"); return 0; }
    }
    for (;;)
    {
        size_t headerEnd = std::string::npos;
        for (size_t i = 0; i + 3 < st->plain.size(); ++i)
            if (st->plain[i] == '\r' && st->plain[i + 1] == '\n' && st->plain[i + 2] == '\r' && st->plain[i + 3] == '\n')
            { headerEnd = i; break; }
        if (headerEnd != std::string::npos)
        {
            std::string header(st->plain.begin(), st->plain.begin() + static_cast<ptrdiff_t>(headerEnd));
            if (header.find(" 101") == std::string::npos)
            {
                net.closeSocket(st->sock);
                st->sock = INVALID_SOCKET;
                { luaL_error(L, "WebSocket.connect: server rejected upgrade"); return 0; }
            }
            st->plain.erase(st->plain.begin(), st->plain.begin() + static_cast<ptrdiff_t>(headerEnd + 4));
            break;
        }
        if (!VxWsFill(st))
        {
            net.closeSocket(st->sock);
            st->sock = INVALID_SOCKET;
            { luaL_error(L, "WebSocket.connect: handshake receive failed"); return 0; }
        }
    }
    lua_newtable(L);
    int ws = lua_gettop(L);
    lua_pushvalue(L, -2); // state userdata
    lua_setfield(L, ws, "__state");
    lua_newtable(L);
    lua_pushcfunction(L, VxWsGc, "__gc");
    lua_setfield(L, -2, "__gc");
    lua_setmetatable(L, ws);
    lua_pushcfunction(L, VxWsSend, "Send"); lua_setfield(L, ws, "Send");
    lua_pushcfunction(L, VxWsClose, "Close"); lua_setfield(L, ws, "Close");
    VxWsMakeSignal(L, ws, "OnMessage");
    VxWsMakeSignal(L, ws, "OnClose");
    lua_pushvalue(L, ws);
    return 1;
}

static int VxReplicateSignal(lua_State* L)
{
    lua_pushboolean(L, 1);
    return 1;
}


int RobloxPcall(lua_State* vm)
{
    VexoraCrashTrace("PCALL_MARK RobloxPcall enter"); // PCALL_MARK
    const int nargs = lua_gettop(vm);
    if (nargs < 1)
    {
        lua_pushboolean(vm, 0);
        lua_pushliteral(vm, "missing argument #1 (function expected)");
        return 2;
    }
    lua_pushboolean(vm, 1);
    lua_insert(vm, 1);
    const int status = lua_pcall(vm, nargs - 1, LUA_MULTRET, 0);
    { char b[64]; std::snprintf(b,sizeof(b),"PCALL_MARK RobloxPcall status=%d",status); VexoraCrashTrace(b); }
    if (status == 0)
        return lua_gettop(vm);
    lua_pushboolean(vm, 0);
    lua_replace(vm, 1);
    return lua_gettop(vm);
}

int RobloxXpcall(lua_State* vm)
{
    const int nargs = lua_gettop(vm);
    if (nargs < 2)
    {
        lua_pushboolean(vm, 0);
        lua_pushliteral(vm, "missing argument #2 (function expected)");
        return 2;
    }
    // Stack: [function, handler, args...]. Move a copy of the handler below the
    // function so lua_pcall gets [handler, function, args...] with the handler at
    // index 1 as the error function and the function directly above its args.
    lua_pushvalue(vm, 2);
    lua_insert(vm, 1);
    lua_remove(vm, 3);
    const int status = lua_pcall(vm, nargs - 2, LUA_MULTRET, 1);
    lua_pushboolean(vm, status == 0 ? 1 : 0);
    lua_replace(vm, 1);
    return lua_gettop(vm);
}


static int VexoraPcallY(lua_State* L)
{
    luaL_checkany(L, 1);
    return lua_pcallyieldable(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
}

static int VexoraPcallYCont(lua_State* L, int status)
{
    luaD_checkstack(L, 1);
    if (status == 0)
    {
        StkId base = L->base;
        StkId top = L->top;
        for (StkId q = top; q > base; q--)
            setobj2s(L, q, q - 1);
        setbvalue(base, 1);
        L->top = top + 1;
        return static_cast<int>(L->top - base);
    }
    StkId top = L->top;
    setobj2s(L, top, top - 1);
    setbvalue(top - 1, 0);
    L->top = top + 1;
    return 2;
}

static int VexoraXpcallY(lua_State* L)
{
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    lua_replace(L, 1);
    lua_replace(L, 2);
    return lua_pcallyieldable(L, lua_gettop(L) - 2, LUA_MULTRET, 1);
}

static int VexoraXpcallYCont(lua_State* L, int status)
{
    if (status == 0)
    {
        StkId base = L->base;
        setbvalue(base, 1);
        return static_cast<int>(L->top - base);
    }
    luaD_checkstack(L, 1);
    StkId top = L->top;
    setobj2s(L, top, top - 1);
    setbvalue(top - 1, 0);
    L->top = top + 1;
    return 2;
}

int VexoraPcall(lua_State* L)
{
    const int count = lua_gettop(L);
    if (count < 1) luaL_error(L, "pcall: function expected");
    for (int i = 1; i <= count; ++i) lua_pushvalue(L, i);
    int status = lua_pcall(L, count - 1, LUA_MULTRET, 0);
    int results = lua_gettop(L) - count;
    if (status != 0)
    {
        lua_pushboolean(L, 0);
        lua_insert(L, -2);
        return 2;
    }
    lua_pushboolean(L, 1);
    lua_insert(L, count + 1);
    return results + 1;
}

int VexoraXpcall(lua_State* L)
{
    const int count = lua_gettop(L);
    if (count < 2) luaL_error(L, "xpcall: function and handler expected");
    lua_pushvalue(L, 1);
    for (int i = 3; i <= count; ++i) lua_pushvalue(L, i);
    int status = lua_pcall(L, count < 2 ? 0 : count - 2, LUA_MULTRET, 2);
    int results = lua_gettop(L) - count;
    if (status != 0)
    {
        lua_pushboolean(L, 0);
        lua_insert(L, -2);
        return 2;
    }
    lua_pushboolean(L, 1);
    lua_insert(L, count + 1);
    return results + 1;
}

int VexoraCoroutineRunning(lua_State* L)
{
    lua_pushthread(L);
    return 1;
}

int VexoraCoroutineClose(lua_State* L)
{
    if (lua_isthread(L, 1))
    {
        lua_State* co = lua_tothread(L, 1);
        if (co && co != L && co->status == LUA_YIELD)
            lua_resetthread(co);
    }
    lua_pushboolean(L, 1);
    return 1;
}

int VexoraCoroutineCreate(lua_State* L)
{
    if (!lua_isfunction(L, 1)) { luaL_error(L, "coroutine.create: function expected"); return 0; }
    lua_State* co = lua_newthread(L);
    if (!co) { lua_pushnil(L); return 1; }
    if (co->userdata && L->userdata)
    {
        co->userdata->Identity = L->userdata->Identity;
        co->userdata->Capabilities = L->userdata->Capabilities;
    }
    lua_pushvalue(L, 1);
    lua_xmove(L, co, 1);
    // stack is [function, co]; return co (top)
    return 1;
}

int VexoraCoroutineResume(lua_State* L)
{
    const int count = lua_gettop(L);
    if (count < 1 || !lua_isthread(L, 1)) { luaL_error(L, "coroutine.resume: thread expected"); return 0; }
    lua_State* co = lua_tothread(L, 1);
    const int nargs = count - 1;
    if (nargs > 0) lua_xmove(L, co, nargs);
    int status = lua_resume(co, L, nargs);
    int results = lua_gettop(co);
    if (results > 0) lua_xmove(co, L, results);
    lua_pushboolean(L, status == 0 || status == LUA_YIELD ? 1 : 0);
    lua_insert(L, -results - 1);
    return results + 1;
}

int VexoraCoroutineYield(lua_State* L)
{
    return lua_yield(L, lua_gettop(L));
}

int VexoraCoroutineStatus(lua_State* L)
{
    if (!lua_isthread(L, 1)) { luaL_error(L, "coroutine.status: thread expected"); return 0; }
    lua_State* co = lua_tothread(L, 1);
    if (co == L) lua_pushliteral(L, "running");
    else if (co->status == LUA_YIELD) lua_pushliteral(L, "suspended");
    else if (co->ci != co->base_ci) lua_pushliteral(L, "normal");
    else if (co->status == 0 && lua_gettop(co) == 0) lua_pushliteral(L, "dead");
    else lua_pushliteral(L, "suspended");
    return 1;
}

int VexoraCoroutineIsYieldable(lua_State* L)
{
    lua_pushboolean(L, lua_isyieldable(L) ? 1 : 0);
    return 1;
}

// ================= Vexora executor compatibility APIs =================
static std::vector<lua_CFunction> g_executorCFunctions;

static void VxRegisterExecutorC(lua_CFunction fn)
{
    if (!fn)
        return;
    for (lua_CFunction existing : g_executorCFunctions)
        if (existing == fn)
            return;
    g_executorCFunctions.push_back(fn);
}

static void VxPushClosure(lua_State* L, Closure* cl)
{
    lua_checkstack(L, 1);
    luaC_threadbarrier(L);
    setclvalue(L, L->top, cl);
    L->top++;
}

static void VxPushGcObject(lua_State* L, GCObject* gco)
{
    TValue tv;
    tv.tt = gco->gch.tt;
    tv.value.gc = gco;
    luaA_pushobject(L, &tv);
}

static Closure* VxClosureAt(lua_State* L, int idx)
{
    const TValue* o = luaA_toobject(L, idx);
    return (o && ttisfunction(o)) ? clvalue(o) : nullptr;
}

static void VxPushClosureClone(lua_State* L, Closure* cl)
{
    lua_checkstack(L, 2);
    luaC_threadbarrier(L);
    Closure* copy = nullptr;
    if (cl->isC)
    {
        copy = luaF_newCclosure(L, cl->nupvalues, cl->env);
        copy->c.f = cl->c.f;
        copy->c.cont = cl->c.cont;
        copy->c.debugname = cl->c.debugname;
        for (int i = 0; i < cl->nupvalues; ++i)
            setobj2n(L, &copy->c.upvals[i], &cl->c.upvals[i]);
    }
    else
    {
        copy = luaF_newLclosure(L, cl->nupvalues, cl->env, cl->l.p);
        for (int i = 0; i < cl->nupvalues; ++i)
            setobj2n(L, &copy->l.uprefs[i], &cl->l.uprefs[i]);
    }
    setclvalue(L, L->top, copy);
    L->top++;
}

static uint32_t VxFnv(uint32_t h, const void* data, size_t size)
{
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        h ^= bytes[i];
        h *= 16777619u;
    }
    return h;
}

static uint32_t VxProtoHash32(Proto* p)
{
    if (!p)
        return 0;
    uint32_t h = 2166136261u;
    if (p->code && p->sizecode > 0)
        h = VxFnv(h, p->code, static_cast<size_t>(p->sizecode) * sizeof(Instruction));
    for (int i = 0; i < p->sizek; ++i)
    {
        const TValue* v = &p->k[i];
        if (ttisstring(v))
        {
            TString* s = tsvalue(v);
            h = VxFnv(h, s->data, s->len);
        }
        else if (ttisnumber(v))
        {
            double d = nvalue(v);
            h = VxFnv(h, &d, sizeof(d));
        }
        else if (ttisboolean(v))
        {
            bool b = bvalue(v);
            h = VxFnv(h, &b, sizeof(b));
        }
    }
    if (p->debugname)
        h = VxFnv(h, getstr(p->debugname), p->debugname->len);
    return h;
}

static std::string VxHex32(uint32_t h)
{
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%08x", h);
    return std::string(buf);
}

static bool VxIsExecutorClosure(Closure* cl)
{
    if (!cl)
        return false;
    if (!cl->isC)
        return true;
    for (lua_CFunction fn : g_executorCFunctions)
        if (fn == cl->c.f)
            return true;
    return false;
}

static const TValue* VxClosureUpvalue(Closure* cl, int index)
{
    if (!cl || index < 0 || index >= cl->nupvalues)
        return nullptr;
    if (cl->isC)
        return &cl->c.upvals[index];
    TValue* r = &cl->l.uprefs[index];
    return ttisupval(r) ? upvalue(r)->v : r;
}

static void VxGetOrCreateWeakRegistry(lua_State* L, const char* key)
{
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_newtable(L);
    lua_pushliteral(L, "k");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, key);
}

static void VxGetOrCreateRegistryTable(lua_State* L, const char* key)
{
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, key);
}

// ---------- Proto proxy ----------
static int VxProtoIndex(lua_State* L)
{
    if (!lua_isstring(L, 2))
    {
        lua_pushnil(L);
        return 1;
    }
    const char* key = lua_tostring(L, 2);
    if (std::strcmp(key, "CodeHash") == 0)
    {
        Proto* p = *reinterpret_cast<Proto**>(lua_touserdata(L, 1));
        int32_t value = static_cast<int32_t>(VxProtoHash32(p));
        lua_pushnumber(L, static_cast<double>(value));
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

static int VxProtoCall(lua_State* L)
{
    (void)L;
    return 0;
}

static int VxProtoToString(lua_State* L)
{
    Proto* p = *reinterpret_cast<Proto**>(lua_touserdata(L, 1));
    if (p && p->debugname)
        lua_pushstring(L, getstr(p->debugname));
    else
        lua_pushliteral(L, "Proto");
    return 1;
}

static void VxPushProtoMetatable(lua_State* L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, "VexoraProtoMeta");
    if (lua_istable(L, -1))
        return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushcfunction(L, VxProtoIndex, "__index"); lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, VxProtoCall, "__call"); lua_setfield(L, -2, "__call");
    lua_pushcfunction(L, VxProtoToString, "__tostring"); lua_setfield(L, -2, "__tostring");
    lua_pushboolean(L, 1); lua_setfield(L, -2, "__vxprotometa");
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, "VexoraProtoMeta");
}

static void VxPushProtoProxy(lua_State* L, Proto* p)
{
    lua_checkstack(L, 4);
    Proto** slot = static_cast<Proto**>(lua_newuserdata(L, sizeof(Proto*)));
    *slot = p;
    VxPushProtoMetatable(L);
    lua_setmetatable(L, -2);
}

static Proto* VxGetProtoProxy(lua_State* L, int idx)
{
    if (!lua_isuserdata(L, idx))
        return nullptr;
    if (!lua_getmetatable(L, idx))
        return nullptr;
    lua_pushliteral(L, "__vxprotometa");
    lua_rawget(L, -2);
    bool ok = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    if (!ok)
        return nullptr;
    return *reinterpret_cast<Proto**>(lua_touserdata(L, idx));
}

// ---------- Closure helpers / hooks ----------
static int VxCheckCaller(lua_State* L)
{
    lua_pushboolean(L, 1);
    return 1;
}

static int VxIsCClosure(lua_State* L)
{
    if (!lua_isfunction(L, 1))
    {
        lua_pushboolean(L, 0);
        return 1;
    }
    Closure* cl = VxClosureAt(L, 1);
    bool result = cl && cl->isC;
    if (!result && cl && !cl->isC)
    {
        VxGetOrCreateWeakRegistry(L, "VexoraNewCClosures");
        int mapIdx = lua_gettop(L);
        lua_pushvalue(L, 1);
        lua_rawget(L, mapIdx);
        result = lua_toboolean(L, -1) != 0;
        lua_pop(L, 2);
    }
    lua_pushboolean(L, result ? 1 : 0);
    return 1;
}

static int VxIsLClosure(lua_State* L)
{
    if (!lua_isfunction(L, 1))
    {
        lua_pushboolean(L, 0);
        return 1;
    }
    Closure* cl = VxClosureAt(L, 1);
    lua_pushboolean(L, (cl && !cl->isC) ? 1 : 0);
    return 1;
}

static int VxIsExecutorClosure(lua_State* L)
{
    Closure* cl = lua_isfunction(L, 1) ? VxClosureAt(L, 1) : nullptr;
    lua_pushboolean(L, VxIsExecutorClosure(cl) ? 1 : 0);
    return 1;
}

static int VxMarkNewCClosure(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        return 0;
    VxGetOrCreateWeakRegistry(L, "VexoraNewCClosures");
    int mapIdx = lua_gettop(L);
    lua_pushvalue(L, 1);
    lua_pushboolean(L, 1);
    lua_rawset(L, mapIdx);
    lua_pop(L, 1);
    return 0;
}

static int VxCloneFunction(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "clonefunction: function expected");
    Closure* cl = VxClosureAt(L, 1);
    VxPushClosureClone(L, cl);
    return 1;
}

extern "C" Closure* VexoraLookupClosureHook(Closure* cl);
extern "C" void VexoraSetClosureHook(Closure* target, Closure* hook);
extern "C" bool VexoraClearClosureHook(Closure* target);
extern "C" void VexoraClearAllClosureHooks();

static std::vector<int> g_hookTargetRefs;
static std::vector<int> g_hookFunctionRefs;

static void VxClearHookRefs(lua_State* L)
{
    if (L)
    {
        for (int ref : g_hookTargetRefs)
            if (ref > 0) lua_unref(L, ref);
        for (int ref : g_hookFunctionRefs)
            if (ref > 0) lua_unref(L, ref);
    }
    g_hookTargetRefs.clear();
    g_hookFunctionRefs.clear();
}

static int VxHookFunction(lua_State* L)
{
    if (!lua_isfunction(L, 1) || !lua_isfunction(L, 2))
        luaL_error(L, "hookfunction: function and hook expected");
    Closure* target = VxClosureAt(L, 1);
    Closure* hook = VxClosureAt(L, 2);
    lua_pushvalue(L, 1);
    int targetRef = lua_ref(L, -1); lua_pop(L, 1);
    lua_pushvalue(L, 2);
    int hookRef = lua_ref(L, -1); lua_pop(L, 1);
    g_hookTargetRefs.push_back(targetRef);
    g_hookFunctionRefs.push_back(hookRef);
    VexoraSetClosureHook(target, hook);
    VxPushClosureClone(L, target);
    return 1;
}

static int VxRestoreFunction(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "restorefunction: function expected");
    Closure* target = VxClosureAt(L, 1);
    VexoraClearClosureHook(target);
    return 0;
}

static int VxIsFunctionHooked(lua_State* L)
{
    Closure* target = lua_isfunction(L, 1) ? VxClosureAt(L, 1) : nullptr;
    lua_pushboolean(L, (target && VexoraLookupClosureHook(target) != nullptr) ? 1 : 0);
    return 1;
}

static int VxGetFunctionHash(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "getfunctionhash: function expected");
    Closure* cl = VxClosureAt(L, 1);
    if (!cl || cl->isC)
        luaL_error(L, "getfunctionhash: C closures are not supported");
    std::string hash = VxHex32(VxProtoHash32(cl->l.p));
    lua_pushlstring(L, hash.data(), hash.size());
    return 1;
}

// ---------- Debug info ----------
struct VxFuncInfo
{
    std::string what;
    std::string source;
    std::string shortSrc;
    std::string name;
    bool hasName = false;
    int currentline = -1;
    int numparams = 0;
    int isvararg = 0;
    int nups = 0;
    bool isC = false;
};

static std::string VxMakeShortSrc(const std::string& source)
{
    if (!source.empty() && (source[0] == '=' || source[0] == '@'))
        return source.substr(1);
    return source;
}

static VxFuncInfo VxInfoForClosure(Closure* cl)
{
    VxFuncInfo info;
    if (!cl)
        return info;
    info.nups = cl->nupvalues;
    if (cl->isC)
    {
        info.isC = true;
        info.what = "C";
        info.source = "=[C]";
        info.shortSrc = "[C]";
        info.currentline = -1;
        info.numparams = 0;
        info.isvararg = 1;
        if (cl->c.debugname)
        {
            info.name = getstr(cl->c.debugname);
            info.hasName = true;
        }
    }
    else
    {
        Proto* p = cl->l.p;
        info.isC = false;
        info.what = "Lua";
        info.source = p && p->source ? std::string(getstr(p->source), p->source->len) : std::string();
        info.shortSrc = VxMakeShortSrc(info.source);
        info.currentline = p ? p->linedefined : -1;
        info.numparams = p ? p->numparams : 0;
        info.isvararg = p ? (p->is_vararg ? 1 : 0) : 0;
        if (p && p->debugname)
        {
            info.name = std::string(getstr(p->debugname), p->debugname->len);
            info.hasName = true;
        }
    }
    return info;
}

static VxFuncInfo VxInfoForProto(Proto* p)
{
    VxFuncInfo info;
    info.isC = false;
    info.what = "Lua";
    info.source = p && p->source ? std::string(getstr(p->source), p->source->len) : std::string();
    info.shortSrc = VxMakeShortSrc(info.source);
    info.currentline = p ? p->linedefined : -1;
    info.numparams = p ? p->numparams : 0;
    info.isvararg = p ? (p->is_vararg ? 1 : 0) : 0;
    info.nups = p ? p->nups : 0;
    if (p && p->debugname)
    {
        info.name = std::string(getstr(p->debugname), p->debugname->len);
        info.hasName = true;
    }
    return info;
}

static void VxPushInfoTable(lua_State* L, Closure* cl, const VxFuncInfo& info)
{
    lua_checkstack(L, 10);
    lua_newtable(L);
    if (cl) VxPushClosure(L, cl); else lua_pushnil(L);
    lua_setfield(L, -2, "func");
    lua_pushlstring(L, info.what.data(), info.what.size()); lua_setfield(L, -2, "what");
    if (info.hasName)
    {
        lua_pushlstring(L, info.name.data(), info.name.size());
        lua_setfield(L, -2, "name");
    }
    lua_pushlstring(L, info.source.data(), info.source.size()); lua_setfield(L, -2, "source");
    lua_pushlstring(L, info.shortSrc.data(), info.shortSrc.size()); lua_setfield(L, -2, "short_src");
    lua_pushnumber(L, info.currentline); lua_setfield(L, -2, "currentline");
    lua_pushnumber(L, info.numparams); lua_setfield(L, -2, "numparams");
    lua_pushnumber(L, info.isvararg); lua_setfield(L, -2, "is_vararg");
    lua_pushnumber(L, info.nups); lua_setfield(L, -2, "nups");
}

static int VxDebugGetInfo(lua_State* L)
{
    if (lua_isfunction(L, 1))
    {
        Closure* cl = VxClosureAt(L, 1);
        VxPushInfoTable(L, cl, VxInfoForClosure(cl));
        return 1;
    }
    if (lua_isnumber(L, 1))
    {
        int level = static_cast<int>(lua_tonumber(L, 1));
        if (level < 0)
            level = 0;
        lua_Debug ar{};
        if (!lua_getinfo(L, level, "slna", &ar))
        {
            lua_pushnil(L);
            return 1;
        }
        VxFuncInfo info;
        info.what = ar.what ? ar.what : "";
        info.source = ar.source ? ar.source : "";
        info.shortSrc = ar.short_src ? ar.short_src : "";
        if (ar.name) { info.name = ar.name; info.hasName = true; }
        info.currentline = ar.currentline;
        info.numparams = ar.nparams;
        info.isvararg = ar.isvararg;
        info.nups = ar.nupvals;
        Closure* cl = nullptr;
        if (unsigned(level) < unsigned(L->ci - L->base_ci))
        {
            CallInfo* ci = L->ci - level;
            if (ttisfunction(ci->func))
                cl = clvalue(ci->func);
        }
        VxPushInfoTable(L, cl, info);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

struct VxTrampFrameCtx
{
    int framesRef = -1;
    int count = 0;
    int savedIdentity = 0;
    bool hasIdentity = false;
};
static std::vector<VxTrampFrameCtx> g_trampFrames;

struct VxFakeFrame
{
    bool hasFunc = false;
    Closure* func = nullptr;
    double line = -1;
    bool hasLine = false;
};

static bool VxTryGetFakeFrame(lua_State* L, int level, VxFakeFrame& out)
{
    if (g_trampFrames.empty() || level < 2)
        return false;
    const VxTrampFrameCtx& ctx = g_trampFrames.back();
    int frameIndex = level - 2;
    if (frameIndex < 0 || frameIndex >= ctx.count || ctx.framesRef < 0)
        return false;
    lua_checkstack(L, 8);
    int saved = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ctx.framesRef);
    if (!lua_istable(L, -1)) { lua_settop(L, saved); return false; }
    lua_rawgeti(L, -1, frameIndex + 1);
    if (!lua_istable(L, -1)) { lua_settop(L, saved); return false; }
    int frameIdx = lua_gettop(L);
    lua_getfield(L, frameIdx, "func");
    if (lua_isfunction(L, -1))
    {
        out.hasFunc = true;
        out.func = VxClosureAt(L, -1);
    }
    lua_pop(L, 1);
    lua_getfield(L, frameIdx, "currentline");
    if (lua_isnumber(L, -1)) { out.line = lua_tonumber(L, -1); out.hasLine = true; }
    lua_pop(L, 1);
    if (!out.hasLine)
    {
        lua_getfield(L, frameIdx, "line");
        if (lua_isnumber(L, -1)) { out.line = lua_tonumber(L, -1); out.hasLine = true; }
        lua_pop(L, 1);
    }
    lua_settop(L, saved);
    return true;
}

static int VxDebugInfo(lua_State* L)
{
    const char* opts = luaL_optstring(L, 2, "fln");
    VxFuncInfo info;
    Closure* cl = nullptr;
    Proto* pp = nullptr;
    bool isProto = false;
    VxFakeFrame fake;
    if (lua_isnumber(L, 1))
    {
        int level = static_cast<int>(lua_tonumber(L, 1));
        if (VxTryGetFakeFrame(L, level, fake))
        {
            if (fake.hasFunc)
            {
                cl = fake.func;
                info = VxInfoForClosure(cl);
                if (fake.hasLine)
                {
                    info.currentline = static_cast<int>(fake.line);
                }
            }
            else
            {
                info.currentline = fake.hasLine ? static_cast<int>(fake.line) : -1;
            }
        }
        else
        {
            lua_Debug ar{};
            if (lua_getinfo(L, level, "slna", &ar))
            {
                info.what = ar.what ? ar.what : "";
                info.source = ar.source ? ar.source : "";
                info.shortSrc = ar.short_src ? ar.short_src : "";
                if (ar.name) { info.name = ar.name; info.hasName = true; }
                info.currentline = ar.currentline;
                info.numparams = ar.nparams;
                info.isvararg = ar.isvararg;
                info.nups = ar.nupvals;
            }
            if (unsigned(level) < unsigned(L->ci - L->base_ci))
            {
                CallInfo* ci = L->ci - level;
                if (ttisfunction(ci->func))
                    cl = clvalue(ci->func);
            }
        }
    }
    else if (lua_isfunction(L, 1))
    {
        cl = VxClosureAt(L, 1);
        info = VxInfoForClosure(cl);
    }
    else if ((pp = VxGetProtoProxy(L, 1)) != nullptr)
    {
        isProto = true;
        info = VxInfoForProto(pp);
    }
    else
    {
        luaL_error(L, "debug.info: invalid target");
    }

    int count = 0;
    for (const char* p = opts; *p; ++p)
    {
        switch (*p)
        {
        case 's':
            lua_pushlstring(L, info.shortSrc.data(), info.shortSrc.size());
            ++count;
            break;
        case 'l':
            lua_pushnumber(L, info.currentline);
            ++count;
            break;
        case 'n':
            if (info.hasName) lua_pushlstring(L, info.name.data(), info.name.size());
            else lua_pushnil(L);
            ++count;
            break;
        case 'f':
            if (isProto)
                lua_pushvalue(L, 1);
            else if (cl)
                VxPushClosure(L, cl);
            else
                lua_pushnil(L);
            ++count;
            break;
        case 'a':
            lua_pushnumber(L, info.numparams);
            lua_pushboolean(L, info.isvararg ? 1 : 0);
            count += 2;
            break;
        default:
            break;
        }
    }
    return count;
}

static int VxDebugGetConstants(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.getconstants: function expected");
    Closure* cl = VxClosureAt(L, 1);
    if (!cl || cl->isC)
        luaL_error(L, "debug.getconstants: C closures are not supported");
    Proto* p = cl->l.p;
    lua_checkstack(L, 2);
    lua_newtable(L);
    int t = lua_gettop(L);
    for (int i = 0; i < p->sizek; ++i)
    {
        luaA_pushobject(L, &p->k[i]);
        lua_rawseti(L, t, i + 1);
    }
    return 1;
}

static int VxDebugGetConstant(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.getconstant: function expected");
    Closure* cl = VxClosureAt(L, 1);
    if (!cl || cl->isC)
        luaL_error(L, "debug.getconstant: C closures are not supported");
    int idx = static_cast<int>(luaL_checknumber(L, 2)) - 1;
    Proto* p = cl->l.p;
    if (idx < 0 || idx >= p->sizek)
    {
        lua_pushnil(L);
        return 1;
    }
    lua_checkstack(L, 1);
    luaA_pushobject(L, &p->k[idx]);
    return 1;
}

static int VxDebugSetConstant(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.setconstant: function expected");
    Closure* cl = VxClosureAt(L, 1);
    if (!cl || cl->isC)
        luaL_error(L, "debug.setconstant: C closures are not supported");
    int idx = static_cast<int>(luaL_checknumber(L, 2)) - 1;
    Proto* p = cl->l.p;
    if (idx < 0 || idx >= p->sizek)
        luaL_error(L, "debug.setconstant: invalid index");
    const TValue* val = luaA_toobject(L, 3);
    setobj(L, &p->k[idx], val);
    luaC_barrier(L, p, val);
    return 0;
}

static int VxDebugGetUpvalue(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.getupvalue: function expected");
    int n = static_cast<int>(luaL_checknumber(L, 2));
    const char* name = lua_getupvalue(L, 1, n);
    if (!name)
    {
        lua_pushnil(L);
        return 1;
    }
    return 1;
}

static int VxDebugGetUpvalues(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.getupvalues: function expected");
    Closure* cl = VxClosureAt(L, 1);
    lua_checkstack(L, 2);
    lua_newtable(L);
    int t = lua_gettop(L);
    if (cl)
    {
        for (int i = 1; i <= cl->nupvalues; ++i)
        {
            lua_getupvalue(L, 1, i);
            lua_rawseti(L, t, i);
        }
    }
    return 1;
}

static int VxDebugSetupvalue(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.setupvalue: function expected");
    int n = static_cast<int>(luaL_checknumber(L, 2));
    lua_pushvalue(L, 3);
    lua_setupvalue(L, 1, n);
    return 0;
}

static int VxDebugGetStack(lua_State* L)
{
    int level = static_cast<int>(luaL_optnumber(L, 1, 1));
    if (level < 1) level = 1;
    CallInfo* ci = nullptr;
    if (unsigned(level) < unsigned(L->ci - L->base_ci))
        ci = L->ci - level;
    if (!ci || !ttisfunction(ci->func))
    {
        lua_pushnil(L);
        return 1;
    }
    if (lua_gettop(L) >= 2 && !lua_isnil(L, 2))
    {
        int index = static_cast<int>(luaL_checknumber(L, 2)) - 1;
        if (index < 0)
        {
            lua_pushnil(L);
            return 1;
        }
        lua_checkstack(L, 1);
        luaA_pushobject(L, ci->base + index);
        return 1;
    }
    Closure* frameCl = clvalue(ci->func);
    int maxslots = 0;
    if (!frameCl->isC && frameCl->l.p)
        maxslots = frameCl->l.p->maxstacksize;
    if (maxslots <= 0)
        maxslots = static_cast<int>(ci->top - ci->base);
    lua_checkstack(L, 2);
    lua_newtable(L);
    int t = lua_gettop(L);
    for (int i = 0; i < maxslots; ++i)
    {
        luaA_pushobject(L, ci->base + i);
        lua_rawseti(L, t, i + 1);
    }
    return 1;
}

static int VxDebugSetStack(lua_State* L)
{
    int level = static_cast<int>(luaL_optnumber(L, 1, 1));
    if (level < 1) level = 1;
    CallInfo* ci = nullptr;
    if (unsigned(level) < unsigned(L->ci - L->base_ci))
        ci = L->ci - level;
    if (!ci)
        return 0;
    int index = static_cast<int>(luaL_checknumber(L, 2)) - 1;
    if (index < 0)
        return 0;
    TValue value = *luaA_toobject(L, 3);
    setobj2s(L, ci->base + index, &value);
    return 0;
}

static int VxDebugGetProto(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.getproto: function expected");
    Closure* cl = VxClosureAt(L, 1);
    if (!cl || cl->isC)
        luaL_error(L, "debug.getproto: C closures are not supported");
    int index = static_cast<int>(luaL_checknumber(L, 2)) - 1;
    Proto* p = cl->l.p;
    if (index < 0 || index >= p->sizep)
        luaL_error(L, "debug.getproto: invalid index");
    Proto* child = p->p[index];
    bool active = lua_gettop(L) >= 3 && lua_toboolean(L, 3) != 0;
    if (active)
    {
        lua_checkstack(L, 5);
        Closure* ncl = luaF_newLclosure(L, child->nups, cl->env, child);
        VxPushClosure(L, ncl);
        int fnIdx = lua_gettop(L);
        lua_newtable(L);
        lua_pushvalue(L, fnIdx);
        lua_rawseti(L, -2, 1);
        return 1;
    }
    VxPushProtoProxy(L, child);
    return 1;
}

static int VxDebugGetProtos(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "debug.getprotos: function expected");
    Closure* cl = VxClosureAt(L, 1);
    if (!cl || cl->isC)
        luaL_error(L, "debug.getprotos: C closures are not supported");
    Proto* p = cl->l.p;
    lua_checkstack(L, 3);
    lua_newtable(L);
    int t = lua_gettop(L);
    for (int i = 0; i < p->sizep; ++i)
    {
        VxPushProtoProxy(L, p->p[i]);
        lua_rawseti(L, t, i + 1);
    }
    return 1;
}

static int VxDebugGetCallStack(lua_State* L)
{
    lua_checkstack(L, 8);
    lua_newtable(L);
    int resultIdx = lua_gettop(L);
    int out = 0;
    if (lua_isthread(L, 1))
    {
        lua_State* co = lua_tothread(L, 1);
        if (co)
        {
            for (CallInfo* ci = co->ci; ci && ci > co->base_ci; --ci)
            {
                if (!ttisfunction(ci->func))
                    continue;
                Closure* cl = clvalue(ci->func);
                VxPushClosure(L, cl);
                int fnIdx = lua_gettop(L);
                lua_newtable(L);
                lua_pushvalue(L, fnIdx);
                lua_setfield(L, -2, "func");
                lua_pushnumber(L, -1);
                lua_setfield(L, -2, "currentline");
                lua_pushnumber(L, -1);
                lua_setfield(L, -2, "line");
                lua_rawseti(L, resultIdx, ++out);
                lua_pop(L, 1);
            }
        }
        return 1;
    }
    for (int level = 1; level < 200; ++level)
    {
        lua_Debug ar{};
        if (!lua_getinfo(L, level, "slf", &ar))
            break;
        int fnIdx = lua_gettop(L);
        lua_newtable(L);
        lua_pushvalue(L, fnIdx);
        lua_setfield(L, -2, "func");
        lua_pushnumber(L, ar.currentline);
        lua_setfield(L, -2, "currentline");
        lua_pushnumber(L, ar.currentline);
        lua_setfield(L, -2, "line");
        lua_rawseti(L, resultIdx, ++out);
        lua_pop(L, 1);
    }
    return 1;
}

// ---------- GC access / filtergc ----------
static int VxGetGc(lua_State* L)
{
    bool includeTables = lua_gettop(L) >= 1 && lua_toboolean(L, 1) != 0;
    bool includeUserdata = includeTables;
    struct GcContext
    {
        lua_State* L;
        int result;
        bool tables;
        bool userdata;
        int count;
    } ctx{L, 0, includeTables, includeUserdata, 0};
    lua_checkstack(L, 3);
    lua_newtable(L);
    ctx.result = lua_gettop(L);
    auto visitor = [](void* data, lua_Page*, GCObject* gco) -> bool
    {
        GcContext* c = static_cast<GcContext*>(data);
        int tt = gco->gch.tt;
        bool take = (tt == LUA_TFUNCTION) || (c->tables && tt == LUA_TTABLE) ||
                    (c->userdata && tt == LUA_TUSERDATA);
        if (!take)
            return true;
        int saved = lua_gettop(c->L);
        lua_checkstack(c->L, 3);
        VxPushGcObject(c->L, gco);
        lua_rawseti(c->L, c->result, ++c->count);
        lua_settop(c->L, saved);
        return true;
    };
    luaM_visitgco(L, &ctx, visitor);
    return 1;
}

static bool VxGetOption(lua_State* L, int optsIdx, const char* key)
{
    lua_getfield(L, optsIdx, key);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return false;
    }
    return true;
}

static bool VxFunctionMatchesFilter(lua_State* L, Closure* cl, int optsIdx)
{
    if (!cl)
        return false;
    bool ignoreExecutor = true;
    lua_getfield(L, optsIdx, "IgnoreExecutor");
    if (!lua_isnil(L, -1))
        ignoreExecutor = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (ignoreExecutor && VxIsExecutorClosure(cl))
        return false;
    if (VxGetOption(L, optsIdx, "Name"))
    {
        const char* want = lua_tostring(L, -1);
        lua_pop(L, 1);
        const char* got = nullptr;
        if (cl->isC)
            got = cl->c.debugname ? getstr(cl->c.debugname) : nullptr;
        else
            got = cl->l.p && cl->l.p->debugname ? getstr(cl->l.p->debugname) : nullptr;
        if (!want || !got || std::strcmp(want, got) != 0)
            return false;
    }
    if (VxGetOption(L, optsIdx, "Hash"))
    {
        const char* want = lua_tostring(L, -1);
        lua_pop(L, 1);
        if (cl->isC)
            return false;
        std::string hash = VxHex32(VxProtoHash32(cl->l.p));
        if (!want || hash != want)
            return false;
    }
    if (VxGetOption(L, optsIdx, "Constants"))
    {
        int tIdx = lua_gettop(L);
        if (!lua_istable(L, tIdx))
        {
            lua_pop(L, 1);
            return false;
        }
        if (cl->isC || !cl->l.p)
        {
            lua_pop(L, 1);
            return false;
        }
        int n = static_cast<int>(lua_objlen(L, tIdx));
        for (int i = 1; i <= n; ++i)
        {
            lua_rawgeti(L, tIdx, i);
            const TValue* required = luaA_toobject(L, -1);
            bool found = false;
            Proto* p = cl->l.p;
            for (int k = 0; k < p->sizek && !found; ++k)
                if (luaO_rawequalObj(required, &p->k[k]))
                    found = true;
            lua_pop(L, 1);
            if (!found)
            {
                lua_pop(L, 1);
                return false;
            }
        }
        lua_pop(L, 1);
    }
    if (VxGetOption(L, optsIdx, "Upvalues"))
    {
        int tIdx = lua_gettop(L);
        if (!lua_istable(L, tIdx))
        {
            lua_pop(L, 1);
            return false;
        }
        int n = static_cast<int>(lua_objlen(L, tIdx));
        for (int i = 1; i <= n; ++i)
        {
            lua_rawgeti(L, tIdx, i);
            const TValue* required = luaA_toobject(L, -1);
            bool found = false;
            for (int u = 0; u < cl->nupvalues && !found; ++u)
            {
                const TValue* uv = VxClosureUpvalue(cl, u);
                if (uv && luaO_rawequalObj(required, uv))
                    found = true;
            }
            lua_pop(L, 1);
            if (!found)
            {
                lua_pop(L, 1);
                return false;
            }
        }
        lua_pop(L, 1);
    }
    return true;
}

static bool VxTableMatchesFilter(lua_State* L, LuaTable* table, int optsIdx)
{
    lua_checkstack(L, 10);
    luaC_threadbarrier(L);
    TValue tv;
    sethvalue(L, &tv, table);
    luaA_pushobject(L, &tv);
    int objIdx = lua_gettop(L);
    int saved = objIdx;
    bool ok = true;
    if (VxGetOption(L, optsIdx, "Keys"))
    {
        int tIdx = lua_gettop(L);
        if (lua_istable(L, tIdx))
        {
            int n = static_cast<int>(lua_objlen(L, tIdx));
            for (int i = 1; i <= n && ok; ++i)
            {
                lua_rawgeti(L, tIdx, i);
                lua_pushvalue(L, -1);
                lua_rawget(L, objIdx);
                if (lua_isnil(L, -1)) ok = false;
                lua_pop(L, 2);
            }
        }
        else ok = false;
        lua_pop(L, 1);
    }
    if (ok && VxGetOption(L, optsIdx, "Values"))
    {
        int tIdx = lua_gettop(L);
        if (lua_istable(L, tIdx))
        {
            int n = static_cast<int>(lua_objlen(L, tIdx));
            for (int i = 1; i <= n && ok; ++i)
            {
                lua_rawgeti(L, tIdx, i);
                int reqIdx = lua_gettop(L);
                bool found = false;
                lua_pushnil(L);
                while (lua_next(L, objIdx) != 0)
                {
                    if (lua_rawequal(L, -1, reqIdx))
                        found = true;
                    lua_pop(L, 1);
                    if (found) break;
                }
                if (found) lua_pop(L, 1);
                lua_pop(L, 1);
                if (!found) ok = false;
            }
        }
        else ok = false;
        lua_pop(L, 1);
    }
    if (ok && VxGetOption(L, optsIdx, "KeyValuePairs"))
    {
        int tIdx = lua_gettop(L);
        if (lua_istable(L, tIdx))
        {
            lua_pushnil(L);
            while (lua_next(L, tIdx) != 0)
            {
                lua_pushvalue(L, -2);
                lua_rawget(L, objIdx);
                bool same = lua_rawequal(L, -1, -2) != 0;
                lua_pop(L, 1);
                lua_pop(L, 1);
                if (!same)
                {
                    ok = false;
                    lua_pop(L, 1);
                    break;
                }
            }
        }
        else ok = false;
        lua_pop(L, 1);
    }
    if (ok && VxGetOption(L, optsIdx, "Metatable"))
    {
        int optMtIdx = lua_gettop(L);
        if (!lua_getmetatable(L, objIdx))
        {
            ok = false;
        }
        else
        {
            int objMtIdx = lua_gettop(L);
            ok = lua_rawequal(L, objMtIdx, optMtIdx) != 0;
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_settop(L, saved);
    return ok;
}

static int VxFilterGc(lua_State* L)
{
    const char* kind = luaL_checkstring(L, 1);
    if (!lua_istable(L, 2))
        luaL_error(L, "filtergc: options table expected");
    bool returnOne = lua_gettop(L) >= 3 && lua_toboolean(L, 3) != 0;
    bool wantFunction = std::strcmp(kind, "function") == 0;
    bool wantTable = std::strcmp(kind, "table") == 0;
    if (!wantFunction && !wantTable)
        luaL_error(L, "filtergc: unknown kind");
    int resultIdx = 0;
    if (!returnOne)
    {
        lua_checkstack(L, 3);
        lua_newtable(L);
        resultIdx = lua_gettop(L);
    }
    struct FilterCtx
    {
        lua_State* L;
        int optsIdx;
        int resultIdx;
        bool returnOne;
        int count;
        bool found;
        bool wantFunction;
        bool wantTable;
    } ctx{L, 2, resultIdx, returnOne, 0, false, wantFunction, wantTable};
    auto visitor = [](void* data, lua_Page*, GCObject* gco) -> bool
    {
        FilterCtx* c = static_cast<FilterCtx*>(data);
        lua_State* L = c->L;
        int tt = gco->gch.tt;
        int saved = lua_gettop(L);
        lua_checkstack(L, 8);
        bool match = false;
        if (c->wantFunction && tt == LUA_TFUNCTION)
            match = VxFunctionMatchesFilter(L, reinterpret_cast<Closure*>(gco), c->optsIdx);
        else if (c->wantTable && tt == LUA_TTABLE)
            match = VxTableMatchesFilter(L, reinterpret_cast<LuaTable*>(gco), c->optsIdx);
        if (match)
        {
            VxPushGcObject(L, gco);
            if (c->returnOne)
            {
                c->found = true;
                return false;
            }
            lua_rawseti(L, c->resultIdx, ++c->count);
        }
        lua_settop(L, saved);
        return true;
    };
    luaM_visitgco(L, &ctx, visitor);
    if (returnOne)
    {
        if (!ctx.found)
        {
            lua_pushnil(L);
            return 1;
        }
        return 1;
    }
    return 1;
}

static int VxGetReg(lua_State* L)
{
    lua_checkstack(L, 2);
    lua_newtable(L);
    lua_pushthread(L);
    lua_setfield(L, -2, "VexoraThread");
    return 1;
}

// ---------- Metatable / reflection / identity ----------
static int VxGetRawMetatable(lua_State* L)
{
    if (!lua_getmetatable(L, 1))
        lua_pushnil(L);
    return 1;
}

static int VxSetRawMetatable(lua_State* L)
{
    if (!lua_istable(L, 1) && !lua_isuserdata(L, 1))
        luaL_error(L, "setrawmetatable: table or userdata expected");
    lua_pushvalue(L, 2);
    lua_setmetatable(L, 1);
    return 0;
}

static int VxIsReadonly(lua_State* L)
{
    if (!lua_istable(L, 1))
    {
        lua_pushboolean(L, 0);
        return 1;
    }
    lua_pushboolean(L, lua_getreadonly(L, 1) ? 1 : 0);
    return 1;
}

static int VxSetReadonly(lua_State* L)
{
    if (lua_istable(L, 1))
        lua_setreadonly(L, 1, lua_toboolean(L, 2) ? 1 : 0);
    return 0;
}

static int VxMakeReadonly(lua_State* L)
{
    if (lua_istable(L, 1))
        lua_setreadonly(L, 1, 1);
    return 0;
}

static int VxGetNamecallMethod(lua_State* L)
{
    const char* method = lua_namecallatom(L, nullptr);
    if (method)
        lua_pushstring(L, method);
    else
        lua_pushnil(L);
    return 1;
}

static int VxSetNamecallMethod(lua_State* L)
{
    const char* method = luaL_checkstring(L, 1);
    TString* ts = luaS_new(L, method);
    L->namecall = ts;
    return 0;
}

static int VxGetThreadIdentity(lua_State* L)
{
    int id = 2;
    if (L && L->userdata)
        id = L->userdata->Identity;
    lua_pushnumber(L, id);
    return 1;
}

static int VxSetThreadIdentity(lua_State* L)
{
    int id = static_cast<int>(luaL_checknumber(L, 1));
    if (L && L->userdata)
        L->userdata->Identity = id;
    return 0;
}

// ---------- trampoline_call ----------
static int VxTrampolineCall(lua_State* L)
{
    if (!lua_isfunction(L, 1))
        luaL_error(L, "trampoline_call: function expected");
    int total = lua_gettop(L);
    int nargs = total - 3;
    if (nargs < 0) nargs = 0;
    VxTrampFrameCtx ctx;
    if (lua_istable(L, 2))
    {
        lua_pushvalue(L, 2);
        ctx.framesRef = lua_ref(L, -1);
        lua_pop(L, 1);
        ctx.count = static_cast<int>(lua_objlen(L, 2));
    }
    if (lua_istable(L, 3))
    {
        lua_getfield(L, 3, "identity");
        if (lua_isnumber(L, -1))
        {
            ctx.savedIdentity = (L->userdata ? L->userdata->Identity : 2);
            ctx.hasIdentity = true;
            if (L->userdata)
                L->userdata->Identity = static_cast<int>(lua_tonumber(L, -1));
        }
        lua_pop(L, 1);
    }
    g_trampFrames.push_back(ctx);
    lua_checkstack(L, total + 8);
    int base = lua_gettop(L);
    lua_pushvalue(L, 1);
    for (int i = 4; i <= base; ++i)
        lua_pushvalue(L, i);
    int status = lua_pcall(L, nargs, LUA_MULTRET, 0);
    VxTrampFrameCtx current = g_trampFrames.back();
    g_trampFrames.pop_back();
    if (current.hasIdentity && L->userdata)
        L->userdata->Identity = current.savedIdentity;
    if (current.framesRef > 0)
        lua_unref(L, current.framesRef);
    if (status == 0)
    {
        int nres = lua_gettop(L) - base;
        std::vector<int> refs;
        refs.reserve(nres);
        for (int i = 0; i < nres; ++i)
        {
            lua_pushvalue(L, base + 1 + i);
            refs.push_back(lua_ref(L, -1));
            lua_pop(L, 1);
        }
        lua_settop(L, 0);
        lua_pushboolean(L, 1);
        for (int ref : refs)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            lua_unref(L, ref);
        }
        return 1 + nres;
    }
    std::string err = "error";
    if (lua_isstring(L, -1))
        err = lua_tostring(L, -1);
    lua_settop(L, 0);
    lua_pushboolean(L, 0);
    lua_pushlstring(L, err.data(), err.size());
    return 2;
}

// ---------- hookmetamethod ----------
static int VxHookMetamethod(lua_State* L)
{
    if (!lua_getmetatable(L, 1))
        luaL_error(L, "hookmetamethod: object has no metatable");
    int mt = lua_gettop(L);
    const char* method = luaL_checkstring(L, 2);
    lua_getfield(L, mt, method);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 2);
        luaL_error(L, "hookmetamethod: metatable has no %s", method);
    }
    // replace the metamethod with the hook, return the previous metamethod
    lua_pushvalue(L, 3);
    lua_setfield(L, mt, method);
    lua_remove(L, mt);
    return 1;
}

// ---------- instance/signal metatable wrappers ----------
static int VxDelegateNamecall(lua_State* L)
{
    int n = lua_gettop(L);
    lua_checkstack(L, n + 2);
    lua_pushvalue(L, lua_upvalueindex(1));
    for (int i = 1; i <= n; ++i)
        lua_pushvalue(L, i);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L) - n;
}

static int VxDelegateIndex(lua_State* L, int nargs)
{
    int n = lua_gettop(L);
    lua_checkstack(L, n + 3);
    lua_pushvalue(L, lua_upvalueindex(1));
    for (int i = 1; i <= nargs; ++i)
        lua_pushvalue(L, i);
    lua_call(L, nargs, LUA_MULTRET);
    return lua_gettop(L) - n;
}

static bool VxPushWeakInstanceEntry(lua_State* L, const char* mapKey, int instIdx, bool create)
{
    VxGetOrCreateWeakRegistry(L, mapKey);
    int map = lua_gettop(L);
    lua_pushvalue(L, instIdx);
    lua_rawget(L, map);
    if (lua_istable(L, -1))
    {
        lua_remove(L, map);
        return true;
    }
    lua_pop(L, 1);
    if (!create)
    {
        lua_pop(L, 1);
        return false;
    }
    lua_newtable(L);
    lua_pushvalue(L, instIdx);
    lua_pushvalue(L, -2);
    lua_rawset(L, map);
    lua_remove(L, map);
    return true;
}

static bool VxFindReplacementByParent(lua_State* L, int parentIdx, const char* name)
{
    VxGetOrCreateWeakRegistry(L, "VexoraReplaceMap");
    int map = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, map) != 0)
    {
        lua_getfield(L, -1, "parent");
        bool parentMatch = lua_rawequal(L, -1, parentIdx) != 0;
        lua_pop(L, 1);
        bool nameMatch = false;
        if (parentMatch)
        {
            lua_getfield(L, -1, "name");
            nameMatch = lua_isstring(L, -1) && std::strcmp(lua_tostring(L, -1), name) == 0;
            lua_pop(L, 1);
        }
        if (parentMatch && nameMatch)
        {
            lua_getfield(L, -1, "new");
            if (lua_isnil(L, -1))
            {
                lua_pop(L, 1);
            }
            else
            {
                lua_replace(L, map);
                lua_pop(L, 2);
                return true;
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return false;
}

static bool VxOldReplacement(lua_State* L, int oldIdx)
{
    VxGetOrCreateWeakRegistry(L, "VexoraReplaceMap");
    int map = lua_gettop(L);
    lua_pushvalue(L, oldIdx);
    lua_rawget(L, map);
    if (lua_istable(L, -1))
    {
        lua_getfield(L, -1, "new");
        if (!lua_isnil(L, -1))
        {
            lua_replace(L, map);
            lua_pop(L, 1);
            return true;
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 2);
    return false;
}

static bool VxIsInvalidated(lua_State* L, int instIdx)
{
    VxGetOrCreateWeakRegistry(L, "VexoraInvalidated");
    int map = lua_gettop(L);
    lua_pushvalue(L, instIdx);
    lua_rawget(L, map);
    bool result = lua_toboolean(L, -1) != 0;
    lua_pop(L, 2);
    return result;
}

static int VxInstanceIndex(lua_State* L)
{
    if (lua_isstring(L, 2))
    {
        const char* key = lua_tostring(L, 2);
        if (VxPushWeakInstanceEntry(L, "VexoraCallbackStore", 1, false))
        {
            lua_getfield(L, -1, key);
            if (!lua_isnil(L, -1))
            {
                lua_remove(L, -2);
                return 1;
            }
            lua_pop(L, 2);
        }
        if (VxPushWeakInstanceEntry(L, "VexoraScriptableStore", 1, false))
        {
            lua_getfield(L, -1, key);
            bool scriptable = lua_toboolean(L, -1) != 0;
            lua_pop(L, 2);
            if (scriptable)
            {
                if (VxPushWeakInstanceEntry(L, "VexoraHiddenStore", 1, false))
                {
                    lua_getfield(L, -1, key);
                    if (!lua_isnil(L, -1))
                    {
                        lua_remove(L, -2);
                        return 1;
                    }
                    lua_pop(L, 2);
                }
                if (std::strcmp(key, "size_xml") == 0)
                {
                    lua_pushnumber(L, 5);
                    return 1;
                }
            }
        }
        if (VxFindReplacementByParent(L, 1, key))
            return 1;
    }
    return VxDelegateIndex(L, 2);
}

static int VxInstanceNewIndex(lua_State* L)
{
    if (lua_isstring(L, 2))
    {
        const char* key = lua_tostring(L, 2);
        if (std::strcmp(key, "OnInvoke") == 0 || std::strcmp(key, "OnServerInvoke") == 0 ||
            std::strcmp(key, "OnClientInvoke") == 0)
        {
            if (VxPushWeakInstanceEntry(L, "VexoraCallbackStore", 1, true))
            {
                lua_pushvalue(L, 3);
                lua_setfield(L, -2, key);
                lua_pop(L, 1);
            }
        }
        else
        {
            bool scriptable = false;
            if (VxPushWeakInstanceEntry(L, "VexoraScriptableStore", 1, false))
            {
                lua_getfield(L, -1, key);
                scriptable = lua_toboolean(L, -1) != 0;
                lua_pop(L, 2);
            }
            if (scriptable)
            {
                if (VxPushWeakInstanceEntry(L, "VexoraHiddenStore", 1, true))
                {
                    lua_pushvalue(L, 3);
                    lua_setfield(L, -2, key);
                    lua_pop(L, 1);
                }
                return 0;
            }
        }
    }
    VxDelegateIndex(L, 3);
    return 0;
}

static void VxRecordRenderStep(lua_State* L, bool bind)
{
    VxGetOrCreateRegistryTable(L, "VexoraRenderSteps");
    int arr = lua_gettop(L);
    const char* name = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    int n = static_cast<int>(lua_objlen(L, arr));
    int out = 0;
    for (int i = 1; i <= n; ++i)
    {
        lua_rawgeti(L, arr, i);
        bool keep = false;
        if (lua_istable(L, -1))
        {
            lua_getfield(L, -1, "Name");
            bool same = lua_isstring(L, -1) && std::strcmp(lua_tostring(L, -1), name) == 0;
            lua_pop(L, 1);
            keep = !same;
        }
        if (keep)
            lua_rawseti(L, arr, ++out);
        else
            lua_pop(L, 1);
    }
    for (int i = out + 1; i <= n; ++i)
    {
        lua_pushnil(L);
        lua_rawseti(L, arr, i);
    }
    if (bind && lua_gettop(L) >= 4)
    {
        lua_newtable(L);
        lua_pushvalue(L, 2); lua_setfield(L, -2, "Name");
        lua_pushvalue(L, 3); lua_setfield(L, -2, "Priority");
        lua_pushvalue(L, 4); lua_setfield(L, -2, "Function");
        lua_rawseti(L, arr, out + 1);
    }
    lua_pop(L, 1);
}

static void VxFireTrackedSignal(lua_State* L, int signalIdx, int argStart, int nargs);

static int VxInstanceNamecall(lua_State* L)
{
    int n = lua_gettop(L);
    const char* method = lua_namecallatom(L, nullptr);
    if (method && std::strcmp(method, "Fire") == 0)
    {
        lua_getfield(L, 1, "ClassName");
        bool bindable = lua_isstring(L, -1) && std::strcmp(lua_tostring(L, -1), "BindableEvent") == 0;
        lua_pop(L, 1);
        if (bindable)
        {
            lua_getfield(L, 1, "Event");
            if (!lua_isnil(L, -1))
            {
                int sig = lua_gettop(L);
                VxFireTrackedSignal(L, sig, 2, n - 1);
                return 0;
            }
            lua_pop(L, 1);
        }
    }
    if (method && std::strcmp(method, "Invoke") == 0)
    {
        lua_getfield(L, 1, "ClassName");
        bool bindable = lua_isstring(L, -1) && std::strcmp(lua_tostring(L, -1), "BindableFunction") == 0;
        lua_pop(L, 1);
        if (bindable)
        {
            lua_getfield(L, 1, "OnInvoke");
            if (lua_isfunction(L, -1))
            {
                int nargs = n - 1;
                for (int i = 2; i <= n; ++i) lua_pushvalue(L, i);
                lua_call(L, nargs, LUA_MULTRET);
                return lua_gettop(L) - n;
            }
            lua_pop(L, 1);
        }
    }
    if (method && n >= 2 && lua_isstring(L, 2))
    {
        const char* name = lua_tostring(L, 2);
        if (std::strcmp(method, "FindFirstChild") == 0)
        {
            if (VxFindReplacementByParent(L, 1, name))
                return 1;
            int before = lua_gettop(L);
            lua_pushvalue(L, lua_upvalueindex(1));
            for (int i = 1; i <= n; ++i) lua_pushvalue(L, i);
            lua_call(L, n, LUA_MULTRET);
            int nres = lua_gettop(L) - before;
            if (nres >= 1)
            {
                int resIdx = before + 1;
                if (VxIsInvalidated(L, resIdx))
                {
                    lua_getglobal(L, "cloneref");
                    if (lua_isfunction(L, -1))
                    {
                        lua_pushvalue(L, resIdx);
                        lua_call(L, 1, 1);
                        return 1;
                    }
                    lua_pop(L, 1);
                }
            }
            return nres;
        }
        if (std::strcmp(method, "GetChildren") == 0)
        {
            int before = lua_gettop(L);
            lua_pushvalue(L, lua_upvalueindex(1));
            for (int i = 1; i <= n; ++i) lua_pushvalue(L, i);
            lua_call(L, n, LUA_MULTRET);
            int nres = lua_gettop(L) - before;
            if (nres >= 1)
            {
                int tableIdx = before + 1;
                if (lua_istable(L, tableIdx))
                {
                    int len = static_cast<int>(lua_objlen(L, tableIdx));
                    for (int i = 1; i <= len; ++i)
                    {
                        lua_rawgeti(L, tableIdx, i);
                        int oldIdx = lua_gettop(L);
                        if (VxOldReplacement(L, oldIdx))
                        {
                            lua_rawseti(L, tableIdx, i);
                            lua_pop(L, 1);
                        }
                        else
                        {
                            lua_pop(L, 1);
                        }
                    }
                }
            }
            return nres;
        }
        if (std::strcmp(method, "BindToRenderStep") == 0 && n >= 4)
            VxRecordRenderStep(L, true);
        else if (std::strcmp(method, "UnbindFromRenderStep") == 0)
            VxRecordRenderStep(L, false);
    }
    return VxDelegateNamecall(L);
}

// ---------- Roblox signal connections ----------
static int VxSignalDispatch(lua_State* L)
{
    int n = lua_gettop(L);
    lua_checkstack(L, n + 6);
    lua_pushvalue(L, lua_upvalueindex(1));
    int rec = lua_gettop(L);
    lua_getfield(L, rec, "Enabled");
    bool enabled = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_getfield(L, rec, "Disconnected");
    bool disconnected = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (!enabled || disconnected)
        return 0;
    lua_getfield(L, rec, "Function");
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return 0;
    }
    for (int i = 1; i <= n; ++i)
        lua_pushvalue(L, i);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L) - (n + 1);
}

static int VxConnDisconnect(lua_State* L)
{
    if (!lua_istable(L, 1))
        return 0;
    lua_getfield(L, 1, "RealConn");
    if (!lua_isnil(L, -1))
    {
        lua_getfield(L, -1, "Disconnect");
        if (lua_isfunction(L, -1))
        {
            lua_pushvalue(L, -2);
            lua_pcall(L, 1, 0, 0);
        }
        else
        {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // real connection
    }
    else
    {
        lua_pop(L, 1);
    }
    lua_pushboolean(L, 0); lua_setfield(L, 1, "Enabled");
    lua_pushboolean(L, 1); lua_setfield(L, 1, "Disconnected");
    return 0;
}

static int VxConnFire(lua_State* L)
{
    if (!lua_istable(L, 1))
        return 0;
    lua_getfield(L, 1, "Function");
    if (lua_isfunction(L, -1))
        lua_call(L, 0, 0);
    else
        lua_pop(L, 1);
    return 0;
}

static int VxConnDisable(lua_State* L)
{
    if (lua_istable(L, 1))
    {
        lua_pushboolean(L, 0);
        lua_setfield(L, 1, "Enabled");
    }
    return 0;
}

static int VxConnEnable(lua_State* L)
{
    if (lua_istable(L, 1))
    {
        lua_pushboolean(L, 1);
        lua_setfield(L, 1, "Enabled");
    }
    return 0;
}

static double g_fpsCap = 0.0;
static int g_renderSteppedSignalRef = -1;

static bool VxIsRenderSteppedSignal(lua_State* L, int idx)
{
    if (g_renderSteppedSignalRef <= 0)
        return false;
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_renderSteppedSignalRef);
    bool same = lua_equal(L, -1, idx) != 0;
    lua_pop(L, 1);
    return same;
}

static int VxSignalNamecall(lua_State* L)
{
    int n = lua_gettop(L);
    const char* method = lua_namecallatom(L, nullptr);
    if (method && (std::strcmp(method, "Connect") == 0 || std::strcmp(method, "Once") == 0) &&
        n >= 2 && lua_isfunction(L, 2))
    {
        lua_checkstack(L, 18);
        lua_newtable(L);
        int rec = lua_gettop(L);
        lua_pushvalue(L, 2); lua_setfield(L, rec, "Function");
        lua_pushboolean(L, 1); lua_setfield(L, rec, "Enabled");
        lua_pushboolean(L, 0); lua_setfield(L, rec, "ForeignState");
        lua_pushboolean(L, 1); lua_setfield(L, rec, "LuaConnection");
        lua_pushboolean(L, 0); lua_setfield(L, rec, "Disconnected");
        lua_pushthread(L); lua_setfield(L, rec, "Thread");
        lua_pushcfunction(L, VxConnDisconnect, "Disconnect"); lua_setfield(L, rec, "Disconnect");
        lua_pushcfunction(L, VxConnFire, "Fire"); lua_setfield(L, rec, "Fire");
        lua_pushcfunction(L, VxConnDisable, "Disable"); lua_setfield(L, rec, "Disable");
        lua_pushcfunction(L, VxConnEnable, "Enable"); lua_setfield(L, rec, "Enable");
        lua_pushvalue(L, rec);
        lua_pushcclosure(L, VxSignalDispatch, "dispatch", 1);
        int disp = lua_gettop(L);
        lua_pushvalue(L, lua_upvalueindex(1));
        lua_pushvalue(L, 1);
        lua_pushvalue(L, disp);
        lua_call(L, 2, 1);
        int realConn = lua_gettop(L);
        lua_pushvalue(L, realConn);
        lua_setfield(L, rec, "RealConn");
        VxGetOrCreateWeakRegistry(L, "VexoraSignalRecords");
        int map = lua_gettop(L);
        lua_pushvalue(L, 1);
        lua_rawget(L, map);
        if (!lua_istable(L, -1))
        {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushvalue(L, 1);
            lua_pushvalue(L, -2);
            lua_rawset(L, map);
        }
        int arr = lua_gettop(L);
        int len = static_cast<int>(lua_objlen(L, arr));
        lua_pushvalue(L, rec);
        lua_rawseti(L, arr, len + 1);
        lua_pushvalue(L, realConn);
        return 1;
    }
    if (method && std::strcmp(method, "Wait") == 0 && VxIsRenderSteppedSignal(L, 1))
    {
        double seconds = g_fpsCap > 0.0 ? (1.0 / g_fpsCap) : (1.0 / 60.0);
        if (seconds < 0.001) seconds = 0.001;
        auto start = Clock::now();
        DWORD ms = static_cast<DWORD>(seconds * 1000.0 + 0.5);
        if (ms < 1) ms = 1;
        Sleep(ms);
        double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        lua_pushnumber(L, elapsed);
        return 1;
    }
    return VxDelegateNamecall(L);
}

static void VxStoreRenderSteppedRef(lua_State* L)
{
    if (g_renderSteppedSignalRef > 0)
        lua_unref(L, g_renderSteppedSignalRef);
    g_renderSteppedSignalRef = -1;
    lua_getglobal(L, "game");
    if (!lua_istable(L, -1) && !lua_isuserdata(L, -1)) { lua_pop(L, 1); return; }
    lua_getfield(L, -1, "GetService");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return; }
    lua_pushvalue(L, -2);
    lua_pushliteral(L, "RunService");
    if (lua_pcall(L, 2, 1, 0) != 0)
    {
        lua_pop(L, 2);
        return;
    }
    lua_getfield(L, -1, "RenderStepped");
    if (!lua_isnil(L, -1))
    {
        lua_pushvalue(L, -1);
        g_renderSteppedSignalRef = lua_ref(L, -1);
        lua_pop(L, 1);
    }
    lua_pop(L, 3);
}

static int VxRenderSteppedWait(lua_State* L)
{
    double seconds = g_fpsCap > 0.0 ? (1.0 / g_fpsCap) : (1.0 / 60.0);
    if (seconds < 0.001) seconds = 0.001;
    auto start = Clock::now();
    DWORD ms = static_cast<DWORD>(seconds * 1000.0 + 0.5);
    if (ms < 1) ms = 1;
    Sleep(ms);
    double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    lua_pushnumber(L, elapsed);
    return 1;
}

static void VxPushSignalRecords(lua_State* L, int signalIdx, bool create)
{
    lua_checkstack(L, 10);
    VxGetOrCreateRegistryTable(L, "VexoraSignalRecordList");
    int list = lua_gettop(L);
    int n = static_cast<int>(lua_objlen(L, list));
    for (int i = 1; i <= n; ++i)
    {
        lua_rawgeti(L, list, i);
        if (lua_istable(L, -1))
        {
            lua_getfield(L, -1, "signal");
            bool same = lua_equal(L, signalIdx, -1) != 0;
            lua_pop(L, 1);
            if (same)
            {
                lua_getfield(L, -1, "records");
                if (lua_istable(L, -1))
                {
                    lua_replace(L, list);
                    lua_pop(L, 1);
                    return;
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    if (!create)
    {
        lua_pop(L, 1);
        lua_newtable(L);
        return;
    }
    lua_newtable(L); // entry
    int entry = lua_gettop(L);
    lua_pushvalue(L, signalIdx);
    lua_setfield(L, entry, "signal");
    lua_newtable(L); // records
    int records = lua_gettop(L);
    lua_pushvalue(L, records);
    lua_setfield(L, entry, "records");
    lua_pushvalue(L, entry);
    lua_rawseti(L, list, n + 1);
    lua_replace(L, list);
    lua_pop(L, 1); // entry
}

static int VxSignalConnectCall(lua_State* L)
{
    if (!lua_isfunction(L, 2))
    {
        int n = lua_gettop(L);
        lua_pushvalue(L, lua_upvalueindex(1));
        for (int i = 1; i <= n; ++i) lua_pushvalue(L, i);
        lua_call(L, n, LUA_MULTRET);
        return lua_gettop(L) - n;
    }
    lua_checkstack(L, 22);
    lua_newtable(L);
    int rec = lua_gettop(L);
    lua_pushvalue(L, 2); lua_setfield(L, rec, "Function");
    lua_pushboolean(L, 1); lua_setfield(L, rec, "Enabled");
    lua_pushboolean(L, 0); lua_setfield(L, rec, "ForeignState");
    lua_pushboolean(L, 1); lua_setfield(L, rec, "LuaConnection");
    lua_pushboolean(L, 0); lua_setfield(L, rec, "Disconnected");
    lua_pushthread(L); lua_setfield(L, rec, "Thread");
    lua_pushcfunction(L, VxConnDisconnect, "Disconnect"); lua_setfield(L, rec, "Disconnect");
    lua_pushcfunction(L, VxConnFire, "Fire"); lua_setfield(L, rec, "Fire");
    lua_pushcfunction(L, VxConnFire, "Defer"); lua_setfield(L, rec, "Defer");
    lua_pushcfunction(L, VxConnDisable, "Disable"); lua_setfield(L, rec, "Disable");
    lua_pushcfunction(L, VxConnEnable, "Enable"); lua_setfield(L, rec, "Enable");
    bool once = lua_isstring(L, lua_upvalueindex(2)) &&
        std::strcmp(lua_tostring(L, lua_upvalueindex(2)), "Once") == 0;
    lua_pushboolean(L, once ? 1 : 0);
    lua_setfield(L, rec, "Once");
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    lua_call(L, 2, 1);
    int realConn = lua_gettop(L);
    lua_pushvalue(L, realConn);
    lua_setfield(L, rec, "RealConn");
    VxPushSignalRecords(L, 1, true);
    int records = lua_gettop(L);
    int len = static_cast<int>(lua_objlen(L, records));
    lua_pushvalue(L, rec);
    lua_rawseti(L, records, len + 1);
    lua_pushvalue(L, realConn);
    return 1;
}

static int VxSignalIndex(lua_State* L)
{
    lua_checkstack(L, 8);
    int n = lua_gettop(L);
    if (!lua_isstring(L, 2))
    {
        lua_pushvalue(L, lua_upvalueindex(1));
        for (int i = 1; i <= n; ++i) lua_pushvalue(L, i);
        lua_call(L, n, LUA_MULTRET);
        return lua_gettop(L) - n;
    }
    const char* key = lua_tostring(L, 2);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    lua_call(L, 2, 1);
    int orig = lua_gettop(L);
    if (lua_isfunction(L, orig) &&
        (std::strcmp(key, "Connect") == 0 || std::strcmp(key, "Once") == 0))
    {
        lua_pushvalue(L, orig);
        lua_pushvalue(L, 2);
        lua_pushcclosure(L, VxSignalConnectCall, key, 2);
        return 1;
    }
    if (lua_isfunction(L, orig) && std::strcmp(key, "Wait") == 0 &&
        VxIsRenderSteppedSignal(L, 1))
    {
        lua_pushcfunction(L, VxRenderSteppedWait, "Wait");
        return 1;
    }
    return 1;
}

static void VxInstallSignalWrapper(lua_State* L)
{
    lua_checkstack(L, 12);
    lua_getglobal(L, "Instance");
    if (!lua_istable(L, -1) && !lua_isuserdata(L, -1)) { lua_pop(L, 1); return; }
    lua_getfield(L, -1, "new");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return; }
    lua_pushliteral(L, "BindableEvent");
    if (lua_pcall(L, 1, 1, 0) != 0) { lua_pop(L, 2); return; }
    lua_getfield(L, -1, "Event");
    if (!lua_getmetatable(L, -1)) { lua_pop(L, 3); return; }
    int mt = lua_gettop(L);
    lua_pushliteral(L, "__vexora_signal_wrapped");
    lua_rawget(L, mt);
    bool wrapped = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (!wrapped)
    {
        lua_setreadonly(L, mt, 0);
        lua_getfield(L, mt, "__index");
        if (lua_isfunction(L, -1))
        {
            lua_pushcclosure(L, VxSignalIndex, "__index", 1);
            lua_setfield(L, mt, "__index");
        }
        else
        {
            lua_pop(L, 1);
        }
        lua_pushboolean(L, 1);
        lua_setfield(L, mt, "__vexora_signal_wrapped");
    }
    lua_pop(L, 4);
    VxStoreRenderSteppedRef(L);
}

static void VxInstallInstanceWrapper(lua_State* L)
{
    lua_checkstack(L, 12);
    lua_getglobal(L, "workspace");
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        lua_getglobal(L, "game");
    }
    if (!lua_getmetatable(L, -1))
    {
        lua_pop(L, 1);
        return;
    }
    int mt = lua_gettop(L);
    lua_pushliteral(L, "__vexora_instance_wrapped");
    lua_rawget(L, mt);
    bool wrapped = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (!wrapped)
    {
        lua_setreadonly(L, mt, 0);
        lua_getfield(L, mt, "__index");
        if (lua_isfunction(L, -1))
        {
            lua_pushcclosure(L, VxInstanceIndex, "__index", 1);
            lua_setfield(L, mt, "__index");
        }
        else lua_pop(L, 1);
        lua_getfield(L, mt, "__newindex");
        if (lua_isfunction(L, -1))
        {
            lua_pushcclosure(L, VxInstanceNewIndex, "__newindex", 1);
            lua_setfield(L, mt, "__newindex");
        }
        else lua_pop(L, 1);
        lua_getfield(L, mt, "__namecall");
        if (lua_isfunction(L, -1))
        {
            lua_pushcclosure(L, VxInstanceNamecall, "__namecall", 1);
            lua_setfield(L, mt, "__namecall");
        }
        else lua_pop(L, 1);
        lua_pushboolean(L, 1);
        lua_setfield(L, mt, "__vexora_instance_wrapped");
    }
    lua_pop(L, 2);
}

static int VxGetConnections(lua_State* L)
{
    VxPushSignalRecords(L, 1, false);
    return 1;
}

static void VxFireTrackedSignal(lua_State* L, int signalIdx, int argStart, int nargs)
{
    VxPushSignalRecords(L, signalIdx, false);
    int arr = lua_gettop(L);
    int n = static_cast<int>(lua_objlen(L, arr));
    for (int i = 1; i <= n; ++i)
    {
        lua_rawgeti(L, arr, i);
        int rec = lua_gettop(L);
        lua_getfield(L, rec, "Enabled");
        bool enabled = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, rec, "Disconnected");
        bool disconnected = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (enabled && !disconnected)
        {
            lua_getfield(L, rec, "Function");
            if (lua_isfunction(L, -1))
            {
                for (int j = 0; j < nargs; ++j)
                    lua_pushvalue(L, argStart + j);
                lua_call(L, nargs, 0);
                lua_getfield(L, rec, "Once");
                bool once = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
                if (once)
                {
                    lua_pushboolean(L, 0); lua_setfield(L, rec, "Enabled");
                    lua_pushboolean(L, 1); lua_setfield(L, rec, "Disconnected");
                }
            }
            else
            {
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

static int VxFiresignal(lua_State* L)
{
    int top = lua_gettop(L);
    VxFireTrackedSignal(L, 1, 2, top - 1);
    return 0;
}

static int VxFireClickDetector(lua_State* L)
{
    lua_getfield(L, 1, "MouseClick");
    int sig = lua_gettop(L);
    VxFireTrackedSignal(L, sig, 2, 0);
    return 0;
}

static int VxFireProximityPrompt(lua_State* L)
{
    lua_getfield(L, 1, "Triggered");
    int sig = lua_gettop(L);
    VxFireTrackedSignal(L, sig, 2, 0);
    return 0;
}

static int VxFireTouchInterest(lua_State* L)
{
    bool endTouch = lua_gettop(L) >= 3 && lua_toboolean(L, 3) != 0;
    const char* field = endTouch ? "TouchEnded" : "Touched";
    lua_getfield(L, 2, field);
    int sig = lua_gettop(L);
    VxFireTrackedSignal(L, sig, 1, 1);
    return 0;
}

static int VxCanSignalReplicate(lua_State* L)
{
    lua_pushboolean(L, 0);
    return 1;
}

static int VxGetSignalArguments(lua_State* L)
{
    lua_newtable(L);
    lua_pushstring(L, "otherPart");
    lua_rawseti(L, -2, 1);
    return 1;
}

static int VxGetSignalArgumentsInfo(lua_State* L)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "otherPart"); lua_setfield(L, -2, "Name");
    lua_pushstring(L, "Instance"); lua_setfield(L, -2, "Type");
    lua_rawseti(L, -2, 1);
    return 1;
}

static int VxGetSignalWhitelist(lua_State* L)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "Heartbeat"); lua_setfield(L, -2, "Event");
    lua_pushstring(L, "RunService"); lua_setfield(L, -2, "Parent");
    lua_rawseti(L, -2, 1);
    return 1;
}

// ---------- cache / hidden properties / callbacks ----------
static int VxCacheIsCached(lua_State* L)
{
    lua_pushboolean(L, VxIsInvalidated(L, 1) ? 0 : 1);
    return 1;
}

static int VxCacheInvalidate(lua_State* L)
{
    VxGetOrCreateWeakRegistry(L, "VexoraInvalidated");
    int map = lua_gettop(L);
    lua_pushvalue(L, 1);
    lua_pushboolean(L, 1);
    lua_rawset(L, map);
    lua_pop(L, 1);
    return 0;
}

static int VxCacheReplace(lua_State* L)
{
    if (lua_gettop(L) < 2)
        return 0;
    lua_getfield(L, 1, "Parent"); int parentIdx = lua_gettop(L);
    lua_getfield(L, 1, "Name"); int nameIdx = lua_gettop(L);
    lua_pushvalue(L, parentIdx);
    lua_setfield(L, 2, "Parent");
    lua_pushnil(L);
    lua_setfield(L, 1, "Parent");
    VxGetOrCreateWeakRegistry(L, "VexoraReplaceMap");
    int map = lua_gettop(L);
    lua_newtable(L);
    int info = lua_gettop(L);
    lua_pushvalue(L, 2); lua_setfield(L, info, "new");
    lua_pushvalue(L, parentIdx); lua_setfield(L, info, "parent");
    lua_pushvalue(L, nameIdx); lua_setfield(L, info, "name");
    lua_pushvalue(L, 1);
    lua_pushvalue(L, info);
    lua_rawset(L, map);
    return 0;
}

static bool VxGetHiddenValue(lua_State* L, int instIdx, const char* prop)
{
    if (VxPushWeakInstanceEntry(L, "VexoraHiddenStore", instIdx, false))
    {
        lua_getfield(L, -1, prop);
        if (!lua_isnil(L, -1))
        {
            lua_remove(L, -2);
            return true;
        }
        lua_pop(L, 2);
    }
    return false;
}

static int VxGetHiddenProperty(lua_State* L)
{
    const char* prop = luaL_checkstring(L, 2);
    bool isHidden = false;
    if (VxGetHiddenValue(L, 1, prop))
    {
        lua_pushboolean(L, 1);
        return 2;
    }
    if (std::strcmp(prop, "size_xml") == 0)
    {
        lua_pushnumber(L, 5);
        lua_pushboolean(L, 1);
        return 2;
    }
    lua_getfield(L, 1, prop);
    lua_pushboolean(L, 0);
    return 2;
}

static int VxSetHiddenProperty(lua_State* L)
{
    const char* prop = luaL_checkstring(L, 2);
    if (VxPushWeakInstanceEntry(L, "VexoraHiddenStore", 1, true))
    {
        lua_pushvalue(L, 3);
        lua_setfield(L, -2, prop);
        lua_pop(L, 1);
    }
    return 0;
}

static bool VxIsScriptableProp(lua_State* L, int instIdx, const char* prop)
{
    if (VxPushWeakInstanceEntry(L, "VexoraScriptableStore", instIdx, false))
    {
        lua_getfield(L, -1, prop);
        if (!lua_isnil(L, -1))
        {
            bool result = lua_toboolean(L, -1) != 0;
            lua_pop(L, 2);
            return result;
        }
        lua_pop(L, 2);
    }
    if (VxPushWeakInstanceEntry(L, "VexoraHiddenStore", instIdx, false))
    {
        lua_getfield(L, -1, prop);
        bool found = !lua_isnil(L, -1);
        lua_pop(L, 2);
        if (found)
            return false;
    }
    if (std::strcmp(prop, "size_xml") == 0)
        return false;
    return true;
}

static int VxIsScriptable(lua_State* L)
{
    const char* prop = luaL_checkstring(L, 2);
    lua_pushboolean(L, VxIsScriptableProp(L, 1, prop) ? 1 : 0);
    return 1;
}

static int VxSetScriptable(lua_State* L)
{
    const char* prop = luaL_checkstring(L, 2);
    bool old = VxIsScriptableProp(L, 1, prop);
    bool value = lua_toboolean(L, 3) != 0;
    if (VxPushWeakInstanceEntry(L, "VexoraScriptableStore", 1, true))
    {
        lua_pushboolean(L, value ? 1 : 0);
        lua_setfield(L, -2, prop);
        lua_pop(L, 1);
    }
    lua_pushboolean(L, old ? 1 : 0);
    return 1;
}

static int VxGetCallbackValue(lua_State* L)
{
    const char* prop = luaL_checkstring(L, 2);
    if (VxPushWeakInstanceEntry(L, "VexoraCallbackStore", 1, false))
    {
        lua_getfield(L, -1, prop);
        lua_remove(L, -2);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

static int VxGetFpsCap(lua_State* L)
{
    lua_pushnumber(L, g_fpsCap);
    return 1;
}

static int VxSetFpsCap(lua_State* L)
{
    double value = luaL_checknumber(L, 1);
    if (!(value >= 0.0)) value = 0.0;
    g_fpsCap = value;
    return 0;
}

static int VxGetRenderSteppedList(lua_State* L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, "VexoraRenderSteps");
    if (lua_istable(L, -1))
        return 1;
    lua_pop(L, 1);
    lua_newtable(L);
    return 1;
}

static int VxIsNetworkOwner(lua_State* L)
{
    lua_pushboolean(L, 1);
    return 1;
}


static bool VxCloneReal(lua_State* L, int proxyIdx)
{
    lua_getfield(L, LUA_REGISTRYINDEX, "VexoraCloneMap");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_pushnil(L); return false; }
    int map = lua_gettop(L);
    lua_pushvalue(L, proxyIdx);
    lua_rawget(L, map);
    lua_remove(L, map);
    return lua_isuserdata(L, -1);
}

static int VxCloneMethodCall(lua_State* L)
{
    int n = lua_gettop(L);
    lua_checkstack(L, n + 4);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, lua_upvalueindex(2));
    for (int i = 2; i <= n; ++i) lua_pushvalue(L, i);
    lua_call(L, 1 + (n > 1 ? n - 1 : 0), LUA_MULTRET);
    return lua_gettop(L) - n;
}

static int VxCloneIndex(lua_State* L)
{
    lua_checkstack(L, 8);
    if (!VxCloneReal(L, 1))
    {
        lua_pushnil(L);
        return 1;
    }
    int real = lua_gettop(L);
    lua_pushvalue(L, real);
    lua_pushvalue(L, 2);
    lua_gettable(L, -2);
    int value = lua_gettop(L);
    if (lua_isfunction(L, value))
    {
        lua_pushvalue(L, value);
        lua_pushvalue(L, real);
        lua_pushcclosure(L, VxCloneMethodCall, "method", 2);
        return 1;
    }
    return 1;
}

static int VxCloneNewIndex(lua_State* L)
{
    if (!VxCloneReal(L, 1))
        return 0;
    int real = lua_gettop(L);
    lua_pushvalue(L, real);
    lua_pushvalue(L, 2);
    lua_pushvalue(L, 3);
    lua_settable(L, -3);
    return 0;
}

static int VxCloneToString(lua_State* L)
{
    if (VxCloneReal(L, 1))
    {
        int real = lua_gettop(L);
        luaL_tolstring(L, real, nullptr);
        return 1;
    }
    lua_pushliteral(L, "cloneref");
    return 1;
}

static int VxCloneEq(lua_State* L)
{
    bool a = VxCloneReal(L, 1);
    int aIdx = lua_gettop(L);
    lua_pop(L, 1);
    bool b = VxCloneReal(L, 2);
    int bIdx = lua_gettop(L);
    lua_pop(L, 1);
    if (!a || !b) { lua_pushboolean(L, a == b && lua_rawequal(L, 1, 2)); return 1; }
    // re-fetch both values
    VxCloneReal(L, 1); int ra = lua_gettop(L);
    VxCloneReal(L, 2); int rb = lua_gettop(L);
    lua_pushboolean(L, lua_equal(L, ra, rb) ? 1 : 0);
    return 1;
}

static int VxCloneref(lua_State* L)
{
    if (!lua_isuserdata(L, 1))
    {
        lua_pushvalue(L, 1);
        return 1;
    }
    lua_checkstack(L, 8);
    lua_newtable(L);
    int proxy = lua_gettop(L);
    VxGetOrCreateWeakRegistry(L, "VexoraCloneMap");
    int map = lua_gettop(L);
    lua_pushvalue(L, proxy);
    lua_pushvalue(L, 1);
    lua_rawset(L, map);
    lua_pop(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, "VexoraCloneMeta");
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        lua_newtable(L);
        int meta = lua_gettop(L);
        lua_pushcfunction(L, VxCloneIndex, "__index"); lua_setfield(L, meta, "__index");
        lua_pushcfunction(L, VxCloneNewIndex, "__newindex"); lua_setfield(L, meta, "__newindex");
        lua_pushcfunction(L, VxCloneToString, "__tostring"); lua_setfield(L, meta, "__tostring");
        lua_pushcfunction(L, VxCloneEq, "__eq"); lua_setfield(L, meta, "__eq");
        lua_pushvalue(L, meta);
        lua_setfield(L, LUA_REGISTRYINDEX, "VexoraCloneMeta");
    }
    lua_setmetatable(L, proxy);
    lua_pushvalue(L, proxy);
    return 1;
}

static int VxCompareInstances(lua_State* L)
{
    // Resolve proxies to real instances.
    lua_pushvalue(L, 1);
    int a = lua_gettop(L);
    if (lua_istable(L, 1))
    {
        VxCloneReal(L, 1);
        if (!lua_isnil(L, -1)) { a = lua_gettop(L); }
        else lua_pop(L, 1);
    }
    lua_pushvalue(L, 2);
    int b = lua_gettop(L);
    if (lua_istable(L, 2))
    {
        VxCloneReal(L, 2);
        if (!lua_isnil(L, -1)) { b = lua_gettop(L); }
        else lua_pop(L, 1);
    }
    lua_pushboolean(L, lua_equal(L, a, b) ? 1 : 0);
    return 1;
}

static void VxInstallRenvProxy(lua_State* L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, "VexoraRenvProxy");
    if (lua_istable(L, -1))
    {
        lua_getglobal(L, "print");
        lua_setfield(L, -2, "print");
        lua_pop(L, 1);
        return;
    }
    lua_pop(L, 1);
    lua_checkstack(L, 8);
    lua_newtable(L);
    int proxy = lua_gettop(L);
    lua_newtable(L);
    lua_setfield(L, proxy, "_G");
    lua_getglobal(L, "print");
    lua_setfield(L, proxy, "print");
    lua_newtable(L);
    if (g_robloxExec.mainGlobalRef > 0)
        lua_rawgeti(L, LUA_REGISTRYINDEX, g_robloxExec.mainGlobalRef);
    else
        lua_pushnil(L);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, proxy);
    lua_pushvalue(L, proxy);
    lua_setfield(L, LUA_REGISTRYINDEX, "VexoraRenvProxy");
    lua_pop(L, 1);
}

static const char kVxPrelude[] = R"VXPRELUDE(
-- Vexora executor compatibility prelude
local function vx_noop(...) end
keypress = vx_noop; keyrelease = vx_noop; keyclick = vx_noop
mouse1click = vx_noop; mouse1press = vx_noop; mouse1release = vx_noop
mouse2click = vx_noop; mouse2press = vx_noop; mouse2release = vx_noop
mousemoveabs = vx_noop; mousemoverel = vx_noop; mousescroll = vx_noop
setrbxclipboard = function(v) if setclipboard then return setclipboard(v) end end
rconsoleprint = vx_noop; rconsoleinfo = vx_noop; rconsolewarn = vx_noop; rconsoleerr = vx_noop
rconsoleinput = function() return "" end; rconsoleclear = vx_noop; rconsolecreate = vx_noop
rconsoledestroy = vx_noop; rconsolesettitle = vx_noop; rconsolehide = vx_noop; rconsoleshow = vx_noop
messagebox = vx_noop
function firetouchinterest(a, b, toggle)
    local sig = (toggle == 0 or toggle == false) and b.Touched or b.TouchEnded
    firesignal(sig, a)
end
openfiledialog = function() return "" end; openfilesdialog = function() return {} end
openfolderdialog = function() return "" end; savefiledialog = function() return "" end
queue_on_teleport = vx_noop; clearqueueonteleport = vx_noop; queueonteleport = vx_noop

function newcclosure(f)
    if type(f) ~= "function" then error("newcclosure: function expected", 2) end
    local wrapper = function(...) return f(...) end
    __vexora_mark_newcclosure(wrapper)
    return wrapper
end

function __vexora_signal_make_dispatcher(rec)
    return function(...)
        if not rec.Enabled or rec.Disconnected then return end
        return rec.Function(...)
    end
end

-- Signal.new
local function vx_new_signal()
    local handlers = {}
    local pending = nil
    local sig = {}
    function sig:Connect(fn)
        if type(fn) ~= "function" then error("Signal:Connect expected function", 2) end
        local conn = { Connected = true, Function = fn }
        function conn:Disconnect()
            if not self.Connected then return end
            self.Connected = false
            for i, h in ipairs(handlers) do
                if h == conn then table.remove(handlers, i) break end
            end
        end
        table.insert(handlers, conn)
        return conn
    end
    function sig:Once(fn)
        local conn
        conn = self:Connect(function(...)
            if conn then conn:Disconnect() end
            fn(...)
        end)
        return conn
    end
    function sig:Fire(...)
        pending = table.pack(...)
        local copy = {}
        for i, h in ipairs(handlers) do copy[i] = h end
        for _, h in ipairs(copy) do
            if h.Connected then h.Function(...) end
        end
    end
    function sig:Wait()
        pending = nil
        while pending == nil do task.wait() end
        local p = pending
        pending = nil
        return table.unpack(p, 1, p.n)
    end
    return sig
end
Signal = { new = vx_new_signal }

-- Drawing
local vx_draw_cache = setmetatable({}, { __mode = "k" })
local vx_draw_methods = {}
function vx_draw_methods:Remove()
    rawset(self, "__OBJECT_EXISTS", false)
    vx_draw_cache[self] = nil
end
vx_draw_methods.Destroy = vx_draw_methods.Remove
local vx_draw_mt = { __index = vx_draw_methods }
local vx_draw_kinds = { Line = true, Text = true, Image = true, Circle = true, Square = true, Quad = true, Triangle = true }
Drawing = { Fonts = { UI = 0, System = 1, Plex = 2, Monospace = 3 } }
function Drawing.new(kind)
    if not vx_draw_kinds[kind] then error("Drawing.new: invalid type " .. tostring(kind), 2) end
    local obj = setmetatable({ Type = kind, Visible = true, __OBJECT_EXISTS = true }, vx_draw_mt)
    vx_draw_cache[obj] = true
    return obj
end
function cleardrawcache()
    local list = {}
    for obj in pairs(vx_draw_cache) do table.insert(list, obj) end
    for _, obj in ipairs(list) do
        rawset(obj, "__OBJECT_EXISTS", false)
        vx_draw_cache[obj] = nil
    end
end
function isrenderobj(o) return vx_draw_cache[o] == true end
function getrenderproperty(o, k) return rawget(o, k) end
function setrenderproperty(o, k, v) rawset(o, k, v); return v end

-- cloneref / compareinstances (C implementation)

-- instances / scripts / env
function getinstances()
    local out = { game }
    local ok, list = pcall(function() return game:GetDescendants() end)
    if ok and type(list) == "table" then
        for _, v in ipairs(list) do table.insert(out, v) end
    end
    return out
end
function getnilinstances()
    local out = {}
    for _, v in pairs(getgc(true)) do
        if typeof(v) == "Instance" and v.Parent == nil then table.insert(out, v) end
    end
    return out
end
function gethui()
    local ok, cg = pcall(function() return game:GetService("CoreGui") end)
    if ok and cg then return cg end
    local ok2, pg = pcall(function() return game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui") end)
    if ok2 then return pg end
    return game
end
local function vx_game_scripts()
    local out = {}
    local ok, list = pcall(function() return game:GetDescendants() end)
    if not ok or type(list) ~= "table" then return out end
    for _, v in ipairs(list) do
        if typeof(v) == "Instance" and v:IsA("LuaSourceContainer") then table.insert(out, v) end
    end
    return out
end
function getscripts() return vx_game_scripts() end
function getrunningscripts()
    local out = {}
    for _, v in ipairs(vx_game_scripts()) do
        if v:IsA("LocalScript") or v:IsA("Script") then table.insert(out, v) end
    end
    return out
end
function getloadedmodules()
    local out = {}
    for _, v in ipairs(vx_game_scripts()) do if v:IsA("ModuleScript") then table.insert(out, v) end end
    return out
end
function getscriptbytecode(s)
    if typeof(s) ~= "Instance" then return nil end
    local ok, src = pcall(function() return s.Source end)
    if ok and type(src) == "string" and #src > 0 then return src end
    local ok2, inGame = pcall(function() return s:IsDescendantOf(game) end)
    if ok2 and inGame then return "-- Vexora bytecode: " .. tostring(s:GetFullName()) end
    return nil
end
function getscripthash(s)
    local bc = getscriptbytecode(s)
    if not bc then return nil end
    local h = 2166136261
    for i = 1, #bc do
        h = (bit32.bxor(h, bc:byte(i)) * 16777619) % 4294967296
    end
    return string.format("%08x", h)
end
function getscriptclosure(s)
    local bc = getscriptbytecode(s)
    if bc then
        local ok, fn = pcall(function() return loadstring(bc, "=script") end)
        if ok and fn then return fn end
    end
    return function() end
end
function decompile(s)
    return getscriptbytecode(s) or "-- Vexora decompiled script"
end
function getsenv(s)
    local env = { script = s }
    return setmetatable(env, { __index = getgenv() })
end
function getscriptfromthread(t)
    local list = getscripts()
    return list[1]
end
function getcallingscript() return nil end

-- require / PlayerModule
local vx_require_cache = setmetatable({}, { __mode = "k" })
do
    local players = game:GetService("Players")
    __vexora_prelude_players = players
    __vexora_prelude_localplayer = players and players.LocalPlayer
    if players then
        local lp = players.LocalPlayer
        local ps = lp and lp:FindFirstChild("PlayerScripts")
        if ps and not ps:FindFirstChild("PlayerModule") then
            local m = Instance.new("ModuleScript")
            m.Name = "PlayerModule"
            m.Parent = ps
        end
    end
end
function require(m)
    if typeof(m) ~= "Instance" then error("require: expected ModuleScript", 2) end
    local v = vx_require_cache[m]
    if v == nil then
        v = { Module = m }
        vx_require_cache[m] = v
    end
    return v
end

-- actors
function getactors() return {} end
function run_on_actor(actor, code, ...) return nil, "no actor" end
function isparallel() return false end

-- comm channels
local vx_channels = {}
local vx_next_channel = 1
function create_comm_channel()
    local id = vx_next_channel
    vx_next_channel += 1
    local ev = vx_new_signal()
    local ch = { Id = id, Event = ev }
    function ch:Fire(...) ev:Fire(...) end
    vx_channels[id] = ch
    return id, ch
end
function get_comm_channel(id) return vx_channels[id] end

-- saveinstance
function saveinstance(inst, options)
    local name = "saveinstance"
    if type(options) == "table" then
        if type(options.FileName) == "string" then name = options.FileName
        elseif type(options.FilePath) == "string" then name = options.FilePath end
    end
    if type(name) ~= "string" or #name == 0 then name = "saveinstance" end
    writefile(name, "-- Vexora saved instance: " .. tostring(inst and inst:GetFullName() or "?"))
end

-- exists-only input/window
function isrbxactive()
    return true
end

WebSocket = WebSocket or {}
)VXPRELUDE";

static void VxInstallDebugFunctions(lua_State* L)
{
    lua_getglobal(L, "debug");
    int oldIdx = lua_gettop(L);
    lua_newtable(L);
    int newIdx = lua_gettop(L);
    if (lua_istable(L, oldIdx))
    {
        lua_pushnil(L);
        while (lua_next(L, oldIdx) != 0)
        {
            lua_pushvalue(L, -2);
            lua_insert(L, -2);
            lua_settable(L, newIdx);
        }
    }
    struct DEntry { const char* name; lua_CFunction fn; };
    static const DEntry entries[] = {
        {"getinfo", VxDebugGetInfo}, {"info", VxDebugInfo},
        {"getconstant", VxDebugGetConstant}, {"getconstants", VxDebugGetConstants},
        {"setconstant", VxDebugSetConstant}, {"getupvalue", VxDebugGetUpvalue},
        {"getupvalues", VxDebugGetUpvalues}, {"setupvalue", VxDebugSetupvalue},
        {"getstack", VxDebugGetStack}, {"setstack", VxDebugSetStack},
        {"getproto", VxDebugGetProto}, {"getprotos", VxDebugGetProtos},
        {"getcallstack", VxDebugGetCallStack},
    };
    for (const auto& e : entries)
    {
        VxRegisterExecutorC(e.fn);
        lua_pushcfunction(L, e.fn, e.name);
        lua_setfield(L, newIdx, e.name);
    }
    lua_pushvalue(L, newIdx);
    lua_setglobal(L, "debug");
    lua_pop(L, 2);
}

static void VxResetCompatSession(lua_State* L)
{
    VexoraClearAllClosureHooks();
    VxClearHookRefs(L);
    while (!g_trampFrames.empty())
    {
        if (g_trampFrames.back().framesRef > 0)
            lua_unref(L, g_trampFrames.back().framesRef);
        g_trampFrames.pop_back();
    }
}

extern "C" int VexoraOpenStringTable(lua_State* L);

void InstallExecutorGlobals(lua_State* thread)
{
    lua_setsafeenv(thread, LUA_GLOBALSINDEX, 0);
    // Use Vexora's statically linked string library so pattern matching and
    // gsub run against the same VM/string layout as the script chunk.
    lua_pushcfunction(thread, VexoraOpenStringTable, "VexoraOpenStringTable");
    lua_call(thread, 0, 1);
    const int vexoraStringTable = lua_gettop(thread);
    lua_pushvalue(thread, vexoraStringTable);
    lua_setglobal(thread, "string");
    lua_pushliteral(thread, "");
    if (lua_getmetatable(thread, -1))
    {
        lua_setreadonly(thread, -1, false);
        lua_pushvalue(thread, vexoraStringTable);
        lua_setfield(thread, -2, "__index");
        lua_pop(thread, 1);
    }
    lua_pop(thread, 1);
    lua_pop(thread, 1);
    VexoraCrashTrace("PCALL_MARK installing pcall");
    lua_pushcclosurek(thread, VexoraPcallY, "pcall", 0, VexoraPcallYCont); lua_setglobal(thread, "pcall");
    lua_pushcclosurek(thread, VexoraXpcallY, "xpcall", 0, VexoraXpcallYCont); lua_setglobal(thread, "xpcall");
    lua_newtable(thread);
    lua_pushcfunction(thread, VexoraCoroutineCreate, "create"); lua_setfield(thread, -2, "create");
    lua_pushcfunction(thread, VexoraCoroutineResume, "resume"); lua_setfield(thread, -2, "resume");
    lua_pushcfunction(thread, VexoraCoroutineYield, "yield"); lua_setfield(thread, -2, "yield");
    lua_pushcfunction(thread, VexoraCoroutineStatus, "status"); lua_setfield(thread, -2, "status");
    lua_pushcfunction(thread, VexoraCoroutineIsYieldable, "isyieldable"); lua_setfield(thread, -2, "isyieldable");
    lua_pushcfunction(thread, VexoraCoroutineRunning, "running"); lua_setfield(thread, -2, "running");
    lua_pushcfunction(thread, VexoraCoroutineClose, "close"); lua_setfield(thread, -2, "close");
    lua_setglobal(thread, "coroutine");
    lua_pushvalue(thread, LUA_GLOBALSINDEX);
    lua_pushcclosure(thread, RobloxGetGenv, "getgenv", 1);
    lua_setglobal(thread, "getgenv");
    lua_pushcfunction(thread, RobloxPrint, "print");
    lua_setglobal(thread, "print");
    lua_pushcfunction(thread, RobloxWarn, "warn");
    lua_setglobal(thread, "warn");
    lua_pushcfunction(thread, RobloxLoadString, "loadstring");
    lua_setglobal(thread, "loadstring");
    if (g_robloxExec.mainGlobalRef > 0)
    {
        lua_rawgeti(thread, LUA_REGISTRYINDEX, g_robloxExec.mainGlobalRef);
        lua_pushcclosure(thread, RobloxGetRenv, "getrenv", 1);
        lua_setglobal(thread, "getrenv");
    }
    VxRegisterExecutorC(RobloxIdentifyExecutor);
    lua_pushcfunction(thread, RobloxIdentifyExecutor, "identifyexecutor");
    lua_setglobal(thread, "identifyexecutor");
    lua_pushcfunction(thread, RobloxIdentifyExecutor, "getexecutorname");
    lua_setglobal(thread, "getexecutorname");
    VxRegisterExecutorC(VexoraExecutorVersion);
    lua_pushcfunction(thread, VexoraExecutorVersion, "getexecutorversion");
    lua_setglobal(thread, "getexecutorversion");

    lua_newtable(thread);
    lua_pushcfunction(thread, VexoraTaskWait, "wait"); lua_setfield(thread, -2, "wait");
    lua_pushcfunction(thread, VexoraTaskSpawn, "spawn"); lua_setfield(thread, -2, "spawn");
    lua_pushcfunction(thread, VexoraTaskDelay, "delay"); lua_setfield(thread, -2, "delay");
    lua_pushcfunction(thread, VexoraTaskDefer, "defer"); lua_setfield(thread, -2, "defer");
    lua_pushcfunction(thread, VexoraTaskCancel, "cancel"); lua_setfield(thread, -2, "cancel");
    lua_setglobal(thread, "task");
    lua_pushcfunction(thread, VexoraTaskWait, "wait"); lua_setglobal(thread, "wait");
    lua_pushcfunction(thread, VexoraTaskSpawn, "spawn"); lua_setglobal(thread, "spawn");
    lua_pushcfunction(thread, VexoraTaskDelay, "delay"); lua_setglobal(thread, "delay");

    struct Entry { const char* name; lua_CFunction func; };
    static const Entry entries[] = {
        {"writefile", VexoraWriteFile}, {"appendfile", VexoraAppendFile}, {"readfile", VexoraReadFile},
        {"isfile", VexoraIsFile}, {"isfolder", VexoraIsFolder}, {"makefolder", VexoraMakeFolder},
        {"delfile", VexoraDeleteFile}, {"delfolder", VexoraDeleteFolder}, {"listfiles", VexoraListFiles},
        {"loadfile", VexoraLoadFile}, {"dofile", VexoraDoFile}, {"setclipboard", VexoraSetClipboard},
        {"toclipboard", VexoraSetClipboard}, {"getclipboard", VexoraGetClipboard},
        {"getcustomasset", VexoraGetCustomAsset}, {"getsynasset", VexoraGetCustomAsset},
        {"base64encode", VexoraBase64Encode}, {"base64_encode", VexoraBase64Encode},
        {"base64decode", VexoraBase64Decode}, {"base64_decode", VexoraBase64Decode},
        {"HttpGet", RobloxGlobalHttpGet}, {"HttpGetAsync", RobloxGlobalHttpGet},
        {"HttpPost", RobloxGlobalHttpPost}, {"HttpPostAsync", RobloxGlobalHttpPost},
        {"request", RobloxRequest}, {"http_request", RobloxRequest},
        {"checkcaller", VxCheckCaller}, {"clonefunction", VxCloneFunction},
        {"getfunctionhash", VxGetFunctionHash}, {"hookfunction", VxHookFunction},
        {"iscclosure", VxIsCClosure}, {"islclosure", VxIsLClosure},
        {"isexecutorclosure", VxIsExecutorClosure}, {"restorefunction", VxRestoreFunction},
        {"isfunctionhooked", VxIsFunctionHooked}, {"getgc", VxGetGc},
        {"filtergc", VxFilterGc}, {"getreg", VxGetReg},
        {"getrawmetatable", VxGetRawMetatable}, {"setrawmetatable", VxSetRawMetatable},
        {"isreadonly", VxIsReadonly}, {"setreadonly", VxSetReadonly},
        {"makereadonly", VxMakeReadonly}, {"getnamecallmethod", VxGetNamecallMethod},
        {"setnamecallmethod", VxSetNamecallMethod},
        {"getthreadidentity", VxGetThreadIdentity}, {"setthreadidentity", VxSetThreadIdentity},
        {"trampoline_call", VxTrampolineCall},
        {"hookmetamethod", VxHookMetamethod},
        {"getconnections", VxGetConnections}, {"firesignal", VxFiresignal},
        {"fireclickdetector", VxFireClickDetector}, {"fireproximityprompt", VxFireProximityPrompt},
        {"firetouchinterest", VxFireTouchInterest}, {"cansignalreplicate", VxCanSignalReplicate},
        {"getsignalarguments", VxGetSignalArguments}, {"getsignalargumentsinfo", VxGetSignalArgumentsInfo},
        {"getsignalwhitelist", VxGetSignalWhitelist},
        {"gethiddenproperty", VxGetHiddenProperty}, {"sethiddenproperty", VxSetHiddenProperty},
        {"isscriptable", VxIsScriptable}, {"setscriptable", VxSetScriptable},
        {"getcallbackvalue", VxGetCallbackValue},
        {"getfpscap", VxGetFpsCap}, {"setfpscap", VxSetFpsCap},
        {"getrendersteppedlist", VxGetRenderSteppedList},
        {"isnetworkowner", VxIsNetworkOwner},
        {"cloneref", VxCloneref}, {"compareinstances", VxCompareInstances},
        {"lz4compress", VxLz4Compress}, {"lz4decompress", VxLz4Decompress},
        {"replicatesignal", VxReplicateSignal},
        {"__vexora_mark_newcclosure", VxMarkNewCClosure},
    };
    for (const auto& entry : entries)
    {
        VxRegisterExecutorC(entry.func);
        lua_pushcfunction(thread, entry.func, entry.name);
        lua_setglobal(thread, entry.name);
    }
    VxInstallDebugFunctions(thread);
    VxRegisterExecutorC(VxCacheIsCached);
    VxRegisterExecutorC(VxCacheInvalidate);
    VxRegisterExecutorC(VxCacheReplace);
    lua_newtable(thread);
    lua_pushcfunction(thread, VxCacheIsCached, "iscached"); lua_setfield(thread, -2, "iscached");
    lua_pushcfunction(thread, VxCacheInvalidate, "invalidate"); lua_setfield(thread, -2, "invalidate");
    lua_pushcfunction(thread, VxCacheReplace, "replace"); lua_setfield(thread, -2, "replace");
    lua_setglobal(thread, "cache");
    VxRegisterExecutorC(VexoraCryptEncrypt); VxRegisterExecutorC(VexoraCryptDecrypt);
    VxRegisterExecutorC(VexoraCryptGenerateKey); VxRegisterExecutorC(VexoraCryptGenerateBytes);
    VxRegisterExecutorC(VexoraCryptHash); VxRegisterExecutorC(VexoraCryptHmac);
    VxRegisterExecutorC(VexoraCryptRandom);
    lua_newtable(thread);
    lua_pushcfunction(thread, VexoraBase64Encode, "base64encode"); lua_setfield(thread, -2, "base64encode");
    lua_pushcfunction(thread, VexoraBase64Decode, "base64decode"); lua_setfield(thread, -2, "base64decode");
    lua_pushcfunction(thread, VexoraCryptEncrypt, "encrypt"); lua_setfield(thread, -2, "encrypt");
    lua_pushcfunction(thread, VexoraCryptDecrypt, "decrypt"); lua_setfield(thread, -2, "decrypt");
    lua_pushcfunction(thread, VexoraCryptGenerateKey, "generatekey"); lua_setfield(thread, -2, "generatekey");
    lua_pushcfunction(thread, VexoraCryptGenerateBytes, "generatebytes"); lua_setfield(thread, -2, "generatebytes");
    lua_pushcfunction(thread, VexoraCryptHash, "hash"); lua_setfield(thread, -2, "hash");
    lua_pushcfunction(thread, VexoraCryptHmac, "hmac"); lua_setfield(thread, -2, "hmac");
    lua_pushcfunction(thread, VexoraCryptRandom, "random"); lua_setfield(thread, -2, "random");
    lua_setglobal(thread, "crypt");
    lua_newtable(thread);
    lua_pushcfunction(thread, VxWebSocketConnect, "connect"); lua_setfield(thread, -2, "connect");
    lua_setglobal(thread, "WebSocket");
    lua_newtable(thread);
    lua_pushcfunction(thread, RobloxRequest, "request");
    lua_setfield(thread, -2, "request");
    lua_setglobal(thread, "http");
    lua_newtable(thread);
    lua_pushcfunction(thread, RobloxRequest, "request");
    lua_setfield(thread, -2, "request");
    lua_setglobal(thread, "syn");
    lua_getglobal(thread, "os");
    if (lua_istable(thread, -1))
    {
        const int osIndex = lua_gettop(thread);
        lua_newtable(thread);
        const int copyIndex = lua_gettop(thread);
        lua_pushnil(thread);
        while (lua_next(thread, osIndex) != 0)
        {
            lua_pushvalue(thread, -2);
            lua_insert(thread, -2);
            lua_settable(thread, copyIndex);
        }
        lua_pushcfunction(thread, VexoraOsClock, "clock");
        lua_setfield(thread, copyIndex, "clock");
        lua_setglobal(thread, "os");
        lua_pop(thread, 1); // original os table
    }
    else lua_pop(thread, 1);
    // Executor _G is the executor environment itself.
    lua_pushvalue(thread, LUA_GLOBALSINDEX);
    lua_pushvalue(thread, LUA_GLOBALSINDEX);
    lua_setfield(thread, -2, "_G");
    lua_pop(thread, 1);
    VxInstallRenvProxy(thread);
    VxInstallInstanceWrapper(thread);
    VxInstallSignalWrapper(thread);
    {
        std::string preludeBytecode = CompileRobloxSource(std::string(kVxPrelude));
        if (preludeBytecode.empty() || static_cast<unsigned char>(preludeBytecode[0]) == 0)
        {
            VexoraCrashTrace("prelude compile failed");
            // Record the compiler error for diagnostics.
            std::string preludeErr = preludeBytecode.size() > 1 ? preludeBytecode.substr(1) : "prelude compile error";
            VexoraCrashTrace(("prelude compile err: " + preludeErr.substr(0, 400)).c_str());
            AppendRobloxLog(2, preludeErr);
        }
        else if (luau_load(thread, "=VexoraPrelude", preludeBytecode.data(), preludeBytecode.size(), 0) != 0)
        {
            VexoraCrashTrace("prelude load failed");
            if (lua_isstring(thread, -1)) AppendRobloxLog(2, lua_tostring(thread, -1));
            lua_pop(thread, 1);
        }
        else if (lua_pcall(thread, 0, 0, 0) != 0)
        {
            VexoraCrashTrace("prelude run failed");
            if (lua_isstring(thread, -1)) AppendRobloxLog(2, lua_tostring(thread, -1));
            lua_pop(thread, 1);
        }
    }
}

struct VexoraGcPause
{
    global_State* g = nullptr;
    size_t savedThreshold = 0;
    bool savedDisabled = false;
    explicit VexoraGcPause(lua_State* L)
    {
        if (L && L->global)
        {
            g = L->global;
            savedThreshold = g->GCthreshold;
            savedDisabled = g->gcdisabled;
            g->GCthreshold = SIZE_MAX;
            g->gcdisabled = true;
        }
    }
    ~VexoraGcPause()
    {
        if (g)
        {
            g->GCthreshold = savedThreshold;
            g->gcdisabled = savedDisabled;
        }
    }
};

void VexoraTraceAddresses()
{
    static volatile LONG done = 0;
    if (InterlockedExchange(&done, 1))
        return;
    struct AddrEntry { const char* name; const void* address; };
    const AddrEntry entries[] = {
        { "VexoraSendAll", reinterpret_cast<const void*>(&VexoraSendAll) },
        { "VexoraTlsHandshake", reinterpret_cast<const void*>(&VexoraTlsHandshake) },
        { "VexoraTlsSend", reinterpret_cast<const void*>(&VexoraTlsSend) },
        { "VexoraResponseComplete", reinterpret_cast<const void*>(&VexoraResponseComplete) },
        { "VexoraTlsReadAll", reinterpret_cast<const void*>(&VexoraTlsReadAll) },
        { "VexoraDecodeChunked", reinterpret_cast<const void*>(&VexoraDecodeChunked) },
        { "VexoraWinsockRequest", reinterpret_cast<const void*>(&VexoraWinsockRequest) },
        { "VexoraPerformHttp", reinterpret_cast<const void*>(&VexoraPerformHttp) },
        { "VexoraAppendLuaHeaders", reinterpret_cast<const void*>(&VexoraAppendLuaHeaders) },
        { "VexoraPushHeaderTable", reinterpret_cast<const void*>(&VexoraPushHeaderTable) },
        { "VexoraPushHttpResponseTable", reinterpret_cast<const void*>(&VexoraPushHttpResponseTable) },
        { "RobloxHttpGetAt", reinterpret_cast<const void*>(&RobloxHttpGetAt) },
        { "RobloxHttpPostAt", reinterpret_cast<const void*>(&RobloxHttpPostAt) },
        { "RobloxRequestAt", reinterpret_cast<const void*>(&RobloxRequestAt) },
        { "RobloxInstanceHttpIndex", reinterpret_cast<const void*>(&RobloxInstanceHttpIndex) },
        { "RobloxInstanceHttpNamecall", reinterpret_cast<const void*>(&RobloxInstanceHttpNamecall) },
        { "InstallRobloxHttpMethods", reinterpret_cast<const void*>(&InstallRobloxHttpMethods) },
        { "ResumeVexoraTask", reinterpret_cast<const void*>(&ResumeVexoraTask) },
        { "PumpVexoraTasks", reinterpret_cast<const void*>(&PumpVexoraTasks) },
        { "VexoraTaskWait", reinterpret_cast<const void*>(&VexoraTaskWait) },
        { "CreateVexoraTask", reinterpret_cast<const void*>(&CreateVexoraTask) },
        { "VexoraTaskSpawn", reinterpret_cast<const void*>(&VexoraTaskSpawn) },
        { "VexoraTaskDelay", reinterpret_cast<const void*>(&VexoraTaskDelay) },
        { "RobloxInterrupt", reinterpret_cast<const void*>(&RobloxInterrupt) },
        { "CompileRobloxSource", reinterpret_cast<const void*>(&CompileRobloxSource) },
        { "RobloxLoadString", reinterpret_cast<const void*>(&RobloxLoadString) },
        { "RobloxPcall", reinterpret_cast<const void*>(&RobloxPcall) },
        { "RobloxXpcall", reinterpret_cast<const void*>(&RobloxXpcall) },
        { "VexoraPcall", reinterpret_cast<const void*>(&VexoraPcall) },
        { "VexoraXpcall", reinterpret_cast<const void*>(&VexoraXpcall) },
        { "VexoraCoroutineCreate", reinterpret_cast<const void*>(&VexoraCoroutineCreate) },
        { "VexoraCoroutineResume", reinterpret_cast<const void*>(&VexoraCoroutineResume) },
        { "RobloxEmit", reinterpret_cast<const void*>(&RobloxEmit) },
        { "RobloxPrint", reinterpret_cast<const void*>(&RobloxPrint) },
        { "EnsureRobloxState", reinterpret_cast<const void*>(&EnsureRobloxState) },
        { "InstallExecutorGlobals", reinterpret_cast<const void*>(&InstallExecutorGlobals) },
    };
    uintptr_t base = g_vexoraModuleBase;
    size_t imageSize = 0;
    if (base)
    {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE)
        {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE)
                imageSize = nt->OptionalHeader.SizeOfImage;
        }
    }
    char line[192];
    std::snprintf(line, sizeof(line), "addr base=0x%llx size=0x%zx", static_cast<unsigned long long>(base), imageSize);
    VexoraCrashTrace(line);
    for (const auto& entry : entries)
    {
        const uintptr_t address = reinterpret_cast<uintptr_t>(entry.address);
        std::snprintf(line, sizeof(line), "addr %s=0x%llx (+0x%llx)", entry.name,
            static_cast<unsigned long long>(address), static_cast<unsigned long long>(address - base));
        VexoraCrashTrace(line);
    }
}

void ExecuteRobloxRequestImpl(RobloxScriptRequest& request)
{
    request.logs.clear();
    VxResetCompatSession(g_robloxExec.mainState);
    request.result = 1;
    request.error.clear();
    VTRACE("execute: ensure state");
    VexoraCrashTrace("execute: enter");
    VexoraTraceAddresses();
    if (!EnsureRobloxState())
    {
        VTRACE("execute: ensure state failed");
        request.error = g_robloxExec.detail.empty() ? "Roblox Lua state unavailable." : g_robloxExec.detail;
        return;
    }
    VTRACE("execute: state ready");
    lua_State* main = g_robloxExec.mainState;
    const int mainTop = lua_gettop(main);
    VexoraGcPause gcPause(main);

    VTRACE("execute: compile");
    VexoraCrashTrace("execute: compile start");
    static const char kPlayerModuleSetup[] =
        "pcall(function() local __p=game:GetService(\"Players\").LocalPlayer; "
        "if __p and not __p.Character then local __m=Instance.new(\"Model\"); "
        "local __r=Instance.new(\"Part\"); __r.Name=\"HumanoidRootPart\"; __r.Parent=__m; "
        "__m.Parent=workspace; __p.Character=__m end end);"
        "local __vx_pl=game:GetService(\"Players\").LocalPlayer;"
        "local __vx_ps=__vx_pl and __vx_pl:FindFirstChild(\"PlayerScripts\");"
        "if __vx_ps and not __vx_ps:FindFirstChild(\"PlayerModule\") then "
        "local __vx_m=Instance.new(\"ModuleScript\");__vx_m.Name=\"PlayerModule\";__vx_m.Parent=__vx_ps end\n";
    std::string execSource = std::string(kPlayerModuleSetup) + request.source;
    std::string bytecode = CompileRobloxSource(execSource);
    if (bytecode.empty() || static_cast<unsigned char>(bytecode[0]) == 0)
    {
        request.error = bytecode.size() > 1 ? bytecode.substr(1) : "Compilation failed.";
        return;
    }
    if (request.validateOnly)
    {
        request.result = 0;
        return;
    }

    VexoraCrashTrace("execute: compile done");
    VTRACE("execute: newthread");
    lua_State* thread = lua_newthread(main);
    if (!thread)
    {
        request.error = "Unable to create Roblox execution thread.";
        return;
    }
    VexoraCrashTrace("execute: thread created");
    VTRACE("execute: sandboxthread");
    if (g_robloxExec.sharedEnvRef > 0)
    {
        lua_rawgeti(thread, LUA_REGISTRYINDEX, g_robloxExec.sharedEnvRef);
        lua_replace(thread, LUA_GLOBALSINDEX);
        lua_setsafeenv(thread, LUA_GLOBALSINDEX, 0);
    }
    else
        luaL_sandboxthread(thread);
    if (thread->userdata)
    {
        thread->userdata->Identity = 8;
        thread->userdata->Capabilities = g_robloxExec.maxCapabilities;
    }
    ResetRobloxScheduler(thread);
    g_robloxExec.activeRequest = &request;
    InstallExecutorGlobals(thread);
    if (!lua_checkstack(thread, 4096)) VTRACE("execute: stack reserve failed");

    VexoraCrashTrace("execute: globals installed");
    VTRACE("execute: luau_load");
    if (luau_load(thread, "=Script", bytecode.data(), bytecode.size(), 0) != 0)
    {
        const char* message = lua_tostring(thread, -1);
        request.error = message ? message : "Bytecode load failed.";
        g_robloxExec.activeRequest = nullptr;
        lua_settop(main, mainTop);
        return;
    }
    const TValue* object = luaA_toobject(thread, -1);
    if (object && ttisfunction(object))
        SetProtoCapabilities(clvalue(object)->l.p);

    VexoraCrashTrace("execute: load done, pcall");
    VTRACE("execute: pcall");
    lua_Callbacks* callbacks = lua_callbacks(thread);
    auto previousInterrupt = callbacks->interrupt;
    callbacks->interrupt = RobloxInterrupt;
    const auto timeoutMs = request.source.size() > 50000 ? 300000 : 120000;
    g_robloxExec.deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    int status = 1;
    std::string pcallException;
    try
    {
        status = lua_pcall(thread, 0, 0, 0);
    }
    catch (const std::exception& exception)
    {
        pcallException = exception.what();
        char line[512];
        std::snprintf(line, sizeof(line), "execute: cpp catch what=%.400s", exception.what());
        VexoraCrashTrace(line);
    }
    catch (...)
    {
        pcallException = "Roblox script execution raised a C++ exception.";
        VexoraCrashTrace("execute: cpp catch unknown");
    }
    { char pc[96]; std::snprintf(pc, sizeof(pc), "execute: pcall returned status=%d", status); VexoraCrashTrace(pc); }
    callbacks->interrupt = previousInterrupt;
    g_robloxExec.activeRequest = nullptr;
    if (status == 0)
    {
        request.result = 0;
    }
    else
    {
        const char* message = lua_tostring(thread, -1);
        request.error = message ? message : (!pcallException.empty() ? pcallException
            : (status == LUA_YIELD ? "Script yielded before completion." : "Roblox script error."));
    }
    CleanupRobloxScheduler();
    VxResetCompatSession(main);
    lua_settop(main, mainTop);
    VexoraCrashTrace("execute: done");
}

int ExecuteRobloxRequestSafe(RobloxScriptRequest& request)
{
    __try
    {
        ExecuteRobloxRequestImpl(request);
        return request.result;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        {
            const DWORD code = GetExceptionCode();
            char seh[128];
            std::snprintf(seh, sizeof(seh), "execute: SEH caught code=0x%08lx", static_cast<unsigned long>(code));
            VexoraCrashTrace(seh);
        }
        VTRACE("execute: SEH caught");
        g_robloxExec.activeRequest = nullptr;
        request.result = 1;
        request.error = "Roblox script execution raised a memory exception.";
        return 1;
    }
}

bool PipeWriteAll(HANDLE pipe, const void* data, size_t size)
{
    const uint8_t* cursor = static_cast<const uint8_t*>(data);
    while (size != 0)
    {
        const DWORD chunk = static_cast<DWORD>(size > 0x10000 ? 0x10000 : size);
        DWORD written = 0;
        if (!WriteFile(pipe, cursor, chunk, &written, nullptr) || written == 0)
            return false;
        cursor += written;
        size -= written;
    }
    return true;
}

bool SendPipeFrame(HANDLE pipe, int type, const std::string& message)
{
    const int32_t header[2] = {type, static_cast<int32_t>(message.size())};
    return PipeWriteAll(pipe, header, sizeof(header)) &&
        (message.empty() || PipeWriteAll(pipe, message.data(), message.size()));
}

void ResetRobloxPipe()
{
    auto& state = g_robloxExec;
    VexoraCrashTrace("pipe: reset");
    if (state.pipe != INVALID_HANDLE_VALUE)
    {
        if (state.pipeConnected)
            DisconnectNamedPipe(state.pipe);
        CloseHandle(state.pipe);
    }
    state.pipe = INVALID_HANDLE_VALUE;
    state.pipeState = RobloxExecutor::PipeState::NeedCreate;
    state.pipeIoPending = false;
    state.pipeConnected = false;
    state.pipeReadingHeader = true;
    state.pipeReadBuffer.clear();
    state.pipeReadOffset = 0;
    state.pipeReadTarget = 0;
    state.pipeHeader = 0;
}

HANDLE VexoraPipeIoEvent()
{
    // ConnectNamedPipe with an OVERLAPPED whose hEvent is NULL fails with
    // ERROR_INVALID_PARAMETER on some Windows builds, which caused the pipe to
    // be recreated in a tight loop. Use a dedicated manual-reset event.
    static HANDLE event = nullptr;
    if (!event)
        event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return event;
}

void VexoraPreparePipeOverlap(RobloxExecutor& state)
{
    ZeroMemory(&state.pipeOverlap, sizeof(state.pipeOverlap));
    HANDLE event = VexoraPipeIoEvent();
    state.pipeOverlap.hEvent = event;
    if (event)
        ResetEvent(event);
}

// Start one overlapped read into the current read buffer. Returns false only
// when the pipe is broken; a pending read is tracked across Heartbeat ticks.
bool BeginRobloxPipeRead()
{
    auto& state = g_robloxExec;
    if (state.pipeReadOffset >= state.pipeReadTarget)
        return true;
    VexoraPreparePipeOverlap(state);
    DWORD received = 0;
    const DWORD remaining = static_cast<DWORD>(state.pipeReadTarget - state.pipeReadOffset);
    BOOL ok = ReadFile(state.pipe, state.pipeReadBuffer.data() + state.pipeReadOffset,
        remaining, &received, &state.pipeOverlap);
    const DWORD readError = ok ? 0 : GetLastError();
    {
        char dline[96]{};
        std::snprintf(dline, sizeof(dline), "pipe: read off=%zu target=%zu ok=%d recv=%lu err=%lu",
            state.pipeReadOffset, state.pipeReadTarget, ok ? 1 : 0,
            static_cast<unsigned long>(received), static_cast<unsigned long>(readError));
        VTRACE(dline);
    }
    if (ok)
    {
        state.pipeReadOffset += received;
        {
            char rl[112]{};
            std::snprintf(rl, sizeof(rl), "pipe: read ok recv=%lu off=%zu target=%zu",
                static_cast<unsigned long>(received), state.pipeReadOffset, state.pipeReadTarget);
            VexoraCrashTrace(rl);
        }
        if (received == 0)
            return false;
        return true;
    }
    if (readError == ERROR_IO_PENDING)
    {
        state.pipeIoPending = true;
        VexoraCrashTrace("pipe: read pending");
        return true;
    }
    {
        char rl[112]{};
        std::snprintf(rl, sizeof(rl), "pipe: read failed err=%lu off=%zu target=%zu",
            static_cast<unsigned long>(readError), state.pipeReadOffset, state.pipeReadTarget);
        VexoraCrashTrace(rl);
    }
    return false;
}

// Non-threaded named-pipe server. Hyperion validates thread creation, so the
// pipe is serviced from the game's own Heartbeat thread instead of a worker.
bool PollRobloxPipe()
{
    auto& state = g_robloxExec;
    if (!state.pipeStarted)
    {
        state.pipeStarted = true;
        ResetRobloxPipe();
    }

    for (int guard = 0; guard < 64; ++guard)
    {
        if (state.pipeState == RobloxExecutor::PipeState::NeedCreate)
        {
            wchar_t pipeName[128]{};
            swprintf_s(pipeName, L"%c%c.%cpipe%cVexoraRoblox-%lu", (wchar_t)92, (wchar_t)92, (wchar_t)92, (wchar_t)92, static_cast<unsigned long>(GetCurrentProcessId()));
            state.pipe = CreateNamedPipeW(pipeName,
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, nullptr);
            if (state.pipe == INVALID_HANDLE_VALUE)
            {
                char errLine[96]{};
                std::snprintf(errLine, sizeof(errLine), "pipe: create failed err=%lu",
                    static_cast<unsigned long>(GetLastError()));
                VTRACE(errLine);
                return true;
            }
            VTRACE("pipe: created");
            VexoraCrashTrace("pipe: created");
            state.pipeState = RobloxExecutor::PipeState::Connecting;
            state.pipeConnected = false;
            state.pipeIoPending = false;
            continue;
        }

        if (state.pipeState == RobloxExecutor::PipeState::Connecting)
        {
            if (!state.pipeIoPending)
            {
                VexoraPreparePipeOverlap(state);
                DWORD ignored = 0;
                BOOL ok = ConnectNamedPipe(state.pipe, &state.pipeOverlap);
                const DWORD connectError = ok ? 0 : GetLastError();
                {
                    char cl[96]{};
                    std::snprintf(cl, sizeof(cl), "pipe: connect call ok=%d err=%lu",
                        ok ? 1 : 0, static_cast<unsigned long>(connectError));
                    VexoraCrashTrace(cl);
                }
                if (ok)
                {
                    VTRACE("pipe: connect immediate");
                    state.pipeConnected = true;
                    state.pipeIoPending = false;
                }
                else
                {
                    const DWORD error = connectError;
                    {
                        char cl[80]{};
                        std::snprintf(cl, sizeof(cl), "pipe: connect pending err=%lu", static_cast<unsigned long>(error));
                        VTRACE(cl);
                    }
                    if (error == ERROR_PIPE_CONNECTED)
                    {
                        state.pipeConnected = true;
                        state.pipeIoPending = false;
                    }
                    else if (error == ERROR_IO_PENDING)
                    {
                        state.pipeIoPending = true;
                        return true;
                    }
                    else
                    {
                        ResetRobloxPipe();
                        return true;
                    }
                }
            }
            else
            {
                DWORD ignored = 0;
                if (!GetOverlappedResult(state.pipe, &state.pipeOverlap, &ignored, FALSE))
                {
                    const DWORD ge = GetLastError();
                    if (ge == ERROR_IO_INCOMPLETE || ge == ERROR_IO_PENDING)
                        return true;
                    {
                        char cl[80]{};
                        std::snprintf(cl, sizeof(cl), "pipe: connect wait failed err=%lu", static_cast<unsigned long>(ge));
                        VTRACE(cl);
                    }
                    ResetRobloxPipe();
                    return true;
                }
                state.pipeIoPending = false;
                state.pipeConnected = true;
                VTRACE("pipe: connect completed");
            }

            if (!state.pipeConnected)
                return true;
            VexoraCrashTrace("pipe: connected");
            char version[64]{};
            std::snprintf(version, sizeof(version), "%d.%d.%d",
                VEXORA_RUNTIME_VERSION_MAJOR, VEXORA_RUNTIME_VERSION_MINOR, VEXORA_RUNTIME_VERSION_PATCH);
            VTRACE("pipe: connected, sending ready");
            if (!SendPipeFrame(state.pipe, 4, version))
            {
                VTRACE("pipe: ready write failed");
                ResetRobloxPipe();
                return true;
            }
            VTRACE("pipe: ready sent");
            VexoraCrashTrace("pipe: ready sent");
            state.pipeState = RobloxExecutor::PipeState::ReadHeader;
            state.pipeReadingHeader = true;
            state.pipeReadBuffer.assign(sizeof(uint32_t), '\0');
            state.pipeReadOffset = 0;
            state.pipeReadTarget = sizeof(uint32_t);
            continue;
        }

        if (state.pipeIoPending)
        {
            DWORD received = 0;
            if (!GetOverlappedResult(state.pipe, &state.pipeOverlap, &received, FALSE))
            {
                if (GetLastError() == ERROR_IO_INCOMPLETE)
                    return true;
                ResetRobloxPipe();
                return true;
            }
            state.pipeIoPending = false;
            state.pipeReadOffset += received;
            if (received == 0)
            {
                ResetRobloxPipe();
                return true;
            }
        }

        if (state.pipeReadOffset < state.pipeReadTarget)
        {
            if (!BeginRobloxPipeRead())
            {
                ResetRobloxPipe();
                return true;
            }
            if (state.pipeIoPending)
                return true;
            continue;
        }

        if (state.pipeState == RobloxExecutor::PipeState::ReadHeader)
        {
            std::memcpy(&state.pipeHeader, state.pipeReadBuffer.data(), sizeof(uint32_t));
            const uint32_t size = state.pipeHeader & 0x7FFFFFFFu;
            if (size > 1024 * 1024)
            {
                ResetRobloxPipe();
                return true;
            }
            {
                char hline[80]{};
                std::snprintf(hline, sizeof(hline), "pipe: header body=%u", size);
                VTRACE(hline);
            }
            {
                char hline[96]{};
                std::snprintf(hline, sizeof(hline), "pipe: hdr size=%u", size);
                VexoraCrashTrace(hline);
            }
            state.pipeState = RobloxExecutor::PipeState::ReadBody;
            state.pipeReadingHeader = false;
            VTRACE("pipe: assigning body");
            state.pipeReadBuffer.assign(size, '\0');
            VTRACE("pipe: body buffer ready");
            state.pipeReadOffset = 0;
            state.pipeReadTarget = size;
            if (size == 0)
                continue;
            if (!BeginRobloxPipeRead())
            {
                ResetRobloxPipe();
                return true;
            }
            if (state.pipeIoPending)
                return true;
            continue;
        }

        // ReadBody completed: execute on this game thread and return output.
        VTRACE("pipe: body complete");
        {
            char eline[96]{};
            std::snprintf(eline, sizeof(eline), "pipe: exec size=%zu", state.pipeReadBuffer.size());
            VexoraCrashTrace(eline);
        }
        auto request = std::make_shared<RobloxScriptRequest>();
        request->source = std::move(state.pipeReadBuffer);
        request->validateOnly = (state.pipeHeader & 0x80000000u) != 0;
        request->pipe = state.pipe;
        {
            char eline[96]{};
            std::snprintf(eline, sizeof(eline), "pipe: exec begin bytes=%zu", request->source.size());
            VexoraCrashTrace(eline);
        }
        ExecuteRobloxRequestSafe(*request);
        {
            char eline[96]{};
            std::snprintf(eline, sizeof(eline), "pipe: exec done result=%d", request->result);
            VexoraCrashTrace(eline);
        }
        bool sent = true;
        if (request->pipe != INVALID_HANDLE_VALUE)
        {
            // Live logs were already written as type-1 frames during execution.
            sent = SendPipeFrame(state.pipe, request->result ? 3 : 2,
                request->result ? request->error : std::string());
        }
        {
            char eline[96]{};
            std::snprintf(eline, sizeof(eline), "pipe: result sent=%d", sent ? 1 : 0);
            VexoraCrashTrace(eline);
        }
        if (!sent)
        {
            ResetRobloxPipe();
            return true;
        }
        state.pipeState = RobloxExecutor::PipeState::ReadHeader;
        state.pipeReadingHeader = true;
        state.pipeReadBuffer.assign(sizeof(uint32_t), '\0');
        state.pipeReadOffset = 0;
        state.pipeReadTarget = sizeof(uint32_t);
        if (!BeginRobloxPipeRead())
        {
            ResetRobloxPipe();
            return true;
        }
        if (state.pipeIoPending)
            return true;
    }
    return true;
}

#endif

int Run(const char* source, const char* name, char* error, int capacity, bool execute)
{
    auto fail = [error, capacity](const char* message)
    {
        if (error && capacity > 0)
            std::snprintf(error, capacity, "%s", message ? message : "Unknown runtime error");
        return 1;
    };

    if (!initialized || !source)
        return fail("Runtime is unavailable or script source is missing");
    if (error && capacity > 0)
        error[0] = '\0';

    try
    {
        RunState state;
        std::unique_ptr<lua_State, decltype(&lua_close)> vm(lua_newstate(Allocate, &state), lua_close);
        if (!vm)
            return fail("Unable to allocate Luau VM");
        lua_callbacks(vm.get())->userdata = &state;
        lua_callbacks(vm.get())->interrupt = Interrupt;

        if (execute)
        {
            lua_pushcfunction(vm.get(), Setup, "setup");
            if (lua_pcall(vm.get(), 0, 0, 0))
                return fail(lua_tostring(vm.get(), -1));
            luaL_sandboxthread(vm.get());
        }

        lua_pushcfunction(vm.get(), ErrorHandler, "error handler");
        const int errorHandler = lua_gettop(vm.get());
        auto bytecode = Luau::compile(source);
        if (luau_load(vm.get(), name ? name : "=Script", bytecode.data(), bytecode.size(), 0))
            return fail(lua_tostring(vm.get(), -1));
        if (execute && lua_pcall(vm.get(), 0, 0, errorHandler))
            return fail(lua_tostring(vm.get(), -1));
        return 0;
    }
    catch (const std::exception& exception)
    {
        return fail(exception.what());
    }
}
}

#ifdef _WIN32
static void WhitelistExecutableRange(uintptr_t start, size_t size)
{
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const uintptr_t pageSize = info.dwPageSize ? info.dwPageSize : 0x1000;
    if (!start || !size)
        return;
    uintptr_t current = start & ~(pageSize - 1);
    const uintptr_t end = (start + size + pageSize - 1) & ~(pageSize - 1);
    int seen = 0, ok = 0, failed = 0;
    DWORD firstError = 0;
    for (; current < end; current += pageSize)
    {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<LPCVOID>(current), &region, sizeof(region)))
            continue;
        if (region.State != MEM_COMMIT)
            continue;
        const DWORD protect = region.Protect & 0xFF;
        if (protect != PAGE_EXECUTE && protect != PAGE_EXECUTE_READ &&
            protect != PAGE_EXECUTE_READWRITE && protect != PAGE_EXECUTE_WRITECOPY)
            continue;
        ++seen;
        DWORD oldProtect = 0;
        if (VirtualProtect(reinterpret_cast<LPVOID>(current), pageSize,
                PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            DWORD restoreProtect = 0;
            if (VirtualProtect(reinterpret_cast<LPVOID>(current), pageSize,
                    protect, &restoreProtect))
                ++ok;
            else
                ++failed;
        }
        else
        {
            ++failed;
            if (!firstError)
                firstError = GetLastError();
        }
    }
    char line[192]{};
    std::snprintf(line, sizeof(line), "whitelist: start=0x%llx size=0x%llx seen=%d ok=%d failed=%d err=%lu",
        static_cast<unsigned long long>(start), static_cast<unsigned long long>(size), seen, ok, failed,
        static_cast<unsigned long>(firstError));
    VTRACE(line);
}
#endif

#ifdef _WIN32
extern "C" int __stdcall _CRT_INIT(void* hinst, unsigned long reason, void* reserved);

static void RegisterManualMapExceptionTable(uintptr_t moduleBase)
{
    if (!moduleBase)
        return;
    wchar_t loadedPath[MAX_PATH]{};
    const DWORD loadedLength = GetModuleFileNameW(reinterpret_cast<HMODULE>(moduleBase), loadedPath, MAX_PATH);
    {
        char line[128]{};
        std::snprintf(line, sizeof(line), "seh: module=0x%llx loadedLen=%lu", static_cast<unsigned long long>(moduleBase), static_cast<unsigned long>(loadedLength));
        VTRACE(line);
    }
    // Loader-backed images already have their exception table registered.
    if (loadedLength != 0)
        return;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return;
    const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (!directory.VirtualAddress || directory.Size < sizeof(RUNTIME_FUNCTION))
        return;
    using RtlAddFunctionTableFn = BOOLEAN(WINAPI*)(PRUNTIME_FUNCTION, DWORD, DWORD64);
    auto addTable = reinterpret_cast<RtlAddFunctionTableFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlAddFunctionTable"));
    if (!addTable)
        return;
    const DWORD count = directory.Size / static_cast<DWORD>(sizeof(RUNTIME_FUNCTION));
    const BOOLEAN added = addTable(reinterpret_cast<PRUNTIME_FUNCTION>(moduleBase + directory.VirtualAddress), count, moduleBase);
    {
        char line[128]{};
        std::snprintf(line, sizeof(line), "seh: rva=0x%lx size=0x%lx count=%lu added=%d", static_cast<unsigned long>(directory.VirtualAddress),
            static_cast<unsigned long>(directory.Size), static_cast<unsigned long>(count), added ? 1 : 0);
        VTRACE(line);
    }
}

static bool ReadClientBool(uintptr_t address)
{
    __try
    {
        return *reinterpret_cast<const volatile uint8_t*>(address) != 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static void SyncRobloxLuauFlags(uintptr_t moduleBase)
{
    if (g_robloxProfile.fullFlagSync)
    {
        FFlag::LuauSaltedInterningTable.value = false;
        FFlag::LuauBufferCage.value = ReadClientBool(moduleBase + g_robloxProfile.flagBufferCage);
        FFlag::LuauGcTraceUdata.value = ReadClientBool(moduleBase + g_robloxProfile.flagGcTraceUdata);
        FFlag::LuauRuntimeFeedback.value = false;
        FFlag::LuauIsYieldableSimplify.value = false;
        FFlag::LuauLoadExplicitGcDisable.value = false;
        DFFlag::LuauGcHeapShrinkFix.value = false;
        FFlag::LuauExperimentalIfLocalSyntax.value = false;
        FFlag::LuauExperimentalWhileLocalSyntax.value = false;
        char line[192]{};
        std::snprintf(line, sizeof(line), "flags(742): salted=0 buffercage=%d gctrace=%d",
            FFlag::LuauBufferCage.value ? 1 : 0, FFlag::LuauGcTraceUdata.value ? 1 : 0);
        VTRACE(line);
        return;
    }
    const bool salted = ReadClientBool(moduleBase + g_robloxProfile.flagSalted);
    FFlag::LuauSaltedInterningTable.value = salted;
    char line[160]{};
    std::snprintf(line, sizeof(line), "flags(one): salted=%d", FFlag::LuauSaltedInterningTable.value ? 1 : 0);
    VTRACE(line);
}
#endif

#ifdef _WIN32
static DWORD WINAPI ModuleHeartbeatThread(LPVOID);
static volatile LONG g_serviceThreadStarted = 0;
typedef VOID (CALLBACK* VexoraTimerProc)(PVOID, BOOLEAN);
static VOID CALLBACK ServiceTimerProc(PVOID, BOOLEAN)
{
    VexoraRuntime_Heartbeat();
}
static void EnsureServiceThread()
{
    if (InterlockedCompareExchange(&g_serviceThreadStarted, 1, 0) != 0)
        return;
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (!kernel)
        kernel = GetModuleHandleW(L"kernelbase.dll");
    typedef BOOL (WINAPI* VexoraCreateTimerQueueTimerFn)(PHANDLE, HANDLE, VexoraTimerProc, PVOID, DWORD, DWORD, ULONG);
    auto createTimer = kernel ? reinterpret_cast<VexoraCreateTimerQueueTimerFn>(
        GetProcAddress(kernel, "CreateTimerQueueTimer")) : nullptr;
    HANDLE timer = nullptr;
    if (createTimer && createTimer(&timer, nullptr, ServiceTimerProc, nullptr, 10, 5, 0))
    {
        VTRACE("service: timer created");
        VexoraCrashTrace("svc: timer created");
    }
    else
    {
        char line[96]{};
        std::snprintf(line, sizeof(line), "service: CreateTimerQueueTimer failed err=%lu",
            static_cast<unsigned long>(GetLastError()));
        VTRACE(line);
    }
}
#endif

int VEXORA_CALL VexoraRuntime_Initialize()
{
#ifdef _WIN32
    static volatile LONG initState = 0;
    const LONG previous = InterlockedCompareExchange(&initState, 1, 0);
    if (previous == 2)
        return 0;
    if (previous == 1)
    {
        while (InterlockedCompareExchange(&initState, 2, 2) == 1)
            SwitchToThread();
        return 0;
    }
#endif
    VTRACE("initialize: enter");
#ifdef _WIN32
    static bool vehInstalled = false;
    if (!vehInstalled)
    {
        vehInstalled = true;
        AddVectoredExceptionHandler(1, VexoraVeh);
        VexoraCrashTrace("=== initialize: VEH installed ===");
    }
#endif
#ifdef _WIN32
    if (!g_vexoraModuleBase)
    {
        MEMORY_BASIC_INFORMATION moduleInfo{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(&VexoraRuntime_Initialize), &moduleInfo, sizeof(moduleInfo)))
            g_vexoraModuleBase = reinterpret_cast<uintptr_t>(moduleInfo.AllocationBase);
    }
    {
        char b[96]{};
        std::snprintf(b, sizeof(b), "init: base=0x%llx", static_cast<unsigned long long>(g_vexoraModuleBase));
        VexoraCrashTrace(b);
    }
    RegisterManualMapExceptionTable(g_vexoraModuleBase);
    VexoraCrashTrace("init: exception table registered");
    wchar_t modulePath[MAX_PATH]{};
    const bool manuallyMapped = !g_vexoraModuleBase ||
        GetModuleFileNameW(reinterpret_cast<HMODULE>(g_vexoraModuleBase), modulePath, MAX_PATH) == 0;
    if (manuallyMapped && !g_vexoraDllMainCalled)
    {
        const int crtResult = _CRT_INIT(reinterpret_cast<void*>(g_vexoraModuleBase), 1, nullptr);
        char line[128]{};
        std::snprintf(line, sizeof(line), "crt: _CRT_INIT result=%d", crtResult);
        VTRACE(line);
    }
    uintptr_t robloxBase = FindModuleBase(L"RobloxPlayerBeta.exe");
    if (!robloxBase)
        robloxBase = FindModuleBase(L"RobloxPlayerBeta.dll");
    if (robloxBase)
    {
        SelectRobloxProfile(robloxBase);
        Offsets::UseRobloxAddresses(robloxBase, g_robloxProfile.nilObject, g_robloxProfile.dummyNode,
            g_robloxProfile.luauExecute, g_robloxProfile.opcodeTable, g_robloxProfile.freeProto);
        SyncRobloxLuauFlags(robloxBase);
        VexoraCrashTrace("init: profile+flags done");
        g_robloxExec.moduleBase = robloxBase;
        if (g_vexoraShellcodePage)
            WhitelistExecutableRange(g_vexoraShellcodePage, 0x1000);
        if (g_vexoraModuleBase)
        {
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_vexoraModuleBase);
            if (dos->e_magic == IMAGE_DOS_SIGNATURE)
            {
                const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
                    g_vexoraModuleBase + dos->e_lfanew);
                if (nt->Signature == IMAGE_NT_SIGNATURE)
                    WhitelistExecutableRange(g_vexoraModuleBase, nt->OptionalHeader.SizeOfImage);
            }
        }
    }
    else
    {
        Offsets::UseStandaloneStorage();
    }
#else
    Offsets::UseStandaloneStorage();
#endif
    initialized = true;
    VexoraCrashTrace("init: returning");
    // InitializeRobloxBridge(); // bypassed for manual-map/CRT-free path
    VTRACE("initialize: done");
#ifdef _WIN32
    VexoraCrashTrace("init: before svc");
    // Only the hooked Heartbeat job thread services the pipe: executing Lua on
    // a timer-pool / worker thread races with the game's Lua state.
    VexoraCrashTrace("init: svc disabled");
    VexoraCrashTrace("init: after svc");
    InterlockedExchange(&initState, 2);
    VexoraCrashTrace("init: exchanged");
#endif
    return 0;
}

#ifdef _WIN32
static std::mutex g_heartbeatLock;
static DWORD WINAPI ModuleHeartbeatThread(LPVOID)
{
    VexoraCrashTrace("svc: thread entered");
    VTRACE("service: thread started");
    for (;;)
    {
        VexoraRuntime_Heartbeat();
        Sleep(5);
    }
    return 0;
}

static bool LoadedAsModuleDll(HMODULE module)
{
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(module, path, MAX_PATH))
        return false;
    const size_t length = std::wcslen(path);
    static constexpr wchar_t suffix[] = L"module.dll";
    const size_t suffixLength = (sizeof(suffix) / sizeof(suffix[0])) - 1;
    return length >= suffixLength && _wcsicmp(path + length - suffixLength, suffix) == 0;
}
#endif

void VEXORA_CALL VexoraRuntime_Heartbeat();

int RobloxVexoraPoll(lua_State*)
{
    static volatile LONG pollCalls = 0;
    const LONG call = InterlockedIncrement(&pollCalls);
    if (call <= 5 || (call % 240) == 0)
    {
        char line[64]{};
        std::snprintf(line, sizeof(line), "vexora_poll call=%ld", static_cast<long>(call));
        VTRACE(line);
    }
    VexoraRuntime_Heartbeat();
    return 0;
}

bool BlockingPipeConnect(HANDLE pipe)
{
    if (ConnectNamedPipe(pipe, nullptr))
        return true;
    return GetLastError() == ERROR_PIPE_CONNECTED;
}

bool BlockingPipeReadExact(HANDLE pipe, void* buffer, DWORD size)
{
    uint8_t* cursor = static_cast<uint8_t*>(buffer);
    DWORD total = 0;
    while (total < size)
    {
        DWORD got = 0;
        if (!ReadFile(pipe, cursor + total, size - total, &got, nullptr) || got == 0)
            return false;
        total += got;
    }
    return true;
}

void StartRobloxPollLoop()
{
    auto& st = g_robloxExec;
    if (st.pollLoopStarted || !st.stateReady || !st.mainState)
        return;
    if (GetEnvironmentVariableA("VEXORA_POLL_BLOCK", nullptr, 0) > 0)
    {
        st.pollLoopStarted = true;
        ResetRobloxPipe();
        VTRACE("poll: blocking sync server start");
        for (;;)
        {
            wchar_t pipeName[128]{};
            swprintf_s(pipeName, L"%c%c.%cpipe%cVexoraRoblox-%lu", (wchar_t)92, (wchar_t)92, (wchar_t)92, (wchar_t)92, static_cast<unsigned long>(GetCurrentProcessId()));
            HANDLE pipe = CreateNamedPipeW(pipeName,
                PIPE_ACCESS_DUPLEX,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, nullptr);
            if (pipe == INVALID_HANDLE_VALUE) { VTRACE("poll: sync create failed"); Sleep(25); continue; }
            VTRACE("poll: sync waiting client");
            if (!BlockingPipeConnect(pipe))
            {
                VTRACE("poll: sync connect failed");
                CloseHandle(pipe);
                Sleep(10);
                continue;
            }
            VTRACE("poll: sync client connected");
            if (!SendPipeFrame(pipe, 4, "1.0.0"))
            {
                VTRACE("poll: sync ready failed");
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
                continue;
            }
            VTRACE("poll: sync ready sent");
            for (;;)
            {
                uint32_t length = 0;
                if (!BlockingPipeReadExact(pipe, &length, sizeof(length)))
                {
                    VTRACE("poll: sync read header done/eof");
                    break;
                }
                VTRACE("poll: sync got header");
                length &= 0x7fffffffu;
                if (length > 1024u * 1024u)
                    break;
                std::string source(length, '\0');
                if (length && !BlockingPipeReadExact(pipe, source.data(), length))
                    break;
                RobloxScriptRequest request;
                request.source = std::move(source);
                request.pipe = pipe;
                request.validateOnly = false;
                ExecuteRobloxRequestSafe(request);
                if (!SendPipeFrame(pipe, request.result ? 3 : 2,
                        request.result ? request.error : std::string()))
                    break;
                VTRACE("poll: sync request served");
            }
            FlushFileBuffers(pipe);
            DisconnectNamedPipe(pipe);
            CloseHandle(pipe);
        }
    }
    lua_State* main = st.mainState;
    if (!IsReadableRange(reinterpret_cast<uintptr_t>(main), sizeof(lua_State)) ||
        main->tt != LUA_TTHREAD || !main->global)
        return;
    const int mainTop = lua_gettop(main);
    VexoraGcPause gcPause(main);
    lua_pushcclosure(main, RobloxVexoraPoll, "__vexora_poll", 0);
    lua_setfield(main, LUA_GLOBALSINDEX, "__vexora_poll");
    if (st.sharedEnvRef > 0)
    {
        lua_rawgeti(main, LUA_REGISTRYINDEX, st.sharedEnvRef);
        lua_pushcclosure(main, RobloxVexoraPoll, "__vexora_poll", 0);
        lua_setfield(main, -2, "__vexora_poll");
        lua_pop(main, 1);
    }
    static const char kPollBootstrap[] =
        "local p = __vexora_poll\n"
        "if type(task) == 'table' and type(task.spawn) == 'function' then\n"
        "  task.spawn(function()\n"
        "    pcall(p)\n"
        "    while true do\n"
        "      task.wait(0.05)\n"
        "      pcall(p)\n"
        "    end\n"
        "  end)\n"
        "end\n";
    std::string bytecode = CompileRobloxSource(kPollBootstrap);
    if (bytecode.empty() || static_cast<unsigned char>(bytecode[0]) == 0)
    {
        VTRACE("poll: compile failed");
        lua_settop(main, mainTop);
        return;
    }
    lua_State* thread = lua_newthread(main);
    if (!thread)
    {
        VTRACE("poll: thread failed");
        lua_settop(main, mainTop);
        return;
    }
    if (st.sharedEnvRef > 0)
    {
        lua_rawgeti(thread, LUA_REGISTRYINDEX, st.sharedEnvRef);
        lua_replace(thread, LUA_GLOBALSINDEX);
        lua_setsafeenv(thread, LUA_GLOBALSINDEX, 0);
    }
    else
        luaL_sandboxthread(thread);
    if (thread->userdata)
    {
        thread->userdata->Identity = 8;
        thread->userdata->Capabilities = st.maxCapabilities;
    }
    ResetRobloxScheduler(thread);
    if (luau_load(thread, "=VexoraPoll", bytecode.data(), bytecode.size(), 0) != 0)
    {
        VTRACE("poll: load failed");
        lua_settop(main, mainTop);
        return;
    }
    const TValue* object = luaA_toobject(thread, -1);
    if (object && ttisfunction(object))
        SetProtoCapabilities(clvalue(object)->l.p);
    const int result = lua_pcall(thread, 0, 0, 0);
    if (result != 0)
    {
        const char* message = lua_tostring(thread, -1);
        VTRACE(message ? message : "poll: pcall failed");
    }
    else
    {
        st.pollLoopStarted = true;
        VTRACE("poll: loop scheduled");
    }
    lua_settop(main, mainTop);
}

void VEXORA_CALL VexoraRuntime_Heartbeat()
{
#ifdef _WIN32
    static unsigned heartbeatTicks = 0;
    const unsigned tick = ++heartbeatTicks;
    if (tick == 1u)
    {
        char hl[80]{};
        std::snprintf(hl, sizeof(hl), "hb: first enter tid=%lu", static_cast<unsigned long>(GetCurrentThreadId()));
        VexoraCrashTrace(hl);
    }
    if ((tick % 240u) == 0u)
    {
        char line[64]{};
        std::snprintf(line, sizeof(line), "hb pre-lock ticks=%u", tick);
        VTRACE(line);
    }
    if (tick <= 8u)
    {
        char line[64]{};
        std::snprintf(line, sizeof(line), "hb tick=%u", tick);
        VexoraCrashTrace(line);
    }
    std::unique_lock<std::mutex> guard(g_heartbeatLock, std::try_to_lock);
    if (!guard.owns_lock())
    {
        if ((tick % 240u) == 0u)
            VTRACE("hb lock busy");
        return;
    }
    if ((tick % 240u) == 0u)
    {
        char line[64]{};
        std::snprintf(line, sizeof(line), "heartbeat ticks=%u", tick);
        VTRACE(line);
    }
    PollRobloxPipe();
    if (g_robloxExec.stateReady && !g_robloxExec.pollLoopStarted)
        StartRobloxPollLoop();
    if ((tick % 240u) == 0u)
    {
        VTRACE("hb poll done");
        char line[64]{};
        std::snprintf(line, sizeof(line), "hb alive tick=%u", tick);
        VexoraCrashTrace(line);
    }
#endif
}

void VEXORA_CALL VexoraRuntime_Shutdown()
{
    logger = nullptr;
    initialized = false;
}

void VEXORA_CALL VexoraRuntime_SetLogCallback(VexoraLogCallback callback)
{
    logger = callback;
}

int VEXORA_CALL VexoraRuntime_ExecuteScript(const char* source, const char* name, char* error, int capacity)
{
    return Run(source, name, error, capacity, true);
}

int VEXORA_CALL VexoraRuntime_ValidateSyntax(const char* source, char* error, int capacity)
{
    return Run(source, "=Script", error, capacity, false);
}

int VEXORA_CALL VexoraRuntime_GetVersion(int* major, int* minor, int* patch)
{
    if (major) *major = VEXORA_RUNTIME_VERSION_MAJOR;
    if (minor) *minor = VEXORA_RUNTIME_VERSION_MINOR;
    if (patch) *patch = VEXORA_RUNTIME_VERSION_PATCH;
    return 0;
}

// Roblox bridge status for diagnostics. Returns 0 when RobloxPlayerBeta is the
// host process and the luaL_loadstring hook was installed, 1 when Roblox is
// present but the pattern/hook failed, and 2 when not running inside Roblox.
// The detail string (UTF-8) is written to the caller's buffer.
int VEXORA_CALL VexoraRuntime_RobloxStatus(char* detail, int detailCapacity)
{
    std::lock_guard<std::mutex> guard(g_roblox.lock);
    if (detail && detailCapacity > 0)
    {
        const char* message = g_roblox.detail.empty()
            ? (g_roblox.active ? "Roblox bridge active." : "Roblox bridge has not been attempted.")
            : g_roblox.detail.c_str();
        std::snprintf(detail, static_cast<size_t>(detailCapacity), "%s", message);
    }
    if (!g_roblox.moduleBase)
        return 2;
    return g_roblox.hooked ? 0 : 1;
}

#ifdef _WIN32
// Loading this DLL into RobloxPlayerBeta.exe via the threadless vtable path
// triggers the Roblox bridge on process attach, so the luaL_loadstring detour
// is in place before the next script is compiled. In the standalone host no
// Roblox module is present and the bridge is a no-op.
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        VexoraCrashTrace("dllmain: attach");
        DisableThreadLibraryCalls(module);
        g_vexoraModuleBase = reinterpret_cast<uintptr_t>(module);
        g_vexoraDllMainCalled = true;
        if (GetModuleHandleW(L"RobloxPlayerBeta.dll") || GetModuleHandleW(L"RobloxPlayerBeta.exe"))
        {
            VexoraRuntime_Initialize();
            VexoraCrashTrace("dllmain: init returned");
            EnsureServiceThread();
            VexoraCrashTrace("dllmain: service thread ensured");
        }
    }
    return TRUE;
}
#endif
