# Vexora Release validation

## Regression and stability

Tests/Program.cs drives the actual WinForms controls and the compiled native pair. It checks navigation, editor layout, loading and saving, multiple tabs, Inject readiness, disabled actions while disconnected and connecting, console output, Stop and reconnection, theme palette recolor and restore, dashboard metrics and the Roblox vtable option in the injection dialog. Runtime checks cover typed Luau, syntax and runtime errors, unsupported Roblox APIs, restricted libraries, memory and output caps, and execution deadlines. The stability workload runs four different scripts in each of 120 fresh host sessions, covering 480 script executions.

The recovery test starts a child editor, waits for the periodic journal to reach disk, kills the child, and opens the editor again. The remaining recovery assertions cover saved-file autosave and preservation of a file changed by another editor.

## Visual checks

The starting screenshot was compared with the original Vexora Dark Neon UI Style Guide.png. The working captures are generated from live WinForms windows. The checks assert six ordered, visible, aligned toolbar buttons within their container for each requested window size and scale, and that document command buttons remain contained or overflow according to the layout. The final session's physical display was 3440×1440 at 150% Windows DPI. All four requested sizes were tested as window client sizes, with 100%, 125% and 150% rows using programmatic layout scaling or native DPI where applicable. Native Windows runs at other DPI settings and physical display-mode switches remain unverified.

The smaller capture with real console output is Artifacts/Vexora.png. The nine matrix images are named Vexora-WIDTHxHEIGHT-SCALE.png. The design retains system fonts and a separate Script Library view. It uses the reference's compact header, dark editor tabs, sidebar accent and console placement.

## Package checks

The verifier extracts the self-contained ZIP to a new temporary directory and starts it with the Windows directory as its working directory, a Windows-only PATH, an empty DOTNET_ROOT and a new bundle-extraction cache. It validates the real Luau health output, repeats the diagnostic with the host and DLL individually absent, and launches the full desktop window. This executes on the same Windows installation. An independent clean Windows image remains unverified.

The package inventory includes Native/VexoraInjector.exe alongside the host and runtime. The package integrity report lists direct PE imports, SHA-256 hashes and Authenticode status for the x64 binaries. This release is unsigned. The archive includes the Luau license and bundles the .NET desktop runtime. Its native direct imports use Windows and Universal CRT system libraries.

See Artifacts/Test-Results.txt, Artifacts/Package-Launch.txt and Artifacts/Package-Integrity.txt for actual run output.

The final run passed 113 automated checks, including 24 layout-matrix checks, on a 3440×1440 display at 150% Windows DPI. The stability workload completed 480 scripts over 120 fresh host sessions in 32.8 seconds. Process injection was verified live with thread hijack, NtCreateThreadEx and CreateRemoteThread, including target survival and diagnostics reporting. The native selftests pass for the generic shellcode path (`--selftest`), manual mapping plus the Roblox entry/vtable shellcode our own process (`--selftest-map`), and the Roblox CFG/shadow-vtable path (`--selftest-roblox`). Live `RobloxPlayerBeta.exe` injection was verified on client version `dd5930ab197f4590` (0.751): the injector selected the inline Heartbeat job (`vtable 0x7FF7EE71A6D8`, `run 0x7FF7EB01ADE0`), manual-mapped `VexoraRuntime.dll` at `0x180000000`, the entry shellcode completed in about 15 ms, the original vtable was restored, and the client remained alive past five minutes. The runtime DLL no longer contains a TLS directory, so manual mapping does not touch Roblox's TLS slot. Theme palette recolor/restore and the Roblox vtable dialog option are covered. The release package build verified the ZIP inventory and runtime health check with VEXORA_RUNTIME_OK and 42 over the pipe. Independent clean-image testing and physical multi-monitor DPI switching remain unverified; the Roblox `luaL_loadstring` detour is intentionally skipped when readable prologues are ambiguous.
