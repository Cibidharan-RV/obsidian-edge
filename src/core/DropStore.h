#pragma once
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct MonitorChoice;

enum class ItemOrigin { ManualDrop, SystemCopy, Generated };
enum class OriginFilter { All, Manual, Auto };

struct ShelfEntry {
    std::filesystem::path path;
    bool temporary{};
    std::wstring displayName{};
    bool selected{};
    bool pinned{};
    uint64_t selectionOrder{};
    ItemOrigin origin{ItemOrigin::ManualDrop};
    ULONGLONG expireAtTick{};

    std::wstring effectiveName() const {
        if (!displayName.empty()) return displayName;
        auto fn = path.filename().wstring();
        return fn.empty() ? path.wstring() : fn;
    }

    bool isRenamed() const {
        if (displayName.empty()) return false;
        auto fn = path.filename().wstring();
        return !fn.empty() && displayName != fn;
    }
};

enum class WindowZone { Auto, LeftHalf, RightHalf, TopHalf, BottomHalf, Full };

struct WindowTarget {
    std::wstring title;
    std::wstring processName;
    std::wstring exePath;
    std::wstring className;
    std::wstring monitorDevice;
    WindowZone zone{WindowZone::Auto};
    HWND lastHwnd{};
};

struct WindowPair {
    std::wstring name;
    WindowTarget left;
    WindowTarget right;
    bool selected{};
    bool pinned{};
};

struct ClipboardEntry {
    std::wstring text;
    bool selected{};
    bool pinned{};
    uint64_t selectionOrder{};
    ItemOrigin origin{ItemOrigin::ManualDrop};
    ULONGLONG expireAtTick{};
};

class DropStore {
    std::filesystem::path scratchpad;
    std::filesystem::path pairsFile;
    std::filesystem::path pinnedFile;
    std::filesystem::path pinnedFilesDir;
    uint64_t nextSelectionSeq{1};
    bool savePairs() const;
    void loadPairs();
    bool savePinned() const;
    void loadPinned();
    void setShelfPinnedState(ShelfEntry& entry, bool pin);
public:
    std::vector<ShelfEntry> shelf;
    std::wstring notes;
    std::vector<WindowPair> pairs;
    std::vector<ClipboardEntry> clipboard;

    void setScratchpad(std::filesystem::path path);
    bool setNotes(std::wstring text);
    bool appendNote(const std::wstring& text);
    bool clearNotes();
    bool moveNotesToClipboard();

    std::wstring suggestTextFileName(const std::wstring& requestedName = L"") const;
    std::filesystem::path saveTextToShelf(const std::wstring& text, const std::wstring& requestedName);

    void setPinnedPath(std::filesystem::path path);

    bool addShelfPaths(const std::vector<std::filesystem::path>& paths, ItemOrigin origin = ItemOrigin::ManualDrop);
    bool removeShelfItem(size_t index);
    size_t removeSelectedShelf();
    void clearShelf(OriginFilter filter = OriginFilter::All);
    void toggleShelfSelection(size_t index);
    void selectShelfRange(size_t a, size_t b, OriginFilter filter = OriginFilter::All);
    void selectAllShelf(OriginFilter filter = OriginFilter::All);
    void clearShelfSelection();
    void invertShelfSelection(OriginFilter filter = OriginFilter::All);
    size_t selectedShelfCount() const;
    bool allSelectedShelfPinned() const;
    bool toggleShelfPin(size_t index);
    bool pinSelectedShelf();
    bool renameShelfItem(size_t index, std::wstring newName);

    void setPairsPath(std::filesystem::path path);
    bool addPair(WindowPair pair);
    bool swapPair(size_t index);
    bool removePair(size_t index);
    size_t removeSelectedPairs();
    void clearPairs();
    void togglePairSelection(size_t index);
    void selectPairRange(size_t a, size_t b);
    void selectAllPairs();
    void clearPairSelection();
    void invertPairSelection();
    size_t selectedPairCount() const;
    bool allSelectedPairsPinned() const;
    bool togglePairPin(size_t index);
    bool pinSelectedPairs();
    bool cyclePairMonitor(size_t index, bool rightSide, const std::vector<MonitorChoice>& monitors);
    bool cyclePairZone(size_t index, bool rightSide);

    void addClipboardText(std::wstring text, ItemOrigin origin = ItemOrigin::ManualDrop);
    bool updateClipboardEntry(size_t index, std::wstring text);
    bool removeClipboardEntry(size_t index);
    size_t removeSelectedClipboard();
    void clearClipboard(OriginFilter filter = OriginFilter::All);
    void toggleClipboardSelection(size_t index);
    void selectClipboardRange(size_t a, size_t b, OriginFilter filter = OriginFilter::All);
    void selectAllClipboard(OriginFilter filter = OriginFilter::All);
    void clearClipboardSelection();
    void invertClipboardSelection(OriginFilter filter = OriginFilter::All);
    size_t selectedClipboardCount() const;
    int clipboardSelectionRank(size_t index) const;
    bool allSelectedClipboardPinned() const;
    bool toggleClipboardPin(size_t index);
    bool pinSelectedClipboard();
    std::wstring joinedSelectedClipboard() const;
    bool moveClipboardEntryToNotes(size_t index);
    size_t moveSelectedClipboardToNotes();

    void scheduleShelfExpire(const std::vector<std::filesystem::path>& paths, ULONGLONG expireAtTick);
    void scheduleClipboardExpire(const std::vector<std::wstring>& texts, ULONGLONG expireAtTick);
    bool hasPendingExpiry() const;
    size_t purgeExpired(ULONGLONG nowTick, bool& shelfChanged, bool& clipChanged);

    static bool matchesOriginFilter(ItemOrigin origin, OriginFilter filter);

    ~DropStore();
};
