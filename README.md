# Vexora Executor

Vexora is a Windows x64 desktop workspace for editing and running standalone Luau. It offers a tabbed editor, script library, live console, and recovery for unsaved drafts.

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

Open the workspace, select **Inject** to connect the app to its own host, then select **Execute**. The host loads the native runtime in its own process and sends output through a named pipe. **Stop** ends the host session. Use **Jump to…** or **Ctrl+K** to open any section, and **Ctrl+1** through **Ctrl+6** to switch sections directly.

The runtime supports standalone Luau, including typed syntax and built-in libraries. Roblox experience scripts belong in an authorized Studio project, which can sync source files through Studio's supported Script Sync workflow. The standalone VM reports unsupported Roblox APIs.

## Source layout

- `VexoraApp/` contains the .NET 10 WinForms desktop and pipe client.
- `VexoraApp/Native/` contains the C++ host and Luau runtime library.
- `VexoraApp/Tests/` exercises both the desktop and native runtime.
- `scripts/`, `docs/`, and `.github/` contain developer tooling and release procedures.

See [architecture](VexoraApp/ARCHITECTURE.md), [verification](VexoraApp/TESTING.md), and [release process](docs/RELEASING.md). Roadmap items include native DPI testing across physical displays, first-party signing, and a clean Windows image test. The current desktop runs an unsigned, same-user native host with bounded script execution.
