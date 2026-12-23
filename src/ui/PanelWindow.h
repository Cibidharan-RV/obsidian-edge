#pragma once
#include "Renderer.h"

enum class DragContent;
struct ShelfDragItem;

constexpr UINT PanelDockChanged = WM_APP + 10;
constexpr UINT PanelMonitorChanged = WM_APP + 11;
constexpr UINT PanelThemeChanged = WM_APP + 13;
constexpr UINT PanelPaletteChanged = WM_APP + 14;
constexpr UINT PanelHotkeyChanged = WM_APP + 15;
constexpr UINT PanelCaptureClipboardChanged = WM_APP + 16;
constexpr UINT PanelKeepAwakeChanged = WM_APP + 17;
constexpr UINT PanelAwakeModeChanged = WM_APP + 18;
constexpr UINT PanelWidthChanged = WM_APP + 23;
constexpr UINT PanelHoverOpenChanged = WM_APP + 24;
constexpr UINT PanelShelfCountChanged = WM_APP + 25;
constexpr UINT PanelDragAutoRemoveChanged = WM_APP + 27;

class PanelWindow {
    HWND hwnd{};
    HWND ownerHwnd{};
    HWND renameEdit{};
    HWND clipViewEdit{};
    HWND notesEdit{};
    HWND textExportEdit{};
    HWND timerEdit{};
    HFONT renameFont{};
    HFONT clipViewFont{};
    HBRUSH editBgBrush{};
    WNDPROC prevEditProc{};
    WNDPROC prevClipEditProc{};
    WNDPROC prevNotesEditProc{};
    WNDPROC prevExportEditProc{};
    WNDPROC prevTimerEditProc{};
    bool updatingNotesText{};
    bool internalDropHandled{};
    int pendingPairIndex{-1};
    int pairTileAttempts{};
    RECT work{};
    UINT dpi{96};
    bool left{}, opened{}, tracking{}, draggingOut{}, draggingOutShelf{}, draggingOutClipboard{};
    bool resizingPanel{};
    int resizeStartScreenX{};
    int resizeStartWidthDip{332};
    int lastSelectAnchor{-1};
    Tab defaultTextTab{Tab::Notes};
    PanelViewState view;
    HitResult pressedHit{};
    int pendingDragIndex{-1};
    HitKind pendingDragKind{HitKind::None};
    POINT dragStartClient{};
    std::vector<ShelfDragItem> activeDragItems;
    int activeDragClipboardIndex{-1};
    bool activeDragClipboardMulti{};
    double position{}, start{};
    ULONGLONG started{};
    Renderer renderer;
    DropStore* store{};
    float scroll{}, maximumScroll{};

    void place();
    void frame();
    void setOpen(bool);
    void checkLeave();
    void switchTab(Tab next);
    void setStatus(const std::wstring& msg);
    void copyToClipboard(const std::wstring& text);
    void copyFilesToClipboard(const std::vector<std::filesystem::path>& paths);
    void beginAutoRemoveSecEdit();
    void finishAutoRemoveSecEdit(bool commit);
    std::vector<size_t> visibleTabIndices() const;
    void moveFocus(int delta);
    void updateDragHoverCoords(const POINTL* screenPt);
    void updateActivationMode();
    void applyWindowChrome();
    void applyEditTheme(HWND edit, bool multiline) const;
    void refreshThemeBrush();
    void refreshPairsCache();
    void startAsyncZip(std::vector<struct ZipSourceItem> items);
    void notifyShelfCountChanged();
    bool isOnResizeEdge(int clientX) const;
    void beginRename(int index);
    void finishRename(bool commit);
    void beginClipboardView(int index);
    void finishClipboardView();
    void layoutClipboardViewer();
    std::wstring selectedViewerText() const;
    void ensureNotesEditor();
    void finishNotesEditor(bool flushToDisk);
    void syncNotesEditorText();
    void layoutNotesEditor();
    void beginTextExport(TextExportSource src, int index = -1);
    void finishTextExport(bool commit);
    void layoutTextExportEdit();
    std::wstring pendingExportText() const;
    void beginHotkeyRecording();
    void finishHotkeyRecording(bool cancelled = false);
    HitResult hitAt(LPARAM lp) const;
    LRESULT handle(UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK renameEditProcedure(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK multilineEditProcedure(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK exportEditProcedure(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK timerEditProcedure(HWND, UINT, WPARAM, LPARAM);

public:
    void dragHoverChanged(bool active, Tab destination);
    void showDroppedItem(DragContent content, bool fromZipDrop = false);
    void setDefaultTextDropTab(Tab next) { defaultTextTab = (next == Tab::Clipboard ? Tab::Clipboard : Tab::Notes); }
    Tab activeTab() const { return view.tab; }
    HWND handle() const { return hwnd; }
    void syncDockSettings(bool dockLeft, std::wstring monitorPref);
    void syncAppearance(ThemeMode mode, ColorPalette palette, std::wstring hotkeyLabel);
    void syncCaptureClipboard(bool enabled);
    void syncKeepAwake(bool active, AwakeMode mode);
    void syncPanelOptions(int widthDip, bool hoverToOpen);
    void syncDragAutoRemove(bool enabled, int seconds);
    void refresh();
    void openIfClosed() { if (!opened) setOpen(true); }
    bool create(HWND controller, DropStore& items);
    void layout(RECT area, UINT scale, bool dockLeft);
    bool isOpen() const { return opened; }
    void toggle() { setOpen(!opened); }
    void destroy();
    ~PanelWindow();
};
