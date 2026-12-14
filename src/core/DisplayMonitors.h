#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct MonitorChoice {
    HMONITOR handle{};
    std::wstring deviceName;
    std::wstring label;
    RECT work{};
    bool primary{};
};

std::vector<MonitorChoice> enumerateMonitors();
HMONITOR resolveMonitorChoice(const std::wstring& monitorPref);
HMONITOR resolveActiveFocusOrCursorMonitor(HWND ignore1 = nullptr, HWND ignore2 = nullptr,
                                           HWND ignore3 = nullptr, HWND ignore4 = nullptr);
bool isTrackableFocusWindow(HWND hwnd, HWND ignore1 = nullptr, HWND ignore2 = nullptr,
                            HWND ignore3 = nullptr, HWND ignore4 = nullptr);
