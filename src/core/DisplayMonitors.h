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
