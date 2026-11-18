# Vexora Release validation

## Regression and stability

Tests/Program.cs drives the actual WinForms controls and the compiled native pair. It checks navigation, editor layout, loading and saving, multiple tabs, Inject readiness, disabled actions while disconnected and connecting, console output, Stop and reconnection. Runtime checks cover typed Luau, syntax and runtime errors, unsupported Roblox APIs, restricted libraries, memory and output caps, and execution deadlines. The stability workload runs four different scripts in each of 120 fresh host sessions, covering 480 script executions.

The recovery test starts a child editor, waits for the periodic journal to reach disk, kills the child, and opens the editor again. The remaining recovery assertions cover saved-file autosave and preservation of a file changed by another editor.

## Visual checks

The starting screenshot was compared with the original Vexora Dark Neon UI Style Guide.png. The working captures are generated from live WinForms windows. The checks assert six ordered, visible, aligned toolbar buttons within their container for each requested window size and scale. The session's physical display was 3440×1440 at 150%. All three requested sizes were tested as window client sizes. The 100% and 125% rows use programmatic layout scaling. Native Windows runs at those DPI settings and physical display-mode switches remain unverified.

The smaller capture with real console output is Artifacts/Vexora.png. The nine matrix images are named Vexora-WIDTHxHEIGHT-SCALE.png. The design retains system fonts and a separate Script Library view. It uses the reference's compact header, dark editor tabs, sidebar accent and console placement.

## Package checks

The verifier extracts the self-contained ZIP to a new temporary directory and starts it with the Windows directory as its working directory, a Windows-only PATH, an empty DOTNET_ROOT and a new bundle-extraction cache. It validates the real Luau health output, repeats the diagnostic with the host and DLL individually absent, and launches the full desktop window. This executes on the same Windows installation. An independent clean Windows image remains unverified.

The package integrity report lists direct PE imports, SHA-256 hashes and Authenticode status for all three x64 binaries. This release is unsigned. The archive includes the Luau license and bundles the .NET desktop runtime. Its native direct imports use Windows and Universal CRT system libraries.

See Artifacts/Test-Results.txt, Artifacts/Package-Launch.txt and Artifacts/Package-Integrity.txt for actual run output.

The final run passed 46 automated checks. The stability workload completed in 33.5 seconds. Six additional package checks passed, including the original bin/Release path and startup of the extracted desktop. The health check received VEXORA_RUNTIME_OK and 42 over the pipe.
