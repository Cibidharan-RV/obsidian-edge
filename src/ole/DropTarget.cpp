#include "DropTarget.h"
#include "../core/DropStore.h"
#include "../core/ZipArchive.h"
#include <ole2.h>
#include <olectl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl.h>
#include <algorithm>
#include <fstream>
#include <limits>
#include <unordered_set>
#include <vector>

namespace {
using namespace Microsoft::WRL;

struct OfferedFormat {
    UINT id;
    DWORD medium;
    DragContent kind;
    const wchar_t* extension{};
};

OfferedFormat chooseFormat(IDataObject* data) {
    static const OfferedFormat formats[]{
        {CF_HDROP, TYMED_HGLOBAL, DragContent::Files},
        {RegisterClipboardFormatW(L"PNG"), TYMED_HGLOBAL | TYMED_ISTREAM, DragContent::Image, L".png"},
        {RegisterClipboardFormatW(L"image/png"), TYMED_HGLOBAL | TYMED_ISTREAM, DragContent::Image, L".png"},
        {RegisterClipboardFormatW(L"JFIF"), TYMED_HGLOBAL | TYMED_ISTREAM, DragContent::Image, L".jpg"},
        {RegisterClipboardFormatW(L"image/jpeg"), TYMED_HGLOBAL | TYMED_ISTREAM, DragContent::Image, L".jpg"},
        {RegisterClipboardFormatW(L"image/gif"), TYMED_HGLOBAL | TYMED_ISTREAM, DragContent::Image, L".gif"},
        {RegisterClipboardFormatW(L"image/webp"), TYMED_HGLOBAL | TYMED_ISTREAM, DragContent::Image, L".webp"},
        {CF_DIBV5, TYMED_HGLOBAL, DragContent::Image, L".bmp"},
        {CF_DIB, TYMED_HGLOBAL, DragContent::Image, L".bmp"},
        {CF_BITMAP, TYMED_GDI, DragContent::Image, L".bmp"},
        {CF_ENHMETAFILE, TYMED_ENHMF, DragContent::Image, L".emf"},
        {CF_METAFILEPICT, TYMED_MFPICT, DragContent::Image, L".wmf"},
        {RegisterClipboardFormatW(L"UniformResourceLocatorW"), TYMED_HGLOBAL, DragContent::Text},
        {RegisterClipboardFormatW(L"UniformResourceLocator"), TYMED_HGLOBAL, DragContent::Text},
        {CF_UNICODETEXT, TYMED_HGLOBAL, DragContent::Text},
        {CF_TEXT, TYMED_HGLOBAL, DragContent::Text},
        {RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW), TYMED_HGLOBAL, DragContent::Files}
    };
    if (data) for (const auto& f : formats) {
        FORMATETC request{static_cast<CLIPFORMAT>(f.id), nullptr, DVASPECT_CONTENT, -1, f.medium};
        if (f.id && data->QueryGetData(&request) == S_OK) return f;
    }
    return {};
}

struct Medium : STGMEDIUM {
    Medium() : STGMEDIUM{} {}
    ~Medium() { ReleaseStgMedium(this); }
};

struct Locked {
    HGLOBAL handle;
    const void* bytes;
    SIZE_T size;
    explicit Locked(HGLOBAL h) : handle(h), bytes(GlobalLock(h)), size(GlobalSize(h)) {}
    ~Locked() { if (bytes) GlobalUnlock(handle); }
};

std::wstring readText(const OfferedFormat& f, HGLOBAL h) {
    Locked block(h);
    if (!block.bytes) return {};
    if (f.id == CF_UNICODETEXT || f.id == RegisterClipboardFormatW(L"UniformResourceLocatorW")) {
        const auto* chars = static_cast<const wchar_t*>(block.bytes);
        return {chars, wcsnlen_s(chars, block.size / sizeof(wchar_t))};
    }
    const auto* chars = static_cast<const char*>(block.bytes);
    const size_t length = strnlen_s(chars, block.size);
    if (!length || length > INT_MAX) return {};
    const int count = static_cast<int>(length);
    const int size = MultiByteToWideChar(CP_ACP, 0, chars, count, nullptr, 0);
    std::wstring result(size, L'\0');
    if (size) MultiByteToWideChar(CP_ACP, 0, chars, count, result.data(), size);
    return result;
}

bool readDropFilePaths(HDROP drop, std::vector<std::wstring>& paths) {
    const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        if (!length) return false;
        std::wstring path(static_cast<size_t>(length) + 1, L'\0');
        if (DragQueryFileW(drop, i, path.data(), length + 1) != length) return false;
        path.resize(length);
        paths.push_back(std::move(path));
    }
    return !paths.empty();
}

bool addFiles(DropStore& store, HDROP drop) {
    std::vector<std::wstring> paths;
    if (!readDropFilePaths(drop, paths)) return false;
    std::vector<ShelfEntry> entries;
    entries.reserve(paths.size());
    for (auto& path : paths) entries.push_back({std::move(path), false});
    auto pos = std::find_if(store.shelf.begin(), store.shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
    store.shelf.insert(pos, entries.begin(), entries.end());
    return !entries.empty();
}

bool appendFilePathsToNotes(DropStore& store, HDROP drop) {
    std::vector<std::wstring> paths;
    if (!readDropFilePaths(drop, paths)) return false;
    std::wstring joined;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (i) joined += L"\r\n";
        joined += paths[i];
    }
    return store.appendNote(joined);
}

bool copyTextToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty()) return false;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    void* dest = GlobalLock(mem);
    if (!dest) {
        GlobalFree(mem);
        return false;
    }
    memcpy(dest, text.c_str(), bytes);
    GlobalUnlock(mem);
    if (!OpenClipboard(owner)) {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, mem)) {
        CloseClipboard();
        GlobalFree(mem);
        return false;
    }
    CloseClipboard();
    return true;
}

bool writeDib(std::ofstream& out, const Locked& block) {
    if (block.size < sizeof(BITMAPINFOHEADER) || block.size > MAXDWORD - sizeof(BITMAPFILEHEADER)) return false;
    BITMAPINFOHEADER info{};
    memcpy(&info, block.bytes, sizeof(info));
    if (info.biSize < sizeof(info) || info.biSize > block.size || !info.biPlanes) return false;
    const DWORD colors = info.biClrUsed ? info.biClrUsed :
        (info.biBitCount && info.biBitCount <= 8 ? 1u << info.biBitCount : 0);
    const DWORD masks = info.biSize == sizeof(info) && info.biCompression == BI_BITFIELDS ? 12 : 0;
    const auto offset = static_cast<ULONGLONG>(info.biSize) + masks + 4ull * colors;
    if (offset >= block.size) return false;
    BITMAPFILEHEADER header{};
    header.bfType = 0x4d42;
    header.bfSize = static_cast<DWORD>(sizeof(header) + block.size);
    header.bfOffBits = static_cast<DWORD>(sizeof(header) + offset);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    return static_cast<bool>(out.write(static_cast<const char*>(block.bytes), static_cast<std::streamsize>(block.size)));
}

bool saveImage(const OfferedFormat& f, const Medium& m, const std::filesystem::path& path) {
    if (m.tymed == TYMED_MFPICT) {
        Locked block(m.hMetaFilePict);
        if (!block.bytes || block.size < sizeof(METAFILEPICT)) return false;
        auto source = static_cast<const METAFILEPICT*>(block.bytes);
        HMETAFILE copy = CopyMetaFileW(source->hMF, path.c_str());
        if (!copy) return false;
        DeleteMetaFile(copy);
        return true;
    }
    if (m.tymed == TYMED_ENHMF) {
        HENHMETAFILE copy = CopyEnhMetaFileW(m.hEnhMetaFile, path.c_str());
        if (!copy) return false;
        DeleteEnhMetaFile(copy);
        return true;
    }
    if (m.tymed == TYMED_GDI || m.tymed == TYMED_ISTREAM) {
        ComPtr<IStream> dest;
        if (FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE,
                FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &dest))) return false;
        if (m.tymed == TYMED_ISTREAM) {
            ULARGE_INTEGER maximum{}, written{};
            maximum.QuadPart = ~0ull;
            m.pstm->Seek({}, STREAM_SEEK_SET, nullptr);
            if (FAILED(m.pstm->CopyTo(dest.Get(), maximum, nullptr, &written)) || !written.QuadPart) return false;
        } else {
            PICTDESC desc{};
            desc.cbSizeofstruct = sizeof(desc); desc.picType = PICTYPE_BITMAP; desc.bmp.hbitmap = m.hBitmap;
            ComPtr<IPicture> pic;
            LONG written{};
            if (FAILED(OleCreatePictureIndirect(&desc, __uuidof(IPicture), FALSE, reinterpret_cast<void**>(pic.GetAddressOf()))) ||
                FAILED(pic->SaveAsFile(dest.Get(), TRUE, &written)) || written <= 0) return false;
        }
        return SUCCEEDED(dest->Commit(STGC_DEFAULT));
    }
    if (m.tymed != TYMED_HGLOBAL) return false;
    Locked block(m.hGlobal);
    if (!block.bytes || !block.size) return false;
    std::ofstream out(path, std::ios::binary);
    if (f.id == CF_DIB || f.id == CF_DIBV5) {
        if (!writeDib(out, block)) return false;
    } else out.write(static_cast<const char*>(block.bytes), static_cast<std::streamsize>(block.size));
    out.close();
    return static_cast<bool>(out);
}

std::filesystem::path temporaryPath(const std::wstring& extension) {
    GUID id{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 40)) return {};
    auto dir = std::filesystem::temp_directory_path() / L"EdgeShelf";
    std::filesystem::create_directories(dir);
    return dir / (std::wstring(name) + extension);
}

bool materializeVirtualFiles(IDataObject* data, HGLOBAL descriptors, DropStore& pending) {
    Locked block(descriptors);
    constexpr size_t header = offsetof(FILEGROUPDESCRIPTORW, fgd);
    if (!block.bytes || block.size < header) return false;
    const auto* group = static_cast<const FILEGROUPDESCRIPTORW*>(block.bytes);
    if (!group->cItems || group->cItems > INT_MAX || group->cItems > (block.size - header) / sizeof(FILEDESCRIPTORW)) return false;
    for (UINT i = 0; i < group->cItems; ++i) {
        const auto& item = group->fgd[i];
        if ((item.dwFlags & FD_ATTRIBUTES) && (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
        const auto length = wcsnlen_s(item.cFileName, MAX_PATH);
        if (!length || length == MAX_PATH) return false;
        std::filesystem::path label(std::wstring(item.cFileName, length));
        auto ext = label.extension().wstring();
        if (ext.size() > 16 || ext.find_first_not_of(L".abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::wstring::npos)
            ext.clear();
        auto path = temporaryPath(ext);
        if (path.empty()) return false;
        pending.shelf.push_back({path, true, label.filename().wstring()});
        FORMATETC request{static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILECONTENTS)), nullptr,
                          DVASPECT_CONTENT, static_cast<LONG>(i), TYMED_ISTREAM | TYMED_HGLOBAL};
        Medium content;
        if (FAILED(data->GetData(&request, &content))) return false;
        if (content.tymed == TYMED_ISTREAM) {
            ComPtr<IStream> output;
            if (FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE,
                    FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &output))) return false;
            ULARGE_INTEGER maximum{};
            maximum.QuadPart = ~0ull;
            content.pstm->Seek({}, STREAM_SEEK_SET, nullptr);
            if (FAILED(content.pstm->CopyTo(output.Get(), maximum, nullptr, nullptr)) || FAILED(output->Commit(STGC_DEFAULT))) return false;
        } else if (content.tymed == TYMED_HGLOBAL) {
            Locked bytes(content.hGlobal);
            if (bytes.size && !bytes.bytes) return false;
            std::ofstream output(path, std::ios::binary);
            if (bytes.size) output.write(static_cast<const char*>(bytes.bytes), static_cast<std::streamsize>(bytes.size));
            output.close();
            if (!output) return false;
        } else return false;
    }
    return true;
}

bool addVirtualFiles(IDataObject* data, HGLOBAL descriptors, DropStore& store) {
    DropStore pending;
    if (!materializeVirtualFiles(data, descriptors, pending)) return false;
    auto pos = std::find_if(store.shelf.begin(), store.shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
    store.shelf.insert(pos, pending.shelf.begin(), pending.shelf.end());
    pending.shelf.clear();
    return true;
}

bool zipDroppedItemsToShelf(IDataObject* data, const OfferedFormat& f, const Medium& m, DropStore& store) {
    std::vector<ZipSourceItem> zipItems;
    DropStore tempOwner;
    if (f.id == CF_HDROP) {
        std::vector<std::wstring> paths;
        if (!readDropFilePaths(static_cast<HDROP>(m.hGlobal), paths)) return false;
        for (const auto& p : paths) {
            std::filesystem::path fsPath(p);
            zipItems.push_back({fsPath, fsPath.filename().wstring()});
        }
    } else if (f.kind == DragContent::Files) {
        if (!materializeVirtualFiles(data, m.hGlobal, tempOwner)) return false;
        for (const auto& entry : tempOwner.shelf) {
            zipItems.push_back({entry.path, entry.effectiveName()});
        }
    } else if (f.kind == DragContent::Image) {
        auto imgPath = temporaryPath(f.extension);
        if (imgPath.empty()) return false;
        if (!saveImage(f, m, imgPath)) {
            DeleteFileW(imgPath.c_str());
            return false;
        }
        const std::wstring label = std::wstring(L"Image") + f.extension;
        tempOwner.shelf.push_back({imgPath, true, label});
        zipItems.push_back({imgPath, label});
    } else {
        return false;
    }

    auto zipPath = makeUniqueTempZipPath(zipItems);
    if (zipPath.empty() || !createZipArchive(zipItems, zipPath)) return false;
    auto pos = std::find_if(store.shelf.begin(), store.shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
    store.shelf.insert(pos, ShelfEntry{zipPath, true, zipPath.filename().wstring(), false, false, 0, ItemOrigin::Generated});
    return true;
}

bool receive(IDataObject* data, const OfferedFormat& f, DropStore& store, int activeTab = -1,
             HWND owner = nullptr, bool dropOnZip = false, HWND panelWindow = nullptr, bool* asyncStarted = nullptr) {
    FORMATETC request{static_cast<CLIPFORMAT>(f.id), nullptr, DVASPECT_CONTENT, -1, f.medium};
    Medium m;
    if (!data || !f.id || FAILED(data->GetData(&request, &m)) || !(f.medium & m.tymed)) return false;
    if (dropOnZip && f.kind != DragContent::Text && f.kind != DragContent::Other) {
        if (f.id == CF_HDROP && panelWindow) {
            std::vector<std::wstring> paths;
            if (readDropFilePaths(static_cast<HDROP>(m.hGlobal), paths)) {
                auto* payload = new std::vector<std::wstring>(std::move(paths));
                if (PostMessageW(panelWindow, PanelZipExternalPaths, 0, reinterpret_cast<LPARAM>(payload))) {
                    if (asyncStarted) *asyncStarted = true;
                    return true;
                }
                delete payload;
            }
        }
        return zipDroppedItemsToShelf(data, f, m, store);
    }
    if (f.id == CF_HDROP) {
        if (activeTab == 2) return appendFilePathsToNotes(store, static_cast<HDROP>(m.hGlobal));
        return addFiles(store, static_cast<HDROP>(m.hGlobal));
    }
    if (f.kind == DragContent::Files) return addVirtualFiles(data, m.hGlobal, store);
    if (f.kind == DragContent::Text) {
        auto text = readText(f, m.hGlobal);
        if (activeTab == 1) {
            store.addClipboardText(text);
            copyTextToClipboard(owner, text);
            return !text.empty();
        }
        return store.appendNote(text);
    }
    auto path = temporaryPath(f.extension);
    if (path.empty()) return false;
    try {
        if (saveImage(f, m, path)) {
            auto pos = std::find_if(store.shelf.begin(), store.shelf.end(), [](const ShelfEntry& e) { return !e.pinned; });
            store.shelf.insert(pos, ShelfEntry{path, true, std::wstring(L"Image") + f.extension});
            return true;
        }
    } catch (...) { DeleteFileW(path.c_str()); throw; }
    DeleteFileW(path.c_str());
    return false;
}

class DragHoverTarget final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDropTarget> {
    HWND window;
    HWND controller;
    DropStore& store;
    bool isPanel{};
    OfferedFormat offer{};

    DWORD effectFor(DWORD allowed) const {
        if (!offer.id) return DROPEFFECT_NONE;
        if (allowed & DROPEFFECT_COPY) return DROPEFFECT_COPY;
        return allowed & DROPEFFECT_LINK;
    }

    LRESULT dragState() const {
        return (isPanel && window) ? SendMessageW(window, PanelQueryDraggingOut, 0, 0) : 0;
    }

    bool handleInternalDragHover(POINTL pt, DWORD* effect) const {
        const LRESULT state = dragState();
        if (!state) return false;
        const bool isShelfDrag = (state & 2) != 0;
        const bool isClipDrag = (state & 4) != 0;
        const int activeTab = static_cast<int>(SendMessageW(window, PanelQueryTab, 0, 0));
        const bool onZip = isShelfDrag &&
            SendMessageW(window, PanelQueryDropOnZip, 0, reinterpret_cast<LPARAM>(&pt)) != 0;
        const bool onNotes = isClipDrag && activeTab == 2;
        *effect = (onZip || onNotes) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        const DragContent hoverKind = isClipDrag ? DragContent::Text
                                                 : (onZip ? DragContent::Files : DragContent::Other);
        SendMessageW(window, PanelDragHover,
                     MAKEWPARAM(2, static_cast<WORD>(hoverKind)),
                     reinterpret_cast<LPARAM>(&pt));
        return true;
    }

public:
    DragHoverTarget(HWND owner, DropStore& destination)
        : window(nullptr), controller(owner), store(destination), isPanel(false) {}
    DragHoverTarget(HWND targetWindow, HWND owner, DropStore& destination, bool panelMode)
        : window(targetWindow), controller(owner), store(destination), isPanel(panelMode) {}

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL pt, DWORD* effect) override {
        if (handleInternalDragHover(pt, effect)) {
            offer = {};
            return S_OK;
        }
        offer = chooseFormat(data);
        *effect = effectFor(*effect);
        if (isPanel && window) {
            SendMessageW(window, PanelDragHover, MAKEWPARAM(1, static_cast<WORD>(offer.kind)), reinterpret_cast<LPARAM>(&pt));
        } else {
            SendMessageW(controller, DragHoverChanged, TRUE, static_cast<LPARAM>(offer.kind));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* effect) override {
        if (handleInternalDragHover(pt, effect)) return S_OK;
        *effect = effectFor(*effect);
        if (isPanel && window) {
            SendMessageW(window, PanelDragHover, MAKEWPARAM(2, static_cast<WORD>(offer.kind)), reinterpret_cast<LPARAM>(&pt));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        offer = {};
        if (isPanel && window) {
            SendMessageW(window, PanelDragHover, 0, 0);
        } else {
            SendMessageW(controller, DragHoverChanged, FALSE, 0);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL pt, DWORD* effect) override {
        const LRESULT state = dragState();
        if (state != 0) {
            *effect = DROPEFFECT_NONE;
            const bool isShelfDrag = (state & 2) != 0;
            const bool isClipDrag = (state & 4) != 0;
            const int activeTab = static_cast<int>(SendMessageW(window, PanelQueryTab, 0, 0));
            const bool onZip = isShelfDrag &&
                SendMessageW(window, PanelQueryDropOnZip, 0, reinterpret_cast<LPARAM>(&pt)) != 0;
            const bool onNotes = isClipDrag && activeTab == 2;
            if (onZip && SendMessageW(window, PanelZipDraggedItems, 0, 0) != 0) {
                *effect = DROPEFFECT_COPY;
            } else if (onNotes && SendMessageW(window, PanelMoveDraggedClipboardToNotes, 0, 0) != 0) {
                *effect = DROPEFFECT_COPY;
            }
            DragLeave();
            return S_OK;
        }
        const DWORD selected = effectFor(*effect);
        *effect = DROPEFFECT_NONE;
        HRESULT result = S_OK;
        int activeTab = -1;
        if (isPanel && window) activeTab = static_cast<int>(SendMessageW(window, PanelQueryTab, 0, 0));
        else if (controller) activeTab = static_cast<int>(SendMessageW(controller, PanelQueryTab, 0, 0));
        const bool dropOnZip = isPanel && window &&
            SendMessageW(window, PanelQueryDropOnZip, 0, reinterpret_cast<LPARAM>(&pt)) != 0;
        const auto kind = offer.kind;
        try {
            bool asyncStarted = false;
            if (selected && receive(data, offer, store, activeTab, controller, dropOnZip,
                                    isPanel ? window : nullptr, &asyncStarted)) {
                *effect = selected;
                if (!asyncStarted) {
                    SendMessageW(controller, DropStored, dropOnZip ? 1 : 0, static_cast<LPARAM>(kind));
                }
            }
        } catch (const std::bad_alloc&) { result = E_OUTOFMEMORY; }
          catch (const std::exception&) { result = E_FAIL; }
        DragLeave();
        return result;
    }
};

class DragOutSource final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDropSource> {
public:
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escapePressed, DWORD keyState) override {
        if (escapePressed) return DRAGDROP_S_CANCEL;
        if (!(keyState & MK_LBUTTON)) return DRAGDROP_S_DROP;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }
};

struct VirtualFileSpec {
    std::filesystem::path sourcePath;
    std::wstring destRelPath;
    bool isDirectory{};
    uint64_t fileSize{};
    FILETIME writeTime{};
};

std::wstring uniqueTopName(std::wstring name, std::unordered_set<std::wstring>& used) {
    if (name.empty()) name = L"item";
    if (used.insert(name).second) return name;
    const std::filesystem::path p(name);
    const std::wstring stem = p.stem().wstring();
    const std::wstring ext = p.extension().wstring();
    for (int i = 2; i < 10000; ++i) {
        std::wstring cand = stem + L" (" + std::to_wstring(i) + L")" + ext;
        if (used.insert(cand).second) return cand;
    }
    return name;
}

std::vector<VirtualFileSpec> flattenForVirtualRename(const std::vector<ShelfDragItem>& items) {
    std::vector<VirtualFileSpec> specs;
    std::unordered_set<std::wstring> usedRoots;
    std::error_code ec;

    for (const auto& item : items) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(item.path.c_str(), GetFileExInfoStandard, &fad)) continue;
        const bool isDir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const std::wstring desired = item.destinationName.empty()
            ? item.path.filename().wstring()
            : item.destinationName;
        const std::wstring rootName = uniqueTopName(desired, usedRoots);

        if (!isDir) {
            const uint64_t sz = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
            specs.push_back({item.path, rootName, false, sz, fad.ftLastWriteTime});
        } else {
            specs.push_back({item.path, rootName, true, 0, fad.ftLastWriteTime});
            for (std::filesystem::recursive_directory_iterator it(item.path,
                     std::filesystem::directory_options::skip_permission_denied, ec), end;
                 it != end && !ec; it.increment(ec)) {
                const auto rel = std::filesystem::relative(it->path(), item.path, ec);
                if (ec) break;
                WIN32_FILE_ATTRIBUTE_DATA cfad{};
                if (!GetFileAttributesExW(it->path().c_str(), GetFileExInfoStandard, &cfad)) continue;
                const bool childDir = (cfad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const uint64_t sz = childDir ? 0 : ((static_cast<uint64_t>(cfad.nFileSizeHigh) << 32) | cfad.nFileSizeLow);
                specs.push_back({it->path(), rootName + L"\\" + rel.wstring(), childDir, sz, cfad.ftLastWriteTime});
            }
        }
    }
    return specs;
}

class VirtualRenameDataObject final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDataObject> {
    std::vector<VirtualFileSpec> specs;
    CLIPFORMAT cfDescriptor{static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW))};
    CLIPFORMAT cfContents{static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILECONTENTS))};

    bool matchDescriptor(const FORMATETC* fmt) const {
        return fmt && fmt->cfFormat == cfDescriptor && fmt->dwAspect == DVASPECT_CONTENT &&
               (fmt->tymed & TYMED_HGLOBAL) != 0;
    }

    bool matchContents(const FORMATETC* fmt) const {
        return fmt && fmt->cfFormat == cfContents && fmt->dwAspect == DVASPECT_CONTENT &&
               (fmt->tymed & TYMED_ISTREAM) != 0 &&
               fmt->lindex >= 0 && static_cast<size_t>(fmt->lindex) < specs.size();
    }

public:
    explicit VirtualRenameDataObject(std::vector<VirtualFileSpec> items) : specs(std::move(items)) {}

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* fmt, STGMEDIUM* med) override {
        if (!fmt || !med) return E_INVALIDARG;
        *med = {};
        if (matchDescriptor(fmt)) {
            if (specs.empty()) return E_FAIL;
            const size_t count = specs.size();
            const size_t total = offsetof(FILEGROUPDESCRIPTORW, fgd) + count * sizeof(FILEDESCRIPTORW);
            HGLOBAL mem = GlobalAlloc(GHND, total);
            if (!mem) return E_OUTOFMEMORY;
            auto* fgd = static_cast<FILEGROUPDESCRIPTORW*>(GlobalLock(mem));
            if (!fgd) {
                GlobalFree(mem);
                return E_OUTOFMEMORY;
            }
            fgd->cItems = static_cast<UINT>(count);
            for (size_t i = 0; i < count; ++i) {
                auto& d = fgd->fgd[i];
                const auto& s = specs[i];
                d.dwFlags = FD_ATTRIBUTES | FD_WRITESTIME | FD_PROGRESSUI | (s.isDirectory ? 0u : FD_FILESIZE);
                d.dwFileAttributes = s.isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                d.ftLastWriteTime = s.writeTime;
                if (!s.isDirectory) {
                    d.nFileSizeHigh = static_cast<DWORD>(s.fileSize >> 32);
                    d.nFileSizeLow = static_cast<DWORD>(s.fileSize & 0xFFFFFFFFu);
                }
                wcsncpy_s(d.cFileName, s.destRelPath.c_str(), _TRUNCATE);
            }
            GlobalUnlock(mem);
            med->tymed = TYMED_HGLOBAL;
            med->hGlobal = mem;
            return S_OK;
        }
        if (matchContents(fmt)) {
            const auto& s = specs[static_cast<size_t>(fmt->lindex)];
            if (s.isDirectory) {
                ComPtr<IStream> empty;
                empty.Attach(SHCreateMemStream(nullptr, 0));
                if (!empty) return E_OUTOFMEMORY;
                med->tymed = TYMED_ISTREAM;
                med->pstm = empty.Detach();
                return S_OK;
            }
            ComPtr<IStream> stream;
            const HRESULT hr = SHCreateStreamOnFileEx(
                s.sourcePath.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
            if (FAILED(hr)) return hr;
            med->tymed = TYMED_ISTREAM;
            med->pstm = stream.Detach();
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* fmt) override {
        if (matchDescriptor(fmt) || matchContents(fmt)) return S_OK;
        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return DATA_S_SAMEFORMATETC;
    }

    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        if (!out) return E_INVALIDARG;
        if (direction != DATADIR_GET) return E_NOTIMPL;
        FORMATETC fmts[2]{
            {cfDescriptor, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
            {cfContents, nullptr, DVASPECT_CONTENT, -1, TYMED_ISTREAM}
        };
        return SHCreateStdEnumFmtEtc(2, fmts, out);
    }

    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
};

ComPtr<IDataObject> buildHdropDataObject(const std::vector<ShelfDragItem>& items) {
    if (items.size() == 1) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(items[0].path.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            ComPtr<IShellItemArray> arr;
            if (SUCCEEDED(SHCreateShellItemArrayFromShellItem(item.Get(), IID_PPV_ARGS(&arr)))) {
                ComPtr<IDataObject> data;
                if (SUCCEEDED(arr->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))))
                    return data;
            }
        }
    }

    // Multi-file Shell IDataObject via PIDLs
    if (items.size() > 1) {
        std::vector<LPITEMIDLIST> pidls;
        pidls.reserve(items.size());
        bool allParsed = true;
        for (const auto& it : items) {
            LPITEMIDLIST pidl{};
            if (FAILED(SHParseDisplayName(it.path.c_str(), nullptr, &pidl, 0, nullptr))) {
                allParsed = false;
                break;
            }
            pidls.push_back(pidl);
        }
        ComPtr<IDataObject> shellData;
        if (allParsed && !pidls.empty()) {
            ComPtr<IShellItemArray> arr;
            if (SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(pidls.size()),
                    const_cast<LPCITEMIDLIST*>(pidls.data()), &arr))) {
                arr->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&shellData));
            }
        }
        for (auto* p : pidls) CoTaskMemFree(p);
        if (shellData) return shellData;
    }

    // Fallback: manual CF_HDROP
    ComPtr<IDataObject> data;
    if (FAILED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&data)))) return nullptr;
    std::wstring packed;
    for (const auto& it : items) {
        packed += it.path.wstring();
        packed.push_back(L'\0');
    }
    packed.push_back(L'\0');

    const size_t pathBytes = packed.size() * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GHND, sizeof(DROPFILES) + pathBytes);
    if (!mem) return nullptr;
    auto* bytes = static_cast<BYTE*>(GlobalLock(mem));
    if (!bytes) {
        GlobalFree(mem);
        return nullptr;
    }
    DROPFILES df{};
    df.pFiles = sizeof(DROPFILES);
    df.fWide = TRUE;
    memcpy(bytes, &df, sizeof(df));
    memcpy(bytes + sizeof(df), packed.data(), pathBytes);
    GlobalUnlock(mem);

    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM med{};
    med.tymed = TYMED_HGLOBAL;
    med.hGlobal = mem;
    if (FAILED(data->SetData(&fmt, &med, TRUE))) {
        ReleaseStgMedium(&med);
        return nullptr;
    }
    return data;
}

ComPtr<IDataObject> buildShelfDataObject(const std::vector<ShelfDragItem>& items) {
    if (items.empty()) return nullptr;
    bool anyRenamed = false;
    for (const auto& it : items) {
        const auto orig = it.path.filename().wstring();
        if (!it.destinationName.empty() && !orig.empty() && it.destinationName != orig) {
            anyRenamed = true;
            break;
        }
    }
    if (anyRenamed) {
        auto specs = flattenForVirtualRename(items);
        if (!specs.empty()) return Make<VirtualRenameDataObject>(std::move(specs));
    }
    return buildHdropDataObject(items);
}
}

HRESULT RegisterDragHoverTarget(HWND window, HWND controller, DropStore& store) {
    auto target = Microsoft::WRL::Make<DragHoverTarget>(window, controller, store, false);
    return target ? RegisterDragDrop(window, target.Get()) : E_OUTOFMEMORY;
}

HRESULT RegisterPanelDropTarget(HWND panel, HWND controller, DropStore& store) {
    auto target = Microsoft::WRL::Make<DragHoverTarget>(panel, controller, store, true);
    return target ? RegisterDragDrop(panel, target.Get()) : E_OUTOFMEMORY;
}

HRESULT RegisterPanelChildDropTarget(HWND child, HWND panel, HWND controller, DropStore& store) {
    auto target = Microsoft::WRL::Make<DragHoverTarget>(panel, controller, store, true);
    return target ? RegisterDragDrop(child, target.Get()) : E_OUTOFMEMORY;
}

HRESULT StartShelfDragOut(const std::vector<ShelfDragItem>& items, DWORD* outEffect) {
    auto data = buildShelfDataObject(items);
    if (!data) return E_FAIL;
    auto source = Make<DragOutSource>();
    if (!source) return E_OUTOFMEMORY;
    DWORD effect = DROPEFFECT_NONE;
    const HRESULT hr = DoDragDrop(data.Get(), source.Get(), DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
    if (outEffect) *outEffect = effect;
    return hr;
}

HRESULT StartFileDragOut(const std::filesystem::path& path, DWORD* outEffect) {
    return StartShelfDragOut({ShelfDragItem{path, path.filename().wstring()}}, outEffect);
}

namespace {
ComPtr<IDataObject> buildTextDataObject(const std::wstring& text) {
    if (text.empty()) return nullptr;
    ComPtr<IDataObject> data;
    if (FAILED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&data)))) return nullptr;

    const size_t wideBytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL wideMem = GlobalAlloc(GHND, wideBytes);
    if (!wideMem) return nullptr;
    void* wideDest = GlobalLock(wideMem);
    if (!wideDest) {
        GlobalFree(wideMem);
        return nullptr;
    }
    memcpy(wideDest, text.c_str(), wideBytes);
    GlobalUnlock(wideMem);

    FORMATETC wFmt{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM wMed{};
    wMed.tymed = TYMED_HGLOBAL;
    wMed.hGlobal = wideMem;
    if (FAILED(data->SetData(&wFmt, &wMed, TRUE))) {
        ReleaseStgMedium(&wMed);
        return nullptr;
    }

    if (text.size() <= static_cast<size_t>(INT_MAX)) {
        const int ansiLen = WideCharToMultiByte(CP_ACP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
        if (ansiLen > 0) {
            HGLOBAL ansiMem = GlobalAlloc(GHND, static_cast<size_t>(ansiLen) + 1);
            if (ansiMem) {
                char* ansiDest = static_cast<char*>(GlobalLock(ansiMem));
                if (ansiDest) {
                    WideCharToMultiByte(CP_ACP, 0, text.data(), static_cast<int>(text.size()), ansiDest, ansiLen, nullptr, nullptr);
                    GlobalUnlock(ansiMem);
                    FORMATETC aFmt{CF_TEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
                    STGMEDIUM aMed{};
                    aMed.tymed = TYMED_HGLOBAL;
                    aMed.hGlobal = ansiMem;
                    if (FAILED(data->SetData(&aFmt, &aMed, TRUE))) ReleaseStgMedium(&aMed);
                } else {
                    GlobalFree(ansiMem);
                }
            }
        }
    }
    return data;
}
}

HRESULT StartTextDragOut(const std::wstring& text, DWORD* outEffect) {
    auto data = buildTextDataObject(text);
    if (!data) return E_FAIL;
    auto source = Make<DragOutSource>();
    if (!source) return E_OUTOFMEMORY;
    DWORD effect = DROPEFFECT_NONE;
    const HRESULT hr = DoDragDrop(data.Get(), source.Get(), DROPEFFECT_COPY, &effect);
    if (outEffect) *outEffect = effect;
    return hr;
}
