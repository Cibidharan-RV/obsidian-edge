#include "EdgeSensorWindow.h"
#include "../ole/DropTarget.h"
#include <ole2.h>
#include <algorithm>

namespace {
constexpr UINT_PTR hoverOpenTimer = 1;

COLORREF rgbToColorRef(UINT32 rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}
}

void EdgeSensorWindow::updatePillGeometry() {
    if (!pill || work.bottom <= work.top) return;
    const int pw = MulDiv(hovering ? 7 : 4, static_cast<int>(dpi), 96);
    const int baseH = hasStaged ? 84 : 72;
    const int ph = std::min<int>(work.bottom - work.top, MulDiv(hovering ? baseH + 10 : baseH, static_cast<int>(dpi), 96));
    const int px = left ? work.left : (work.right - pw);
    const int py = work.top + (work.bottom - work.top - ph) / 2;
    SetWindowPos(pill, HWND_TOPMOST, px, py, pw, ph, SWP_NOACTIVATE);
    HRGN region = CreateRoundRectRgn(0, 0, pw + 1, ph + 1, pw, pw);
    if (region && !SetWindowRgn(pill, region, TRUE)) DeleteObject(region);
    const BYTE alpha = hovering ? 220 : (hasStaged || keepAwake ? 130 : 92);
    SetLayeredWindowAttributes(pill, 0, alpha, LWA_ALPHA);
    InvalidateRect(pill, nullptr, FALSE);
}

LRESULT EdgeSensorWindow::handleProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_DPICHANGED) {
        PostMessageW(ownerHwnd, WM_DISPLAYCHANGE, 0, 0);
        return 0;
    }
    if (msg == WM_ERASEBKGND && hwnd == pill) return 1;
    if (msg == WM_PAINT && hwnd == pill) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT r{};
        GetClientRect(hwnd, &r);
        HBRUSH fill = CreateSolidBrush(rgbToColorRef(accentRgb));
        if (fill) {
            FillRect(hdc, &r, fill);
            DeleteObject(fill);
        }
        if (keepAwake) {
            const int dotH = std::max(4, MulDiv(6, static_cast<int>(dpi), 96));
            RECT dotRect{r.left, r.top + 3, r.right, std::min(r.bottom, r.top + 3 + dotH)};
            HBRUSH awakeBrush = CreateSolidBrush(RGB(255, 213, 79));
            if (awakeBrush) {
                FillRect(hdc, &dotRect, awakeBrush);
                DeleteObject(awakeBrush);
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEMOVE) {
        bool& trackFlag = (hwnd == pill) ? trackingPill : trackingSensor;
        if (!trackFlag) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            trackFlag = TrackMouseEvent(&tme) != FALSE;
        }
        if (!hovering) {
            hovering = true;
            updatePillGeometry();
            if (hoverToOpen) SetTimer(pill, hoverOpenTimer, 220, nullptr);
        }
        return 0;
    }
    if (msg == WM_MOUSELEAVE) {
        if (hwnd == pill) trackingPill = false;
        else trackingSensor = false;
        if (!trackingPill && !trackingSensor && hovering) {
            hovering = false;
            KillTimer(pill, hoverOpenTimer);
            updatePillGeometry();
        }
        return 0;
    }
    if (msg == WM_TIMER && wp == hoverOpenTimer && hwnd == pill) {
        KillTimer(pill, hoverOpenTimer);
        if (hovering && hoverToOpen && ownerHwnd) {
            PostMessageW(ownerHwnd, OpenPanelHover, 0, 0);
        }
        return 0;
    }
    if (hwnd == pill) {
        if (msg == WM_LBUTTONDOWN) {
            KillTimer(pill, hoverOpenTimer);
            SetCapture(hwnd);
            return 0;
        }
        if (msg == WM_LBUTTONUP && GetCapture() == hwnd) {
            RECT bounds{};
            GetClientRect(hwnd, &bounds);
            const POINT point{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            ReleaseCapture();
            if (PtInRect(&bounds, point)) PostMessageW(ownerHwnd, TogglePanel, 0, 0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK EdgeSensorWindow::edgeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<EdgeSensorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<EdgeSensorWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->handleProc(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

bool EdgeSensorWindow::create(HWND owner, DropStore& store) {
    ownerHwnd = owner;
    WNDCLASSW wc{};
    wc.lpfnWndProc = edgeProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"EdgeShelf.Edge";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    auto window = [&] {
        return CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, owner, nullptr, wc.hInstance, this);
    };
    sensor = window();
    pill = window();
    if (!sensor || !pill) return false;
    return SetLayeredWindowAttributes(sensor, 0, 1, LWA_ALPHA) &&
           SetLayeredWindowAttributes(pill, 0, 92, LWA_ALPHA) &&
           SUCCEEDED(RegisterDragHoverTarget(sensor, owner, store)) &&
           SUCCEEDED(RegisterDragHoverTarget(pill, owner, store));
}

void EdgeSensorWindow::layout(RECT w, UINT scaleDpi, bool dockLeft) {
    work = w;
    dpi = scaleDpi;
    left = dockLeft;
    SetWindowPos(sensor, HWND_TOPMOST, left ? w.left : w.right - 2, w.top, 2, w.bottom - w.top, SWP_NOACTIVATE);
    updatePillGeometry();
}

void EdgeSensorWindow::syncVisuals(UINT32 accent, bool awakeOn, bool stagedItems, bool openOnHover) {
    accentRgb = accent;
    keepAwake = awakeOn;
    hasStaged = stagedItems;
    hoverToOpen = openOnHover;
    updatePillGeometry();
}

void EdgeSensorWindow::show(bool visible) {
    ShowWindow(sensor, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    ShowWindow(pill, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
}

void EdgeSensorWindow::destroy() {
    if (pill) KillTimer(pill, hoverOpenTimer);
    for (HWND window : {pill, sensor}) {
        if (window) {
            RevokeDragDrop(window);
            DestroyWindow(window);
        }
    }
    pill = nullptr;
    sensor = nullptr;
}
