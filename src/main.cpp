#include "ui/EdgeSensorWindow.h"
#include "ui/PanelWindow.h"
#include "ui/TrayIcon.h"
#include "ole/DropTarget.h"
#include "core/AppSettings.h"
#include "core/DisplayMonitors.h"
#include "core/DropStore.h"
#include <shlobj.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
constexpr wchar_t controllerClass[] = L"EdgeShelf.Controller";
constexpr UINT shortcutId = 1;
constexpr UINT_PTR awakeTimerId = 2;
constexpr UINT_PTR followTimerId = 3;
constexpr UINT_PTR expireTimerId = 4;
constexpr UINT RevealFromRelaunch = WM_APP + 26;
constexpr UINT WM_DWM_COLOR_CHANGED = 0x0320;

std::filesystem::path makeUniqueCapturePath() {
    wchar_t temp[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, temp);
    if (!len || len >= MAX_PATH) return {};
    const auto dir = std::filesystem::path(temp) / L"EdgeShelf" / L"Captures";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return {};
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t base[64]{};
    swprintf_s(base, L"Screenshot_%04u%02u%02u_%02u%02u%02u",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    auto candidate = dir / (std::wstring(base) + L".png");
    if (!std::filesystem::exists(candidate, ec)) return candidate;
    for (int i = 2; i < 1000; ++i) {
        candidate = dir / (std::wstring(base) + L"_" + std::to_wstring(i) + L".png");
        if (!std::filesystem::exists(candidate, ec)) return candidate;
    }
    return {};
}

bool saveHBitmapAsPng(HBITMAP hbm, const std::filesystem::path& outPath) {
    if (!hbm || outPath.empty()) return false;
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        return false;
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapUseAlpha, &wicBmp)))
        return false;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(outPath.c_str(), GENERIC_WRITE)))
        return false;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)))
        return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->WriteSource(wicBmp.Get(), nullptr)) ||
        FAILED(frame->Commit()) ||
        FAILED(encoder->Commit())) {
        DeleteFileW(outPath.c_str());
        return false;
    }
    return true;
}

struct Application;
Application* g_appInstance = nullptr;

struct Application {
    HWND controller{};
    HWINEVENTHOOK foregroundHook{};
    HMONITOR lastCursorMonitor{};
    HWND lastFocusHwnd{};
    DropStore store;
    PanelWindow panel;
    EdgeSensorWindow edge;
    TrayIcon tray;
    UINT taskbarCreated{};
    bool left{true}, shortcutRegistered{}, clipboardListening{}, captureClipboardEnabled{true}, keepAwake{}, hoverToOpen{};
    bool dragAutoRemove{};
    int dragAutoRemoveSec{30};
    int panelWidthDip{340};
    Tab lastTextDropTab{Tab::Notes};
    ThemeMode themeMode{ThemeMode::Dark};
    ColorPalette colorPalette{ColorPalette::Obsidian};
    AwakeMode awakeMode{AwakeMode::Power};
    HotkeySpec hotkey{MOD_WIN | MOD_SHIFT, 'E'};
    std::wstring monitorPref{L"Primary"};
    RECT area{};
    std::wstring config;

    bool isFollowMode() const {
        return _wcsicmp(monitorPref.c_str(), L"FollowPointer") == 0;
    }

    static void CALLBACK foregroundEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject,
                                             LONG idChild, DWORD, DWORD) {
        if (event != EVENT_SYSTEM_FOREGROUND || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
        if (g_appInstance) g_appInstance->updateFollowMonitorFromFocus(hwnd);
    }

    void syncFollowTracking() {
        if (isFollowMode()) {
            if (!foregroundHook) {
                foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                    nullptr, foregroundEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            }
            POINT pt{};
            GetCursorPos(&pt);
            lastCursorMonitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
            lastFocusHwnd = GetForegroundWindow();
            SetTimer(controller, followTimerId, 180, nullptr);
        } else {
            if (foregroundHook) {
                UnhookWinEvent(foregroundHook);
                foregroundHook = nullptr;
            }
            if (controller) KillTimer(controller, followTimerId);
            lastCursorMonitor = nullptr;
            lastFocusHwnd = nullptr;
        }
    }

    void updateFollowMonitorFromFocus(HWND fg) {
        if (!isFollowMode() || panel.isOpen()) return;
        if (!isTrackableFocusWindow(fg, controller, panel.handle(), edge.sensorHandle(), edge.pillHandle())) return;
        lastFocusHwnd = fg;
        HMONITOR target = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        if (target && target != currentMonitor()) layout(target);
    }

    void onFollowTimer() {
        if (!isFollowMode() || panel.isOpen()) return;
        POINT pt{};
        GetCursorPos(&pt);
        HMONITOR curMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        if (curMon && curMon != lastCursorMonitor) {
            lastCursorMonitor = curMon;
            if (curMon != currentMonitor()) layout(curMon);
            return;
        }
        const HWND fg = GetForegroundWindow();
        if (fg && fg != lastFocusHwnd) updateFollowMonitorFromFocus(fg);
    }

    void layout(HMONITOR monitor) {
        MONITORINFO mi{sizeof(mi), {}, {}, 0};
        if (!GetMonitorInfoW(monitor, &mi)) return;
        area = mi.rcWork;
        UINT x = 96, y = 96;
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
        panel.layout(area, x, left);
        edge.layout(area, x, left);
    }

    HMONITOR currentMonitor() const {
        return MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST);
    }

    void toggle(bool followActive) {
        if (!panel.isOpen()) {
            if (followActive && isFollowMode()) {
                layout(resolveActiveFocusOrCursorMonitor(controller, panel.handle(),
                    edge.sensorHandle(), edge.pillHandle()));
            } else if (!followActive && isFollowMode()) {
                layout(currentMonitor());
            } else {
                layout(resolveMonitorChoice(monitorPref));
            }
        }
        panel.toggle();
    }

    bool registerConfiguredHotkey(const HotkeySpec& next) {
        if (!next.valid()) return false;
        if (shortcutRegistered) {
            UnregisterHotKey(controller, shortcutId);
            shortcutRegistered = false;
        }
        if (RegisterHotKey(controller, shortcutId, MOD_NOREPEAT | next.modifiers, next.vk)) {
            hotkey = next;
            shortcutRegistered = true;
            return true;
        }
        // Restore previous hotkey if the new one failed
        if (hotkey.valid()) {
            shortcutRegistered = RegisterHotKey(controller, shortcutId,
                MOD_NOREPEAT | hotkey.modifiers, hotkey.vk) != FALSE;
        }
        return false;
    }

    bool readSettings() {
        PWSTR path{};
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) return false;
        auto dir = std::filesystem::path(path) / L"EdgeShelf";
        CoTaskMemFree(path);
        config = (dir / L"config.ini").wstring();
        store.setScratchpad(dir / L"scratchpad.txt");
        store.setPairsPath(dir / L"pairs.json");
        store.setPinnedPath(dir / L"pinned.json");

        wchar_t dock[32]{}, hotkeyStr[64]{}, monitor[128]{}, textTab[32]{}, themeStr[32]{}, palStr[32]{}, awakeStr[32]{};
        GetPrivateProfileStringW(L"Panel", L"Dock", L"Left", dock, 32, config.c_str());
        GetPrivateProfileStringW(L"Panel", L"Hotkey", L"Win+Shift+E", hotkeyStr, 64, config.c_str());
        GetPrivateProfileStringW(L"Panel", L"Monitor", L"Primary", monitor, 128, config.c_str());
        GetPrivateProfileStringW(L"Panel", L"LastTextDropTab", L"Notes", textTab, 32, config.c_str());
        GetPrivateProfileStringW(L"Panel", L"Theme", L"Dark", themeStr, 32, config.c_str());
        GetPrivateProfileStringW(L"Panel", L"Palette", L"Obsidian", palStr, 32, config.c_str());
        GetPrivateProfileStringW(L"Panel", L"AwakeMode", L"Power", awakeStr, 32, config.c_str());
        captureClipboardEnabled = GetPrivateProfileIntW(L"Panel", L"CaptureClipboard", 1, config.c_str()) != 0;
        panelWidthDip = std::clamp<int>(GetPrivateProfileIntW(L"Panel", L"PanelWidth", 340, config.c_str()), 280, 520);
        hoverToOpen = GetPrivateProfileIntW(L"Panel", L"HoverToOpen", 0, config.c_str()) != 0;
        dragAutoRemove = GetPrivateProfileIntW(L"Panel", L"DragAutoRemove", 0, config.c_str()) != 0;
        dragAutoRemoveSec = std::clamp<int>(GetPrivateProfileIntW(L"Panel", L"DragAutoRemoveSec", 30, config.c_str()), 1, 3600);

        left = _wcsicmp(dock, L"Right") != 0;
        monitorPref = monitor;
        lastTextDropTab = _wcsicmp(textTab, L"Clipboard") == 0 ? Tab::Clipboard : Tab::Notes;
        themeMode = parseThemeMode(themeStr);
        colorPalette = parseColorPalette(palStr);
        awakeMode = parseAwakeMode(awakeStr);

        HotkeySpec parsed{};
        if (!parseHotkeyString(hotkeyStr, parsed)) parsed = HotkeySpec{MOD_WIN | MOD_SHIFT, 'E'};
        hotkey = parsed;
        shortcutRegistered = RegisterHotKey(controller, shortcutId,
            MOD_NOREPEAT | hotkey.modifiers, hotkey.vk) != FALSE;
        return true;
    }

    bool saveSettings() const {
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path(config).parent_path(), error);
        if (error) return false;
        const std::wstring hkStr = formatHotkeyString(hotkey);
        const bool okHk = WritePrivateProfileStringW(L"Panel", L"Hotkey", hkStr.c_str(), config.c_str()) != FALSE;
        const bool okDock = WritePrivateProfileStringW(L"Panel", L"Dock", left ? L"Left" : L"Right", config.c_str()) != FALSE;
        const bool okMon = WritePrivateProfileStringW(L"Panel", L"Monitor",
            monitorPref.empty() ? L"Primary" : monitorPref.c_str(), config.c_str()) != FALSE;
        const bool okTextTab = WritePrivateProfileStringW(L"Panel", L"LastTextDropTab",
            lastTextDropTab == Tab::Clipboard ? L"Clipboard" : L"Notes", config.c_str()) != FALSE;
        const bool okTheme = WritePrivateProfileStringW(L"Panel", L"Theme",
            themeModeKey(themeMode), config.c_str()) != FALSE;
        const bool okPal = WritePrivateProfileStringW(L"Panel", L"Palette",
            paletteKey(colorPalette), config.c_str()) != FALSE;
        const bool okCap = WritePrivateProfileStringW(L"Panel", L"CaptureClipboard",
            captureClipboardEnabled ? L"1" : L"0", config.c_str()) != FALSE;
        const bool okAwake = WritePrivateProfileStringW(L"Panel", L"AwakeMode",
            awakeModeKey(awakeMode), config.c_str()) != FALSE;
        const std::wstring widthStr = std::to_wstring(panelWidthDip);
        const bool okW = WritePrivateProfileStringW(L"Panel", L"PanelWidth", widthStr.c_str(), config.c_str()) != FALSE;
        const bool okHover = WritePrivateProfileStringW(L"Panel", L"HoverToOpen", hoverToOpen ? L"1" : L"0", config.c_str()) != FALSE;
        const bool okAutoRem = WritePrivateProfileStringW(L"Panel", L"DragAutoRemove", dragAutoRemove ? L"1" : L"0", config.c_str()) != FALSE;
        const std::wstring autoSecStr = std::to_wstring(dragAutoRemoveSec);
        const bool okAutoSec = WritePrivateProfileStringW(L"Panel", L"DragAutoRemoveSec", autoSecStr.c_str(), config.c_str()) != FALSE;
        return okHk && okDock && okMon && okTextTab && okTheme && okPal && okCap && okAwake && okW && okHover && okAutoRem && okAutoSec;
    }

    void syncEdgeVisuals() {
        const auto colors = resolveThemeColors(themeMode, colorPalette);
        edge.syncVisuals(colors.accent, keepAwake, !store.shelf.empty(), hoverToOpen);
    }

    void applyKeepAwake() {
        KillTimer(controller, awakeTimerId);
        if (keepAwake) {
            SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
            if (awakeMode == AwakeMode::AntiIdle) {
                SetTimer(controller, awakeTimerId, 45000, nullptr);
            }
        } else {
            SetThreadExecutionState(ES_CONTINUOUS);
        }
        panel.syncKeepAwake(keepAwake, awakeMode);
        syncEdgeVisuals();
    }

    void pulseAntiIdle() {
        if (!keepAwake || awakeMode != AwakeMode::AntiIdle) return;
        SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
        LASTINPUTINFO lii{sizeof(lii)};
        if (GetLastInputInfo(&lii)) {
            const DWORD idleMs = GetTickCount() - lii.dwTime;
            if (idleMs < 30000) return;
        }
        INPUT inputs[2]{};
        inputs[0].type = INPUT_MOUSE;
        inputs[0].mi.dwFlags = MOUSEEVENTF_MOVE;
        inputs[0].mi.dx = 1;
        inputs[1].type = INPUT_MOUSE;
        inputs[1].mi.dwFlags = MOUSEEVENTF_MOVE;
        inputs[1].mi.dx = -1;
        SendInput(2, inputs, sizeof(INPUT));
    }

    void captureClipboard() {
        if (!captureClipboardEnabled) return;
        const HWND clipOwner = GetClipboardOwner();
        if (clipOwner && (clipOwner == panel.handle() || clipOwner == controller ||
                          IsChild(panel.handle(), clipOwner))) return;

        // Respect Windows / password-manager privacy markers.
        static const UINT fmtExclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
        static const UINT fmtHistory = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
        if (fmtExclude && IsClipboardFormatAvailable(fmtExclude)) return;
        if (fmtHistory && IsClipboardFormatAvailable(fmtHistory)) {
            if (!OpenClipboard(controller)) return;
            bool allow = true;
            if (HANDLE h = GetClipboardData(fmtHistory)) {
                if (const auto* flag = static_cast<const DWORD*>(GlobalLock(h))) {
                    if (GlobalSize(h) >= sizeof(DWORD) && *flag == 0) allow = false;
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
            if (!allow) return;
        }

        if (IsClipboardFormatAvailable(CF_HDROP)) {
            if (!OpenClipboard(controller)) return;
            HANDLE data = GetClipboardData(CF_HDROP);
            std::vector<std::filesystem::path> paths;
            if (data) {
                HDROP drop = static_cast<HDROP>(GlobalLock(data));
                if (drop) {
                    const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
                    for (UINT i = 0; i < count; ++i) {
                        const UINT len = DragQueryFileW(drop, i, nullptr, 0);
                        if (len > 0) {
                            std::wstring p(static_cast<size_t>(len) + 1, L'\0');
                            if (DragQueryFileW(drop, i, p.data(), len + 1) == len) {
                                p.resize(len);
                                paths.emplace_back(std::move(p));
                            }
                        }
                    }
                    GlobalUnlock(data);
                }
            }
            CloseClipboard();
            if (store.addShelfPaths(paths, ItemOrigin::SystemCopy)) {
                panel.refresh();
                syncEdgeVisuals();
            }
            return;
        }

        static const UINT fmtPng = RegisterClipboardFormatW(L"PNG");
        if ((fmtPng && IsClipboardFormatAvailable(fmtPng)) || IsClipboardFormatAvailable(CF_BITMAP)) {
            if (!OpenClipboard(controller)) return;
            std::filesystem::path savedPath;
            if (fmtPng && IsClipboardFormatAvailable(fmtPng)) {
                if (HANDLE data = GetClipboardData(fmtPng)) {
                    const SIZE_T bytesLen = GlobalSize(data);
                    if (const auto* raw = static_cast<const char*>(GlobalLock(data))) {
                        if (bytesLen > 0) {
                            const auto outPath = makeUniqueCapturePath();
                            if (!outPath.empty()) {
                                std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
                                out.write(raw, static_cast<std::streamsize>(bytesLen));
                                out.close();
                                if (out) savedPath = outPath;
                            }
                        }
                        GlobalUnlock(data);
                    }
                }
            }
            if (savedPath.empty() && IsClipboardFormatAvailable(CF_BITMAP)) {
                if (auto hbm = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP))) {
                    const auto outPath = makeUniqueCapturePath();
                    if (!outPath.empty() && saveHBitmapAsPng(hbm, outPath)) savedPath = outPath;
                }
            }
            CloseClipboard();
            if (!savedPath.empty()) {
                auto pos = std::find_if(store.shelf.begin(), store.shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
                store.shelf.insert(pos, ShelfEntry{savedPath, true, savedPath.filename().wstring(), false, false, 0, ItemOrigin::SystemCopy});
                panel.refresh();
                syncEdgeVisuals();
                return;
            }
        }

        if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return;
        if (!OpenClipboard(controller)) return;
        HANDLE data = GetClipboardData(CF_UNICODETEXT);
        if (data) {
            const auto* chars = static_cast<const wchar_t*>(GlobalLock(data));
            if (chars) {
                const SIZE_T maxChars = GlobalSize(data) / sizeof(wchar_t);
                std::wstring text(chars, wcsnlen_s(chars, maxChars));
                GlobalUnlock(data);
                if (!text.empty()) {
                    store.addClipboardText(std::move(text), ItemOrigin::SystemCopy);
                    panel.refresh();
                }
            }
        }
        CloseClipboard();
    }

    bool start() {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = procedure;
        wc.lpszClassName = controllerClass;
        if (!RegisterClassW(&wc)) return false;
        controller = CreateWindowExW(WS_EX_TOOLWINDOW, controllerClass, L"EdgeShelf controller", WS_POPUP,
                                     0, 0, 0, 0, nullptr, nullptr, wc.hInstance, this);
        if (!controller || !readSettings() || !panel.create(controller, store) || !edge.create(controller, store))
            return false;
        clipboardListening = AddClipboardFormatListener(controller) != FALSE;
        g_appInstance = this;
        panel.setDefaultTextDropTab(lastTextDropTab);
        panel.syncDockSettings(left, monitorPref);
        panel.syncAppearance(themeMode, colorPalette, formatHotkeyString(hotkey));
        panel.syncCaptureClipboard(captureClipboardEnabled);
        panel.syncKeepAwake(keepAwake, awakeMode);
        panel.syncPanelOptions(panelWidthDip, hoverToOpen);
        panel.syncDragAutoRemove(dragAutoRemove, dragAutoRemoveSec);
        SetTimer(controller, expireTimerId, 1000, nullptr);
        layout(isFollowMode()
            ? resolveActiveFocusOrCursorMonitor(controller, panel.handle(), edge.sensorHandle(), edge.pillHandle())
            : resolveMonitorChoice(monitorPref));
        syncEdgeVisuals();
        syncFollowTracking();
        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        if (!tray.create(controller)) return false;
        edge.show(true);
        return true;
    }

    void applyMonitorPref(std::wstring nextPref) {
        monitorPref = std::move(nextPref);
        panel.syncDockSettings(left, monitorPref);
        layout(isFollowMode()
            ? resolveActiveFocusOrCursorMonitor(controller, panel.handle(), edge.sensorHandle(), edge.pillHandle())
            : resolveMonitorChoice(monitorPref));
        syncFollowTracking();
        saveSettings();
    }

    void command(UINT id) {
        if (id >= MonitorBase) {
            const auto mons = enumerateMonitors();
            const size_t idx = static_cast<size_t>(id - MonitorBase);
            if (idx < mons.size()) applyMonitorPref(mons[idx].deviceName);
            return;
        }
        switch (id) {
        case Toggle: toggle(true); break;
        case DockLeft:
        case DockRight:
            left = id == DockLeft;
            panel.syncDockSettings(left, monitorPref);
            layout(currentMonitor());
            if (!saveSettings()) MessageBoxW(controller, L"Could not save the dock setting.", L"EdgeShelf", MB_ICONWARNING);
            break;
        case MonitorPrimary:
            applyMonitorPref(L"Primary");
            break;
        case MonitorFollow:
            applyMonitorPref(L"FollowPointer");
            break;
        case CaptureClipboardToggle:
            captureClipboardEnabled = !captureClipboardEnabled;
            panel.syncCaptureClipboard(captureClipboardEnabled);
            saveSettings();
            break;
        case KeepAwakeToggle:
            keepAwake = !keepAwake;
            applyKeepAwake();
            break;
        case OpenConfig:
            if (!saveSettings() || reinterpret_cast<INT_PTR>(ShellExecuteW(controller, L"open", config.c_str(),
                nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                MessageBoxW(controller, L"Could not open config.ini.", L"EdgeShelf", MB_ICONWARNING);
            break;
        case Quit: PostQuitMessage(0); break;
        }
    }

    static LRESULT CALLBACK procedure(HWND w, UINT m, WPARAM p, LPARAM l) {
        if (m == WM_NCCREATE) SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(
            reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        auto* app = reinterpret_cast<Application*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!app) return DefWindowProcW(w, m, p, l);
        if (app->taskbarCreated && m == app->taskbarCreated) { app->tray.restore(); return 0; }
        switch (m) {
        case WM_CLOSE: PostQuitMessage(0); return 0;
        case TogglePanel: app->toggle(false); return 0;
        case RevealFromRelaunch: app->toggle(true); return 0;
        case OpenPanelHover:
            if (!app->panel.isOpen()) {
                if (app->isFollowMode()) app->layout(app->currentMonitor());
                else app->layout(resolveMonitorChoice(app->monitorPref));
                app->panel.openIfClosed();
            }
            return 0;
        case DragHoverChanged: {
            const auto content = static_cast<DragContent>(l);
            const Tab destination = content == DragContent::Text ? app->lastTextDropTab : Tab::Shelf;
            app->panel.dragHoverChanged(p != 0, destination);
            return 0;
        }
        case PanelQueryTab:
            return static_cast<LRESULT>(app->panel.activeTab());
        case DropStored: {
            const auto content = static_cast<DragContent>(l);
            if (p == 0 && content == DragContent::Text) {
                const Tab active = app->panel.activeTab();
                if (active == Tab::Clipboard || active == Tab::Notes) {
                    if (app->lastTextDropTab != active) {
                        app->lastTextDropTab = active;
                        app->panel.setDefaultTextDropTab(active);
                        app->saveSettings();
                    }
                }
            }
            app->panel.showDroppedItem(content, p != 0);
            return 0;
        }
        case PanelDockChanged:
            app->left = p != 0;
            app->panel.syncDockSettings(app->left, app->monitorPref);
            app->layout(app->currentMonitor());
            app->saveSettings();
            return 0;
        case PanelMonitorChanged:
            if (p == 0) app->applyMonitorPref(L"Primary");
            else if (p == 1) app->applyMonitorPref(L"FollowPointer");
            else if (p == 2 && l) app->applyMonitorPref(reinterpret_cast<const wchar_t*>(l));
            return 0;
        case PanelThemeChanged:
            app->themeMode = static_cast<ThemeMode>(p);
            app->panel.syncAppearance(app->themeMode, app->colorPalette, formatHotkeyString(app->hotkey));
            app->syncEdgeVisuals();
            app->saveSettings();
            return 0;
        case PanelPaletteChanged:
            app->colorPalette = static_cast<ColorPalette>(p);
            app->panel.syncAppearance(app->themeMode, app->colorPalette, formatHotkeyString(app->hotkey));
            app->syncEdgeVisuals();
            app->saveSettings();
            return 0;
        case PanelHotkeyChanged: {
            const HotkeySpec requested{static_cast<UINT>(p), static_cast<UINT>(l)};
            const bool ok = app->registerConfiguredHotkey(requested);
            app->panel.syncAppearance(app->themeMode, app->colorPalette, formatHotkeyString(app->hotkey));
            if (ok) app->saveSettings();
            return ok ? 1 : 0;
        }
        case PanelCaptureClipboardChanged:
            app->captureClipboardEnabled = p != 0;
            app->panel.syncCaptureClipboard(app->captureClipboardEnabled);
            app->saveSettings();
            return 0;
        case PanelKeepAwakeChanged:
            app->keepAwake = p != 0;
            app->applyKeepAwake();
            return 0;
        case PanelAwakeModeChanged:
            app->awakeMode = static_cast<AwakeMode>(p);
            app->applyKeepAwake();
            app->saveSettings();
            return 0;
        case PanelWidthChanged:
            app->panelWidthDip = std::clamp<int>(static_cast<int>(p), 280, 520);
            app->saveSettings();
            return 0;
        case PanelHoverOpenChanged:
            app->hoverToOpen = p != 0;
            app->syncEdgeVisuals();
            app->saveSettings();
            return 0;
        case PanelShelfCountChanged:
            app->syncEdgeVisuals();
            return 0;
        case PanelDragAutoRemoveChanged:
            app->dragAutoRemove = p != 0;
            app->dragAutoRemoveSec = std::clamp<int>(static_cast<int>(l), 1, 3600);
            app->panel.syncDragAutoRemove(app->dragAutoRemove, app->dragAutoRemoveSec);
            app->saveSettings();
            return 0;
        case WM_TIMER:
            if (p == awakeTimerId) app->pulseAntiIdle();
            else if (p == followTimerId) app->onFollowTimer();
            else if (p == expireTimerId) {
                bool shelfChanged = false, clipChanged = false;
                const bool pending = app->store.hasPendingExpiry();
                if (pending) {
                    app->store.purgeExpired(GetTickCount64(), shelfChanged, clipChanged);
                    if (shelfChanged || clipChanged || app->panel.isOpen()) {
                        app->panel.refresh();
                        if (shelfChanged) app->syncEdgeVisuals();
                    }
                }
            }
            return 0;
        case WM_CLIPBOARDUPDATE: app->captureClipboard(); return 0;
        case WM_HOTKEY: if (p == shortcutId) app->toggle(true); return 0;
        case TrayEvent:
            if (l == WM_RBUTTONUP) {
                const auto mons = enumerateMonitors();
                app->command(app->tray.menu(app->panel.isOpen(), app->left, app->shortcutRegistered,
                                            app->captureClipboardEnabled, app->keepAwake, app->monitorPref, mons));
            }
            if (l == WM_LBUTTONUP) app->toggle(true);
            return 0;
        case WM_DWM_COLOR_CHANGED:
            if (app->colorPalette == ColorPalette::System) {
                app->panel.syncAppearance(app->themeMode, app->colorPalette, formatHotkeyString(app->hotkey));
                app->syncEdgeVisuals();
            }
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            if (app->area.bottom != app->area.top) app->layout(resolveMonitorChoice(app->monitorPref));
            if (app->themeMode == ThemeMode::System || app->colorPalette == ColorPalette::System) {
                app->panel.syncAppearance(app->themeMode, app->colorPalette, formatHotkeyString(app->hotkey));
                app->syncEdgeVisuals();
            }
            return 0;
        }
        return DefWindowProcW(w, m, p, l);
    }

    ~Application() {
        g_appInstance = nullptr;
        if (foregroundHook) UnhookWinEvent(foregroundHook);
        if (controller) {
            KillTimer(controller, followTimerId);
            KillTimer(controller, expireTimerId);
        }
        if (keepAwake) {
            if (controller) KillTimer(controller, awakeTimerId);
            SetThreadExecutionState(ES_CONTINUOUS);
        }
        if (clipboardListening) RemoveClipboardFormatListener(controller);
        if (shortcutRegistered) UnregisterHotKey(controller, shortcutId);
        tray.remove();
        edge.destroy();
        panel.destroy();
        if (controller) DestroyWindow(controller);
    }
};
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE guard = CreateMutexW(nullptr, FALSE, L"Local\\EdgeShelf.SingleInstance");
    if (!guard) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(controllerClass, nullptr)) {
            PostMessageW(existing, RevealFromRelaunch, 0, 0);
        }
        CloseHandle(guard);
        return 0;
    }
    if (FAILED(OleInitialize(nullptr))) { CloseHandle(guard); return 1; }
    int result = 1;
    {
        Application app;
        if (app.start()) {
            MSG msg{};
            BOOL status{};
            while ((status = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            result = status < 0 ? 1 : static_cast<int>(msg.wParam);
        } else MessageBoxW(nullptr, L"Could not initialize the EdgeShelf desktop shell.", L"EdgeShelf", MB_ICONERROR);
    }
    OleUninitialize();
    CloseHandle(guard);
    return result;
}
