#include "PanelWindow.h"
#include "../core/ZipArchive.h"
#include "../ole/DropTarget.h"
#include <ole2.h>
#include <shellapi.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <memory>

namespace {
constexpr UINT_PTR motion = 1, collapse = 2, dragSwitch = 3, statusClear = 4, notesSave = 5, pairsRefresh = 6, pairTileRetry = 7;
constexpr DWORD kDwmBorderColorAttr = 34;

OriginFilter nextOriginFilter(OriginFilter f) {
    switch (f) {
    case OriginFilter::All: return OriginFilter::Manual;
    case OriginFilter::Manual: return OriginFilter::Auto;
    case OriginFilter::Auto: default: return OriginFilter::All;
    }
}

COLORREF toColorRef(UINT32 rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

std::wstring normalizeCrLf(const std::wstring& src) {
    std::wstring normalized;
    normalized.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        if (src[i] == L'\n' && (i == 0 || src[i - 1] != L'\r')) normalized += L"\r\n";
        else normalized.push_back(src[i]);
    }
    return normalized;
}

std::wstring readEditText(HWND edit) {
    if (!edit) return {};
    const int len = GetWindowTextLengthW(edit);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(edit, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    return buf;
}

void positionChildDip(HWND child, UINT dpi, D2D1_RECT_F dip) {
    if (!child || dip.right <= dip.left || dip.bottom <= dip.top) return;
    const int x = MulDiv(static_cast<int>(std::lround(dip.left)), static_cast<int>(dpi), 96);
    const int y = MulDiv(static_cast<int>(std::lround(dip.top)), static_cast<int>(dpi), 96);
    const int w = std::max(40, MulDiv(static_cast<int>(std::lround(dip.right - dip.left)), static_cast<int>(dpi), 96));
    const int h = std::max(18, MulDiv(static_cast<int>(std::lround(dip.bottom - dip.top)), static_cast<int>(dpi), 96));
    SetWindowPos(child, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}
}

PanelWindow::~PanelWindow() {
    if (renameFont) DeleteObject(renameFont);
    if (clipViewFont) DeleteObject(clipViewFont);
    if (editBgBrush) DeleteObject(editBgBrush);
}

bool PanelWindow::create(HWND owner, DropStore& items) {
    ownerHwnd = owner;
    store = &items;
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"EdgeShelf.Panel";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName,
        L"EdgeShelf", WS_POPUP, 0, 0, 1, 1, owner, nullptr, wc.hInstance, this);
    if (!hwnd) return false;
    const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    applyWindowChrome();
    refreshThemeBrush();
    return SUCCEEDED(RegisterPanelDropTarget(hwnd, owner, items));
}

void PanelWindow::applyWindowChrome() {
    if (!hwnd) return;
    const BOOL dark = view.colors.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const COLORREF borderRef = toColorRef(view.colors.border);
    DwmSetWindowAttribute(hwnd, kDwmBorderColorAttr, &borderRef, sizeof(borderRef));
}

void PanelWindow::applyEditTheme(HWND edit, bool multiline) const {
    if (!edit) return;
    SetWindowTheme(edit, view.colors.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    if (multiline) {
        const int pad = MulDiv(6, static_cast<int>(dpi), 96);
        SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(pad, pad));
    }
    InvalidateRect(edit, nullptr, TRUE);
}

void PanelWindow::refreshThemeBrush() {
    if (editBgBrush) DeleteObject(editBgBrush);
    editBgBrush = CreateSolidBrush(toColorRef(view.colors.surfaceAlt));
}

void PanelWindow::refreshPairsCache() {
    view.monitors = enumerateMonitors();
    view.liveWindowsCache = enumerateOpenWindows();
    if (view.picker.active) view.picker.liveWindows = view.liveWindowsCache;
}

void PanelWindow::notifyShelfCountChanged() {
    if (ownerHwnd && store) {
        PostMessageW(ownerHwnd, PanelShelfCountChanged, static_cast<WPARAM>(store->shelf.size()), 0);
    }
}

bool PanelWindow::isOnResizeEdge(int clientX) const {
    if (!hwnd || !opened || position < 1.0) return false;
    RECT r{};
    GetClientRect(hwnd, &r);
    const int grip = std::max(5, MulDiv(6, static_cast<int>(dpi), 96));
    return left ? (clientX >= r.right - grip) : (clientX <= grip);
}

void PanelWindow::startAsyncZip(std::vector<ZipSourceItem> items) {
    if (items.empty() || view.zipBusy || !hwnd) return;
    view.zipBusy = true;
    view.dragOverZip = false;
    setStatus(L"Creating .zip archive...");

    struct ZipJob {
        HWND targetHwnd;
        std::vector<ZipSourceItem> items;
    };
    auto* job = new ZipJob{hwnd, std::move(items)};
    const BOOL ok = TrySubmitThreadpoolCallback(
        [](PTP_CALLBACK_INSTANCE, PVOID ctx) {
            std::unique_ptr<ZipJob> j(static_cast<ZipJob*>(ctx));
            auto zipPath = makeUniqueTempZipPath(j->items);
            if (!zipPath.empty() && !createZipArchive(j->items, zipPath)) zipPath.clear();
            auto* result = new std::filesystem::path(std::move(zipPath));
            if (!PostMessageW(j->targetHwnd, PanelZipCompleted, 0, reinterpret_cast<LPARAM>(result))) {
                delete result;
            }
        },
        job, nullptr);
    if (!ok) {
        delete job;
        view.zipBusy = false;
        setStatus(L"Could not start zip task");
    }
}

void PanelWindow::updateActivationMode() {
    if (!hwnd) return;
    const bool allowFocus = (renameEdit != nullptr) || (clipViewEdit != nullptr) ||
                            (notesEdit != nullptr) || (textExportEdit != nullptr) ||
                            (timerEdit != nullptr) || view.recordingHotkey;
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR next = allowFocus ? (ex & ~WS_EX_NOACTIVATE) : (ex | WS_EX_NOACTIVATE);
    if (next != ex) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next);
}

void PanelWindow::syncDockSettings(bool dockLeft, std::wstring monitorPref) {
    view.dockLeft = dockLeft;
    view.monitorPref = std::move(monitorPref);
    if (view.dockOverlayOpen) {
        view.monitors = enumerateMonitors();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void PanelWindow::syncAppearance(ThemeMode mode, ColorPalette palette, std::wstring hotkeyLabel) {
    view.themeMode = mode;
    view.palette = palette;
    view.colors = resolveThemeColors(mode, palette);
    view.hotkeyLabel = std::move(hotkeyLabel);
    refreshThemeBrush();
    if (hwnd) {
        applyWindowChrome();
        applyEditTheme(clipViewEdit, true);
        applyEditTheme(notesEdit, true);
        applyEditTheme(renameEdit, false);
        applyEditTheme(textExportEdit, false);
        applyEditTheme(timerEdit, false);
        if (opened || position > 0) InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void PanelWindow::syncCaptureClipboard(bool enabled) {
    view.captureClipboard = enabled;
    if (opened || position > 0) InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::syncKeepAwake(bool active, AwakeMode mode) {
    view.keepAwake = active;
    view.awakeMode = mode;
    if (opened || position > 0) InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::syncPanelOptions(int widthDip, bool hoverToOpen) {
    view.panelWidthDip = std::clamp(widthDip, 280, 520);
    view.hoverToOpen = hoverToOpen;
    if (opened || position > 0) {
        place();
        if (clipViewEdit) layoutClipboardViewer();
        if (notesEdit) layoutNotesEditor();
        if (textExportEdit) layoutTextExportEdit();
    }
}

void PanelWindow::syncDragAutoRemove(bool enabled, int seconds) {
    view.dragAutoRemove = enabled;
    view.dragAutoRemoveSec = std::clamp(seconds, 1, 3600);
    if (opened || position > 0) InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::copyFilesToClipboard(const std::vector<std::filesystem::path>& paths) {
    if (paths.empty()) return;
    std::wstring packed;
    for (const auto& p : paths) {
        const auto s = p.wstring();
        if (s.empty()) continue;
        packed += s;
        packed.push_back(L'\0');
    }
    if (packed.empty()) return;
    packed.push_back(L'\0');
    const size_t pathBytes = packed.size() * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GHND, sizeof(DROPFILES) + pathBytes);
    if (!mem) return;
    auto* bytes = static_cast<BYTE*>(GlobalLock(mem));
    if (!bytes) {
        GlobalFree(mem);
        return;
    }
    DROPFILES df{};
    df.pFiles = sizeof(DROPFILES);
    df.fWide = TRUE;
    memcpy(bytes, &df, sizeof(df));
    memcpy(bytes + sizeof(df), packed.data(), pathBytes);
    GlobalUnlock(mem);
    if (!OpenClipboard(hwnd)) {
        GlobalFree(mem);
        return;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, mem)) {
        CloseClipboard();
        GlobalFree(mem);
        return;
    }
    CloseClipboard();
}

void PanelWindow::beginAutoRemoveSecEdit() {
    finishAutoRemoveSecEdit(false);
    view.editingAutoRemoveSec = true;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
    const D2D1_RECT_F dip = renderer.autoRemoveTimerRect();
    if (dip.right <= dip.left || dip.bottom <= dip.top) {
        view.editingAutoRemoveSec = false;
        return;
    }
    const int x = MulDiv(static_cast<int>(std::lround(dip.left)), static_cast<int>(dpi), 96);
    const int y = MulDiv(static_cast<int>(std::lround(dip.top)), static_cast<int>(dpi), 96);
    const int w = std::max(36, MulDiv(static_cast<int>(std::lround(dip.right - dip.left)), static_cast<int>(dpi), 96));
    const int h = std::max(18, MulDiv(static_cast<int>(std::lround(dip.bottom - dip.top)), static_cast<int>(dpi), 96));
    const std::wstring current = std::to_wstring(view.dragAutoRemoveSec);
    timerEdit = CreateWindowExW(0, L"EDIT", current.c_str(),
        WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
        x, y, w, h, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!timerEdit) {
        view.editingAutoRemoveSec = false;
        return;
    }
    updateActivationMode();
    SetWindowLongPtrW(timerEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    prevTimerEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(timerEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(timerEditProcedure)));
    if (!renameFont) {
        renameFont = CreateFontW(-MulDiv(12, static_cast<int>(dpi), 96), 0, 0, 0, FW_SEMIBOLD,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }
    if (renameFont) SendMessageW(timerEdit, WM_SETFONT, reinterpret_cast<WPARAM>(renameFont), TRUE);
    applyEditTheme(timerEdit, false);
    SetForegroundWindow(hwnd);
    SetFocus(timerEdit);
    SendMessageW(timerEdit, EM_SETSEL, 0, -1);
}

void PanelWindow::finishAutoRemoveSecEdit(bool commit) {
    if (!timerEdit && !view.editingAutoRemoveSec) return;
    HWND edit = timerEdit;
    timerEdit = nullptr;
    view.editingAutoRemoveSec = false;
    int nextSec = view.dragAutoRemoveSec;
    if (commit && edit) {
        const std::wstring txt = readEditText(edit);
        if (!txt.empty()) {
            nextSec = std::clamp(_wtoi(txt.c_str()), 1, 3600);
        }
    }
    if (edit) {
        if (prevTimerEditProc) {
            SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevTimerEditProc));
            prevTimerEditProc = nullptr;
        }
        DestroyWindow(edit);
    }
    updateActivationMode();
    if (commit) {
        view.dragAutoRemoveSec = nextSec;
        if (ownerHwnd) {
            SendMessageW(ownerHwnd, PanelDragAutoRemoveChanged,
                         view.dragAutoRemove ? 1 : 0, static_cast<LPARAM>(view.dragAutoRemoveSec));
        }
        setStatus(L"Auto-remove timer: " + std::to_wstring(view.dragAutoRemoveSec) + L" s");
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

LRESULT CALLBACK PanelWindow::timerEditProcedure(HWND edit, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<PanelWindow*>(GetWindowLongPtrW(edit, GWLP_USERDATA));
    if (!self || !self->prevTimerEditProc) return DefWindowProcW(edit, msg, wp, lp);
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) {
            self->finishAutoRemoveSecEdit(true);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            self->finishAutoRemoveSecEdit(false);
            return 0;
        }
    }
    if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    if (msg == WM_KILLFOCUS) {
        self->finishAutoRemoveSecEdit(true);
        return 0;
    }
    return CallWindowProcW(self->prevTimerEditProc, edit, msg, wp, lp);
}

std::vector<size_t> PanelWindow::visibleTabIndices() const {
    std::vector<size_t> out;
    if (!store) return out;
    if (view.tab == Tab::Shelf) {
        for (size_t i = 0; i < store->shelf.size(); ++i) {
            if (DropStore::matchesOriginFilter(store->shelf[i].origin, view.shelfFilter)) out.push_back(i);
        }
    } else if (view.tab == Tab::Clipboard && view.viewingClipboardIndex < 0) {
        for (size_t i = 0; i < store->clipboard.size(); ++i) {
            if (DropStore::matchesOriginFilter(store->clipboard[i].origin, view.clipboardFilter)) out.push_back(i);
        }
    } else if (view.tab == Tab::Pairs && !view.picker.active) {
        for (size_t i = 0; i < store->pairs.size(); ++i) out.push_back(i);
    }
    return out;
}

void PanelWindow::moveFocus(int delta) {
    const auto visible = visibleTabIndices();
    if (visible.empty()) {
        view.focusedIndex = -1;
        return;
    }
    int pos = -1;
    for (size_t i = 0; i < visible.size(); ++i) {
        if (static_cast<int>(visible[i]) == view.focusedIndex) { pos = static_cast<int>(i); break; }
    }
    if (pos < 0) pos = (delta > 0) ? 0 : static_cast<int>(visible.size()) - 1;
    else pos = std::clamp(pos + delta, 0, static_cast<int>(visible.size()) - 1);
    view.focusedIndex = static_cast<int>(visible[static_cast<size_t>(pos)]);
    const float stride = (view.tab == Tab::Pairs) ? 96.f : 56.f;
    const float targetY = static_cast<float>(pos) * stride;
    if (targetY < scroll) scroll = targetY;
    else if (targetY > scroll + 220.f) scroll = std::clamp(targetY - 180.f, 0.f, maximumScroll);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::dragHoverChanged(bool active, Tab destination) {
    view.dragHovering = active;
    KillTimer(hwnd, collapse);
    if (active) {
        finishRename(true);
        finishTextExport(false);
        finishClipboardView();
        finishHotkeyRecording(true);
        view.openDropdown = SettingsDropdown::None;
        if (view.tab != destination) {
            scroll = 0;
            view.picker.active = false;
        }
        view.dockOverlayOpen = false;
        if (destination != Tab::Notes) finishNotesEditor(true);
        view.tab = destination;
        setOpen(true);
        if (destination == Tab::Notes) ensureNotesEditor();
        InvalidateRect(hwnd, nullptr, FALSE);
    } else {
        view.dragTabCandidate = -1;
        view.dragOverZip = false;
        KillTimer(hwnd, dragSwitch);
        if (opened && !view.pinned) SetTimer(hwnd, collapse, 400, nullptr);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void PanelWindow::showDroppedItem(DragContent content, bool fromZipDrop) {
    if (fromZipDrop) {
        finishNotesEditor(true);
        view.tab = Tab::Shelf;
        scroll = 0.f;
        if (!store->shelf.empty()) setStatus(L"Zipped to " + store->shelf.front().effectiveName());
    } else if (view.tab == Tab::Notes) {
        syncNotesEditorText();
        scroll = FLT_MAX;
    } else if (view.tab == Tab::Clipboard && content == DragContent::Text) {
        scroll = 0.f;
    } else if (content == DragContent::Text) {
        view.tab = defaultTextTab;
        if (defaultTextTab == Tab::Notes) {
            ensureNotesEditor();
            syncNotesEditorText();
        } else {
            finishNotesEditor(true);
        }
        scroll = (defaultTextTab == Tab::Clipboard) ? 0.f : FLT_MAX;
    } else {
        finishNotesEditor(true);
        view.tab = Tab::Shelf;
        scroll = 0.f;
    }
    notifyShelfCountChanged();
    InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::refresh() {
    if (notesEdit && view.tab == Tab::Notes && !view.dockOverlayOpen) syncNotesEditorText();
    notifyShelfCountChanged();
    if (opened || position > 0) InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::switchTab(Tab next) {
    finishRename(true);
    finishAutoRemoveSecEdit(true);
    finishTextExport(false);
    finishClipboardView();
    finishHotkeyRecording(true);
    view.openDropdown = SettingsDropdown::None;
    view.dockOverlayOpen = false;
    view.focusedIndex = -1;
    lastSelectAnchor = -1;
    if (next != Tab::Notes) finishNotesEditor(true);
    if (view.tab != next) {
        view.tab = next;
        scroll = 0.f;
        view.contentHover = {};
        if (next != Tab::Pairs) {
            view.picker.active = false;
            KillTimer(hwnd, pairsRefresh);
        }
    }
    if (next == Tab::Pairs) {
        refreshPairsCache();
        if (opened) SetTimer(hwnd, pairsRefresh, 1500, nullptr);
    }
    if (next == Tab::Notes && opened) ensureNotesEditor();
}

void PanelWindow::setStatus(const std::wstring& msg) {
    view.statusText = msg;
    SetTimer(hwnd, statusClear, 2400, nullptr);
    InvalidateRect(hwnd, nullptr, FALSE);
    layoutClipboardViewer();
    layoutNotesEditor();
}

void PanelWindow::copyToClipboard(const std::wstring& text) {
    if (text.empty()) return;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return;
    void* dest = GlobalLock(mem);
    if (!dest) {
        GlobalFree(mem);
        return;
    }
    memcpy(dest, text.c_str(), bytes);
    GlobalUnlock(mem);
    if (!OpenClipboard(hwnd)) {
        GlobalFree(mem);
        return;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, mem)) {
        CloseClipboard();
        GlobalFree(mem);
        return;
    }
    CloseClipboard();
}

void PanelWindow::beginRename(int index) {
    if (!store || index < 0 || static_cast<size_t>(index) >= store->shelf.size()) return;
    finishRename(false);
    view.renamingShelfIndex = index;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    const D2D1_RECT_F dip = renderer.renameRect();
    if (dip.right <= dip.left || dip.bottom <= dip.top) {
        view.renamingShelfIndex = -1;
        return;
    }

    const int x = MulDiv(static_cast<int>(std::lround(dip.left)), static_cast<int>(dpi), 96);
    const int y = MulDiv(static_cast<int>(std::lround(dip.top)), static_cast<int>(dpi), 96);
    const int w = std::max(40, MulDiv(static_cast<int>(std::lround(dip.right - dip.left)), static_cast<int>(dpi), 96));
    const int h = std::max(18, MulDiv(static_cast<int>(std::lround(dip.bottom - dip.top)), static_cast<int>(dpi), 96));

    const std::wstring current = store->shelf[static_cast<size_t>(index)].effectiveName();
    renameEdit = CreateWindowExW(0, L"EDIT", current.c_str(),
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        x, y, w, h, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!renameEdit) {
        view.renamingShelfIndex = -1;
        return;
    }

    updateActivationMode();
    SetWindowLongPtrW(renameEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    prevEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(renameEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(renameEditProcedure)));

    if (renameFont) DeleteObject(renameFont);
    renameFont = CreateFontW(-MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_SEMIBOLD,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (renameFont) SendMessageW(renameEdit, WM_SETFONT, reinterpret_cast<WPARAM>(renameFont), TRUE);

    SetForegroundWindow(hwnd);
    SetFocus(renameEdit);

    const auto stemLen = std::filesystem::path(current).stem().wstring().size();
    SendMessageW(renameEdit, EM_SETSEL, 0, stemLen > 0 ? static_cast<LPARAM>(stemLen) : -1);
}

void PanelWindow::finishRename(bool commit) {
    if (!renameEdit) {
        view.renamingShelfIndex = -1;
        return;
    }
    HWND edit = renameEdit;
    renameEdit = nullptr;
    const int idx = view.renamingShelfIndex;
    view.renamingShelfIndex = -1;

    if (commit && store && idx >= 0 && static_cast<size_t>(idx) < store->shelf.size()) {
        const int len = GetWindowTextLengthW(edit);
        if (len > 0) {
            std::wstring text(static_cast<size_t>(len) + 1, L'\0');
            GetWindowTextW(edit, text.data(), len + 1);
            text.resize(static_cast<size_t>(len));
            if (store->renameShelfItem(static_cast<size_t>(idx), std::move(text))) {
                setStatus(L"Renamed destination: " + store->shelf[static_cast<size_t>(idx)].effectiveName());
            } else {
                setStatus(L"Invalid filename");
            }
        }
    }

    if (prevEditProc) {
        SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevEditProc));
        prevEditProc = nullptr;
    }
    DestroyWindow(edit);
    updateActivationMode();
    InvalidateRect(hwnd, nullptr, FALSE);
}

LRESULT CALLBACK PanelWindow::renameEditProcedure(HWND edit, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<PanelWindow*>(GetWindowLongPtrW(edit, GWLP_USERDATA));
    if (!self || !self->prevEditProc) return DefWindowProcW(edit, msg, wp, lp);
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) {
            self->finishRename(true);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            self->finishRename(false);
            return 0;
        }
    }
    if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    if (msg == WM_KILLFOCUS) {
        self->finishRename(true);
        return 0;
    }
    return CallWindowProcW(self->prevEditProc, edit, msg, wp, lp);
}

void PanelWindow::beginClipboardView(int index) {
    if (!store || index < 0 || static_cast<size_t>(index) >= store->clipboard.size()) return;
    finishClipboardView();
    finishTextExport(false);
    view.viewingClipboardIndex = index;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    const D2D1_RECT_F dip = renderer.clipViewRect();
    if (dip.right <= dip.left || dip.bottom <= dip.top) {
        view.viewingClipboardIndex = -1;
        return;
    }

    const int x = MulDiv(static_cast<int>(std::lround(dip.left)), static_cast<int>(dpi), 96);
    const int y = MulDiv(static_cast<int>(std::lround(dip.top)), static_cast<int>(dpi), 96);
    const int w = std::max(40, MulDiv(static_cast<int>(std::lround(dip.right - dip.left)), static_cast<int>(dpi), 96));
    const int h = std::max(40, MulDiv(static_cast<int>(std::lround(dip.bottom - dip.top)), static_cast<int>(dpi), 96));

    const std::wstring normalized = normalizeCrLf(store->clipboard[static_cast<size_t>(index)].text);
    clipViewEdit = CreateWindowExW(0, L"EDIT", normalized.c_str(),
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        x, y, w, h, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!clipViewEdit) {
        view.viewingClipboardIndex = -1;
        return;
    }
    SetWindowLongPtrW(clipViewEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    prevClipEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(clipViewEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(multilineEditProcedure)));
    updateActivationMode();

    if (clipViewFont) DeleteObject(clipViewFont);
    clipViewFont = CreateFontW(-MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (clipViewFont) SendMessageW(clipViewEdit, WM_SETFONT, reinterpret_cast<WPARAM>(clipViewFont), TRUE);
    applyEditTheme(clipViewEdit, true);

    SetForegroundWindow(hwnd);
    SetFocus(clipViewEdit);
    SendMessageW(clipViewEdit, EM_SETSEL, 0, 0);
}

void PanelWindow::layoutClipboardViewer() {
    if (!clipViewEdit) return;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
    positionChildDip(clipViewEdit, dpi, renderer.clipViewRect());
}

void PanelWindow::finishClipboardView() {
    if (clipViewEdit) {
        if (prevClipEditProc) {
            SetWindowLongPtrW(clipViewEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevClipEditProc));
            prevClipEditProc = nullptr;
        }
        DestroyWindow(clipViewEdit);
        clipViewEdit = nullptr;
    }
    view.viewingClipboardIndex = -1;
    updateActivationMode();
}

std::wstring PanelWindow::selectedViewerText() const {
    if (!clipViewEdit) return {};
    DWORD startSel = 0, endSel = 0;
    SendMessageW(clipViewEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&startSel), reinterpret_cast<LPARAM>(&endSel));
    if (endSel <= startSel) return {};
    const std::wstring buf = readEditText(clipViewEdit);
    if (endSel > buf.size()) return {};
    return buf.substr(startSel, endSel - startSel);
}

void PanelWindow::ensureNotesEditor() {
    if (!store || view.tab != Tab::Notes || view.dockOverlayOpen || !hwnd) return;
    if (notesEdit) {
        layoutNotesEditor();
        return;
    }
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    const D2D1_RECT_F dip = renderer.notesRect();
    if (dip.right <= dip.left || dip.bottom <= dip.top) return;

    const int x = MulDiv(static_cast<int>(std::lround(dip.left)), static_cast<int>(dpi), 96);
    const int y = MulDiv(static_cast<int>(std::lround(dip.top)), static_cast<int>(dpi), 96);
    const int w = std::max(40, MulDiv(static_cast<int>(std::lround(dip.right - dip.left)), static_cast<int>(dpi), 96));
    const int h = std::max(40, MulDiv(static_cast<int>(std::lround(dip.bottom - dip.top)), static_cast<int>(dpi), 96));

    const std::wstring normalized = normalizeCrLf(store->notes);
    notesEdit = CreateWindowExW(0, L"EDIT", normalized.c_str(),
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        x, y, w, h, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!notesEdit) return;

    SetWindowLongPtrW(notesEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    prevNotesEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(notesEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(multilineEditProcedure)));
    updateActivationMode();

    if (!clipViewFont) {
        clipViewFont = CreateFontW(-MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }
    if (clipViewFont) SendMessageW(notesEdit, WM_SETFONT, reinterpret_cast<WPARAM>(clipViewFont), TRUE);
    applyEditTheme(notesEdit, true);
    if (ownerHwnd) RegisterPanelChildDropTarget(notesEdit, hwnd, ownerHwnd, *store);
}

void PanelWindow::layoutNotesEditor() {
    if (!notesEdit) return;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
    positionChildDip(notesEdit, dpi, renderer.notesRect());
}

void PanelWindow::syncNotesEditorText() {
    if (!notesEdit || !store) return;
    const std::wstring targetText = normalizeCrLf(store->notes);
    if (readEditText(notesEdit) == targetText) return;
    updatingNotesText = true;
    SetWindowTextW(notesEdit, targetText.c_str());
    updatingNotesText = false;
}

void PanelWindow::finishNotesEditor(bool flushToDisk) {
    KillTimer(hwnd, notesSave);
    if (!notesEdit) return;
    if (flushToDisk && store) {
        store->setNotes(readEditText(notesEdit));
    }
    if (prevNotesEditProc) {
        SetWindowLongPtrW(notesEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevNotesEditProc));
        prevNotesEditProc = nullptr;
    }
    RevokeDragDrop(notesEdit);
    DestroyWindow(notesEdit);
    notesEdit = nullptr;
    updateActivationMode();
}

std::wstring PanelWindow::pendingExportText() const {
    if (!store) return {};
    switch (view.textExportSource) {
    case TextExportSource::ClipboardSelected:
        return store->joinedSelectedClipboard();
    case TextExportSource::ClipboardItem:
        if (view.textExportIndex >= 0 && static_cast<size_t>(view.textExportIndex) < store->clipboard.size()) {
            return store->clipboard[static_cast<size_t>(view.textExportIndex)].text;
        }
        return {};
    case TextExportSource::ClipboardViewer: {
        const std::wstring sel = selectedViewerText();
        if (!sel.empty()) return sel;
        if (view.viewingClipboardIndex >= 0 &&
            static_cast<size_t>(view.viewingClipboardIndex) < store->clipboard.size()) {
            return store->clipboard[static_cast<size_t>(view.viewingClipboardIndex)].text;
        }
        return {};
    }
    case TextExportSource::Notes:
        return notesEdit ? readEditText(notesEdit) : store->notes;
    case TextExportSource::None:
        return {};
    }
    return {};
}

void PanelWindow::beginTextExport(TextExportSource src, int index) {
    if (!store) return;
    finishTextExport(false);
    finishRename(true);
    view.textExportSource = src;
    view.textExportIndex = index;
    if (pendingExportText().empty()) {
        view.textExportSource = TextExportSource::None;
        view.textExportIndex = -1;
        setStatus(L"No text to save as file");
        return;
    }
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
    if (view.viewingClipboardIndex >= 0) layoutClipboardViewer();
    if (notesEdit) layoutNotesEditor();

    const D2D1_RECT_F dip = renderer.exportNameRect();
    if (dip.right <= dip.left || dip.bottom <= dip.top) {
        view.textExportSource = TextExportSource::None;
        view.textExportIndex = -1;
        return;
    }
    const int x = MulDiv(static_cast<int>(std::lround(dip.left)), static_cast<int>(dpi), 96);
    const int y = MulDiv(static_cast<int>(std::lround(dip.top)), static_cast<int>(dpi), 96);
    const int w = std::max(40, MulDiv(static_cast<int>(std::lround(dip.right - dip.left)), static_cast<int>(dpi), 96));
    const int h = std::max(18, MulDiv(static_cast<int>(std::lround(dip.bottom - dip.top)), static_cast<int>(dpi), 96));

    const std::wstring suggested = store->suggestTextFileName();
    textExportEdit = CreateWindowExW(0, L"EDIT", suggested.c_str(),
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        x, y, w, h, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!textExportEdit) {
        view.textExportSource = TextExportSource::None;
        view.textExportIndex = -1;
        return;
    }

    updateActivationMode();
    SetWindowLongPtrW(textExportEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    prevExportEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(textExportEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(exportEditProcedure)));

    if (!renameFont) {
        renameFont = CreateFontW(-MulDiv(13, static_cast<int>(dpi), 96), 0, 0, 0, FW_SEMIBOLD,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }
    if (renameFont) SendMessageW(textExportEdit, WM_SETFONT, reinterpret_cast<WPARAM>(renameFont), TRUE);

    SetForegroundWindow(hwnd);
    SetFocus(textExportEdit);
    const auto stemLen = std::filesystem::path(suggested).stem().wstring().size();
    SendMessageW(textExportEdit, EM_SETSEL, 0, stemLen > 0 ? static_cast<LPARAM>(stemLen) : -1);
}

void PanelWindow::layoutTextExportEdit() {
    if (!textExportEdit) return;
    positionChildDip(textExportEdit, dpi, renderer.exportNameRect());
}

void PanelWindow::finishTextExport(bool commit) {
    if (!textExportEdit && view.textExportSource == TextExportSource::None) return;
    HWND edit = textExportEdit;
    textExportEdit = nullptr;

    std::wstring savedName;
    bool ok = false;
    if (commit && store && edit) {
        const std::wstring requested = readEditText(edit);
        const std::wstring text = pendingExportText();
        const auto saved = store->saveTextToShelf(text, requested);
        if (!saved.empty()) {
            savedName = saved.filename().wstring();
            ok = true;
        }
    }

    view.textExportSource = TextExportSource::None;
    view.textExportIndex = -1;

    if (edit) {
        if (prevExportEditProc) {
            SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevExportEditProc));
            prevExportEditProc = nullptr;
        }
        DestroyWindow(edit);
    }
    updateActivationMode();
    InvalidateRect(hwnd, nullptr, FALSE);
    if (clipViewEdit) layoutClipboardViewer();
    if (notesEdit) layoutNotesEditor();
    if (commit) {
        if (ok) notifyShelfCountChanged();
        setStatus(ok ? (L"Saved to Shelf: " + savedName) : L"Could not save text file");
    }
}

LRESULT CALLBACK PanelWindow::multilineEditProcedure(HWND edit, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<PanelWindow*>(GetWindowLongPtrW(edit, GWLP_USERDATA));
    WNDPROC prev = self ? (edit == self->notesEdit ? self->prevNotesEditProc : self->prevClipEditProc) : nullptr;
    if (!self || !prev) return DefWindowProcW(edit, msg, wp, lp);
    if (msg == WM_KEYDOWN && wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return 0;
    }
    return CallWindowProcW(prev, edit, msg, wp, lp);
}

LRESULT CALLBACK PanelWindow::exportEditProcedure(HWND edit, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<PanelWindow*>(GetWindowLongPtrW(edit, GWLP_USERDATA));
    if (!self || !self->prevExportEditProc) return DefWindowProcW(edit, msg, wp, lp);
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) {
            self->finishTextExport(true);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            self->finishTextExport(false);
            return 0;
        }
        if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(edit, EM_SETSEL, 0, -1);
            return 0;
        }
    }
    if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
    return CallWindowProcW(self->prevExportEditProc, edit, msg, wp, lp);
}

void PanelWindow::beginHotkeyRecording() {
    view.recordingHotkey = true;
    updateActivationMode();
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::finishHotkeyRecording(bool cancelled) {
    if (!view.recordingHotkey) return;
    view.recordingHotkey = false;
    updateActivationMode();
    if (cancelled) setStatus(L"Shortcut unchanged");
    else InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::updateDragHoverCoords(const POINTL* screenPt) {
    if (!screenPt) return;
    POINT client{screenPt->x, screenPt->y};
    ScreenToClient(hwnd, &client);
    RECT r{};
    GetClientRect(hwnd, &r);
    const float s = 96.f / static_cast<float>(dpi);
    const float x = static_cast<float>(client.x) * s;
    const float y = static_cast<float>(client.y) * s;
    const int header = Renderer::hit(x, y, static_cast<float>(r.right) * s);
    const int prevHover = view.headerHover;
    const bool prevZipHover = view.dragOverZip;
    view.headerHover = (header >= 0 && header < 4) ? header : -1;
    view.dragOverZip = (!draggingOutClipboard && !view.dockOverlayOpen &&
                        view.tab == Tab::Shelf && renderer.isOverZip(x, y));

    if (header >= 0 && header < 4) {
        if (static_cast<int>(view.tab) != header || view.dockOverlayOpen) {
            if (view.dragTabCandidate != header) {
                view.dragTabCandidate = header;
                SetTimer(hwnd, dragSwitch, 150, nullptr);
            }
        } else {
            view.dragTabCandidate = -1;
            KillTimer(hwnd, dragSwitch);
        }
    } else {
        if (view.dragTabCandidate != -1) {
            view.dragTabCandidate = -1;
            KillTimer(hwnd, dragSwitch);
        }
    }
    if (prevHover != view.headerHover || prevZipHover != view.dragOverZip) InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::layout(RECT area, UINT scale, bool dockLeft) {
    work = area;
    dpi = scale;
    left = dockLeft;
    view.dockLeft = dockLeft;
    if (opened || position > 0) {
        place();
        if (clipViewEdit) layoutClipboardViewer();
        if (notesEdit) layoutNotesEditor();
        if (textExportEdit) layoutTextExportEdit();
    }
}

void PanelWindow::place() {
    const int inset = MulDiv(10, dpi, 96);
    const int w = std::clamp<int>(MulDiv(view.panelWidthDip, dpi, 96), 1, std::max<int>(1, work.right - work.left - 2 * inset));
    const int h = MulDiv(work.bottom - work.top, 68, 100);
    const int delta = static_cast<int>(std::lround(position * (w + inset)));
    const int x = left ? work.left - w + delta : work.right - delta;
    if (position < 1) {
        HRGN clip = CreateRectRgn(std::clamp<int>(work.left - x, 0, w), 0, std::clamp<int>(work.right - x, 0, w), h);
        if (clip && !SetWindowRgn(hwnd, clip, FALSE)) DeleteObject(clip);
    } else {
        SetWindowRgn(hwnd, nullptr, FALSE);
    }
    SetWindowPos(hwnd, HWND_TOPMOST, x, work.top + (work.bottom - work.top - h) / 2, w, h, SWP_NOACTIVATE);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void PanelWindow::setOpen(bool value) {
    if (value == opened) return;
    if (!value) {
        KillTimer(hwnd, pairsRefresh);
        finishRename(true);
        finishAutoRemoveSecEdit(true);
        finishTextExport(false);
        finishNotesEditor(true);
        finishClipboardView();
        finishHotkeyRecording(false);
        view.openDropdown = SettingsDropdown::None;
        view.focusedIndex = -1;
    }
    if (value && !renderer.initialize()) {
        renderer.discard();
        MessageBoxW(hwnd, L"Could not initialize the panel renderer.", L"EdgeShelf", MB_ICONERROR);
        return;
    }
    KillTimer(hwnd, collapse);
    opened = value;
    start = position;
    started = GetTickCount64();
    if (value) {
        if (view.tab == Tab::Pairs) {
            refreshPairsCache();
            SetTimer(hwnd, pairsRefresh, 1500, nullptr);
        }
        place();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
    if (!SetTimer(hwnd, motion, USER_TIMER_MINIMUM, nullptr)) {
        started -= 180;
        frame();
    }
}

void PanelWindow::frame() {
    const double t = std::min(1.0, static_cast<double>(GetTickCount64() - started) / 180.);
    const double remaining = 1. - t;
    position = start + ((opened ? 1. : 0.) - start) * (1. - remaining * remaining * remaining);
    place();
    if (t == 1.) {
        KillTimer(hwnd, motion);
        if (!opened) {
            ShowWindow(hwnd, SW_HIDE);
            if (store) renderer.pruneUnusedPreviews(*store);
            view.headerHover = -1;
            view.contentHover = {};
            view.dragTabCandidate = -1;
            view.dragOverZip = false;
            view.dockOverlayOpen = false;
            pressedHit = {};
            pendingDragIndex = -1;
            pendingDragKind = HitKind::None;
            resizingPanel = false;
        } else {
            if (view.tab == Tab::Notes && !view.dockOverlayOpen) ensureNotesEditor();
            checkLeave();
        }
    } else {
        UpdateWindow(hwnd);
        DwmFlush();
    }
}

void PanelWindow::checkLeave() {
    KillTimer(hwnd, collapse);
    RECT rect{};
    POINT pt{};
    GetWindowRect(hwnd, &rect);
    GetCursorPos(&pt);
    if (opened && !view.pinned && !view.dragHovering && !draggingOut &&
        !renameEdit && !clipViewEdit && !textExportEdit && !timerEdit && !view.recordingHotkey &&
        view.openDropdown == SettingsDropdown::None && !PtInRect(&rect, pt)) {
        if (notesEdit && GetFocus() == notesEdit) return;
        SetTimer(hwnd, collapse, 400, nullptr);
    }
}

HitResult PanelWindow::hitAt(LPARAM lp) const {
    RECT r{};
    GetClientRect(hwnd, &r);
    const float s = 96.f / static_cast<float>(dpi);
    return renderer.hitTest(GET_X_LPARAM(lp) * s, GET_Y_LPARAM(lp) * s, static_cast<float>(r.right) * s);
}

LRESULT CALLBACK PanelWindow::procedure(HWND w, UINT m, WPARAM p, LPARAM l) {
    auto* self = reinterpret_cast<PanelWindow*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        self = static_cast<PanelWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->hwnd = w;
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->handle(m, p, l) : DefWindowProcW(w, m, p, l);
}

LRESULT PanelWindow::handle(UINT m, WPARAM p, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        HWND child = ChildWindowFromPointEx(hwnd, pt, CWP_SKIPINVISIBLE);
        const bool overChild = (child && child != hwnd);
        return (overChild || renameEdit || textExportEdit || timerEdit || view.recordingHotkey) ? MA_ACTIVATE : MA_NOACTIVATE;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        if (reinterpret_cast<HWND>(l) == renameEdit ||
            reinterpret_cast<HWND>(l) == clipViewEdit ||
            reinterpret_cast<HWND>(l) == notesEdit ||
            reinterpret_cast<HWND>(l) == textExportEdit ||
            reinterpret_cast<HWND>(l) == timerEdit) {
            HDC hdc = reinterpret_cast<HDC>(p);
            SetTextColor(hdc, toColorRef(view.colors.primary));
            SetBkColor(hdc, toColorRef(view.colors.surfaceAlt));
            return reinterpret_cast<LRESULT>(editBgBrush ? editBgBrush : GetStockObject(BLACK_BRUSH));
        }
        break;
    case WM_COMMAND:
        if (HIWORD(p) == EN_CHANGE && store) {
            HWND srcEdit = reinterpret_cast<HWND>(l);
            if (srcEdit == notesEdit && !updatingNotesText) {
                const bool wasEmpty = store->notes.empty();
                store->notes = readEditText(notesEdit);
                SetTimer(hwnd, notesSave, 350, nullptr);
                if (wasEmpty != store->notes.empty()) {
                    const RECT topBand{0, 0, 10000, MulDiv(78, static_cast<int>(dpi), 96)};
                    InvalidateRect(hwnd, &topBand, FALSE);
                }
                return 0;
            }
            if (srcEdit == clipViewEdit && view.viewingClipboardIndex >= 0) {
                store->updateClipboardEntry(static_cast<size_t>(view.viewingClipboardIndex), readEditText(clipViewEdit));
                return 0;
            }
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(p) == WA_INACTIVE && view.recordingHotkey) {
            finishHotkeyRecording(true);
        }
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (view.recordingHotkey) {
            const UINT vk = static_cast<UINT>(p);
            if (vk == VK_ESCAPE) {
                finishHotkeyRecording(true);
                return 0;
            }
            if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
                vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
                vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
                vk == VK_LWIN || vk == VK_RWIN) {
                return 0;
            }
            UINT mods = 0;
            if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
            if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
            if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
            if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= MOD_WIN;
            if (mods == 0 && !(vk >= VK_F1 && vk <= VK_F12)) {
                setStatus(L"Include Ctrl, Alt, Shift, or Win (or F1-F12)");
                return 0;
            }
            view.recordingHotkey = false;
            updateActivationMode();
            if (ownerHwnd) {
                const LRESULT ok = SendMessageW(ownerHwnd, PanelHotkeyChanged, mods, static_cast<LPARAM>(vk));
                setStatus(ok ? (L"Shortcut set: " + view.hotkeyLabel) : L"Shortcut unavailable (already in use)");
            }
            return 0;
        }
        if (m == WM_KEYDOWN && !renameEdit && !textExportEdit && !timerEdit && !clipViewEdit && (!notesEdit || GetFocus() != notesEdit)) {
            if ((GetKeyState(VK_CONTROL) & 0x8000) && p >= '1' && p <= '4') {
                switchTab(static_cast<Tab>(p - '1'));
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (p == VK_ESCAPE) {
                if (view.openDropdown != SettingsDropdown::None) {
                    view.openDropdown = SettingsDropdown::None;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (store) {
                    if (view.tab == Tab::Shelf && store->selectedShelfCount() > 0) {
                        store->clearShelfSelection();
                        setStatus(L"Selection cleared");
                        return 0;
                    }
                    if (view.tab == Tab::Clipboard && store->selectedClipboardCount() > 0) {
                        store->clearClipboardSelection();
                        setStatus(L"Selection cleared");
                        return 0;
                    }
                    if (view.tab == Tab::Pairs && store->selectedPairCount() > 0) {
                        store->clearPairSelection();
                        setStatus(L"Selection cleared");
                        return 0;
                    }
                }
            }
            if (p == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) && store && !view.dockOverlayOpen) {
                if (view.tab == Tab::Shelf) store->selectAllShelf(view.shelfFilter);
                else if (view.tab == Tab::Clipboard) store->selectAllClipboard(view.clipboardFilter);
                else if (view.tab == Tab::Pairs) store->selectAllPairs();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (!view.dockOverlayOpen && store) {
                if (p == VK_DOWN) { moveFocus(1); return 0; }
                if (p == VK_UP) { moveFocus(-1); return 0; }
                if (p == VK_SPACE && view.focusedIndex >= 0) {
                    const size_t fi = static_cast<size_t>(view.focusedIndex);
                    if (view.tab == Tab::Shelf && fi < store->shelf.size()) store->toggleShelfSelection(fi);
                    else if (view.tab == Tab::Clipboard && fi < store->clipboard.size()) store->toggleClipboardSelection(fi);
                    else if (view.tab == Tab::Pairs && fi < store->pairs.size()) store->togglePairSelection(fi);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (p == VK_RETURN && view.focusedIndex >= 0) {
                    const size_t fi = static_cast<size_t>(view.focusedIndex);
                    if (view.tab == Tab::Shelf && fi < store->shelf.size()) {
                        ShellExecuteW(hwnd, L"open", store->shelf[fi].path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        return 0;
                    }
                    if (view.tab == Tab::Clipboard && fi < store->clipboard.size()) {
                        beginClipboardView(view.focusedIndex);
                        return 0;
                    }
                    if (view.tab == Tab::Pairs && fi < store->pairs.size()) {
                        bool needsRetry = false;
                        if (startActivateAndTilePair(store->pairs[fi], work, needsRetry)) {
                            if (needsRetry) {
                                pendingPairIndex = view.focusedIndex;
                                pairTileAttempts = 0;
                                SetTimer(hwnd, pairTileRetry, 150, nullptr);
                                setStatus(L"Launching pair windows...");
                            } else if (!view.pinned) {
                                setOpen(false);
                            }
                        } else {
                            setStatus(L"Could not restore pair windows");
                        }
                        return 0;
                    }
                }
                if (p == VK_DELETE) {
                    if (view.tab == Tab::Shelf) {
                        if (store->selectedShelfCount() > 0) {
                            store->removeSelectedShelf();
                            renderer.pruneUnusedPreviews(*store);
                            notifyShelfCountChanged();
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        } else if (view.focusedIndex >= 0 && store->removeShelfItem(static_cast<size_t>(view.focusedIndex))) {
                            renderer.pruneUnusedPreviews(*store);
                            notifyShelfCountChanged();
                            view.focusedIndex = -1;
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        }
                    } else if (view.tab == Tab::Clipboard) {
                        if (store->selectedClipboardCount() > 0) {
                            store->removeSelectedClipboard();
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        } else if (view.focusedIndex >= 0 && store->removeClipboardEntry(static_cast<size_t>(view.focusedIndex))) {
                            view.focusedIndex = -1;
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        }
                    } else if (view.tab == Tab::Pairs) {
                        if (store->selectedPairCount() > 0) {
                            store->removeSelectedPairs();
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        } else if (view.focusedIndex >= 0 && store->removePair(static_cast<size_t>(view.focusedIndex))) {
                            view.focusedIndex = -1;
                            InvalidateRect(hwnd, nullptr, FALSE);
                            return 0;
                        }
                    }
                }
            }
        }
        break;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT && !draggingOut) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (resizingPanel || isOnResizeEdge(pt.x)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    case PanelPreviewReady:
        renderer.consumeReadyPreviews();
        if (opened || position > 0) InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case PanelZipCompleted: {
        std::unique_ptr<std::filesystem::path> zipPath(reinterpret_cast<std::filesystem::path*>(l));
        view.zipBusy = false;
        if (store && zipPath && !zipPath->empty()) {
            auto pos = std::find_if(store->shelf.begin(), store->shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
            store->shelf.insert(pos, ShelfEntry{*zipPath, true, zipPath->filename().wstring(), false, false, 0, ItemOrigin::Generated});
            view.tab = Tab::Shelf;
            scroll = 0.f;
            notifyShelfCountChanged();
            setStatus(L"Zipped to " + zipPath->filename().wstring());
        } else {
            setStatus(L"Could not create zip archive");
        }
        return 0;
    }
    case PanelZipExternalPaths: {
        std::unique_ptr<std::vector<std::wstring>> paths(reinterpret_cast<std::vector<std::wstring>*>(l));
        if (paths && !paths->empty()) {
            std::vector<ZipSourceItem> zipItems;
            zipItems.reserve(paths->size());
            for (const auto& pStr : *paths) {
                std::filesystem::path fsPath(pStr);
                zipItems.push_back({fsPath, fsPath.filename().wstring()});
            }
            view.tab = Tab::Shelf;
            startAsyncZip(std::move(zipItems));
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        if (opened || position > 0) renderer.paint(hwnd, dpi, view, *store, scroll, maximumScroll);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case PanelQueryTab:
        return static_cast<LRESULT>(view.tab);
    case PanelQueryDraggingOut:
        return (draggingOut ? 1 : 0) | (draggingOutShelf ? 2 : 0) | (draggingOutClipboard ? 4 : 0);
    case PanelZipDraggedItems: {
        if (!store || activeDragItems.empty() || view.zipBusy) return 0;
        internalDropHandled = true;
        std::vector<ZipSourceItem> zipItems;
        zipItems.reserve(activeDragItems.size());
        for (const auto& item : activeDragItems) {
            zipItems.push_back({item.path, item.destinationName});
        }
        startAsyncZip(std::move(zipItems));
        return 1;
    }
    case PanelMoveDraggedClipboardToNotes: {
        if (!store) return 0;
        internalDropHandled = true;
        bool moved = false;
        if (activeDragClipboardMulti) {
            moved = store->moveSelectedClipboardToNotes() > 0;
        } else if (activeDragClipboardIndex >= 0 &&
                   static_cast<size_t>(activeDragClipboardIndex) < store->clipboard.size()) {
            moved = store->moveClipboardEntryToNotes(static_cast<size_t>(activeDragClipboardIndex));
        }
        if (moved) {
            view.tab = Tab::Notes;
            ensureNotesEditor();
            syncNotesEditorText();
            scroll = FLT_MAX;
            setStatus(L"Moved to Notes");
            return 1;
        }
        return 0;
    }
    case PanelQueryDropOnZip: {
        const auto* screenPt = reinterpret_cast<const POINTL*>(l);
        if (!screenPt || view.dockOverlayOpen || view.tab != Tab::Shelf) return 0;
        POINT client{screenPt->x, screenPt->y};
        ScreenToClient(hwnd, &client);
        const float s = 96.f / static_cast<float>(dpi);
        return renderer.isOverZip(static_cast<float>(client.x) * s, static_cast<float>(client.y) * s) ? 1 : 0;
    }
    case PanelDragHover: {
        const int action = LOWORD(p);
        const auto content = static_cast<DragContent>(HIWORD(p));
        if (action == 0) {
            view.dragHovering = false;
            view.dragTabCandidate = -1;
            view.headerHover = -1;
            view.dragOverZip = false;
            KillTimer(hwnd, dragSwitch);
            if (opened && !view.pinned && !draggingOut) SetTimer(hwnd, collapse, 400, nullptr);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else {
            KillTimer(hwnd, collapse);
            view.dragHovering = true;
            if (action == 1 && !opened) {
                const Tab destination = content == DragContent::Text ? defaultTextTab : Tab::Shelf;
                if (view.tab != destination) {
                    scroll = 0.f;
                    view.picker.active = false;
                }
                view.dockOverlayOpen = false;
                view.openDropdown = SettingsDropdown::None;
                if (destination != Tab::Notes) finishNotesEditor(true);
                view.tab = destination;
                setOpen(true);
                if (destination == Tab::Notes) ensureNotesEditor();
            }
            updateDragHoverCoords(reinterpret_cast<const POINTL*>(l));
        }
        return 0;
    }
    case WM_TIMER:
        if (p == motion) frame();
        if (p == collapse) {
            KillTimer(hwnd, collapse);
            POINT pt{};
            RECT r{};
            GetCursorPos(&pt);
            GetWindowRect(hwnd, &r);
            if (!view.pinned && !view.dragHovering && !draggingOut &&
                !renameEdit && !clipViewEdit && !textExportEdit && !timerEdit && !view.recordingHotkey &&
                view.openDropdown == SettingsDropdown::None &&
                !(notesEdit && GetFocus() == notesEdit) && !PtInRect(&r, pt)) {
                setOpen(false);
            } else if (opened && PtInRect(&r, pt) && !tracking) {
                TRACKMOUSEEVENT e{sizeof(e), TME_LEAVE, hwnd, 0};
                tracking = TrackMouseEvent(&e) != FALSE;
            }
        }
        if (p == dragSwitch) {
            KillTimer(hwnd, dragSwitch);
            if (view.dragHovering && view.dragTabCandidate >= 0 && view.dragTabCandidate < 4) {
                switchTab(static_cast<Tab>(view.dragTabCandidate));
                view.dragTabCandidate = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        if (p == statusClear) {
            KillTimer(hwnd, statusClear);
            view.statusText.clear();
            InvalidateRect(hwnd, nullptr, FALSE);
            layoutClipboardViewer();
            layoutNotesEditor();
        }
        if (p == notesSave) {
            KillTimer(hwnd, notesSave);
            if (notesEdit && store) store->setNotes(readEditText(notesEdit));
        }
        if (p == pairsRefresh) {
            if (opened && view.tab == Tab::Pairs && !view.dockOverlayOpen) {
                refreshPairsCache();
                InvalidateRect(hwnd, nullptr, FALSE);
            } else {
                KillTimer(hwnd, pairsRefresh);
            }
        }
        if (p == pairTileRetry) {
            if (!store || pendingPairIndex < 0 || static_cast<size_t>(pendingPairIndex) >= store->pairs.size()) {
                KillTimer(hwnd, pairTileRetry);
                pendingPairIndex = -1;
            } else {
                const bool done = pollAndTilePendingPair(store->pairs[static_cast<size_t>(pendingPairIndex)], work);
                if (done || ++pairTileAttempts >= 30) {
                    KillTimer(hwnd, pairTileRetry);
                    pendingPairIndex = -1;
                    if (done) {
                        setStatus(L"Pair tiled");
                        if (!view.pinned) setOpen(false);
                    }
                }
            }
        }
        return 0;
    case WM_MOUSEWHEEL:
        finishRename(true);
        view.openDropdown = SettingsDropdown::None;
        scroll = std::clamp(scroll - 48.f * GET_WHEEL_DELTA_WPARAM(p) / WHEEL_DELTA, 0.f, maximumScroll);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        KillTimer(hwnd, collapse);
        if (resizingPanel) {
            POINT pt{};
            GetCursorPos(&pt);
            const int deltaPx = left ? (pt.x - resizeStartScreenX) : (resizeStartScreenX - pt.x);
            const int deltaDip = MulDiv(deltaPx, 96, static_cast<int>(dpi));
            const int nextW = std::clamp(resizeStartWidthDip + deltaDip, 280, 520);
            if (nextW != view.panelWidthDip) {
                view.panelWidthDip = nextW;
                place();
                if (clipViewEdit) layoutClipboardViewer();
                if (notesEdit) layoutNotesEditor();
                if (textExportEdit) layoutTextExportEdit();
            }
            return 0;
        }
        if (!tracking) {
            TRACKMOUSEEVENT e{sizeof(e), TME_LEAVE, hwnd, 0};
            tracking = TrackMouseEvent(&e) != FALSE;
        }
        if (pendingDragIndex >= 0 && (p & MK_LBUTTON)) {
            const int dx = std::abs(GET_X_LPARAM(l) - dragStartClient.x);
            const int dy = std::abs(GET_Y_LPARAM(l) - dragStartClient.y);
            if (dx >= GetSystemMetrics(SM_CXDRAG) || dy >= GetSystemMetrics(SM_CYDRAG)) {
                const int idx = pendingDragIndex;
                const HitKind kind = pendingDragKind;
                pendingDragIndex = -1;
                pendingDragKind = HitKind::None;
                pressedHit = {};
                if (GetCapture() == hwnd) ReleaseCapture();
                if (kind == HitKind::ShelfCard && idx >= 0 && static_cast<size_t>(idx) < store->shelf.size()) {
                    activeDragItems.clear();
                    const auto& clicked = store->shelf[static_cast<size_t>(idx)];
                    if (clicked.selected && store->selectedShelfCount() > 1) {
                        for (const auto& entry : store->shelf) {
                            if (entry.selected) activeDragItems.push_back({entry.path, entry.effectiveName()});
                        }
                    } else {
                        activeDragItems.push_back({clicked.path, clicked.effectiveName()});
                    }
                    draggingOut = true;
                    draggingOutShelf = true;
                    draggingOutClipboard = false;
                    internalDropHandled = false;
                    DWORD outEffect = DROPEFFECT_NONE;
                    const HRESULT hr = StartShelfDragOut(activeDragItems, &outEffect);
                    draggingOutShelf = false;
                    draggingOut = false;
                    if (hr == DRAGDROP_S_DROP && outEffect != DROPEFFECT_NONE && !internalDropHandled && view.dragAutoRemove) {
                        std::vector<std::filesystem::path> draggedPaths;
                        draggedPaths.reserve(activeDragItems.size());
                        for (const auto& di : activeDragItems) draggedPaths.push_back(di.path);
                        const ULONGLONG expireAt = GetTickCount64() + static_cast<ULONGLONG>(view.dragAutoRemoveSec) * 1000ULL;
                        store->scheduleShelfExpire(draggedPaths, expireAt);
                        setStatus(L"Auto-removing in " + std::to_wstring(view.dragAutoRemoveSec) + L"s");
                    }
                    activeDragItems.clear();
                    view.dragOverZip = false;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    checkLeave();
                } else if (kind == HitKind::ClipboardItem && idx >= 0 &&
                           static_cast<size_t>(idx) < store->clipboard.size()) {
                    const auto& clicked = store->clipboard[static_cast<size_t>(idx)];
                    activeDragClipboardMulti = clicked.selected && store->selectedClipboardCount() > 1;
                    activeDragClipboardIndex = idx;
                    std::vector<std::wstring> draggedTexts;
                    if (activeDragClipboardMulti) {
                        for (const auto& ce : store->clipboard) {
                            if (ce.selected) draggedTexts.push_back(ce.text);
                        }
                    } else {
                        draggedTexts.push_back(clicked.text);
                    }
                    const std::wstring text = activeDragClipboardMulti
                        ? store->joinedSelectedClipboard()
                        : clicked.text;
                    draggingOut = true;
                    draggingOutShelf = false;
                    draggingOutClipboard = true;
                    internalDropHandled = false;
                    DWORD outEffect = DROPEFFECT_NONE;
                    const HRESULT hr = StartTextDragOut(text, &outEffect);
                    draggingOutClipboard = false;
                    draggingOut = false;
                    if (hr == DRAGDROP_S_DROP && outEffect != DROPEFFECT_NONE && !internalDropHandled && view.dragAutoRemove) {
                        const ULONGLONG expireAt = GetTickCount64() + static_cast<ULONGLONG>(view.dragAutoRemoveSec) * 1000ULL;
                        store->scheduleClipboardExpire(draggedTexts, expireAt);
                        setStatus(L"Auto-removing in " + std::to_wstring(view.dragAutoRemoveSec) + L"s");
                    }
                    activeDragClipboardIndex = -1;
                    activeDragClipboardMulti = false;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    checkLeave();
                }
                return 0;
            }
        }
        const HitResult hit = hitAt(l);
        const int newHeader = hit.kind == HitKind::Tab ? hit.index
                            : (hit.kind == HitKind::Pin ? 4
                            : (hit.kind == HitKind::Close ? 5
                            : (hit.kind == HitKind::DockSettings ? 6
                            : (hit.kind == HitKind::KeepAwake ? 7 : -1))));
        const HitResult newContent = (newHeader == -1) ? hit : HitResult{};
        if (view.headerHover != newHeader || !(view.contentHover == newContent)) {
            view.headerHover = newHeader;
            view.contentHover = newContent;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking = false;
        view.headerHover = -1;
        view.contentHover = {};
        if (pendingDragIndex < 0) pressedHit = {};
        InvalidateRect(hwnd, nullptr, FALSE);
        checkLeave();
        return 0;
    case WM_LBUTTONDOWN: {
        if (renameEdit) finishRename(true);
        if (timerEdit) finishAutoRemoveSecEdit(true);
        view.focusedIndex = -1;
        if (isOnResizeEdge(GET_X_LPARAM(l)) && !view.recordingHotkey) {
            resizingPanel = true;
            POINT pt{};
            GetCursorPos(&pt);
            resizeStartScreenX = pt.x;
            resizeStartWidthDip = view.panelWidthDip;
            SetCapture(hwnd);
            return 0;
        }
        const HitResult hit = hitAt(l);
        if (view.recordingHotkey && hit.kind != HitKind::SettingsHotkeyRecord) finishHotkeyRecording(true);
        pressedHit = hit;
        if ((hit.kind == HitKind::ShelfCard || hit.kind == HitKind::ClipboardItem) && hit.index >= 0) {
            pendingDragIndex = hit.index;
            pendingDragKind = hit.kind;
            dragStartClient = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            SetCapture(hwnd);
        } else {
            pendingDragIndex = -1;
            pendingDragKind = HitKind::None;
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const HitResult hit = hitAt(l);
        if (hit.kind == HitKind::ShelfCard && hit.index >= 0 &&
            static_cast<size_t>(hit.index) < store->shelf.size()) {
            const auto& path = store->shelf[static_cast<size_t>(hit.index)].path;
            ShellExecuteW(hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd) ReleaseCapture();
        if (resizingPanel) {
            resizingPanel = false;
            if (ownerHwnd) SendMessageW(ownerHwnd, PanelWidthChanged, static_cast<WPARAM>(view.panelWidthDip), 0);
            setStatus(L"Panel width: " + std::to_wstring(view.panelWidthDip) + L" px");
            return 0;
        }
        pendingDragIndex = -1;
        pendingDragKind = HitKind::None;
        const HitResult hit = hitAt(l);
        if (hit == pressedHit) {
            switch (hit.kind) {
            case HitKind::Tab:
                if (hit.index >= 0 && hit.index < 4) switchTab(static_cast<Tab>(hit.index));
                break;
            case HitKind::Pin:
                view.pinned = !view.pinned;
                setStatus(view.pinned ? L"Panel locked open" : L"Panel auto-hides on leave");
                checkLeave();
                break;
            case HitKind::Close:
                setOpen(false);
                break;
            case HitKind::KeepAwake:
                view.keepAwake = !view.keepAwake;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelKeepAwakeChanged, view.keepAwake ? 1 : 0, 0);
                setStatus(view.keepAwake
                    ? (view.awakeMode == AwakeMode::AntiIdle ? L"Screen Awake: ON (+ Anti-Idle)" : L"Screen Awake: ON")
                    : L"Screen Awake: OFF");
                break;
            case HitKind::DockSettings:
                finishRename(true);
                finishTextExport(false);
                finishNotesEditor(true);
                finishClipboardView();
                finishHotkeyRecording(false);
                view.openDropdown = SettingsDropdown::None;
                view.dockOverlayOpen = !view.dockOverlayOpen;
                scroll = 0.f;
                if (view.dockOverlayOpen) view.monitors = enumerateMonitors();
                else if (view.tab == Tab::Notes) ensureNotesEditor();
                break;
            case HitKind::DockClose:
                finishHotkeyRecording(false);
                view.openDropdown = SettingsDropdown::None;
                view.dockOverlayOpen = false;
                scroll = 0.f;
                if (view.tab == Tab::Notes) ensureNotesEditor();
                break;
            case HitKind::SettingsDropdownEdge:
                view.openDropdown = (view.openDropdown == SettingsDropdown::Edge) ? SettingsDropdown::None : SettingsDropdown::Edge;
                break;
            case HitKind::SettingsDropdownMonitor:
                view.monitors = enumerateMonitors();
                view.openDropdown = (view.openDropdown == SettingsDropdown::Monitor) ? SettingsDropdown::None : SettingsDropdown::Monitor;
                break;
            case HitKind::SettingsDropdownWidth:
                view.openDropdown = (view.openDropdown == SettingsDropdown::Width) ? SettingsDropdown::None : SettingsDropdown::Width;
                break;
            case HitKind::SettingsWidthPreset:
                view.openDropdown = SettingsDropdown::None;
                if (hit.index >= 280 && hit.index <= 520) {
                    view.panelWidthDip = hit.index;
                    place();
                    if (ownerHwnd) SendMessageW(ownerHwnd, PanelWidthChanged, static_cast<WPARAM>(view.panelWidthDip), 0);
                    setStatus(L"Panel width: " + std::to_wstring(view.panelWidthDip) + L" px");
                }
                break;
            case HitKind::SettingsHoverOpenToggle:
                view.openDropdown = SettingsDropdown::None;
                view.hoverToOpen = !view.hoverToOpen;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelHoverOpenChanged, view.hoverToOpen ? 1 : 0, 0);
                setStatus(view.hoverToOpen ? L"Hover edge to open: ON" : L"Hover edge to open: OFF");
                break;
            case HitKind::SettingsDropdownTheme:
                view.openDropdown = (view.openDropdown == SettingsDropdown::Theme) ? SettingsDropdown::None : SettingsDropdown::Theme;
                break;
            case HitKind::SettingsDropdownPalette:
                view.openDropdown = (view.openDropdown == SettingsDropdown::Palette) ? SettingsDropdown::None : SettingsDropdown::Palette;
                break;
            case HitKind::SettingsDropdownAwakeMode:
                view.openDropdown = (view.openDropdown == SettingsDropdown::AwakeMode) ? SettingsDropdown::None : SettingsDropdown::AwakeMode;
                break;
            case HitKind::SettingsDropdownHotkeyPreset:
                view.openDropdown = (view.openDropdown == SettingsDropdown::HotkeyPreset) ? SettingsDropdown::None : SettingsDropdown::HotkeyPreset;
                break;
            case HitKind::DockLeftEdge:
                view.dockLeft = true;
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelDockChanged, 1, 0);
                setStatus(L"Docked to left edge");
                break;
            case HitKind::DockRightEdge:
                view.dockLeft = false;
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelDockChanged, 0, 0);
                setStatus(L"Docked to right edge");
                break;
            case HitKind::DockMonitorPrimary:
                view.monitorPref = L"Primary";
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelMonitorChanged, 0, 0);
                setStatus(L"Moved to Primary monitor");
                break;
            case HitKind::DockMonitorFollow:
                view.monitorPref = L"FollowPointer";
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelMonitorChanged, 1, 0);
                setStatus(L"Panel follows focus window & pointer");
                break;
            case HitKind::DockMonitorSpecific:
                view.openDropdown = SettingsDropdown::None;
                if (hit.index >= 0 && static_cast<size_t>(hit.index) < view.monitors.size()) {
                    view.monitorPref = view.monitors[static_cast<size_t>(hit.index)].deviceName;
                    if (ownerHwnd) SendMessageW(ownerHwnd, PanelMonitorChanged, 2,
                        reinterpret_cast<LPARAM>(view.monitorPref.c_str()));
                    setStatus(L"Moved to " + view.monitors[static_cast<size_t>(hit.index)].label);
                }
                break;
            case HitKind::SettingsThemeSystem:
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelThemeChanged, static_cast<WPARAM>(ThemeMode::System), 0);
                setStatus(L"Theme: System");
                break;
            case HitKind::SettingsThemeDark:
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelThemeChanged, static_cast<WPARAM>(ThemeMode::Dark), 0);
                setStatus(L"Theme: Dark");
                break;
            case HitKind::SettingsThemeLight:
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelThemeChanged, static_cast<WPARAM>(ThemeMode::Light), 0);
                setStatus(L"Theme: Light");
                break;
            case HitKind::SettingsPalette:
                view.openDropdown = SettingsDropdown::None;
                if (hit.index >= 0 && hit.index <= 6 && ownerHwnd) {
                    const auto pal = static_cast<ColorPalette>(hit.index);
                    SendMessageW(ownerHwnd, PanelPaletteChanged, static_cast<WPARAM>(pal), 0);
                    setStatus(std::wstring(L"Palette: ") + paletteDisplayName(pal));
                }
                break;
            case HitKind::SettingsHotkeyRecord:
                view.openDropdown = SettingsDropdown::None;
                pressedHit = {};
                beginHotkeyRecording();
                return 0;
            case HitKind::SettingsHotkeyPreset:
                view.openDropdown = SettingsDropdown::None;
                if (ownerHwnd) {
                    UINT mods = (MOD_WIN | MOD_SHIFT);
                    UINT vk = 'E';
                    if (hit.index == 1) { mods = MOD_ALT; vk = VK_SPACE; }
                    else if (hit.index == 2) { mods = (MOD_CONTROL | MOD_ALT); vk = 'E'; }
                    const LRESULT ok = SendMessageW(ownerHwnd, PanelHotkeyChanged, mods, static_cast<LPARAM>(vk));
                    setStatus(ok ? (L"Shortcut set: " + view.hotkeyLabel) : L"Shortcut unavailable");
                }
                break;
            case HitKind::SettingsCaptureClipboard:
                view.openDropdown = SettingsDropdown::None;
                view.captureClipboard = !view.captureClipboard;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelCaptureClipboardChanged, view.captureClipboard ? 1 : 0, 0);
                setStatus(view.captureClipboard ? L"System copy capture: ON" : L"System copy capture: OFF");
                break;
            case HitKind::SettingsDragAutoRemoveToggle:
                view.openDropdown = SettingsDropdown::None;
                view.dragAutoRemove = !view.dragAutoRemove;
                if (ownerHwnd) {
                    SendMessageW(ownerHwnd, PanelDragAutoRemoveChanged,
                                 view.dragAutoRemove ? 1 : 0, static_cast<LPARAM>(view.dragAutoRemoveSec));
                }
                setStatus(view.dragAutoRemove
                    ? (L"Drag auto-remove: ON (" + std::to_wstring(view.dragAutoRemoveSec) + L"s)")
                    : L"Drag auto-remove: OFF");
                break;
            case HitKind::SettingsDragAutoRemoveSec:
                view.openDropdown = SettingsDropdown::None;
                pressedHit = {};
                beginAutoRemoveSecEdit();
                return 0;
            case HitKind::SettingsKeepAwakeToggle:
                view.openDropdown = SettingsDropdown::None;
                view.keepAwake = !view.keepAwake;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelKeepAwakeChanged, view.keepAwake ? 1 : 0, 0);
                setStatus(view.keepAwake
                    ? (view.awakeMode == AwakeMode::AntiIdle ? L"Screen Awake: ON (+ Anti-Idle)" : L"Screen Awake: ON")
                    : L"Screen Awake: OFF");
                break;
            case HitKind::SettingsAwakePower:
                view.openDropdown = SettingsDropdown::None;
                view.awakeMode = AwakeMode::Power;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelAwakeModeChanged, static_cast<WPARAM>(AwakeMode::Power), 0);
                setStatus(L"Awake mode: Display Power");
                break;
            case HitKind::SettingsAwakeAntiIdle:
                view.openDropdown = SettingsDropdown::None;
                view.awakeMode = AwakeMode::AntiIdle;
                if (ownerHwnd) SendMessageW(ownerHwnd, PanelAwakeModeChanged, static_cast<WPARAM>(AwakeMode::AntiIdle), 0);
                setStatus(L"Awake mode: Display Power + Anti-Idle");
                break;
            case HitKind::ShelfCard:
                if (hit.index >= 0 && (GetKeyState(VK_CONTROL) & 0x8000)) {
                    if ((GetKeyState(VK_SHIFT) & 0x8000) && lastSelectAnchor >= 0) {
                        store->selectShelfRange(static_cast<size_t>(lastSelectAnchor), static_cast<size_t>(hit.index), view.shelfFilter);
                    } else {
                        store->toggleShelfSelection(static_cast<size_t>(hit.index));
                    }
                    lastSelectAnchor = hit.index;
                }
                break;
            case HitKind::ShelfToggleSelect:
                if (hit.index >= 0) {
                    if ((GetKeyState(VK_SHIFT) & 0x8000) && lastSelectAnchor >= 0) {
                        store->selectShelfRange(static_cast<size_t>(lastSelectAnchor), static_cast<size_t>(hit.index), view.shelfFilter);
                    } else {
                        store->toggleShelfSelection(static_cast<size_t>(hit.index));
                    }
                    lastSelectAnchor = hit.index;
                }
                break;
            case HitKind::ShelfCancelSelection:
                store->clearShelfSelection();
                lastSelectAnchor = -1;
                setStatus(L"Selection cleared");
                break;
            case HitKind::ShelfCycleFilter:
                view.shelfFilter = nextOriginFilter(view.shelfFilter);
                scroll = 0.f;
                break;
            case HitKind::ShelfPinItem:
                if (hit.index >= 0 && store->toggleShelfPin(static_cast<size_t>(hit.index))) {
                    const bool isNowPinned = store->shelf[static_cast<size_t>(hit.index)].pinned;
                    setStatus(isNowPinned ? L"Pinned item to Shelf" : L"Unpinned Shelf item");
                }
                break;
            case HitKind::ShelfPinSelected:
                if (store->pinSelectedShelf()) {
                    setStatus(store->allSelectedShelfPinned() ? L"Pinned selected Shelf items" : L"Unpinned selected Shelf items");
                }
                break;
            case HitKind::ShelfCopySelected: {
                std::vector<std::filesystem::path> paths;
                for (const auto& entry : store->shelf) {
                    if (entry.selected) paths.push_back(entry.path);
                }
                if (!paths.empty()) {
                    copyFilesToClipboard(paths);
                    setStatus(L"Copied " + std::to_wstring(paths.size()) +
                              (paths.size() == 1 ? L" file to clipboard" : L" files to clipboard"));
                }
                break;
            }
            case HitKind::ShelfRename:
                if (hit.index >= 0) {
                    pressedHit = {};
                    beginRename(hit.index);
                    return 0;
                }
                break;
            case HitKind::ShelfRemove:
                if (hit.index >= 0) {
                    store->removeShelfItem(static_cast<size_t>(hit.index));
                    renderer.pruneUnusedPreviews(*store);
                    notifyShelfCountChanged();
                }
                break;
            case HitKind::ShelfInvert:
                store->invertShelfSelection(view.shelfFilter);
                break;
            case HitKind::ShelfClear:
                if (store->selectedShelfCount() > 0) {
                    const size_t removed = store->removeSelectedShelf();
                    renderer.pruneUnusedPreviews(*store);
                    notifyShelfCountChanged();
                    setStatus(removed > 0 ? (L"Removed " + std::to_wstring(removed) + L" selected")
                                          : L"Selected items are pinned");
                } else {
                    store->clearShelf(view.shelfFilter);
                    renderer.pruneUnusedPreviews(*store);
                    notifyShelfCountChanged();
                    scroll = 0.f;
                    setStatus(view.shelfFilter == OriginFilter::Auto ? L"Cleared auto-captured files" : L"Cleared Shelf");
                }
                break;
            case HitKind::ShelfZip: {
                if (view.zipBusy) break;
                std::vector<ZipSourceItem> zipItems;
                for (const auto& entry : store->shelf) {
                    if (entry.selected) zipItems.push_back({entry.path, entry.effectiveName()});
                }
                if (zipItems.empty()) {
                    setStatus(L"Select items or drop files onto Zip");
                } else {
                    startAsyncZip(std::move(zipItems));
                }
                break;
            }
            case HitKind::ClipboardItem:
                if (hit.index >= 0 && static_cast<size_t>(hit.index) < store->clipboard.size()) {
                    if (GetKeyState(VK_CONTROL) & 0x8000) {
                        if ((GetKeyState(VK_SHIFT) & 0x8000) && lastSelectAnchor >= 0) {
                            store->selectClipboardRange(static_cast<size_t>(lastSelectAnchor), static_cast<size_t>(hit.index), view.clipboardFilter);
                        } else {
                            store->toggleClipboardSelection(static_cast<size_t>(hit.index));
                        }
                        lastSelectAnchor = hit.index;
                    } else {
                        pressedHit = {};
                        beginClipboardView(hit.index);
                        return 0;
                    }
                }
                break;
            case HitKind::ClipboardViewBack:
                finishTextExport(false);
                finishClipboardView();
                break;
            case HitKind::ClipboardViewCopy:
                if (view.viewingClipboardIndex >= 0 &&
                    static_cast<size_t>(view.viewingClipboardIndex) < store->clipboard.size()) {
                    const std::wstring sel = selectedViewerText();
                    const std::wstring& full = store->clipboard[static_cast<size_t>(view.viewingClipboardIndex)].text;
                    copyToClipboard(sel.empty() ? full : sel);
                    setStatus(sel.empty() ? L"Copied full text" : L"Copied selection");
                }
                break;
            case HitKind::ClipboardViewToNotes:
                if (view.viewingClipboardIndex >= 0 &&
                    static_cast<size_t>(view.viewingClipboardIndex) < store->clipboard.size()) {
                    const std::wstring sel = selectedViewerText();
                    if (!sel.empty()) {
                        if (store->appendNote(sel)) setStatus(L"Appended selection to Notes");
                    } else {
                        const size_t idx = static_cast<size_t>(view.viewingClipboardIndex);
                        if (store->moveClipboardEntryToNotes(idx)) {
                            finishTextExport(false);
                            finishClipboardView();
                            setStatus(L"Moved entry to Notes");
                        }
                    }
                }
                break;
            case HitKind::ClipboardViewSaveToFile:
                pressedHit = {};
                beginTextExport(TextExportSource::ClipboardViewer, view.viewingClipboardIndex);
                return 0;
            case HitKind::ClipboardViewPin:
                if (view.viewingClipboardIndex >= 0 &&
                    store->toggleClipboardPin(static_cast<size_t>(view.viewingClipboardIndex))) {
                    const bool isNowPinned = store->clipboard[static_cast<size_t>(view.viewingClipboardIndex)].pinned;
                    setStatus(isNowPinned ? L"Pinned entry to Clipboard" : L"Unpinned Clipboard entry");
                }
                break;
            case HitKind::ClipboardSaveItemToFile:
                if (hit.index >= 0) {
                    pressedHit = {};
                    beginTextExport(TextExportSource::ClipboardItem, hit.index);
                    return 0;
                }
                break;
            case HitKind::ClipboardSaveSelectedToFile:
                pressedHit = {};
                beginTextExport(TextExportSource::ClipboardSelected, -1);
                return 0;
            case HitKind::ClipboardToggleSelect:
                if (hit.index >= 0) {
                    if ((GetKeyState(VK_SHIFT) & 0x8000) && lastSelectAnchor >= 0) {
                        store->selectClipboardRange(static_cast<size_t>(lastSelectAnchor), static_cast<size_t>(hit.index), view.clipboardFilter);
                    } else {
                        store->toggleClipboardSelection(static_cast<size_t>(hit.index));
                    }
                    lastSelectAnchor = hit.index;
                }
                break;
            case HitKind::ClipboardCancelSelection:
                store->clearClipboardSelection();
                lastSelectAnchor = -1;
                setStatus(L"Selection cleared");
                break;
            case HitKind::ClipboardCycleFilter:
                view.clipboardFilter = nextOriginFilter(view.clipboardFilter);
                scroll = 0.f;
                break;
            case HitKind::ClipboardCopyItem:
                if (hit.index >= 0 && static_cast<size_t>(hit.index) < store->clipboard.size()) {
                    copyToClipboard(store->clipboard[static_cast<size_t>(hit.index)].text);
                    setStatus(L"Snippet copied");
                }
                break;
            case HitKind::ClipboardOpenUrl:
                if (hit.index >= 0 && static_cast<size_t>(hit.index) < store->clipboard.size()) {
                    std::wstring url = store->clipboard[static_cast<size_t>(hit.index)].text;
                    while (!url.empty() && (url.front() == L' ' || url.front() == L'\t' || url.front() == L'\r' || url.front() == L'\n')) url.erase(0, 1);
                    while (!url.empty() && (url.back() == L' ' || url.back() == L'\t' || url.back() == L'\r' || url.back() == L'\n')) url.pop_back();
                    if (!url.empty()) ShellExecuteW(hwnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                break;
            case HitKind::ClipboardPinItem:
                if (hit.index >= 0 && store->toggleClipboardPin(static_cast<size_t>(hit.index))) {
                    const bool isNowPinned = store->clipboard[static_cast<size_t>(hit.index)].pinned;
                    setStatus(isNowPinned ? L"Pinned entry to Clipboard" : L"Unpinned Clipboard entry");
                }
                break;
            case HitKind::ClipboardPinSelected:
                if (store->pinSelectedClipboard()) {
                    setStatus(store->allSelectedClipboardPinned() ? L"Pinned selected entries" : L"Unpinned selected entries");
                }
                break;
            case HitKind::ClipboardCopySelected: {
                const auto joined = store->joinedSelectedClipboard();
                if (!joined.empty()) {
                    copyToClipboard(joined);
                    setStatus(L"Copied selected in order");
                }
                break;
            }
            case HitKind::ClipboardMoveToNotes: {
                const size_t moved = store->moveSelectedClipboardToNotes();
                if (moved > 0) setStatus(L"Moved " + std::to_wstring(moved) + L" to Notes");
                break;
            }
            case HitKind::ClipboardInvert:
                store->invertClipboardSelection(view.clipboardFilter);
                break;
            case HitKind::ClipboardRemove:
                if (hit.index >= 0) {
                    finishTextExport(false);
                    store->removeClipboardEntry(static_cast<size_t>(hit.index));
                }
                break;
            case HitKind::ClipboardClear:
                finishTextExport(false);
                if (store->selectedClipboardCount() > 0) {
                    const size_t removed = store->removeSelectedClipboard();
                    setStatus(removed > 0 ? (L"Removed " + std::to_wstring(removed) + L" selected")
                                          : L"Selected entries are pinned");
                } else {
                    store->clearClipboard(view.clipboardFilter);
                    scroll = 0.f;
                    setStatus(view.clipboardFilter == OriginFilter::Auto ? L"Cleared auto-captured entries" : L"Cleared Clipboard");
                }
                break;
            case HitKind::NotesMoveToClipboard:
                if (notesEdit) store->setNotes(readEditText(notesEdit));
                finishTextExport(false);
                if (store->moveNotesToClipboard()) {
                    syncNotesEditorText();
                    scroll = 0.f;
                    setStatus(L"Moved Notes to Clipboard");
                }
                break;
            case HitKind::NotesSaveToFile:
                if (notesEdit) store->notes = readEditText(notesEdit);
                pressedHit = {};
                beginTextExport(TextExportSource::Notes, -1);
                return 0;
            case HitKind::NotesCopy:
                if (notesEdit) store->notes = readEditText(notesEdit);
                copyToClipboard(store->notes);
                setStatus(L"Notes copied to clipboard");
                break;
            case HitKind::NotesClear:
                finishTextExport(false);
                store->clearNotes();
                syncNotesEditorText();
                scroll = 0.f;
                setStatus(L"Notes cleared");
                break;
            case HitKind::TextExportConfirm:
                pressedHit = {};
                finishTextExport(true);
                return 0;
            case HitKind::TextExportCancel:
                pressedHit = {};
                finishTextExport(false);
                return 0;
            case HitKind::PairsCaptureTop2: {
                WindowPair pair;
                if (captureTopWindowPair(pair)) {
                    store->addPair(std::move(pair));
                    view.picker.active = false;
                    refreshPairsCache();
                    scroll = 0.f;
                    setStatus(L"Saved top 2 windows as pair");
                } else {
                    setStatus(L"Open at least 2 windows first");
                }
                break;
            }
            case HitKind::PairsPickToggle:
                view.picker.active = true;
                view.picker.selectingRight = false;
                view.picker.hasLeft = false;
                view.picker.hasRight = false;
                view.picker.left = {};
                view.picker.right = {};
                refreshPairsCache();
                scroll = 0.f;
                break;
            case HitKind::PairsPickCancel:
                view.picker.active = false;
                scroll = 0.f;
                break;
            case HitKind::PairsPickLeftSlot:
                view.picker.selectingRight = false;
                break;
            case HitKind::PairsPickRightSlot:
                view.picker.selectingRight = true;
                break;
            case HitKind::PairsPickLeftMonitor:
                cycleTargetMonitor(view.picker.left, view.monitors);
                break;
            case HitKind::PairsPickLeftZone:
                cycleTargetZone(view.picker.left);
                break;
            case HitKind::PairsPickRightMonitor:
                cycleTargetMonitor(view.picker.right, view.monitors);
                break;
            case HitKind::PairsPickRightZone:
                cycleTargetZone(view.picker.right);
                break;
            case HitKind::PairsLiveWindow:
                if (hit.index >= 0 && static_cast<size_t>(hit.index) < view.picker.liveWindows.size()) {
                    const auto& picked = view.picker.liveWindows[static_cast<size_t>(hit.index)];
                    if (!view.picker.selectingRight) {
                        const auto prevMon = view.picker.left.monitorDevice;
                        const auto prevZone = view.picker.left.zone;
                        view.picker.left = picked.target;
                        if (!prevMon.empty() && !view.picker.hasLeft) view.picker.left.monitorDevice = prevMon;
                        if (prevZone != WindowZone::Auto && !view.picker.hasLeft) view.picker.left.zone = prevZone;
                        view.picker.hasLeft = true;
                        if (!view.picker.hasRight) view.picker.selectingRight = true;
                    } else {
                        const auto prevMon = view.picker.right.monitorDevice;
                        const auto prevZone = view.picker.right.zone;
                        view.picker.right = picked.target;
                        if (!prevMon.empty() && !view.picker.hasRight) view.picker.right.monitorDevice = prevMon;
                        if (prevZone != WindowZone::Auto && !view.picker.hasRight) view.picker.right.zone = prevZone;
                        view.picker.hasRight = true;
                    }
                }
                break;
            case HitKind::PairsPickSave:
                if (view.picker.hasLeft && view.picker.hasRight) {
                    WindowPair pair;
                    pair.left = view.picker.left;
                    pair.right = view.picker.right;
                    pair.name = makePairName(pair.left, pair.right);
                    store->addPair(std::move(pair));
                    view.picker.active = false;
                    scroll = 0.f;
                    setStatus(L"Window pair saved");
                }
                break;
            case HitKind::PairsCard:
                if (hit.index >= 0 && static_cast<size_t>(hit.index) < store->pairs.size()) {
                    if (GetKeyState(VK_CONTROL) & 0x8000) {
                        if ((GetKeyState(VK_SHIFT) & 0x8000) && lastSelectAnchor >= 0) {
                            store->selectPairRange(static_cast<size_t>(lastSelectAnchor), static_cast<size_t>(hit.index));
                        } else {
                            store->togglePairSelection(static_cast<size_t>(hit.index));
                        }
                        lastSelectAnchor = hit.index;
                    } else {
                        bool needsRetry = false;
                        if (startActivateAndTilePair(store->pairs[static_cast<size_t>(hit.index)], work, needsRetry)) {
                            if (needsRetry) {
                                pendingPairIndex = hit.index;
                                pairTileAttempts = 0;
                                SetTimer(hwnd, pairTileRetry, 150, nullptr);
                                setStatus(L"Launching pair windows...");
                            } else if (!view.pinned) {
                                setOpen(false);
                            }
                        } else {
                            setStatus(L"Could not restore pair windows");
                        }
                    }
                }
                break;
            case HitKind::PairsToggleSelect:
                if (hit.index >= 0) {
                    if ((GetKeyState(VK_SHIFT) & 0x8000) && lastSelectAnchor >= 0) {
                        store->selectPairRange(static_cast<size_t>(lastSelectAnchor), static_cast<size_t>(hit.index));
                    } else {
                        store->togglePairSelection(static_cast<size_t>(hit.index));
                    }
                    lastSelectAnchor = hit.index;
                }
                break;
            case HitKind::PairsCancelSelection:
                store->clearPairSelection();
                lastSelectAnchor = -1;
                setStatus(L"Selection cleared");
                break;
            case HitKind::PairsPinItem:
                if (hit.index >= 0 && store->togglePairPin(static_cast<size_t>(hit.index))) {
                    const bool isNowPinned = store->pairs[static_cast<size_t>(hit.index)].pinned;
                    setStatus(isNowPinned ? L"Pinned window pair" : L"Unpinned window pair");
                }
                break;
            case HitKind::PairsPinSelected:
                if (store->pinSelectedPairs()) {
                    setStatus(store->allSelectedPairsPinned() ? L"Pinned selected pairs" : L"Unpinned selected pairs");
                }
                break;
            case HitKind::PairsInvert:
                store->invertPairSelection();
                break;
            case HitKind::PairsClear:
                if (store->selectedPairCount() > 0) {
                    const size_t removed = store->removeSelectedPairs();
                    setStatus(removed > 0 ? (L"Removed " + std::to_wstring(removed) + L" selected")
                                          : L"Selected pairs are pinned");
                } else {
                    store->clearPairs();
                    scroll = 0.f;
                }
                break;
            case HitKind::PairsSwap:
                if (hit.index >= 0) store->swapPair(static_cast<size_t>(hit.index));
                break;
            case HitKind::PairsRemove:
                if (hit.index >= 0) store->removePair(static_cast<size_t>(hit.index));
                break;
            case HitKind::PairsCardLeftMonitor:
                if (hit.index >= 0) store->cyclePairMonitor(static_cast<size_t>(hit.index), false, view.monitors);
                break;
            case HitKind::PairsCardLeftZone:
                if (hit.index >= 0) store->cyclePairZone(static_cast<size_t>(hit.index), false);
                break;
            case HitKind::PairsCardRightMonitor:
                if (hit.index >= 0) store->cyclePairMonitor(static_cast<size_t>(hit.index), true, view.monitors);
                break;
            case HitKind::PairsCardRightZone:
                if (hit.index >= 0) store->cyclePairZone(static_cast<size_t>(hit.index), true);
                break;
            case HitKind::None:
                view.openDropdown = SettingsDropdown::None;
                break;
            }
        }
        pressedHit = {};
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CLOSE:
        setOpen(false);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
    case WM_DPICHANGED:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, m, p, l);
}

void PanelWindow::destroy() {
    KillTimer(hwnd, pairsRefresh);
    KillTimer(hwnd, pairTileRetry);
    finishRename(false);
    finishAutoRemoveSecEdit(false);
    finishTextExport(false);
    finishNotesEditor(true);
    finishClipboardView();
    finishHotkeyRecording(false);
    renderer.shutdownAsync();
    renderer.discard();
    if (hwnd) {
        RevokeDragDrop(hwnd);
        DestroyWindow(hwnd);
    }
}
