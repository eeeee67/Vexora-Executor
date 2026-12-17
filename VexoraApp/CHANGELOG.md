# Vexora Release changelog

## Roblox path and visual refresh

- Added the Roblox threadless injection method (`.byfron` CFG bitmap scan/commit/patch, Heartbeat inline-name job selection, shadow vtable, RX entry shellcode) with manual runtime mapping and a TLS-free runtime DLL; live-verified on RobloxPlayerBeta 0.751.
- Added the Roblox runtime bridge (`luaL_loadstring` readable-page scan, unique-match detour/status export) and fixed injection dialogs to auto-select RobloxPlayerBeta.exe rather than RobloxCrashHandler.exe.
- Rebuilt the Dashboard as a command center with hero banner, runtime/session/Roblox-target/last-injection cards and quick actions.
- Added custom neon buttons, gradient sidebar/header/gutter/panels and a restyled Roblox-focused injection dialog with method hints.
- Implemented real theme switching with four palettes, recursive workspace recoloring and saved selection; replaced the old placeholder theme message box.

## Process injection and diagnostics

- Bundled Native/VexoraInjector.exe and added the Diagnostics, Tools and Exec menu entry points for choosing a live process, optional Roblox filter, DLL and injection method.
- Added last-injection reporting and a diagnostics summary covering host, runtime version, deployment, process injection, device, CLR, last operation and recent console output.
- Added runtime `warn`, writable `getgenv()`, traceback errors and version information in the ready frame.

## Editor and console

- Added a single-pass Luau syntax highlighter, smart auto-indent, and Tab/Shift+Tab indentation commands.
- Reworked console output with timestamps, wrap toggle, message counts, search focus shortcut, context menu and consistent retention behavior.
- Added crash logs, global exception handling, corrupt-settings backup and recovery, and adaptive command-row heights for high-DPI displays.

## Visual layout

- Compared the previous running-window capture with Vexora Dark Neon UI Style Guide.png. Replaced the repeated branding and white native tab background with a compact header, a cyan-to-violet accent, dark tabs, and a console aligned under the editor.
- Restyled the collapsible sidebar and moved the toolbar below the editor. Replaced fixed right-edge console button positions with a measured layout to prevent clipping at high DPI.
- Enabled per-monitor DPI awareness and stored window dimensions in logical units. The existing Library and Settings remain separate navigation views.

## Standalone runtime

- Added the ordered Inject, Execute, Stop, Clear, Open and Save toolbar and the four connection states. The connected message depends on an acknowledgment from the runtime host after DLL initialization.
- Kept the Lua VM fresh per script while allowing several scripts during one host session. Stop terminates the owned host and a new Inject establishes the next session.
- Added startup checks for the native executable and DLL. They report the missing absolute path and remain valid when the app starts from an unrelated working directory.

## Editor data

- Added a crash recovery journal, atomic saves, and opt-in file autosave with an on-disk baseline check. Added a visible new-tab control and keyboard shortcuts for new tab, close, open, save, Save As and execution.

## Packaging

- Fixed the split between build locations. MSBuild now copies the native binaries and license to both normal output and publishing output.
- Switched the distributable ZIP to a self-contained x64 package. Added publish and package verification scripts and generated hash, imports and signature reports.
- Preserved the pre-change ZIP, binaries and prior screenshot under Artifacts/Previous-Release. The Git checkpoint is 29c0718.
