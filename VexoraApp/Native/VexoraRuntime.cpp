#include "VexoraRuntime.h"
#include "Luau/Compiler.h"
#include "lua.h"
#include "lualib.h"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using Clock = std::chrono::steady_clock;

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

bool ReadTextSection(uintptr_t base, std::vector<uint8_t>& text, uintptr_t& textBase)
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
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i)
    {
        IMAGE_SECTION_HEADER header{};
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(sectionList + i * sizeof(header)),
                &header, sizeof(header), nullptr))
            continue;
        char name[9]{};
        std::memcpy(name, header.Name, 8);
        if (_stricmp(name, ".text") != 0)
            continue;
        const size_t size = header.Misc.VirtualSize ? header.Misc.VirtualSize : header.SizeOfRawData;
        if (!size || size > 0x04000000)
            return false;
        textBase = base + header.VirtualAddress;
        text.resize(size);
        SIZE_T read = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(textBase), text.data(),
            text.size(), &read) && read == text.size();
    }
    return false;
}

// Scans for the Luau `luaL_loadstring(lua_State* L, const char* source)`
// prologue shape used by RobloxPlayerBeta. The exact signature varies by
// version, so this matches the common Luau compiler prologue and returns the
// first candidate.
uintptr_t FindLuaLoadString(const std::vector<uint8_t>& text, uintptr_t textBase)
{
    for (size_t i = 0; i + 8 <= text.size(); ++i)
    {
        // 48 89 54 24 ??   mov [rsp+??], rdx  (save source)
        // 48 8B DA         mov rbx, rdx
        if (text[i] == 0x48 && text[i + 1] == 0x89 && text[i + 2] == 0x54 && text[i + 3] == 0x24 &&
            (text[i + 4] & 0x80) && text[i + 5] == 0x48 && text[i + 6] == 0x8B && text[i + 7] == 0xDA)
            return textBase + i;
    }
    return 0;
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
    uintptr_t module = FindModuleBase(L"RobloxPlayerBeta.dll");
    if (!module)
        module = FindModuleBase(L"RobloxPlayerBeta.exe");
    if (!module)
    {
        g_roblox.detail = "RobloxPlayerBeta is not loaded in this process.";
        return;
    }
    g_roblox.moduleBase = module;
    std::vector<uint8_t> text;
    uintptr_t textBase = 0;
    if (!ReadTextSection(module, text, textBase))
    {
        g_roblox.detail = "Could not read RobloxPlayerBeta's .text section.";
        return;
    }
    const uintptr_t loadString = FindLuaLoadString(text, textBase);
    if (!loadString)
    {
        g_roblox.detail = "luaL_loadstring pattern was not found in this Roblox version.";
        return;
    }
    g_roblox.loadString = loadString;
    g_roblox.active = true;
    uintptr_t trampoline = 0;
    if (InstallDetour(loadString, reinterpret_cast<uintptr_t>(&RobloxLoadStringHook), trampoline))
    {
        g_originalLoadString = reinterpret_cast<LuaLoadStringFn>(trampoline);
        g_roblox.hookTrampoline = trampoline;
        g_roblox.hookTarget = loadString;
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

int VEXORA_CALL VexoraRuntime_Initialize()
{
    initialized = true;
    InitializeRobloxBridge();
    return 0;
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
        DisableThreadLibraryCalls(module);
        if (GetModuleHandleW(L"RobloxPlayerBeta.dll") || GetModuleHandleW(L"RobloxPlayerBeta.exe"))
            InitializeRobloxBridge();
    }
    return TRUE;
}
#endif
