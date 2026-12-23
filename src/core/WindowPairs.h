#pragma once
#include "DropStore.h"
#include "DisplayMonitors.h"
#include <vector>

struct LiveWindow {
    HWND hwnd{};
    WindowTarget target;
    RECT bounds{};
};

std::vector<LiveWindow> enumerateOpenWindows();
bool captureTopWindowPair(WindowPair& outPair);
bool isPairWindowOpen(const WindowTarget& target, const std::vector<LiveWindow>& live);
bool activateAndTilePair(WindowPair& pair, RECT fallbackWorkArea);
bool startActivateAndTilePair(WindowPair& pair, RECT fallbackWorkArea, bool& needsRetry);
bool pollAndTilePendingPair(WindowPair& pair, RECT fallbackWorkArea);
std::wstring makePairName(const WindowTarget& left, const WindowTarget& right);
std::wstring formatTargetPlacementBadge(const WindowTarget& target, bool isRightSlot,
                                        const std::vector<MonitorChoice>& monitors);
void cycleTargetMonitor(WindowTarget& target, const std::vector<MonitorChoice>& monitors);
void cycleTargetZone(WindowTarget& target);
