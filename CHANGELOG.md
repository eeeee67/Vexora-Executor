# Changelog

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
