#include "TrayIcon.h"
#include <array>

bool TrayIcon::create(HWND owner) {
    icon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!icon) {
        // Fallback three-shelf silhouette with a transparent background.
        std::array<BYTE, 32> mask, glyph{};
        mask.fill(0xff);
        for (int y = 2; y < 14; ++y) for (int x = 2; x < 14; ++x) {
            if (x < 4 || y == 3 || y == 7 || y == 12) {
                auto index = static_cast<size_t>(y * 2 + x / 8);
                auto bit = static_cast<BYTE>(0x80u >> (x % 8));
                mask[index] &= static_cast<BYTE>(~bit);
                glyph[index] |= bit;
            }
        }
        icon = CreateIcon(GetModuleHandleW(nullptr), 16, 16, 1, 1, mask.data(), glyph.data());
    }
    data.cbSize = sizeof(data);
    data.hWnd = owner;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = TrayEvent;
    data.hIcon = icon;
    wcscpy_s(data.szTip, L"EdgeShelf");
    if (!icon) return false;
    restore();
    return true;
}

bool TrayIcon::restore() {
    added = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    return added;
}

UINT TrayIcon::menu(bool open, bool left, bool hotkey, bool captureClipboard, bool keepAwake,
                    const std::wstring& monitorPref, const std::vector<MonitorChoice>& monitors) {
    HMENU m = CreatePopupMenu();
    if (!m) return 0;
    AppendMenuW(m, MF_STRING, Toggle, open ? L"Hide panel" : L"Show panel");
    if (!hotkey) AppendMenuW(m, MF_GRAYED, 0, L"Global shortcut unavailable");
    AppendMenuW(m, MF_STRING | (captureClipboard ? MF_CHECKED : 0), CaptureClipboardToggle,
                L"Capture system copy");
    AppendMenuW(m, MF_STRING | (keepAwake ? MF_CHECKED : 0), KeepAwakeToggle,
                L"Keep screen awake");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (left ? MF_CHECKED : 0), DockLeft, L"Dock left");
    AppendMenuW(m, MF_STRING | (left ? 0 : MF_CHECKED), DockRight, L"Dock right");

    HMENU monMenu = CreatePopupMenu();
    if (monMenu) {
        const bool isFollow = _wcsicmp(monitorPref.c_str(), L"FollowPointer") == 0;
        const bool isPrimary = monitorPref.empty() || _wcsicmp(monitorPref.c_str(), L"Primary") == 0;
        AppendMenuW(monMenu, MF_STRING | (isPrimary ? MF_CHECKED : 0), MonitorPrimary, L"Primary monitor");
        AppendMenuW(monMenu, MF_STRING | (isFollow ? MF_CHECKED : 0), MonitorFollow, L"Follow focus / pointer");
        if (!monitors.empty()) AppendMenuW(monMenu, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < monitors.size(); ++i) {
            const bool checked = !isFollow && !isPrimary &&
                _wcsicmp(monitorPref.c_str(), monitors[i].deviceName.c_str()) == 0;
            AppendMenuW(monMenu, MF_STRING | (checked ? MF_CHECKED : 0),
                        MonitorBase + static_cast<UINT>(i), monitors[i].label.c_str());
        }
        AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(monMenu), L"Monitor");
    }

    AppendMenuW(m, MF_STRING, OpenConfig, L"Open config");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, Quit, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(data.hWnd);
    UINT command = static_cast<UINT>(TrackPopupMenuEx(
        m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, data.hWnd, nullptr));
    PostMessageW(data.hWnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    return command;
}

void TrayIcon::remove() {
    if (added) Shell_NotifyIconW(NIM_DELETE, &data);
    added = false;
}

TrayIcon::~TrayIcon() {
    remove();
    if (icon) DestroyIcon(icon);
}
