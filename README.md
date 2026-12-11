# Notepad++ Plugins

Collection of Notepad++ plugins. Each plugin lives in its own folder with its own README.

| Folder | Plugin | Technology |
| :-- | :-- | :-- |
| [`JSONPlusPlus/`](JSONPlusPlus) | JSON++ – synchronized, editable pretty view for compact JSON | C++20, CMake |
| [`TiffPlusPlus/`](TiffPlusPlus) | Tiff++ – embedded XML and image viewer for TIFF | C++17, CMake, Win32/WIC |
| [`MarkdownLive/`](MarkdownLive) | Markdown Live – live preview and editing helpers | C++17, CMake, WebView2 |
| [`PathTrail/`](PathTrail) | PathTrail – history of opened files with clickable paths, search and folder hotspots | C++17, CMake, WebView2 |

## Common behavior

- **Menu layout:** toggle panel, pin panel, commands, options, About – Title Case labels.
- **Panels** are titled with the plugin name, close automatically when a document of another type is activated and
  reopen for the next matching document (except PathTrail, whose panel belongs to no document). The **pin** (in the
  panel and in the menu) keeps a panel open on its document.
- **Toolbar button** for each panel, with icons for light and dark mode.
- **Settings** are stored as `<Plugin>.ini` in the Notepad++ plugin config folder
  (`Settings > Open Plugins Config Folder`). The WebView2 based panels (MarkdownLive, PathTrail) share one WebView2
  data folder there (`WebView2`), so they share one set of browser processes.
- **Fast startup:** all plugins are native single DLLs (static C runtime, WebView2 loader linked statically). At startup
  they only register their menus; panels, WebView2 and file access start when a plugin is used for the first time.

## Build and delivery (GitHub Actions)

All plugins are built, tested and uploaded the same way on `windows-latest` (Visual Studio / MSVC, CMake), for
**x64**.

| Workflow | Trigger | Result |
| :-- | :-- | :-- |
| *JSON++*, *Tiff++*, *MarkdownLive*, *PathTrail* | push/PR with changes in the plugin folder, manually (*Run workflow*) | `<Plugin>-x64` |
| *Bundle* | manually (*Run workflow*), tag `v*` | all single artifacts + `NotepadPlugins-x64`; tags also create a release with all zips |
| *Format* | push/PR with C++ changes | checks the sources against `.clang-format` |

A push that only touches one plugin only builds that plugin. Changes in `.github/actions/` build all plugins.

Package conventions (`.github/actions/upload-plugin`):

- Each artifact `<Plugin>-x64.zip` contains exactly one folder `<Plugin>/` (name = DLL name) with the plugin files,
  its `README.md` and `LICENSE`. The folder is copied as-is to `…\Notepad++\plugins\`.
- The DLL exports required by Notepad++ are checked before the upload.
- `NotepadPlugins-x64.zip` contains all plugin folders side by side: extract it and copy the content to
  `…\Notepad++\plugins\`.

## Installation

1. Close Notepad++ (64-bit).
2. Extract the artifact or release zip and copy the plugin folder(s) to `…\Notepad++\plugins\`, e.g.
   `plugins\MarkdownLive\MarkdownLive.dll`.
3. Start Notepad++.

The requirements of each plugin are listed in its README.

## Repository conventions

- `.editorconfig` and `.clang-format` (C++) apply to all plugins; `.gitattributes` normalizes line endings.
- Code, comments, UI texts and documentation are in English.

## License

GPL-3.0-or-later, see [LICENSE](LICENSE). Third-party components keep their own licenses (see the plugin READMEs).
