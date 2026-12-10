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
- **Item Pinning**: Pin shelf items so they persist across restarts (stored safely in `%LOCALAPPDATA%\EdgeShelf\PinnedFiles\` and `pinned.json`).

### Clipboard Tab
- **Full-Text Viewer**: Clicking a clipboard card opens a selectable full-text `EDIT` viewer instead of blindly overwriting the Windows clipboard.
- **Drag Out & Send to Notes**: Drag text/URLs out of clipboard cards or move entries directly between **Clipboard** and **Notes**.
- **Adaptive Drop Routing**: Tracks `LastTextDropTab` so dragging text/URLs onto the shelf defaults to the tab you used last (`Clipboard` or `Notes`).
- **Selection-Ordered Multi-Copy**: Selecting multiple clipboard entries preserves the exact selection order when copying/appending combined text.
- **System Copy Capture (Optional Toggle)**: Uses `AddClipboardFormatListener` to automatically capture copied text into **Clipboard** and copied files into **Shelf**.
- **Item Pinning**: Pin important snippets in `pinned.json` so they are retained across sessions.

### Notes Tab
- Persistent UTF-8 scratchpad saved to `%LOCALAPPDATA%\EdgeShelf\scratchpad.txt`.
- Accepts dropped text/URLs and entries moved from the **Clipboard** tab.

### Pairs Tab (Multi-Monitor Window Tiling)
- **Capture & Save Window Pairs**: Capture active window pairs or select open windows to save reusable workspace pairs (`pairs.json`).
- **Per-Window Monitor & Zone Assignment**: Assign each window in a pair independently to a monitor (`M1`, `M2`, etc.) and placement zone (`Auto`, `Left`, `Right`, `Full`).
- **DPI-Safe Activation & Tiling**: Restores, activates, and tiles both windows onto their target monitor work areas cleanly.
- **Pin Pairs**: Pin favorite window pairs so they stay accessible.

### Settings & Personalization
- **Dock Edge & Target Monitor**: Dock on the **Left** or **Right** edge of any connected monitor.
- **Customizable Global Hotkey**: Record and register your preferred toggle shortcut via `RegisterHotKey`.
- **Keep Screen Awake Modes**:
  - **Display Power** — prevents Windows display sleep via `SetThreadExecutionState`.
  - **+ Anti-Idle** — combines `SetThreadExecutionState` with subtle periodic `SendInput` activity every 45 seconds.
- **System Copy Capture**: Toggle automatic background capture of copied text and files.
- **Theme & Color Palette**:
  - **Themes**: `System` (follows Windows light/dark theme), `Dark`, `Light`.
  - **Palettes**: `System` (Windows accent), `Obsidian`, `Ocean`, `Emerald`, `Violet`, `Amber`, `Rose`.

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
