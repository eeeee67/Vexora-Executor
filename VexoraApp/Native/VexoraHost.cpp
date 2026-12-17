#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "VexoraRuntime.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>

namespace
{
HANDLE pipe = INVALID_HANDLE_VALUE;

bool Transfer(void* data, DWORD size, bool write)
{
    auto* cursor = static_cast<char*>(data);
    while (size != 0)
    {
        DWORD transferred = 0;
        BOOL ok = write
            ? WriteFile(pipe, cursor, size, &transferred, nullptr)
            : ReadFile(pipe, cursor, size, &transferred, nullptr);
        if (!ok || transferred == 0)
            return false;
        cursor += transferred;
        size -= transferred;
    }
    return true;
}

bool Send(uint32_t type, const char* text)
{
    uint32_t header[] = {type, static_cast<uint32_t>(std::strlen(text))};
    return Transfer(header, sizeof(header), true)
        && Transfer(const_cast<char*>(text), header[1], true);
}

void VEXORA_CALL Log(const char* message, int)
{
    Send(1, message);
}

int Run(HMODULE runtime)
{
    const auto initialize = reinterpret_cast<decltype(&VexoraRuntime_Initialize)>(
        GetProcAddress(runtime, "VexoraRuntime_Initialize"));
    const auto shutdown = reinterpret_cast<decltype(&VexoraRuntime_Shutdown)>(
        GetProcAddress(runtime, "VexoraRuntime_Shutdown"));
    const auto setLog = reinterpret_cast<decltype(&VexoraRuntime_SetLogCallback)>(
        GetProcAddress(runtime, "VexoraRuntime_SetLogCallback"));
    const auto execute = reinterpret_cast<decltype(&VexoraRuntime_ExecuteScript)>(
        GetProcAddress(runtime, "VexoraRuntime_ExecuteScript"));
    const auto validate = reinterpret_cast<decltype(&VexoraRuntime_ValidateSyntax)>(
        GetProcAddress(runtime, "VexoraRuntime_ValidateSyntax"));
    const auto getVersion = reinterpret_cast<decltype(&VexoraRuntime_GetVersion)>(
        GetProcAddress(runtime, "VexoraRuntime_GetVersion"));

    if (!initialize || !shutdown || !setLog || !execute || !validate || !getVersion || initialize() != 0)
        return Send(3, "Runtime initialization failed") ? 0 : 1;

    setLog(Log);
    int status = 0;
    int major = 0, minor = 0, patch = 0;
    getVersion(&major, &minor, &patch);
    char ready[64];
    std::snprintf(ready, sizeof(ready), "%d.%d.%d", major, minor, patch);
    if (!Send(4, ready))
        status = 1;
    uint32_t size = 0;
    while (status == 0 && Transfer(&size, sizeof(size), false))
    {
        const bool syntaxOnly = (size & 0x80000000u) != 0;
        size &= 0x7fffffffu;
        if (size > 1024 * 1024)
        {
            status = 1;
            break;
        }
        std::string source(size, '\0');
        if (!Transfer(source.data(), size, false))
        {
            status = 1;
            break;
        }
        char error[4096]{};
        int result = 1;
        if (source.find('\0') == std::string::npos)
            result = syntaxOnly ? validate(source.c_str(), error, sizeof(error))
                                : execute(source.c_str(), "=Script", error, sizeof(error));
        if (!Send(result ? 3 : 2, result ? (*error ? error : "Invalid script source") : ""))
            status = 1;
    }
    shutdown();
    return status;
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2 || std::wcsncmp(argv[1], L"Vexora-", 7) != 0 || std::wcslen(argv[1]) != 39)
        return 2;

    std::wstring endpoint = L"\\\\.\\pipe\\";
    endpoint += argv[1];
    pipe = CreateFileW(endpoint.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE)
        return 3;

    wchar_t path[32768];
    DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    HMODULE runtime = nullptr;
    if (length && length < std::size(path))
    {
        std::wstring dll(path, length);
        dll.resize(dll.find_last_of(L'\\') + 1);
        dll += L"VexoraRuntime.dll";
        runtime = LoadLibraryExW(dll.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    }

    const int result = runtime ? Run(runtime)
        : (Send(3, "Unable to load VexoraRuntime.dll") ? 0 : 4);
    if (runtime)
        FreeLibrary(runtime);
    CloseHandle(pipe);
    return result;
}
