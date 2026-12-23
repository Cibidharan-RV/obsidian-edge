#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "../core/AppSettings.h"
#include "../core/DisplayMonitors.h"
#include "../core/DropStore.h"
#include "../core/WindowPairs.h"

constexpr UINT PanelPreviewReady = WM_APP + 19;
constexpr UINT PanelZipCompleted = WM_APP + 20;

enum class Tab { Shelf, Clipboard, Notes, Pairs };

enum class SettingsDropdown {
    None,
    HotkeyPreset,
    AwakeMode,
    Edge,
    Monitor,
    Width,
    Theme,
    Palette
};

enum class TextExportSource {
    None,
    ClipboardSelected,
    ClipboardItem,
    ClipboardViewer,
    Notes
};

enum class HitKind {
    None,
    Tab,
    Pin,
    Close,
    KeepAwake,
    DockSettings,
    DockClose,
    DockLeftEdge,
    DockRightEdge,
    DockMonitorPrimary,
    DockMonitorFollow,
    DockMonitorSpecific,
    SettingsThemeSystem,
    SettingsThemeDark,
    SettingsThemeLight,
    SettingsPalette,
    SettingsHotkeyRecord,
    SettingsHotkeyPreset,
    SettingsCaptureClipboard,
    SettingsDragAutoRemoveToggle,
    SettingsDragAutoRemoveSec,
    SettingsKeepAwakeToggle,
    SettingsAwakePower,
    SettingsAwakeAntiIdle,
    SettingsDropdownEdge,
    SettingsDropdownMonitor,
    SettingsDropdownWidth,
    SettingsWidthPreset,
    SettingsHoverOpenToggle,
    SettingsDropdownTheme,
    SettingsDropdownPalette,
    SettingsDropdownAwakeMode,
    SettingsDropdownHotkeyPreset,
    ShelfCard,
    ShelfToggleSelect,
    ShelfCancelSelection,
    ShelfCycleFilter,
    ShelfPinItem,
    ShelfPinSelected,
    ShelfCopySelected,
    ShelfRename,
    ShelfRemove,
    ShelfInvert,
    ShelfClear,
    ShelfZip,
    ClipboardItem,
    ClipboardToggleSelect,
    ClipboardCancelSelection,
    ClipboardCycleFilter,
    ClipboardPinItem,
    ClipboardPinSelected,
    ClipboardMoveToNotes,
    ClipboardCopyItem,
    ClipboardOpenUrl,
    ClipboardSaveItemToFile,
    ClipboardSaveSelectedToFile,
    ClipboardRemove,
    ClipboardCopySelected,
    ClipboardInvert,
    ClipboardClear,
    ClipboardViewBack,
    ClipboardViewCopy,
    ClipboardViewToNotes,
    ClipboardViewSaveToFile,
    ClipboardViewPin,
    NotesMoveToClipboard,
    NotesSaveToFile,
    NotesCopy,
    NotesClear,
    TextExportConfirm,
    TextExportCancel,
    PairsCaptureTop2,
    PairsPickToggle,
    PairsPickLeftSlot,
    PairsPickRightSlot,
    PairsPickLeftMonitor,
    PairsPickLeftZone,
    PairsPickRightMonitor,
    PairsPickRightZone,
    PairsPickSave,
    PairsPickCancel,
    PairsLiveWindow,
    PairsCard,
    PairsToggleSelect,
    PairsCancelSelection,
    PairsPinItem,
    PairsPinSelected,
    PairsInvert,
    PairsClear,
    PairsSwap,
    PairsRemove,
    PairsCardLeftMonitor,
    PairsCardLeftZone,
    PairsCardRightMonitor,
    PairsCardRightZone
};

struct HitResult {
    HitKind kind{HitKind::None};
    int index{-1};
    bool operator==(const HitResult&) const = default;
};

struct PairPickerState {
    bool active{};
    bool selectingRight{};
    bool hasLeft{};
    bool hasRight{};
    WindowTarget left{};
    WindowTarget right{};
    std::vector<LiveWindow> liveWindows;
};

struct PanelViewState {
    Tab tab{Tab::Shelf};
    bool pinned{};
    int headerHover{-1};
    HitResult contentHover{};
    bool dragHovering{};
    int dragTabCandidate{-1};
    bool dragOverZip{};
    int renamingShelfIndex{-1};
    int viewingClipboardIndex{-1};
    int focusedIndex{-1};
    bool dockOverlayOpen{};
    SettingsDropdown openDropdown{SettingsDropdown::None};
    TextExportSource textExportSource{TextExportSource::None};
    int textExportIndex{-1};
    bool dockLeft{true};
    int panelWidthDip{332};
    bool hoverToOpen{};
    bool zipBusy{};
    bool dragAutoRemove{};
    int dragAutoRemoveSec{30};
    bool editingAutoRemoveSec{};
    OriginFilter shelfFilter{OriginFilter::All};
    OriginFilter clipboardFilter{OriginFilter::All};
    std::wstring monitorPref{L"Primary"};
    std::vector<MonitorChoice> monitors;
    std::vector<LiveWindow> liveWindowsCache;
    ThemeMode themeMode{ThemeMode::Dark};
    ColorPalette palette{ColorPalette::Obsidian};
    ThemeColors colors{resolveThemeColors(ThemeMode::Dark, ColorPalette::Obsidian)};
    std::wstring hotkeyLabel{L"Win+Shift+E"};
    bool recordingHotkey{};
    bool captureClipboard{true};
    bool keepAwake{};
    AwakeMode awakeMode{AwakeMode::Power};
    PairPickerState picker;
    std::wstring statusText;
};

class Renderer {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;

    struct HitZone {
        D2D1_RECT_F rect{};
        HitResult hit{};
    };

    struct PreviewCacheItem {
        Ptr<ID2D1Bitmap> bitmap;
        bool isVisualPreview{};
        bool loading{};
        bool missing{};
        std::wstring subtitle;
    };

    struct DecodedPreview {
        std::wstring key;
        std::vector<uint8_t> bgra;
        UINT width{};
        UINT height{};
        bool isVisualPreview{};
        std::wstring subtitle;
    };

    struct AsyncPreviewHub {
        std::mutex mtx;
        std::vector<DecodedPreview> ready;
        HWND notifyHwnd{};
        bool alive{true};
    };

    Ptr<ID2D1Factory> factory;
    Ptr<IDWriteFactory> write;
    Ptr<IWICImagingFactory> wic;
    Ptr<IDWriteTextFormat> icons, smallIcons, title, caption, body, leftTrim, smallTrim, badgeFont;
    Ptr<ID2D1HwndRenderTarget> target;
    Ptr<ID2D1SolidColorBrush> brush;
    std::shared_ptr<AsyncPreviewHub> previewHub;

    std::vector<HitZone> zones;
    D2D1_RECT_F zipDropRect{};
    D2D1_RECT_F activeRenameRect{};
    D2D1_RECT_F clipboardViewerRect{};
    D2D1_RECT_F notesEditorRect{};
    D2D1_RECT_F textExportRect{};
    D2D1_RECT_F autoRemoveSecRect{};
    D2D1_RECT_F settingsAnchorRect{};
    std::unordered_map<std::wstring, PreviewCacheItem> shelfPreviews;
    std::unordered_map<std::wstring, Ptr<ID2D1Bitmap>> appIcons;

    void label(const wchar_t* text, IDWriteTextFormat* font, D2D1_RECT_F box, UINT32 rgb);
    void button(D2D1_RECT_F box, const wchar_t* text, HitResult hit, const PanelViewState& view,
                bool primaryStyle = false, bool enabled = true);
    void iconButton(D2D1_RECT_F box, const wchar_t* glyph, HitResult hit, const PanelViewState& view,
                    bool primaryStyle = false, bool enabled = true);
    void iconTextButton(D2D1_RECT_F box, const wchar_t* glyph, const wchar_t* text, HitResult hit,
                        const PanelViewState& view, bool primaryStyle = false, bool enabled = true);
    void toggleSwitch(D2D1_RECT_F box, bool on, HitResult hit, const PanelViewState& view);
    void dropdownBox(D2D1_RECT_F box, const wchar_t* text, HitResult hit, bool isOpen,
                     const PanelViewState& view, UINT32 swatchColor = 0, bool showSwatch = false);
    void paintScrollbar(float w, float top, float bottom, float scroll, float maximumScroll, const ThemeColors& c);
    void paintTextExportBar(float w, float y, const PanelViewState& view);
    void paintDropdownPopup(float w, float bodyTop, float bodyBottom, const PanelViewState& view);
    void checkbox(D2D1_RECT_F box, bool checked, bool hovered, HitKind kind, int index,
                  const ThemeColors& c, int orderNumber = 0);
    void pushZone(D2D1_RECT_F box, HitKind kind, int index = -1);

    Ptr<ID2D1Bitmap> bitmapFromWicSource(IWICBitmapSource* source);
    Ptr<ID2D1Bitmap> bitmapFromHBitmap(HBITMAP hbm);
    Ptr<ID2D1Bitmap> bitmapFromHIcon(HICON icon);
    Ptr<ID2D1Bitmap> bitmapFromBgra(const std::vector<uint8_t>& pixels, UINT w, UINT h);
    const PreviewCacheItem* getShelfPreview(const ShelfEntry& entry, HWND notifyHwnd);
    ID2D1Bitmap* getAppIcon(const WindowTarget& target);

    void paintDockOverlay(float w, float h, const PanelViewState& view, float& scroll, float& maximumScroll);
    void paintShelf(HWND hwnd, float w, float h, const DropStore& store, const PanelViewState& view,
                    float& scroll, float& maximumScroll);
    void paintClipboard(float w, float h, const DropStore& store, const PanelViewState& view,
                        float& scroll, float& maximumScroll);
    void paintNotes(float w, float h, const DropStore& store, const PanelViewState& view,
                    float& scroll, float& maximumScroll);
    void paintPairs(float w, float h, const DropStore& store, const PanelViewState& view,
                    float& scroll, float& maximumScroll);

public:
    bool initialize();
    void discard();
    void shutdownAsync();
    void consumeReadyPreviews();
    void pruneUnusedPreviews(const DropStore& store);
    void paint(HWND hwnd, UINT dpi, const PanelViewState& view, const DropStore& store,
               float& scroll, float& maximumScroll);
    HitResult hitTest(float x, float y, float width) const;
    bool isOverZip(float x, float y) const;
    D2D1_RECT_F renameRect() const { return activeRenameRect; }
    D2D1_RECT_F clipViewRect() const { return clipboardViewerRect; }
    D2D1_RECT_F notesRect() const { return notesEditorRect; }
    D2D1_RECT_F exportNameRect() const { return textExportRect; }
    D2D1_RECT_F autoRemoveTimerRect() const { return autoRemoveSecRect; }
    static int hit(float x, float y, float width);
    ~Renderer();
};
