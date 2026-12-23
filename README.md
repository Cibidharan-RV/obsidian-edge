# EdgeShelf

A lightweight native Windows (C++20 / Win32 / Direct2D / OLE Drag-and-Drop) edge-docked productivity shelf for staging files, managing clipboard snippets, taking quick notes, tiling multi-monitor window pairs, and keeping your display awake.

---

## Features

### Edge Trigger, Tray & Panel
- **2px Edge Sensor & Hover Pill**: Hides silently along the configured left or right monitor edge and reveals the panel on hover, drag-hover, or global hotkey.
- **Drag-Over Tab Switching**: Hovering over tab headers (`Shelf`, `Clipboard`, `Notes`, `Pairs`) while dragging files or text switches tabs automatically so you can drop directly into the target view.
- **Header Controls**:
  - **Keep Screen Awake** (`☀` / `\uE706`) — toggles awake protection directly from the header.
  - **Pin Panel** — keeps the panel open until unpinned.
  - **Settings** — opens the inline settings overlay.
- **System Tray Integration**: Lives in the Windows notification area and recovers automatically on `TaskbarCreated` if Explorer restarts.

### Shelf Tab (Files & Folders)
- **Visual Previews**: Displays file thumbnails and system icons rendered via Direct2D/WIC.
- **Drag In & Drag Out**: Drag files/folders onto the shelf to stage them, and drag single or multiple selected items back out to Explorer or other apps via `BHID_DataObject` / `CF_HDROP`.
- **Virtual Destination Rename (Zero Disk Duplicates)**: Rename staged items inline; dragging renamed items out uses a custom `VirtualRenameDataObject` (`CFSTR_FILEDESCRIPTORW` + `CFSTR_FILECONTENTS` `IStream`) so the file is renamed at the drop destination without creating duplicate copies on disk.
- **Multi-Selection & Invert**: Select individual items, invert the current selection, or batch drag-out selected files.
- **Built-In Zip Creation**:
  - Drop external files or drag staged shelf items onto the bottom **Zip** dropzone to pack them into a new archive on the shelf.
  - Select multiple shelf items and click **Zip Selected** to bundle them into a `.zip` while keeping the originals on the shelf.
  - Uses a built-in pure C++20 UTF-8 Store ZIP writer (`ZipArchive`).
- **Item Pinning & Origin Tags**: Pin shelf items so they persist across restarts (`%LOCALAPPDATA%\EdgeShelf\PinnedFiles\` and `pinned.json`). Cards use distinct color rails and tags for **Drop** (emerald), **Auto** (sky blue), and **Created** (amber), plus a `Missing` indicator if a source file disappears.
- **Copy Selected Files & Drag Auto-Remove**: Copy selected Shelf files back to the Windows clipboard (`CF_HDROP`), cancel selection with `×` or `Esc`, and optionally enable a configurable **Drag Auto-Remove** timer in Settings (editable in seconds) to clear unpinned items after dragging them out.
- **Async Thumbnails & Zip**: Image decoding, Shell thumbnails, and Zip creation run on background threads so the UI stays responsive.

### Clipboard Tab
- **Full-Text Editable Viewer**: Clicking a clipboard card opens an editable `EDIT` viewer (supports `Ctrl+A`, text selection, live saving, and pinned entry persistence) instead of blindly overwriting the Windows clipboard.
- **Full-Width Snippets & Quick Actions**: Entries display across the full card width until hovered, when **Copy**, **Pin**, **Save as File**, **Open URL** (for links), and **Remove** icons appear cleanly. Hex color snippets (`#RRGGBB`) display a live color swatch dot.
- **Export to Text File on Shelf**: Turn any snippet, selected snippets, or active viewer selection into a staged file on the **Shelf** with custom extensions (defaults to `text_doc.txt`, `text_doc_2.txt`, etc., automatically appends `.txt` when no extension is typed, or keeps any custom `.ext` such as `.json`, `.md`, or `.py`).
- **Drag Out & Send to Notes**: Drag text/URLs out of clipboard cards or move entries directly between **Clipboard** and **Notes**.
- **Adaptive Drop Routing**: Tracks `LastTextDropTab` so dragging text/URLs onto the shelf defaults to the tab you used last (`Clipboard` or `Notes`).
- **Selection-Ordered Multi-Copy**: Selecting multiple clipboard entries preserves the exact selection order when copying/appending combined text.
- **Smart System Copy Capture**: Uses `AddClipboardFormatListener` to capture copied text into **Clipboard**, copied files and screenshots/images (`PNG` / bitmap) into **Shelf**, and respects password-manager privacy markers (`ExcludeClipboardContentFromMonitorProcessing` / `CanIncludeInClipboardHistory`).
- **Item Pinning**: Pin important snippets in `pinned.json` so they are retained across sessions (manually dropped items are protected from the 30-item auto-capture cap).

### Notes Tab
- **Editable Scratchpad**: Directly type, edit, and select text inside the persistent UTF-8 scratchpad saved to `%LOCALAPPDATA%\EdgeShelf\scratchpad.txt`.
- **Save as File to Shelf**: Export notes directly to the **Shelf** as `.txt` or any custom file extension (`text_doc.txt` default numbering).
- **Drag & Drop Support**: Accepts dropped text/URLs/paths directly onto the editor and moves entries seamlessly between **Notes** and **Clipboard**.

### Pairs Tab (Multi-Monitor Window Tiling)
- **Capture & Save Window Pairs**: Capture active window pairs or select open windows to save reusable workspace pairs (`pairs.json`).
- **Per-Window Monitor & Zone Assignment**: Assign each window in a pair independently to a monitor (`M1`, `M2`, etc.) and placement zone (`Auto`, `Left`, `Right`, `Top`, `Bottom`, `Full`).
- **Non-Blocking Launch & DPI-Safe Tiling**: Restores/launches missing apps asynchronously without freezing the UI and tiles both windows onto their target monitor work areas cleanly.
- **Pin Pairs**: Pin favorite window pairs so they stay accessible.

### Settings, Keyboard & Windows Integration
- **Organized Settings Cards**: Cleanly grouped sections (**Behavior & Input**, **Position & Display**, **Appearance**) using Fluent-style toggle switches, editable **Drag Auto-Remove** timer (`1–3600s`), and dropdown menus with hover tooltips.
- **Resizable Panel & Smart Edge Pill**: Drag the inner edge (`280–520 px`) or pick `Compact` / `Standard` / `Wide` presets, optional **Hover Edge to Open**, and an accent-tinted edge pill with a Keep Awake dot.
- **Keyboard Navigation**: `Ctrl+1..4` switches tabs, `Up`/`Down` moves focus, `Space` toggles selection, `Enter` opens/tiles, `Delete` removes unpinned items, `Ctrl+A` selects all, and `Esc` clears selection or closes dropdowns.
- **Native Icon & Smart Relaunch**: Embeds a multi-resolution `.ico`, `PerMonitorV2` manifest, and version metadata. Launching `EdgeShelf.exe` while already running brings up the active panel instead of exiting silently.
- **Dock Edge & Target Monitor**: Dock on the **Left** or **Right** edge of **Primary**, any connected monitor, or **Follow Focus / Pointer** (automatically moves the edge sensor and panel to whichever monitor has the active focused window or cursor).
- **Customizable Global Hotkey**: Record custom shortcuts or pick presets via `RegisterHotKey`.
- **Keep Screen Awake Modes**: Toggle in the header or Settings between **Display Power** (`SetThreadExecutionState`) and **+ Anti-Idle** (`SendInput` every 45 seconds).
- **System Copy Capture**: Toggle automatic background capture of copied text and files.
- **Theme & Color Palette**: Choose **Theme** (`System`, `Dark`, `Light`) and **Color Palette** (`System`, `Obsidian`, `Ocean`, `Emerald`, `Violet`, `Amber`, `Rose`).

---

## Project Structure

```text
obsidian-edge/
├── CMakeLists.txt
├── cmake/
│   └── DebugRuntime.cmake
└── src/
    ├── main.cpp                      # WinMain entry point, tray routing, hotkeys, clipboard listener, awake timer
    ├── core/
    │   ├── AppSettings.h / .cpp      # INI config, theme/palette resolution, hotkey parser, awake & capture settings
    │   ├── DisplayMonitors.h / .cpp  # Multi-monitor enumeration & monitor selection helpers
    │   ├── DropStore.h / .cpp        # Shelf, Clipboard, Notes, Pairs state & atomic UTF-8 JSON persistence
    │   ├── WindowPairs.h / .cpp      # Window enumeration, pair capture, per-monitor DPI-safe tiling
    │   └── ZipArchive.h / .cpp       # Pure C++20 UTF-8 Store ZIP writer
    ├── ole/
    │   └── DropTarget.h / .cpp       # OLE DropTarget, CF_HDROP & VirtualRenameDataObject drag-out, internal drag/drop
    └── ui/
        ├── EdgeSensorWindow.h / .cpp # 2px monitor-edge hover trigger & pill indicator
        ├── PanelWindow.h / .cpp      # Main Direct2D panel window, hit-testing, inline controls & overlays
        ├── Renderer.h / .cpp         # Direct2D / DirectWrite / WIC UI rendering
        └── TrayIcon.h / .cpp         # Notification area tray icon & context menu
```

---

## Persistent Data Location

User settings and pinned state are stored in `%LOCALAPPDATA%\EdgeShelf\`:

- `config.ini` — Dock side, target monitor, hotkey, theme, palette, adaptive text drop tab, capture & keep-awake settings.
- `scratchpad.txt` — Notes tab content.
- `pairs.json` — Saved window pairs with monitor device and zone metadata.
- `pinned.json` — Pinned shelf and clipboard item metadata.
- `PinnedFiles\` — Cached copies of pinned shelf files.

---

## Building from Source (Windows)

### Prerequisites
- Windows 10 or Windows 11
- Visual Studio 2022/2026 Build Tools (MSVC with C++20 and Windows SDK)
- CMake 3.24+
- Ninja (recommended for `Ninja Multi-Config`)

### Build with CMake + Ninja Multi-Config

Open a Developer Command Prompt (or run `vcvars64.bat`) in the repository root:

```bat
cmake -S . -B build-ninja -G "Ninja Multi-Config" ^
  -DCMAKE_CXX_FLAGS_DEBUG="/Z7 /Ob0 /Od" ^
  -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="/Z7 /O2 /Ob1 /DNDEBUG"

cmake --build build-ninja --config Release
```

The Release executable is produced at `build-ninja\Release\EdgeShelf.exe` (or copy it to `out\Release\EdgeShelf.exe`).

> **Note:** Debug builds enable `/fsanitize=address` in [CMakeLists.txt](CMakeLists.txt). Using `/Z7` embedded debug info avoids `mspdbsrv` (`C1902`) issues in restricted build environments.

---

## Tech Stack
- **Language**: C++20 (`/W4 /permissive- /utf-8`)
- **Graphics & Text**: Direct2D (`d2d1`), DirectWrite (`dwrite`), Windows Imaging Component (`windowscodecs`), DWM (`dwmapi`)
- **Shell & OLE**: `ole32`, `oleaut32`, `shell32`, `shcore`, `shlwapi`, `user32`, `gdi32`
