#pragma once
#include <windows.h>
constexpr UINT TogglePanel = WM_APP+1;
class DropStore;
class EdgeSensorWindow {
    HWND sensor{}, pill{};
public:
    bool create(HWND owner, DropStore& store);
    void layout(RECT work, UINT dpi, bool left);
    void show(bool visible);
    void destroy();
};
