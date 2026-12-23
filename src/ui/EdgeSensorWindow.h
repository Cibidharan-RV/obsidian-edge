#pragma once
#include <windows.h>
constexpr UINT TogglePanel = WM_APP + 1;
constexpr UINT OpenPanelHover = WM_APP + 22;
class DropStore;
class EdgeSensorWindow {
    HWND sensor{}, pill{};
    HWND ownerHwnd{};
    RECT work{};
    UINT dpi{96};
    bool left{true};
    bool hovering{};
    bool trackingSensor{}, trackingPill{};
    bool keepAwake{};
    bool hasStaged{};
    bool hoverToOpen{};
    UINT32 accentRgb{0xE53935u};

    void updatePillGeometry();
    LRESULT handleProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK edgeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
public:
    HWND sensorHandle() const { return sensor; }
    HWND pillHandle() const { return pill; }
    bool create(HWND owner, DropStore& store);
    void layout(RECT workArea, UINT scaleDpi, bool dockLeft);
    void syncVisuals(UINT32 accent, bool awakeOn, bool stagedItems, bool openOnHover);
    void show(bool visible);
    void destroy();
};
