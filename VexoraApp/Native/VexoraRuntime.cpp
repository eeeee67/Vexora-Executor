#include "VexoraRuntime.h"
#include "Luau/Compiler.h"
#include "lua.h"
#include "lualib.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>

using Clock = std::chrono::steady_clock;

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

int Print(lua_State* vm)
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
        logger(buffer, 0);
    return 0;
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

    for (const char* name : {"print", "warn"})
    {
        lua_pushcfunction(vm, Print, name);
        lua_setglobal(vm, name);
    }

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

        auto bytecode = Luau::compile(source);
        if (luau_load(vm.get(), name ? name : "=Script", bytecode.data(), bytecode.size(), 0))
            return fail(lua_tostring(vm.get(), -1));
        if (execute && lua_pcall(vm.get(), 0, 0, 0))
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
    if (major) *major = 1;
    if (minor) *minor = 1;
    if (patch) *patch = 0;
    return 0;
}
