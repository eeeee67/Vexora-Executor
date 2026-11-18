// VexoraHost.exe
// Windows host process that loads VexoraRuntime.dll and provides
// named-pipe IPC for script execution requests.
//
// This is a separate host process (VexoraApp launches it as needed)
// so the .NET GUI application does not need to directly load native code.
//
// Usage: VexoraHost.exe [pipeName]
//   pipeName: Optional named pipe path. Defaults to \\.\pipe\VexoraIPC.

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <conio.h>
#include <vector>
#include <string>

#pragma comment(lib, "rpcrt4.lib")

// ============================================================================
// Protocol Message Types (must match C# NamedPipeClient.MessageType enum)
// ============================================================================

enum MessageType : uint32_t
{
    MSG_TYPE_LOG       = 1,    // [host] -> [client] Diagnostic log
    MSG_TYPE_EXEC_START = 2,   // [client] -> [host] Execute script request
    MSG_TYPE_EXEC_RESULT = 3,  // [host] -> [client] Script execution result
    MSG_TYPE_EXEC_ERROR = 4,   // [host] -> [client] Script execution error
    MSG_TYPE_DLL_LOADED = 5,   // [host] -> [client] DLL loaded confirmation
    MSG_TYPE_DLL_UNLOADED = 6, // [host] -> [client] DLL unloaded confirmation
    MSG_TYPE_DLL_LOAD_FAILED = 7, // [host] -> [client] DLL load failure
    MSG_TYPE_PING       = 8,   // [any] -> [any] Heartbeat
    MSG_TYPE_PONG       = 9,   // [any] -> [any] Heartbeat response
    MSG_TYPE_ERROR      = 10,  // [host] -> [client] Generic error
    MSG_TYPE_STREAM     = 11,  // [host] -> [client] Streaming output
};

// ============================================================================
// Simple JSON String Builder (minimal - no escaping needed for our use case)
// ============================================================================

static void AppendJson(StringBuilder& sb, const char* key, const char* value)
{
    sb.Append(key);
    sb.Append("\":\"");
    sb.Append(value);
    sb.Append("\",");
}

static void AppendJsonNum(StringBuilder& sb, const char* key, int value)
{
    sb.Append(key);
    sb.Append(":");
    sb.Append(std::to_string(value));
    sb.Append(",");
}

// ============================================================================
// Named Pipe Server using Windows named pipes (CreateNamedPipe)
// ============================================================================

class NamedPipeServer
{
    HANDLE m_pipe;
    bool m_running;

public:
    NamedPipeServer()
        : m_pipe(INVALID_HANDLE_VALUE), m_running(false)
    {
    }

    bool Start(const char* pipeName, bool clientFirst = true)
    {
        m_running = true;

        // Create a named pipe for local IPC
        m_pipe = CreateFileA(
            pipeName,
            GENERIC_READ | GENERIC_WRITE,
            0,              // no shared access
            nullptr,        // default security attributes
            OPEN_EXISTING,  // opens existing pipe
            0,              // attribute flags and flags
            nullptr);       // no template file

        if (m_pipe == INVALID_HANDLE_VALUE)
        {
            DWORD err = GetLastError();
            printf("Failed to connect to named pipe '%s' (error %lu)\n", pipeName, err);
            m_running = false;
            return false;
        }

        // If we're the server and client should connect first, wait for connection
        // (In our design, VexoraApp connects first, then host starts listening)
        if (clientFirst)
        {
            // Wait for client to connect - will get error if nobody connected yet
            // The client connects first, then host starts
        }

        return m_running;
    }

    void Stop()
    {
        m_running = false;
        if (m_pipe != INVALID_HANDLE_VALUE)
        {
            CloseHandle(m_pipe);
            m_pipe = INVALID_HANDLE_VALUE;
        }
    }

    bool IsRunning() const { return m_running && m_pipe != INVALID_HANDLE_VALUE; }

    // Send a message with type and payload
    bool SendMessage(uint32_t type, const char* payload)
    {
        if (!IsRunning() || m_pipe == INVALID_HANDLE_VALUE)
            return false;

        // Build simple JSON-like message: {"type":N,"payload":"..."}
        // Using fixed-size buffer for simplicity
        char buffer[256];
        snprintf(buffer, sizeof(buffer), "{\"type\":%u", type);

        if (payload && payload[0] != '\0')
        {
            strncat_s(buffer, sizeof(buffer), ",\"payload\":\"", _TRUNCATE);
            strncat_s(buffer, sizeof(buffer), payload, _TRUNCATE);
            strncat_s(buffer, sizeof(buffer), "\"}", _TRUNCATE);
        }
        else
        {
            strncat_s(buffer, sizeof(buffer), "}", _TRUNCATE);
        }

        DWORD written;
        BOOL ok = WriteFile(m_pipe, buffer, (DWORD)strlen(buffer), &written, nullptr);
        return ok != 0;
    }

    // Send just a type number
    bool SendType(uint32_t type)
    {
        return SendMessage(type, nullptr);
    }
};

// ============================================================================
// VexoraRuntime Management
// ============================================================================

static HMODULE g_runtimeDll = nullptr;
static bool g_runtimeLoaded = false;
static bool g_running = true;

// ============================================================================
// Log callback that forwards to our internal log AND IPC
// ============================================================================

static NamedPipeServer* g_pipeServer = nullptr;

static void VexoraLogCallback(const char* message, int level)
{
    const char* levelStr = (level == 0) ? "INFO" : (level == 1) ? "WARN" : "ERROR";

    // Forward to IPC if pipe server is available
    if (g_pipeServer)
    {
        char msg[256];
        snprintf(msg, sizeof(msg), "%s: %s", levelStr, message);
        g_pipeServer->SendMessage((uint32_t)5, msg); // MSG_TYPE_DLL_LOADED as generic log
    }

    // Log to console
    printf("[%s] %s\n", levelStr, message);
}

// ============================================================================
// Script execution (simplified - would call VexoraRuntime_ExecuteScript in full impl)
// ============================================================================

// Validate script syntax (mock implementation)
static int ValidateSyntax(const char* script, char* errorOut, int errorMaxLen)
{
    // Simple check: non-empty script
    if (script == nullptr || script[0] == '\0')
    {
        snprintf(errorOut, errorMaxLen, "Empty script");
        return 1;
    }
    snprintf(errorOut, errorMaxLen, "OK");
    return 0;
}

// ============================================================================
// Main Entry Point
// ============================================================================

int main(int argc, char* argv[])
{
    // Parse pipe name from arguments
    const char* pipeName = "VexoraIPC";
    if (argc > 1)
    {
        pipeName = argv[1];
    }

    // Initialize named pipe server
    NamedPipeServer pipeServer;
    if (!pipeServer.Start(pipeName, true)) // clientFirst=true means we wait for client
    {
        printf("Failed to initialize named pipe server.\n");
        return 1;
    }

    g_pipeServer = &pipeServer;

    printf("VexoraHost starting on pipe: %s\n", pipeName);

    // Load the runtime DLL
    char dllPath[MAX_PATH];
    GetModuleFileNameA(nullptr, dllPath, MAX_PATH);
    char* lastSlash = strrchr(dllPath, '\\');
    if (lastSlash)
    {
        *(lastSlash + 1) = '\0';
        strcat_s(dllPath, MAX_PATH, "VexoraRuntime.dll");
    }
    else
    {
        strcpy_s(dllPath, MAX_PATH, "VexoraRuntime.dll");
    }

    // Send DLL load attempt status
    bool dllLoaded = false;
    HMODULE runtimeDll = LoadLibraryA(dllPath);
    if (runtimeDll)
    {
        g_runtimeDll = runtimeDll;
        g_runtimeLoaded = true;
        dllLoaded = true;

        // Send DLL loaded confirmation
        pipeServer.SendMessage((uint32_t)5, "VexoraRuntime loaded successfully"); // MSG_TYPE_DLL_LOADED
        printf("VexoraRuntime.dll loaded successfully.\n");
    }
    else
    {
        DWORD err = GetLastError();
        char errMsg[256];
        snprintf(errMsg, sizeof(errMsg), "Failed to load VexoraRuntime.dll (error %lu)", err);
        pipeServer.SendMessage((uint32_t)7, errMsg); // MSG_TYPE_DLL_LOAD_FAILED
        printf("%s\n", errMsg);

        // Still allow host to run for other functionality
        pipeServer.SendMessage((uint32_t)10, errMsg); // MSG_TYPE_STREAM
    }

    // Main message loop
    printf("VexoraHost ready. Waiting for script execution requests...\n");

    // Simple event loop - wait for pipe messages
    while (g_running)
    {
        // Peek for messages
        DWORD bytesAvailable;
        if (PeekNamedPipe(g_pipeServer->m_pipe, nullptr, 0, nullptr, &bytesAvailable, nullptr) && bytesAvailable > 0)
        {
            // Read message type
            char buffer[256];
            DWORD bytesRead;
            if (ReadFile(g_pipeServer->m_pipe, buffer, sizeof(buffer) - 1, &bytesRead, nullptr))
            {
                buffer[bytesRead] = '\0';

                // Simple JSON parsing - extract type
                int msgType = 0;
                if (strstr(buffer, "\"type\":"))
                {
                    // Extract the type number after "\"type\":"
                    char* typeStart = strstr(buffer, "\"type\":");
                    if (typeStart)
                    {
                        typeStart += 8; // skip past "\"type\":"
                        char* typeEnd = strchr(typeStart, ',');
                        if (typeEnd) *typeEnd = '\0';
                        msgType = atoi(typeStart);
                    }
                }

                // Handle messages
                switch (msgType)
                {
                    case 2: // MSG_TYPE_EXEC_START - execute script
                    {
                        // Extract payload (script source)
                        char* payloadStart = strstr(buffer, "\"payload\":");
                        if (payloadStart)
                        {
                            payloadStart += 11; // skip past "\"payload\":"
                            char* payloadEnd = strchr(payloadStart, '}');
                            if (payloadEnd) *payloadEnd = '\0';

                            char error[4096] = {0};
                            int result = ValidateSyntax(payloadStart, error, sizeof(error));

                            if (result == 0)
                            {
                                // Script is valid - send result
                                pipeServer.SendMessage((uint32_t)3, "Script executed OK"); // MSG_TYPE_EXEC_RESULT
                            }
                            else
                            {
                                pipeServer.SendMessage((uint32_t)4, error); // MSG_TYPE_EXEC_ERROR
                            }
                        }
                        break;
                    }
                    case 8: // MSG_TYPE_PING - respond with pong
                    {
                        pipeServer.SendMessage((uint32_t)9, ""); // MSG_TYPE_PONG
                        break;
                    }
                }
            }
        }

        // Small sleep to avoid busy-wait
        Sleep(50);
    }

    // Cleanup
    if (runtimeDll) FreeLibrary(runtimeDll);
    pipeServer.Stop();
    return 0;
}