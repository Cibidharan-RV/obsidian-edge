#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include "../core/DisplayMonitors.h"

constexpr UINT TrayEvent = WM_APP + 2;
enum TrayCommand {
    Toggle = 100,
    DockLeft,
    DockRight,
    MonitorFollow,
    MonitorPrimary,
    CaptureClipboardToggle,
    KeepAwakeToggle,
    OpenConfig,
    Quit,
    MonitorBase = 200
};

class TrayIcon {
    NOTIFYICONDATAW data{};
    HICON icon{};
    bool added{};
public:
    bool create(HWND owner);
    bool restore();
    void remove();
    UINT menu(bool open, bool left, bool hotkey, bool captureClipboard, bool keepAwake,
              const std::wstring& monitorPref, const std::vector<MonitorChoice>& monitors);
    ~TrayIcon();
};
