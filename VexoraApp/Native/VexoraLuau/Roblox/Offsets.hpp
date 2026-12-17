#pragma once

#include <cstdint>
#include <cstddef>

// Runtime-selectable addresses for the few Lua VM globals that Roblox exposes
// as static objects/functions. Standalone execution uses Vexora-owned dummy
// objects; inside RobloxPlayerBeta the matching client addresses are installed.
struct lua_State;

namespace VexoraLuauOffsetsStorage
{
alignas(16) inline unsigned char nilValue[16] = {};
alignas(16) inline unsigned char dummyNode[96] = {};
}

namespace Offsets
{
namespace Luau
{
inline uintptr_t LuaO_NilObject = reinterpret_cast<uintptr_t>(VexoraLuauOffsetsStorage::nilValue);
inline uintptr_t LuaH_DummyNode = reinterpret_cast<uintptr_t>(VexoraLuauOffsetsStorage::dummyNode);
inline uintptr_t Luau_Execute = 0;
inline uintptr_t OpcodeLookupTable = 0;
inline constexpr unsigned OpcodeWireMultiplier = 227;
}

inline uintptr_t luaF_freeproto = 0;

inline void UseStandaloneStorage()
{
    Luau::LuaO_NilObject = reinterpret_cast<uintptr_t>(VexoraLuauOffsetsStorage::nilValue);
    Luau::LuaH_DummyNode = reinterpret_cast<uintptr_t>(VexoraLuauOffsetsStorage::dummyNode);
    Luau::Luau_Execute = 0;
    Luau::OpcodeLookupTable = 0;
    luaF_freeproto = 0;
}

inline void UseRobloxAddresses(uintptr_t moduleBase, uintptr_t nilObject, uintptr_t dummyNode,
    uintptr_t execute, uintptr_t lookupTable, uintptr_t freeProto)
{
    if (!moduleBase)
    {
        UseStandaloneStorage();
        return;
    }
    Luau::LuaO_NilObject = moduleBase + nilObject;
    Luau::LuaH_DummyNode = moduleBase + dummyNode;
    Luau::Luau_Execute = moduleBase + execute;
    Luau::OpcodeLookupTable = moduleBase + lookupTable;
    luaF_freeproto = freeProto ? moduleBase + freeProto : 0;
}

inline void UseRobloxStorage(uintptr_t moduleBase)
{
    // Legacy 0.751 (version-dd5930ab197f4590) fallback profile.
    UseRobloxAddresses(moduleBase, 0x6C1B2C8, 0x6C1B180, 0x24F7560, 0x77E8880, 0x2552440);
}
}

namespace Roblox
{
inline void Luau_Execute(lua_State* L)
{
    if (Offsets::Luau::Luau_Execute)
        reinterpret_cast<void(__fastcall*)(lua_State*)>(Offsets::Luau::Luau_Execute)(L);
}
}
