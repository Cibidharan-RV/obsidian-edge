#pragma once
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

class DropStore;
constexpr UINT DragHoverChanged = WM_APP + 3;
constexpr UINT DropStored = WM_APP + 4;
constexpr UINT PanelDragHover = WM_APP + 5;
constexpr UINT PanelQueryTab = WM_APP + 6;
constexpr UINT PanelQueryDraggingOut = WM_APP + 7;
constexpr UINT PanelQueryDropOnZip = WM_APP + 8;
constexpr UINT PanelZipDraggedItems = WM_APP + 9;
constexpr UINT PanelMoveDraggedClipboardToNotes = WM_APP + 12;
constexpr UINT PanelZipExternalPaths = WM_APP + 21;

enum class DragContent { Other, Files, Text, Image };

struct ShelfDragItem {
    std::filesystem::path path;
    std::wstring destinationName;
};

// Registration keeps the target alive until RevokeDragDrop.
HRESULT RegisterDragHoverTarget(HWND window, HWND controller, DropStore& store);
HRESULT RegisterPanelDropTarget(HWND panel, HWND controller, DropStore& store);
HRESULT RegisterPanelChildDropTarget(HWND child, HWND panel, HWND controller, DropStore& store);
HRESULT StartFileDragOut(const std::filesystem::path& path, DWORD* outEffect = nullptr);
HRESULT StartShelfDragOut(const std::vector<ShelfDragItem>& items, DWORD* outEffect = nullptr);
HRESULT StartTextDragOut(const std::wstring& text, DWORD* outEffect = nullptr);
