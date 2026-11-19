# Vexora architecture and Release build

## Windows deployment

The x64 ZIP bundles the .NET desktop runtime. Extract the complete archive and start VexoraApp.exe. The desktop resolves Native/VexoraHost.exe and Native/VexoraRuntime.dll from its own deployment folder. The working directory plays no part in resolution. Startup checks report any missing file with its full path. The Inject action repeats the check so a repaired deployment can connect.

The earlier failure came from starting VexoraApp/bin/Release/VexoraApp.exe while the native pair existed only under Artifacts/Release/Native. The Release project now requires both native files and the license in VexoraApp/Native/bin/Release. MSBuild copies them into the Native subfolder of every build and publish output. The native pair sits beside the self-contained application bundle as separate files.

## Build and test

The native build uses LLVM-MinGW clang++ and Luau 0.747 at c87565b8b0db5d5d5bfd2b8b00ad6573e5d06d9f. Place that upstream checkout in VexoraApp/Native/Dependencies/luau. The desktop needs the .NET 10 SDK to build. PowerShell 7.4 or later supports the package test's per-process environment settings.

```powershell
./Build-Release.ps1 -Dotnet '<dotnet SDK executable>' -Clang '<LLVM-MinGW clang++ executable>'
./Publish-Release.ps1 -Dotnet '<dotnet SDK executable>'
dotnet run --project Tests -c Release -- (Join-Path (Get-Location) 'Artifacts/Vexora.png')
./Tests/Verify-Package.ps1 -ReadObj '<llvm-readobj executable>'
```

Build-Release.ps1 builds the normal project output and the framework-dependent test build at Artifacts/Release. Publish-Release.ps1 produces the self-contained ZIP. Close the local Vexora instance before rebuilding in its active deployment folder. The package verifier extracts to a fresh temporary folder, tests the native launch and reports missing dependencies, then opens the shipped desktop window.

## Execution and connection lifecycle

1. Inject starts the project-owned VexoraHost.exe. The desktop creates an asynchronous current-user-only named pipe with a random endpoint and validates the connecting PID.
2. The host connects with identification-level impersonation, loads its sibling runtime DLL through a restricted search and initializes the C ABI. The ready frame activates Execute and marks the connection Connected.
3. Each execution sends a little-endian unsigned 32-bit byte count followed by UTF-8 source. The host processes requests serially in its existing connection, with a fresh Luau VM for each script. Responses contain little-endian unsigned 32-bit type and byte count, then UTF-8. Frame 4 is the initial readiness acknowledgment. Frames 1, 2 and 3 are log, completion and error.
   Vexora 2 sets the high bit of the request length for compile-only validation. The host clears the flag before applying the size cap and calls ValidateSyntax. Ship the desktop and host together. The desktop can wait 4–8 seconds per request according to the saved preference. The startup deadline remains eight seconds and the VM deadline remains three seconds.
4. Stop ends the owned host process and invalidates the pipe. Inject can establish a fresh session. A normal shutdown closes the pipe, after which the host shuts down and unloads the DLL. Unexpected loss of the host sets Error and allows the operator to retry.
5. The fixed health diagnostic, VexoraApp.exe --verify-runtime, runs an arithmetic script through the same implementation and returns exit code 0 only after receiving the expected log and a successful result.

## Editor recovery

Dirty tabs are periodically checkpointed to an atomic JSON journal under the current user's Local AppData. The active editor holds an exclusive journal lease. Restart after an abrupt exit restores unsaved tabs. The next 1.2-second timer tick bounds the normal checkpoint interval. File autosave is opt-in under Settings and updates a previously opened file only when the saved baseline matches the copy on disk. Conflicts remain recoverable as drafts. Recovered files require a deliberate Save or Save As. The journal is capped at 32 MiB.

## Runtime contract

The DLL exports Initialize, Shutdown, SetLogCallback, ExecuteScript, ValidateSyntax and GetVersion with the VexoraRuntime_ prefix. See Native/VexoraRuntime.h for the signatures. Call Initialize before setting a callback or using the compiler. ExecuteScript and ValidateSyntax return zero on success and write diagnostics to the caller-supplied buffer on failure. The C API is single-threaded. Callback text is valid for the duration of the callback.

Scripts can use standalone Luau builtins and standard libraries such as math, string, table, utf8, buffer and bit32. Host additions are print and warn routed to the console. The environment removes os, debug, getfenv, setfenv and loadstring and exposes no filesystem, network or native process API. Common Roblox-specific globals and require report that Studio is needed. Other unsupported globals use Luau's usual error behavior. The resulting environment is an in-process VM sandbox inside a separate child running as the desktop user. The VM allocator has a 32 MiB budget, IPC source is capped at 1 MiB, and script output is capped at 64 KiB. The VM has a three-second execution deadline and the desktop has an eight-second wall-clock deadline for the full operation.

## Roblox Studio development

For places you can edit, configure Studio's Script Sync for a local folder. Open the synced .luau file in Vexora, edit and save it in place, then use Studio's play test to run code that depends on the Roblox data model. Use Save as to create a new file in the synced directory and follow Studio's filename conventions for the intended script type. Keep Studio and Vexora edits coordinated to avoid overwriting a file that changed after it was opened. [Roblox Creator Hub Script Sync documentation](https://create.roblox.com/docs/scripting/sync)

## Verification

See TESTING.md for scope and reproduction. Artifacts/Test-Results.txt records the automated checks. Package-Launch.txt records the isolated extraction and startup. Package-Integrity.txt records the packaged SHA-256 hashes, x64 PE imports and Authenticode results.
