# Changelog

## [1.3.0]

- Moved TextLT and Connect to C++20. Linux GCC builds require GCC 15 or
  newer. Preserved UTF-8 paths, including Windows Unicode filenames, and
  kept Formulon 0.21.0 on its upstream C++17 configuration.
- Set Ubuntu 24.04 LTS (glibc 2.39) as the minimum Linux release platform.
  Removed the legacy GCC 11 preset. Installers check compatibility before
  replacing an existing installation.
- Added recursive ELF architecture, symbol version, and dependency checks
  for the Linux archive and AppImage. CI now tests both packages and the
  Piper server on a clean Ubuntu 24.04 runtime before upload.
- Included the Piper server in native packages and fixed AppImage startup
  when invoking the launcher through AppRun.
- See the [v1.3.0 release notes](docs/releases/v1.3.0.md).

### Changes also shipped in 1.2.0 rebuilds

- Added nearby TextLT pairing over IPv4 and IPv6, network diagnostics,
  conversation history controls, and Windows Telegram connection fixes.
- Added a resizable, scrollable project tree, filename and path clipboard
  actions, folder tabs, two-panel file transfers, and remote progress feedback.
- Updated Formulon to 0.21.0. Added chart editing and drawing previews,
  sparklines, conditional formatting, Excel tables, filters, and calculated
  columns. Grouped calculation passes and preserved manual recalculation on save.
- Expanded spreadsheet, Connect, and remote transfer regression coverage
  and improved Linux and macOS terminal test reliability.

## [1.2.0] - 2026-12-11

- Added the Sheets workspace for XLSX and CSV, with Formulon formulas, pivot
  tables, sorting, and Undo/Redo for worksheet edits.
- Added page-level Actions variables, switchable options, resolved previews,
  and an `f(x)` builder with 41 functions. Actions v1 and v2 libraries upgrade
  to v3 with a backup of the original file.
- Added project management and file-tab context menus.
- Standardized release builds and the Linux source installer on CMake 4.2.3.
- See the [v1.2.0 release notes](docs/releases/v1.2.0.md).

## [1.1.2] - 2026-12-03

- Added JSON Tools under Options, with 30 built-in JSON processors, a query
  builder, search and element editing, comparison, and statistics. Apply can
  commit multiple staged edits in one Undo step.
- Added context-aware Quick Text Formatting tabs, including ten JSON presets
  for JSON files.
- Added Text Statistics under Edit and aligned the Recent Files dialog with
  the file sidebar.
- Redesigned Connect around conversations, with tabs, retained drafts, and
  split views. Fixed the Actions sidebar when selecting a project-named group.
- See the [v1.1.2 release notes](docs/releases/v1.1.2.md).

## [1.1.1] - 2026-11-27

- Redesigned the main menu, sidebar controls, and workspace layouts for Actions,
  Notes, and Connect.
- Added an open-files bar for switching between open documents.

## [1.1.0]

- Added TextLT Connect pairing and direct text/file transfers, LocalSend
  transfers, and horizontal scrolling for Docs and Git Logs.
- See the [v1.1.0 release notes](docs/releases/v1.1.0.md).
