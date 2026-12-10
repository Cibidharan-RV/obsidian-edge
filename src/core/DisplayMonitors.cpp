#include "DisplayMonitors.h"
#include <algorithm>
#include <cstdio>

std::vector<MonitorChoice> enumerateMonitors() {
    std::vector<MonitorChoice> list;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* out = reinterpret_cast<std::vector<MonitorChoice>*>(lp);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hm, &mi)) {
            MonitorChoice c;
            c.handle = hm;
            c.deviceName = mi.szDevice;
            c.work = mi.rcWork;
            c.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            out->push_back(std::move(c));
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&list));

    std::stable_sort(list.begin(), list.end(), [](const MonitorChoice& a, const MonitorChoice& b) {
        return a.primary && !b.primary;
    });

    for (size_t i = 0; i < list.size(); ++i) {
        const auto& m = list[i];
        const int w = m.work.right - m.work.left;
        const int h = m.work.bottom - m.work.top;
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        int rw = w, rh = h;
        if (GetMonitorInfoW(m.handle, &mi)) {
            rw = mi.rcMonitor.right - mi.rcMonitor.left;
            rh = mi.rcMonitor.bottom - mi.rcMonitor.top;
        }
        wchar_t buf[128]{};
        swprintf_s(buf, L"Display %zu%s  \u2022  %d\u00D7%d",
                   i + 1, m.primary ? L" (Primary)" : L"", rw, rh);
        list[i].label = buf;
    }
    return list;
}

HMONITOR resolveMonitorChoice(const std::wstring& monitorPref) {
    if (_wcsicmp(monitorPref.c_str(), L"FollowPointer") == 0) {
        POINT pt{};
        GetCursorPos(&pt);
        return MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    }
    if (!monitorPref.empty() && _wcsicmp(monitorPref.c_str(), L"Primary") != 0) {
        for (const auto& m : enumerateMonitors()) {
            if (_wcsicmp(m.deviceName.c_str(), monitorPref.c_str()) == 0) return m.handle;
        }
    }
    return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
}
