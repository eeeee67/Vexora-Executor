# Changelog

## 1.0.0 Runtime and injection overdrive

- Added Native/VexoraInjector.exe with thread hijack, NtCreateThreadEx, CreateRemoteThread and a Roblox threadless vtable method (`.byfron` CFG bitmap scan/commit/patch, Heartbeat inline-name job discovery, shadow vtable, RX shellcode), automatic fallback, optional hidden remote thread, timeout handling, module verification, CLI listing/hold/selftest modes, and Roblox CFG/manual-map selftests.
- Implemented manual mapping for Roblox (`LoadLibraryW` fails with error 577 under signature policy), including relocations, import/API-set resolution, section protections, and a register/XMM-preserving entry shellcode; built the runtime without TLS for safe manual mapping.
- Added the Roblox runtime bridge: loading VexoraRuntime.dll into RobloxPlayerBeta scans committed readable `.text`/`.byfron` executable pages for the luaL_loadstring stack-frame prologue, installs a detour only on a unique match, captures a Lua state, and reports status through VexoraRuntime_RobloxStatus.
- Fixed live Roblox injection: auto-select the exact RobloxPlayerBeta.exe client instead of CrashHandler, commit the CFG bitmap page before patching, and verified live against client 0.751 (version dd5930ab197f4590).
- Added live theme palettes (Dark Neon, Midnight, Obsidian Steel, Solar Flare) with recursive workspace recolor and persistence, and rebuilt the Dashboard as a command center with runtime, session, Roblox target and last-injection cards.
- Added custom-painted neon buttons, gradient sidebar/header/panels, restyled console and editor surfaces, and a redesigned Roblox-focused process injection dialog with method hints.
- Added the process injection dialog and integrated it into Diagnostics, Tools and the Exec menu. ProcessInjector.cs enumerates live targets, filters for Roblox, validates helper deployment, runs injections asynchronously and keeps the last report for diagnostics.
- Expanded the runtime with `warn`, a writable `getgenv()` table, Luau tracebacks on errors, and runtime version reporting in the host ready frame. Diagnostics now shows runtime version, deployment, process injection status, last operation and recent operations and output.
- Added Luau syntax highlighting, smart editor indentation and Tab/Shift+Tab block operations. Reworked the console with timestamps, wrapping, message counts, search shortcut and copy/context actions.
- Added crash logging with global exception handlers and corrupt-settings backup/recovery. Improved adaptive toolbar and command-row sizing across DPI scales and fixed high-DPI toolbar clipping.
- Added automated coverage for runtime additions, live injection across the three generic methods, Roblox CFG/shadow-vtable selftest, theme recoloring, Roblox injection dialog method, corrupt settings recovery, and high-DPI layout. Bumped the release version to 1.0.0.

## 2.0 Overdrive local candidate

- Added dashboard, workspace, console, diagnostics, and development-tool destinations with live local metrics.
- Added document and line commands, Save All, reopen closed tabs, narrow-width command overflow, and additional shortcuts.
- Added retained console search and severity filters, follow mode, selection copying, and retention preferences.
- Added local library sort, preview, duplication, and template copies without implicit overwrite.
- Made full Windows CI package uploads opt-in with one-day retention. The local candidate reuses the existing standalone native artifacts.

## v2.0.0 local candidate

- Reorganized the scripting workspace with compact command rows, resizable output, a status bar and a diagnostics pane.
- Added document search and replace, line navigation, built-in completion suggestions, dirty-tab markers and recent documents.
- Added compile-only validation through the Luau DLL, error navigation, local host restart and real process diagnostics.
- Added scoped library folders, favorites, searchable tags, recent filtering and file metadata.
- Added persisted editor appearance, font, shortcut, timeout and output preferences. Settings writes now use a temporary file and replace.
- Added a native host version resource and fresh release staging with ZIP inventory validation.

## v0.1.0 candidate

- Added a consistent section header, Jump to menu, numbered keyboard shortcuts, and sidebar tooltips.
- Rebuilt the controlled native host from source and restored its ready frame and persistent script-request protocol.
- Added an x64 MSVC, CMake and Ninja build, .NET 10 verification workflow, and VS Code tasks.
- Added versioned Windows bundles with SHA-256 checksums, source provenance, and an extracted-package runtime test.
- Added maintainer, release, contribution, and security documentation.

See [the prior workspace changes](VexoraApp/CHANGELOG.md) for the preceding editor recovery and standalone runtime work.
