#pragma once

#if defined(_M_X64) || defined(__x86_64__)
#define VEXORA_CALL __cdecl
#else
#define VEXORA_CALL __stdcall
#endif

#ifdef VEXORA_RUNTIME_EXPORTS
#define VEXORA_API __declspec(dllexport)
#else
#define VEXORA_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ---------- Initialization / Shutdown ----------
VEXORA_API int VEXORA_CALL VexoraRuntime_Initialize(void);
VEXORA_API void VEXORA_CALL VexoraRuntime_Shutdown(void);
// Called from the injected Roblox Heartbeat hook to drain queued scripts on
// the game thread.
VEXORA_API void VEXORA_CALL VexoraRuntime_Heartbeat(void);

// ---------- Luau Script Execution ----------
// Compiles and executes a Luau script string.
// Returns 0 on success, non-zero on error.
// errorMessage buffer receives error text on failure.
VEXORA_API int VEXORA_CALL VexoraRuntime_ExecuteScript(
    const char* scriptSource,
    const char* scriptName,
    char* errorMessage,
    int errorMessageMaxLen
);

// ---------- Luau Syntax Validation ----------
// Validates script syntax without executing.
// Returns 0 if valid, non-zero if errors found.
VEXORA_API int VEXORA_CALL VexoraRuntime_ValidateSyntax(
    const char* scriptSource,
    char* errorMessage,
    int errorMessageMaxLen
);

// ---------- Logging Callback ----------
typedef void (VEXORA_CALL *VexoraLogCallback)(
    const char* message,
    int level  // 0=Info, 1=Warning, 2=Error
);

VEXORA_API void VEXORA_CALL VexoraRuntime_SetLogCallback(VexoraLogCallback callback);

// ---------- Version ----------
VEXORA_API int VEXORA_CALL VexoraRuntime_GetVersion(int* major, int* minor, int* patch);

// ---------- Roblox bridge ----------
// When this DLL is loaded into RobloxPlayerBeta.exe, loading it locates
// luaL_loadstring by pattern scan and installs a detour to capture the Lua
// state and register executor globals. Returns 0 when active (hooked), 1 when
// Roblox is present but the scan/hook failed, 2 when not inside Roblox.
VEXORA_API int VEXORA_CALL VexoraRuntime_RobloxStatus(char* detail, int detailCapacity);

#ifdef __cplusplus
}
#endif

