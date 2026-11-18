# Vexora Release changelog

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
