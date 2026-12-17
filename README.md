# Vexora Executor

Vexora is a Windows x64 desktop workspace for editing and running standalone Luau. It offers a tabbed editor, script library, live console, crash recovery, diagnostics, a theme studio, and a Roblox-focused process injection toolkit.

![Vexora running on Windows](assets/workspace.png)

## Build and test

Use Windows 11 x64, PowerShell 7, Git, the .NET 10 SDK, and Visual Studio Build Tools with Desktop development with C++, CMake, and Ninja. From the repository root:

```powershell
./scripts/Build-Native.ps1
dotnet build VexoraApp/VexoraApp.csproj -c Release -o VexoraApp/Artifacts/Release
dotnet run --project VexoraApp/Tests -c Release
./scripts/New-ReleasePackage.ps1
```

If the system `dotnet` only sees installed runtimes, dot-source `scripts/Enter-DevelopmentEnvironment.ps1` first. It puts the user-local SDK and VS developer tools on the current shell's PATH.

## Use Vexora

Open the workspace, select **Inject** to connect the app to its own host, then select **Execute**. The host loads the native runtime in its own process and sends output through a named pipe. **Stop** ends the host session. Use **Jump to…** or **Ctrl+K** to open any section, and **Ctrl+1** through **Ctrl+9** to switch sections directly. Use **Themes** to switch between four live palettes (Dark Neon, Midnight, Obsidian Steel, Solar Flare); the workspace recolors instantly and remembers the choice. The **Dashboard** shows live runtime, session, Roblox target and last-injection cards with quick actions.

The runtime supports standalone Luau, including typed syntax and built-in libraries. Scripts also receive `warn` and a writable `getgenv()` table, and Luau runtime errors include a traceback. Roblox experience scripts belong in an authorized Studio project, which can sync source files through Studio's supported Script Sync workflow. The standalone VM reports unsupported Roblox APIs.

For process injection, open **Diagnostics → Inject DLL…**, **Tools → Inject DLL into process…**, **Inject into Roblox…** from the dashboard, or **Exec → Process injection…**. Choose a process (Roblox processes are listed first and selected automatically when present), optionally filter to Roblox, select a DLL (default `Native\VexoraRuntime.dll`), and pick a method: **Auto**, **Roblox threadless vtable**, **Thread hijack**, **NtCreateThreadEx**, or **CreateRemoteThread**. The result and last report appear in the dialog and diagnostics.

The bundled `Native\VexoraInjector.exe` follows the threadless chain described in *The SKID Bible* for `RobloxPlayerBeta.exe`: it pattern-scans RobloxPlayerBeta's `.byfron` section for Hyperion's CFG bitmap, commits and marks the shellcode page as an indirect-call target, finds the task-scheduler Heartbeat job by its inline `Heartbeat` SSO name and self-pointer layout, swaps in a read-only shadow vtable whose run slot points at the shellcode, and manually maps the runtime DLL on the game's own thread without creating a remote thread. Manual mapping avoids Roblox's `LoadLibraryW` signature policy (`ERROR_INVALID_IMAGE_HASH`); the shipped runtime is TLS-free so it needs no loader-allocated TLS slot. When the runtime starts inside Roblox, it also scans readable executable pages for `luaL_loadstring` and safely skips the detour when the pattern is ambiguous. Exact Roblox offset and signature locations vary by client version, so protected processes may still reject or detect injection.

## Source layout

- `VexoraApp/` contains the .NET 10 WinForms desktop, pipe client, visual controls, theme studio, and process injection UI/helper integration.
- `VexoraApp/Native/` contains the C++ host, Luau runtime library, and process injection helper (`VexoraInjector.cpp`).
- `VexoraApp/Tests/` exercises both the desktop and native runtime.
- `scripts/`, `docs/`, and `.github/` contain developer tooling and release procedures.

See [architecture](VexoraApp/ARCHITECTURE.md), [verification](VexoraApp/TESTING.md), and [release process](docs/RELEASING.md). Roadmap items include native DPI testing across physical displays, first-party signing, and a clean Windows image test. The current desktop runs an unsigned, same-user native host with bounded script execution.
