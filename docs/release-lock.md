# Vexora V1.0 release lock

V1.0 is blocked. Keep the development repository private. The Windows workflow has read-only GitHub contents access and can create a private verification artifact on explicit request. It has no public publishing step. Keep source, checkpoints, symbol files, and obfuscation maps in private storage.

Complete every item against the same candidate commit and ZIP SHA-256 before adding a publishing workflow or creating a release or tag.

- [ ] Allen independently verifies all required functionality. Protected-client injection remains unverified and blocks V1.0.
- [ ] Windows verification passes for the candidate commit. Compare Release regressions with and without managed identifier renaming and verify startup and shutdown from the extracted candidate ZIP.
- [ ] Verify both missing-native-file diagnostics, the standalone Luau health result, and the native export list. Review the ZIP inventory, third-party notices, signing status, and credential scan. Record the ZIP SHA-256 and commit.
- [ ] Allen manually reviews the exact candidate ZIP and records explicit approval tied to its commit and SHA-256. Approval for a different build does not authorize this one.

Distribute only the approved compiled ZIP and its checksum through a separately approved channel. The ZIP contains the bundled Windows desktop executable, the native host and Luau runtime, and the Luau and .NET notices. Keep QA logs, PDBs, source, test binaries, SDK files, credentials, and mapping files private. Store signing credentials outside the repository and application. Use a trusted signature for publisher authentication before public distribution. A bare SHA-256 supports integrity comparison against an independently trusted checksum.

## Internal comparison

Build the native components with `scripts/Build-Native.ps1`. Use separate staging directories for each baseline and protected comparison. Install the pinned Obfuscar tool into a private tool directory.

```powershell
dotnet tool install Obfuscar.GlobalTool --version 2.2.50 --tool-path <private-tool-directory>
```

Run `scripts/New-ReleasePackage.ps1` for the baseline. Add `-Obfuscator` pointing at the pinned `obfuscar.console.exe` and `-FrameworkDirectory` pointing at the installed .NET 10 WindowsDesktop shared runtime directory for the protected run. Copy the baseline ZIP and checksum into a separate private directory before running the protected build. Package provenance records whether obfuscation was selected. The mapping stays under the application's intermediate output directory.

The opt-in pass renames selected private editor and library methods. It preserves serialized settings and drafts, public interfaces, native imports, and the native ABI. String hiding is disabled. The bundled managed IL and native code remain available for analysis. If protection breaks a feature, use the baseline for diagnosis and keep the release blocked.
