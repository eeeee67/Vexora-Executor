# Vexora architecture and Release build

## Windows release

Extract the whole x64 bundle and open VexoraApp.exe. The desktop requires the x64 .NET 10 Desktop Runtime. Keep the Native folder beside the executable. The working output is Artifacts/Release. Build-Release.ps1 uses the .NET 10 SDK and an x64 LLVM-MinGW clang++ toolchain. The legacy Visual Studio project files are preserved as historical build inputs. The PowerShell build is the maintained entry point for this release.

The upstream Luau checkout is VexoraApp/Native/Dependencies/luau at tag 0.747, commit c87565b8b0db5d5d5bfd2b8b00ad6573e5d06d9f. The distribution includes the Luau license. Build and test from the workspace root.

```powershell
./Build-Release.ps1 -Dotnet '<dotnet SDK executable>' -Clang '<LLVM-MinGW clang++ executable>'
dotnet run --project Tests -c Release -- (Join-Path (Get-Location) 'Artifacts/Vexora.png')
```

## Execution

1. The editor sends UTF-8 source to HostService when Run is pressed. A per-run host keeps startup free of runtime loading.
2. The desktop creates an asynchronous current-user-only named pipe with a random endpoint. It starts the app-relative host and validates the connecting process ID against the process it launched.
3. The host opens the existing endpoint with identification-level impersonation and loads its sibling VexoraRuntime.dll using a restricted loader search. It resolves the C ABI, initializes the DLL, and accepts one request.
4. The request is a little-endian unsigned 32-bit byte count followed by source. Each response is a little-endian unsigned 32-bit type and byte count followed by UTF-8. Type 1 is a log, type 2 is empty success, and type 3 is an error. Success also requires a clean host exit.
5. The DLL creates a fresh Luau VM, compiles source and runs bytecode from its own compiler. It forwards print and warn output. The desktop polls no idle host and closes the host process on cancellation or timeout. On normal completion the host shuts down the runtime, unloads the DLL and closes the pipe.

## Runtime contract

The DLL exports Initialize, Shutdown, SetLogCallback, ExecuteScript, ValidateSyntax and GetVersion with the VexoraRuntime_ prefix. See Native/VexoraRuntime.h for the signatures. Call Initialize before setting a callback or using the compiler. ExecuteScript and ValidateSyntax return zero on success and write diagnostics to the caller-supplied buffer on failure. The C API is single-threaded. Callback text is valid for the duration of the callback.

Scripts can use standalone Luau builtins and standard libraries such as math, string, table, utf8, buffer and bit32. Host additions are print and warn routed to the console. The environment removes os, debug, getfenv, setfenv and loadstring and exposes no filesystem, network or native process API. Common Roblox-specific globals and require report that Studio is needed. Other unsupported globals use Luau's usual error behavior. The resulting environment is an in-process VM sandbox inside a separate child running as the desktop user. The VM allocator has a 32 MiB budget, IPC source is capped at 1 MiB, and script output is capped at 64 KiB. The VM has a three-second execution deadline and the desktop has an eight-second wall-clock deadline for the full operation.

## Roblox Studio development

For places you can edit, configure Studio's Script Sync for a local folder. Open the synced .luau file in Vexora, edit and save it in place, then use Studio's play test to run code that depends on the Roblox data model. Use Save as to create a new file in the synced directory and follow Studio's filename conventions for the intended script type. Keep Studio and Vexora edits coordinated to avoid overwriting a file that changed after it was opened. [Roblox Creator Hub Script Sync documentation](https://create.roblox.com/docs/scripting/sync)

## Verification and remaining work

Artifacts/Test-Results.txt records the executed Windows tests. The desktop smoke test showed the WinForms window, clicked navigation, resized it, loaded and saved a temporary script and ran it. Artifacts/Vexora.png captures the test window with the resulting console output. Open and Save As dialog interactions, the library import dialog, Studio live synchronization and long-running stability were outside this automated run. The standalone runtime uses compile and runtime diagnostics. Full Luau language-server features, editor autosave behavior, further visual refinement against a supplied reference image and a low-privilege OS sandbox remain follow-up work.
