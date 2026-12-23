#include "WindowPairs.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cwchar>

namespace {
bool isSystemShellClass(const std::wstring& cls) {
    static constexpr const wchar_t* skip[]{
        L"EdgeShelf.Controller",
        L"EdgeShelf.Panel",
        L"EdgeShelf.Edge",
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"ForegroundStaging",
        L"MultitaskingViewFrame",
        L"Windows.UI.Core.CoreWindow",
        L"ApplicationManager_DesktopShellWindow"
    };
    for (const auto* s : skip) {
        if (cls == s) return true;
    }
    return false;
}

std::wstring queryExePath(HWND hwnd) {
    DWORD pid{};
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    std::wstring path(1024, L'\0');
    DWORD len = static_cast<DWORD>(path.size());
    const BOOL ok = QueryFullProcessImageNameW(proc, 0, path.data(), &len);
    CloseHandle(proc);
    if (!ok || !len) return {};
    path.resize(len);
    return path;
}

std::wstring friendlyAppLabel(const WindowTarget& t) {
    if (!t.processName.empty()) {
        auto stem = std::filesystem::path(t.processName).stem().wstring();
        if (!stem.empty()) return stem;
        return t.processName;
    }
    return t.title;
}

bool equalsIgnoreCase(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

void detectWindowMonitorAndZone(HWND hwnd, RECT bounds, WindowTarget& target) {
    HMONITOR hm = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hm, &mi)) return;
    target.monitorDevice = mi.szDevice;

    const LONG workW = std::max<LONG>(1, mi.rcWork.right - mi.rcWork.left);
    const LONG winW = std::max<LONG>(1, bounds.right - bounds.left);
    if (IsZoomed(hwnd) || winW >= (workW * 4) / 5) {
        target.zone = WindowZone::Full;
    } else {
        const LONG centerX = (bounds.left + bounds.right) / 2;
        const LONG midX = mi.rcWork.left + workW / 2;
        target.zone = (centerX < midX) ? WindowZone::LeftHalf : WindowZone::RightHalf;
    }
}

HWND findMatchingWindow(const WindowTarget& target, const std::vector<LiveWindow>& live, HWND alreadyPicked) {
    if (target.lastHwnd && target.lastHwnd != alreadyPicked && IsWindow(target.lastHwnd)) {
        for (const auto& w : live) {
            if (w.hwnd == target.lastHwnd &&
                (target.exePath.empty() || equalsIgnoreCase(w.target.exePath, target.exePath)))
                return w.hwnd;
        }
    }
    if (!target.exePath.empty()) {
        for (const auto& w : live) {
            if (w.hwnd != alreadyPicked && equalsIgnoreCase(w.target.exePath, target.exePath) && w.target.title == target.title)
                return w.hwnd;
        }
        for (const auto& w : live) {
            if (w.hwnd != alreadyPicked && equalsIgnoreCase(w.target.exePath, target.exePath) && w.target.className == target.className)
                return w.hwnd;
        }
        for (const auto& w : live) {
            if (w.hwnd != alreadyPicked && equalsIgnoreCase(w.target.exePath, target.exePath))
                return w.hwnd;
        }
    }
    if (!target.title.empty()) {
        for (const auto& w : live) {
            if (w.hwnd != alreadyPicked && w.target.title == target.title)
                return w.hwnd;
        }
    }
    return nullptr;
}

RECT resolveTargetWorkArea(const WindowTarget& target, const std::vector<MonitorChoice>& monitors, RECT fallback) {
    if (!target.monitorDevice.empty()) {
        for (const auto& m : monitors) {
            if (equalsIgnoreCase(m.deviceName, target.monitorDevice)) return m.work;
        }
    }
    return fallback;
}

RECT computeZoneRect(RECT monWork, WindowZone zone, bool isRightSlot) {
    const WindowZone effective = (zone == WindowZone::Auto)
        ? (isRightSlot ? WindowZone::RightHalf : WindowZone::LeftHalf)
        : zone;
    const LONG midX = monWork.left + (monWork.right - monWork.left) / 2;
    const LONG midY = monWork.top + (monWork.bottom - monWork.top) / 2;
    switch (effective) {
    case WindowZone::Full: return monWork;
    case WindowZone::LeftHalf: return {monWork.left, monWork.top, midX, monWork.bottom};
    case WindowZone::RightHalf: return {midX, monWork.top, monWork.right, monWork.bottom};
    case WindowZone::TopHalf: return {monWork.left, monWork.top, monWork.right, midY};
    case WindowZone::BottomHalf: return {monWork.left, midY, monWork.right, monWork.bottom};
    case WindowZone::Auto: default: return {monWork.left, monWork.top, midX, monWork.bottom};
    }
}

void placeWindowOnTarget(HWND hwnd, RECT monWork, WindowZone zone, bool isRightSlot) {
    if (!hwnd) return;
    if (IsIconic(hwnd) || IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);

    const RECT desired = computeZoneRect(monWork, zone, isRightSlot);
    auto applyAdjusted = [&](RECT box) {
        RECT wr{}, ext{};
        RECT adj = box;
        if (GetWindowRect(hwnd, &wr) &&
            SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext, sizeof(ext)))) {
            adj.left -= (ext.left - wr.left);
            adj.top -= (ext.top - wr.top);
            adj.right += (wr.right - ext.right);
            adj.bottom += (wr.bottom - ext.bottom);
        }
        SetWindowPos(hwnd, HWND_TOP, adj.left, adj.top,
                     std::max<LONG>(100, adj.right - adj.left),
                     std::max<LONG>(100, adj.bottom - adj.top),
                     SWP_SHOWWINDOW | SWP_NOACTIVATE);
    };

    // Apply twice so moving across monitors with different DPI updates frame metrics first.
    applyAdjusted(desired);
    applyAdjusted(desired);
}
}

std::wstring makePairName(const WindowTarget& left, const WindowTarget& right) {
    return friendlyAppLabel(left) + L"  \u21C4  " + friendlyAppLabel(right);
}

std::wstring formatTargetPlacementBadge(const WindowTarget& target, bool isRightSlot,
                                        const std::vector<MonitorChoice>& monitors) {
    std::wstring monLabel = L"Auto";
    if (!target.monitorDevice.empty()) {
        for (size_t i = 0; i < monitors.size(); ++i) {
            if (equalsIgnoreCase(monitors[i].deviceName, target.monitorDevice)) {
                monLabel = L"M" + std::to_wstring(i + 1);
                break;
            }
        }
    }
    const WindowZone effective = (target.zone == WindowZone::Auto)
        ? (isRightSlot ? WindowZone::RightHalf : WindowZone::LeftHalf)
        : target.zone;
    const wchar_t* zLabel = L"Left";
    if (target.zone == WindowZone::Auto) zLabel = isRightSlot ? L"Auto:R" : L"Auto:L";
    else if (effective == WindowZone::RightHalf) zLabel = L"Right";
    else if (effective == WindowZone::TopHalf) zLabel = L"Top";
    else if (effective == WindowZone::BottomHalf) zLabel = L"Bottom";
    else if (effective == WindowZone::Full) zLabel = L"Full";
    return monLabel + L" \u00B7 " + zLabel;
}

void cycleTargetMonitor(WindowTarget& target, const std::vector<MonitorChoice>& monitors) {
    if (monitors.empty()) return;
    int cur = -1;
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (equalsIgnoreCase(target.monitorDevice, monitors[i].deviceName)) {
            cur = static_cast<int>(i);
            break;
        }
    }
    const int next = cur + 1;
    if (next >= static_cast<int>(monitors.size())) target.monitorDevice.clear();
    else target.monitorDevice = monitors[static_cast<size_t>(next)].deviceName;
}

void cycleTargetZone(WindowTarget& target) {
    switch (target.zone) {
    case WindowZone::Auto: target.zone = WindowZone::LeftHalf; break;
    case WindowZone::LeftHalf: target.zone = WindowZone::RightHalf; break;
    case WindowZone::RightHalf: target.zone = WindowZone::TopHalf; break;
    case WindowZone::TopHalf: target.zone = WindowZone::BottomHalf; break;
    case WindowZone::BottomHalf: target.zone = WindowZone::Full; break;
    case WindowZone::Full: target.zone = WindowZone::Auto; break;
    }
}

std::vector<LiveWindow> enumerateOpenWindows() {
    struct EnumState {
        std::vector<LiveWindow> windows;
        DWORD selfPid{GetCurrentProcessId()};
    } state;

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* s = reinterpret_cast<EnumState*>(lp);
        if (!IsWindowVisible(hwnd)) return TRUE;

        DWORD pid{};
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == s->selfPid) return TRUE;

        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) return TRUE;
        if (GetWindow(hwnd, GW_OWNER) != nullptr && !(ex & WS_EX_APPWINDOW)) return TRUE;

        DWORD cloaked{};
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            return TRUE;

        const int titleLen = GetWindowTextLengthW(hwnd);
        if (titleLen <= 0) return TRUE;

        wchar_t clsBuf[256]{};
        if (!GetClassNameW(hwnd, clsBuf, 256)) return TRUE;
        std::wstring cls(clsBuf);
        if (isSystemShellClass(cls)) return TRUE;

        std::wstring title(static_cast<size_t>(titleLen) + 1, L'\0');
        const int copied = GetWindowTextW(hwnd, title.data(), titleLen + 1);
        if (copied <= 0) return TRUE;
        title.resize(static_cast<size_t>(copied));

        RECT rc{};
        if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 40 || (rc.bottom - rc.top) < 40) return TRUE;

        std::wstring exe = queryExePath(hwnd);
        std::wstring proc = exe.empty() ? L"" : std::filesystem::path(exe).filename().wstring();

        LiveWindow lw;
        lw.hwnd = hwnd;
        lw.bounds = rc;
        lw.target.title = std::move(title);
        lw.target.processName = std::move(proc);
        lw.target.exePath = std::move(exe);
        lw.target.className = std::move(cls);
        lw.target.lastHwnd = hwnd;
        detectWindowMonitorAndZone(hwnd, rc, lw.target);
        s->windows.push_back(std::move(lw));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&state));

    return state.windows;
}

bool captureTopWindowPair(WindowPair& outPair) {
    auto live = enumerateOpenWindows();
    if (live.size() < 2) return false;
    auto first = live[0];
    auto second = live[1];
    if (first.bounds.left > second.bounds.left + 80) std::swap(first, second);
    outPair.left = std::move(first.target);
    outPair.right = std::move(second.target);
    if (equalsIgnoreCase(outPair.left.monitorDevice, outPair.right.monitorDevice) &&
        outPair.left.zone == outPair.right.zone) {
        outPair.left.zone = WindowZone::LeftHalf;
        outPair.right.zone = WindowZone::RightHalf;
    }
    outPair.name = makePairName(outPair.left, outPair.right);
    return true;
}

bool isPairWindowOpen(const WindowTarget& target, const std::vector<LiveWindow>& live) {
    return findMatchingWindow(target, live, nullptr) != nullptr;
}

bool startActivateAndTilePair(WindowPair& pair, RECT fallbackWorkArea, bool& needsRetry) {
    needsRetry = false;
    auto live = enumerateOpenWindows();
    HWND leftHwnd = findMatchingWindow(pair.left, live, nullptr);
    HWND rightHwnd = findMatchingWindow(pair.right, live, leftHwnd);

    bool launchedAny = false;
    auto launchIfMissing = [&](HWND& hw, const WindowTarget& target) {
        if (hw || target.exePath.empty()) return;
        const auto res = reinterpret_cast<INT_PTR>(ShellExecuteW(
            nullptr, L"open", target.exePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (res > 32) launchedAny = true;
    };
    launchIfMissing(leftHwnd, pair.left);
    launchIfMissing(rightHwnd, pair.right);

    if (!leftHwnd && !rightHwnd && !launchedAny) return false;

    const auto monitors = enumerateMonitors();
    const RECT leftMonWork = resolveTargetWorkArea(pair.left, monitors, fallbackWorkArea);
    const RECT rightMonWork = resolveTargetWorkArea(pair.right, monitors, fallbackWorkArea);

    if (leftHwnd) {
        placeWindowOnTarget(leftHwnd, leftMonWork, pair.left.zone, false);
        pair.left.lastHwnd = leftHwnd;
    }
    if (rightHwnd) {
        placeWindowOnTarget(rightHwnd, rightMonWork, pair.right.zone, true);
        pair.right.lastHwnd = rightHwnd;
    }

    if (launchedAny && (!leftHwnd || !rightHwnd)) {
        needsRetry = true;
        return true;
    }

    if (rightHwnd) SetForegroundWindow(rightHwnd);
    if (leftHwnd) SetForegroundWindow(leftHwnd);
    return true;
}

bool pollAndTilePendingPair(WindowPair& pair, RECT fallbackWorkArea) {
    const auto live = enumerateOpenWindows();
    HWND leftHwnd = findMatchingWindow(pair.left, live, nullptr);
    HWND rightHwnd = findMatchingWindow(pair.right, live, leftHwnd);
    if (!leftHwnd || !rightHwnd) return false;

    const auto monitors = enumerateMonitors();
    const RECT leftMonWork = resolveTargetWorkArea(pair.left, monitors, fallbackWorkArea);
    const RECT rightMonWork = resolveTargetWorkArea(pair.right, monitors, fallbackWorkArea);
    placeWindowOnTarget(leftHwnd, leftMonWork, pair.left.zone, false);
    placeWindowOnTarget(rightHwnd, rightMonWork, pair.right.zone, true);
    pair.left.lastHwnd = leftHwnd;
    pair.right.lastHwnd = rightHwnd;
    SetForegroundWindow(rightHwnd);
    SetForegroundWindow(leftHwnd);
    return true;
}

bool activateAndTilePair(WindowPair& pair, RECT fallbackWorkArea) {
    bool needsRetry = false;
    if (!startActivateAndTilePair(pair, fallbackWorkArea, needsRetry)) return false;
    if (needsRetry) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            Sleep(60);
            if (pollAndTilePendingPair(pair, fallbackWorkArea)) break;
        }
    }
    return true;
}
