#include "EdgeSensorWindow.h"
#include "../ole/DropTarget.h"
#include <ole2.h>
#include <algorithm>
namespace {
LRESULT CALLBACK edgeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg==WM_DPICHANGED) {
        PostMessageW(GetWindow(hwnd,GW_OWNER),WM_DISPLAYCHANGE,0,0);
        return 0;
    }
    if (GetWindowLongPtrW(hwnd,GWLP_USERDATA)) {
        if (msg==WM_LBUTTONDOWN) {
            SetCapture(hwnd);
            return 0;
        }
        if (msg==WM_LBUTTONUP && GetCapture()==hwnd) {
            RECT bounds{};
            GetClientRect(hwnd,&bounds);
            const POINT point{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            ReleaseCapture();
            if (PtInRect(&bounds,point)) PostMessageW(GetWindow(hwnd,GW_OWNER),TogglePanel,0,0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
bool EdgeSensorWindow::create(HWND owner, DropStore& store) {
    WNDCLASSW wc{};
    wc.lpfnWndProc=edgeProc;
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"EdgeShelf.Edge";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hbrBackground=static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    if (!RegisterClassW(&wc)) return false;
    auto window = [&] {
        return CreateWindowExW(WS_EX_LAYERED|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            wc.lpszClassName,L"",WS_POPUP,0,0,1,1,owner,nullptr,wc.hInstance,nullptr);
    };
    sensor=window(); pill=window();
    if (!sensor || !pill) return false;
    SetWindowLongPtrW(pill,GWLP_USERDATA,1);
    return SetLayeredWindowAttributes(sensor,0,1,LWA_ALPHA) &&
           SetLayeredWindowAttributes(pill,0,51,LWA_ALPHA) &&
           SUCCEEDED(RegisterDragHoverTarget(sensor,owner,store)) &&
           SUCCEEDED(RegisterDragHoverTarget(pill,owner,store));
}
void EdgeSensorWindow::layout(RECT w, UINT dpi, bool left) {
    const int pw=MulDiv(4,dpi,96), ph=std::min<int>(w.bottom-w.top,MulDiv(72,dpi,96));
    SetWindowPos(sensor,HWND_TOPMOST,left?w.left:w.right-2,w.top,2,w.bottom-w.top,SWP_NOACTIVATE);
    SetWindowPos(pill,HWND_TOPMOST,left?w.left:w.right-pw,w.top+(w.bottom-w.top-ph)/2,pw,ph,SWP_NOACTIVATE);
    HRGN region=CreateRoundRectRgn(0,0,pw+1,ph+1,pw,pw);
    if (region && !SetWindowRgn(pill,region,TRUE)) DeleteObject(region);
}
void EdgeSensorWindow::show(bool visible) {
    ShowWindow(sensor,visible?SW_SHOWNOACTIVATE:SW_HIDE);
    ShowWindow(pill,visible?SW_SHOWNOACTIVATE:SW_HIDE);
}
void EdgeSensorWindow::destroy() {
    for (HWND window : {pill, sensor}) {
        if (window) {
            RevokeDragDrop(window);
            DestroyWindow(window);
        }
    }
}
