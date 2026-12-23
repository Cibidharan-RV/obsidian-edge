#include "Renderer.h"
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cwchar>
#include <cwctype>

namespace {
std::wstring lowerExt(const std::filesystem::path& p) {
    std::wstring ext = p.extension().wstring();
    for (auto& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
    return ext;
}

bool isImageExtension(const std::wstring& ext) {
    static constexpr const wchar_t* exts[]{
        L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".webp", L".ico", L".tif", L".tiff", L".jfif"
    };
    for (const auto* e : exts) {
        if (ext == e) return true;
    }
    return false;
}

std::wstring formatBytes(uint64_t bytes) {
    wchar_t buf[64]{};
    if (bytes < 1024ull) {
        swprintf_s(buf, L"%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ull * 1024ull) {
        swprintf_s(buf, L"%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024ull * 1024ull * 1024ull) {
        swprintf_s(buf, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        swprintf_s(buf, L"%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

std::wstring singleLineSnippet(const std::wstring& text, size_t maxChars = 180) {
    std::wstring out;
    out.reserve(std::min(text.size(), maxChars));
    bool prevSpace = false;
    for (wchar_t ch : text) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
        if (ch == L' ') {
            if (prevSpace || out.empty()) continue;
            prevSpace = true;
        } else {
            prevSpace = false;
        }
        out.push_back(ch);
        if (out.size() >= maxChars) break;
    }
    return out;
}

std::wstring friendlyTargetLabel(const WindowTarget& t) {
    if (!t.processName.empty()) {
        auto stem = std::filesystem::path(t.processName).stem().wstring();
        if (!stem.empty()) return stem;
        return t.processName;
    }
    return t.title.empty() ? L"Window" : t.title;
}

D2D1_RECT_F fitAspect(D2D1_RECT_F bounds, D2D1_SIZE_F src) {
    const float bw = std::max(1.f, bounds.right - bounds.left);
    const float bh = std::max(1.f, bounds.bottom - bounds.top);
    if (src.width <= 0.f || src.height <= 0.f) return bounds;
    const float scale = std::min(bw / src.width, bh / src.height);
    const float dw = src.width * scale;
    const float dh = src.height * scale;
    const float dx = bounds.left + (bw - dw) * 0.5f;
    const float dy = bounds.top + (bh - dh) * 0.5f;
    return {dx, dy, dx + dw, dy + dh};
}

std::wstring headerHintText(const PanelViewState& view) {
    if (!view.statusText.empty()) return view.statusText;
    if (view.recordingHotkey) return L"Press key combination (Esc to cancel)...";
    switch (view.headerHover) {
    case 0: return L"Shelf \u2014 drop, preview, rename, zip, drag out";
    case 1: return L"Clipboard \u2014 click to read/select, drag to move";
    case 2: return L"Notes \u2014 scratchpad";
    case 3: return L"Pairs \u2014 save & snap window pairs";
    case 4: return view.pinned
        ? L"Panel locked open \u2014 click to allow auto-hide"
        : L"Keep panel open (stops auto-hide)";
    case 5: return L"Close panel";
    case 6: return L"Settings: position, theme, palette, shortcut";
    case 7: return view.keepAwake
        ? (view.awakeMode == AwakeMode::AntiIdle
            ? L"Screen Awake: ON (+ Anti-Idle) \u2014 click to turn off"
            : L"Screen Awake: ON (Display Power) \u2014 click to turn off")
        : L"Keep screen awake (prevent sleep/lock)";
    default: break;
    }
    switch (view.contentHover.kind) {
    case HitKind::ShelfCancelSelection:
    case HitKind::ClipboardCancelSelection:
    case HitKind::PairsCancelSelection: return L"Cancel selection (Esc)";
    case HitKind::ShelfCycleFilter:
    case HitKind::ClipboardCycleFilter: return L"Filter items: All / Dropped / Auto-copied";
    case HitKind::ShelfPinSelected: return L"Pin or unpin selected Shelf items";
    case HitKind::ShelfCopySelected: return L"Copy selected files to clipboard (Ctrl+V)";
    case HitKind::ShelfInvert: return L"Invert Shelf selection";
    case HitKind::ShelfClear: return L"Remove selected (or clear unpinned Shelf items)";
    case HitKind::ShelfZip: return view.zipBusy ? L"Creating zip archive..." : L"Drop files or zip selected Shelf items";
    case HitKind::ShelfPinItem: return L"Pin or unpin item";
    case HitKind::ShelfRename: return L"Rename destination filename (no disk copy)";
    case HitKind::ShelfRemove: return L"Remove from Shelf";
    case HitKind::ClipboardCopySelected: return L"Copy selected entries in numbered order";
    case HitKind::ClipboardCopyItem: return L"Copy snippet to clipboard";
    case HitKind::ClipboardOpenUrl: return L"Open link in browser";
    case HitKind::ClipboardMoveToNotes: return L"Move selected entries to Notes";
    case HitKind::ClipboardSaveSelectedToFile:
    case HitKind::ClipboardSaveItemToFile:
    case HitKind::ClipboardViewSaveToFile:
    case HitKind::NotesSaveToFile: return L"Save as file on Shelf (.txt default or custom .ext)";
    case HitKind::ClipboardPinSelected: return L"Pin or unpin selected Clipboard entries";
    case HitKind::ClipboardInvert: return L"Invert Clipboard selection";
    case HitKind::ClipboardClear: return L"Remove selected (or clear unpinned Clipboard entries)";
    case HitKind::ClipboardPinItem: return L"Pin or unpin snippet";
    case HitKind::ClipboardRemove: return L"Remove snippet";
    case HitKind::ClipboardViewBack: return L"Back to Clipboard list (edits kept)";
    case HitKind::ClipboardViewCopy: return L"Copy selection (or full text) to clipboard";
    case HitKind::ClipboardViewToNotes: return L"Send selection (or entry) to Notes";
    case HitKind::ClipboardViewPin: return L"Pin or unpin this Clipboard entry";
    case HitKind::NotesCopy: return L"Copy all Notes to clipboard";
    case HitKind::NotesMoveToClipboard: return L"Move Notes into Clipboard";
    case HitKind::NotesClear: return L"Clear all Notes";
    case HitKind::TextExportConfirm: return L"Save text file to Shelf (Enter)";
    case HitKind::TextExportCancel: return L"Cancel export (Esc)";
    case HitKind::PairsCaptureTop2: return L"Save top 2 active windows as a pair";
    case HitKind::PairsPickToggle: return L"Pick two open windows manually";
    case HitKind::PairsPickCancel: return L"Close window picker";
    case HitKind::PairsPinSelected: return L"Pin or unpin selected pairs";
    case HitKind::PairsInvert: return L"Invert pair selection";
    case HitKind::PairsClear: return L"Remove selected (or clear unpinned pairs)";
    case HitKind::PairsSwap: return L"Swap Left and Right window slots";
    case HitKind::PairsPinItem: return L"Pin or unpin window pair";
    case HitKind::PairsRemove: return L"Remove window pair";
    case HitKind::PairsCardLeftMonitor:
    case HitKind::PairsCardRightMonitor: return L"Cycle monitor target (Auto, M1, M2...)";
    case HitKind::PairsCardLeftZone:
    case HitKind::PairsCardRightZone: return L"Cycle window snap zone (Auto, Left, Right, Top, Bottom, Full)";
    case HitKind::SettingsDragAutoRemoveToggle: return L"Auto-remove unpinned items after dragging out";
    case HitKind::SettingsDragAutoRemoveSec: return L"Click to edit removal timer in seconds (1-3600)";
    default: return {};
    }
}

const wchar_t* filterChipLabel(OriginFilter f) {
    switch (f) {
    case OriginFilter::Manual: return L"Dropped";
    case OriginFilter::Auto: return L"Auto";
    case OriginFilter::All: default: return L"All";
    }
}

const wchar_t* originPrefix(ItemOrigin origin) {
    switch (origin) {
    case ItemOrigin::SystemCopy: return L"Auto";
    case ItemOrigin::Generated: return L"Created";
    case ItemOrigin::ManualDrop: default: return L"Drop";
    }
}

UINT32 originRailColor(ItemOrigin origin, const ThemeColors& c) {
    switch (origin) {
    case ItemOrigin::SystemCopy: return c.autoTint;
    case ItemOrigin::Generated: return c.createdTint;
    case ItemOrigin::ManualDrop: default: return c.dropTint;
    }
}

bool isHttpUrl(const std::wstring& raw) {
    size_t start = 0, end = raw.size();
    while (start < end && (raw[start] == L' ' || raw[start] == L'\t' || raw[start] == L'\r' || raw[start] == L'\n')) ++start;
    while (end > start && (raw[end - 1] == L' ' || raw[end - 1] == L'\t' || raw[end - 1] == L'\r' || raw[end - 1] == L'\n')) --end;
    if (end <= start) return false;
    const std::wstring_view sv(raw.data() + start, end - start);
    if (sv.find_first_of(L" \t\r\n") != std::wstring_view::npos) return false;
    return (sv.size() > 7 && _wcsnicmp(sv.data(), L"http://", 7) == 0) ||
           (sv.size() > 8 && _wcsnicmp(sv.data(), L"https://", 8) == 0);
}

bool parseHexColorSnippet(const std::wstring& raw, UINT32& outRgb) {
    size_t start = 0, end = raw.size();
    while (start < end && (raw[start] == L' ' || raw[start] == L'\t' || raw[start] == L'\r' || raw[start] == L'\n')) ++start;
    while (end > start && (raw[end - 1] == L' ' || raw[end - 1] == L'\t' || raw[end - 1] == L'\r' || raw[end - 1] == L'\n')) --end;
    if (end - start != 7 || raw[start] != L'#') return false;
    UINT32 val = 0;
    for (size_t i = start + 1; i < end; ++i) {
        const wchar_t ch = raw[i];
        val <<= 4;
        if (ch >= L'0' && ch <= L'9') val |= static_cast<UINT32>(ch - L'0');
        else if (ch >= L'a' && ch <= L'f') val |= static_cast<UINT32>(10 + ch - L'a');
        else if (ch >= L'A' && ch <= L'F') val |= static_cast<UINT32>(10 + ch - L'A');
        else return false;
    }
    outRgb = val;
    return true;
}

std::wstring formatRemainingSecs(ULONGLONG expireAtTick, ULONGLONG nowTick) {
    if (expireAtTick == 0) return {};
    const ULONGLONG rem = (expireAtTick > nowTick) ? ((expireAtTick - nowTick + 999ULL) / 1000ULL) : 0ULL;
    return std::to_wstring(rem) + L"s";
}

bool decodeWicToBgra(IWICImagingFactory* wicFactory, IWICBitmapSource* source,
                     std::vector<uint8_t>& outBgra, UINT& outW, UINT& outH) {
    if (!wicFactory || !source) return false;
    UINT w{}, h{};
    if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0) return false;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(wicFactory->CreateFormatConverter(&converter))) return false;
    if (FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;
    const UINT stride = w * 4;
    outBgra.resize(static_cast<size_t>(stride) * static_cast<size_t>(h));
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(outBgra.size()), outBgra.data()))) {
        outBgra.clear();
        return false;
    }
    outW = w;
    outH = h;
    return true;
}

bool extractHBitmapToBgra(HBITMAP hbm, std::vector<uint8_t>& outBgra, UINT& outW, UINT& outH) {
    if (!hbm) return false;
    BITMAP bm{};
    if (!GetObjectW(hbm, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return false;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = bm.bmWidth;
    bmi.bmiHeader.biHeight = -bm.bmHeight;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    outBgra.resize(static_cast<size_t>(bm.bmWidth) * static_cast<size_t>(bm.bmHeight) * 4);
    HDC screenDc = GetDC(nullptr);
    const int lines = GetDIBits(screenDc, hbm, 0, static_cast<UINT>(bm.bmHeight), outBgra.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, screenDc);
    if (!lines) {
        outBgra.clear();
        return false;
    }
    bool anyAlpha = false;
    for (size_t i = 3; i < outBgra.size(); i += 4) {
        if (outBgra[i] != 0) { anyAlpha = true; break; }
    }
    if (!anyAlpha) {
        for (size_t i = 3; i < outBgra.size(); i += 4) outBgra[i] = 255;
    }
    outW = static_cast<UINT>(bm.bmWidth);
    outH = static_cast<UINT>(bm.bmHeight);
    return true;
}
}

bool Renderer::initialize() {
    if (caption) return true;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(write.GetAddressOf()))))
        return false;

    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));

    auto format = [&](const wchar_t* face, float size, IDWriteTextFormat** out,
                      DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL) {
        return write->CreateTextFormat(face, nullptr, weight,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", out);
    };

    Ptr<IDWriteFontCollection> fonts;
    UINT32 index{};
    BOOL found{};
    if (SUCCEEDED(write->GetSystemFontCollection(&fonts)))
        fonts->FindFamilyName(L"Segoe UI Variable", &index, &found);
    const auto face = found ? L"Segoe UI Variable" : L"Segoe UI";

    if (FAILED(format(L"Segoe MDL2 Assets", 16, &icons)) ||
        FAILED(format(L"Segoe MDL2 Assets", 11, &smallIcons)) ||
        FAILED(format(face, 14, &body)) ||
        FAILED(format(face, 18, &title)) ||
        FAILED(format(face, 12.f, &caption)) ||
        FAILED(format(face, 13.5f, &leftTrim, DWRITE_FONT_WEIGHT_SEMI_BOLD)) ||
        FAILED(format(face, 11.5f, &smallTrim)) ||
        FAILED(format(face, 10.5f, &badgeFont, DWRITE_FONT_WEIGHT_BOLD)))
        return false;

    for (auto* f : {icons.Get(), smallIcons.Get(), title.Get(), caption.Get(), badgeFont.Get()}) {
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    for (auto* f : {leftTrim.Get(), smallTrim.Get()}) {
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        Ptr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(write->CreateEllipsisTrimmingSign(f, &ellipsis))) {
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            f->SetTrimming(&trimming, ellipsis.Get());
        }
    }
    if (!previewHub) previewHub = std::make_shared<AsyncPreviewHub>();
    return true;
}

Renderer::~Renderer() {
    shutdownAsync();
}

void Renderer::shutdownAsync() {
    if (previewHub) {
        std::lock_guard<std::mutex> lock(previewHub->mtx);
        previewHub->alive = false;
        previewHub->notifyHwnd = nullptr;
        previewHub->ready.clear();
    }
}

void Renderer::discard() {
    brush.Reset();
    target.Reset();
    shelfPreviews.clear();
    appIcons.clear();
}

void Renderer::consumeReadyPreviews() {
    if (!previewHub) return;
    std::vector<DecodedPreview> batch;
    {
        std::lock_guard<std::mutex> lock(previewHub->mtx);
        batch.swap(previewHub->ready);
    }
    for (auto& d : batch) {
        auto it = shelfPreviews.find(d.key);
        if (it == shelfPreviews.end()) continue;
        it->second.loading = false;
        if (!d.subtitle.empty()) it->second.subtitle = std::move(d.subtitle);
        it->second.isVisualPreview = d.isVisualPreview;
        if (!d.bgra.empty() && d.width > 0 && d.height > 0 && target) {
            it->second.bitmap = bitmapFromBgra(d.bgra, d.width, d.height);
        }
    }
}

void Renderer::pruneUnusedPreviews(const DropStore& store) {
    if (shelfPreviews.size() <= 32) return;
    for (auto it = shelfPreviews.begin(); it != shelfPreviews.end();) {
        bool keep = false;
        for (const auto& s : store.shelf) {
            if (s.path.wstring() == it->first) { keep = true; break; }
        }
        if (!keep) it = shelfPreviews.erase(it);
        else ++it;
    }
}

void Renderer::label(const wchar_t* text, IDWriteTextFormat* font, D2D1_RECT_F box, UINT32 rgb) {
    brush->SetColor(D2D1::ColorF(rgb));
    target->DrawText(text, static_cast<UINT32>(wcslen(text)), font, box, brush.Get(),
                     D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Renderer::pushZone(D2D1_RECT_F box, HitKind kind, int index) {
    zones.push_back({box, {kind, index}});
}

void Renderer::button(D2D1_RECT_F box, const wchar_t* text, HitResult hit, const PanelViewState& view,
                      bool primaryStyle, bool enabled) {
    const auto& c = view.colors;
    const bool isHover = enabled && (view.contentHover == hit);
    UINT32 bg = c.surface;
    UINT32 borderCol = c.border;
    UINT32 fg = enabled ? c.primary : c.secondary;
    if (primaryStyle) {
        bg = enabled ? (isHover ? c.accentHover : c.accent) : c.surface;
        borderCol = enabled ? c.accent : c.border;
        fg = enabled ? c.onAccent : c.secondary;
    } else if (isHover) {
        bg = c.hover;
        borderCol = c.secondary;
    }
    brush->SetColor(D2D1::ColorF(bg));
    target->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get());
    brush->SetColor(D2D1::ColorF(borderCol));
    target->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get(), 1.f);
    label(text, caption.Get(), box, fg);
    if (enabled) pushZone(box, hit.kind, hit.index);
}

void Renderer::iconButton(D2D1_RECT_F box, const wchar_t* glyph, HitResult hit, const PanelViewState& view,
                          bool primaryStyle, bool enabled) {
    const auto& c = view.colors;
    const bool isHover = enabled && (view.contentHover == hit);
    UINT32 bg = c.surface;
    UINT32 borderCol = c.border;
    UINT32 fg = enabled ? c.primary : c.secondary;
    if (primaryStyle) {
        bg = enabled ? (isHover ? c.accentHover : c.accent) : c.surface;
        borderCol = enabled ? c.accent : c.border;
        fg = enabled ? c.onAccent : c.secondary;
    } else if (isHover) {
        bg = c.hover;
        borderCol = c.secondary;
    }
    brush->SetColor(D2D1::ColorF(bg));
    target->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get());
    brush->SetColor(D2D1::ColorF(borderCol));
    target->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get(), 1.f);
    const float w = box.right - box.left;
    IDWriteTextFormat* fmt = (w >= 34.f) ? icons.Get() : smallIcons.Get();
    label(glyph, fmt, box, fg);
    if (enabled) pushZone(box, hit.kind, hit.index);
}

void Renderer::iconTextButton(D2D1_RECT_F box, const wchar_t* glyph, const wchar_t* text, HitResult hit,
                              const PanelViewState& view, bool primaryStyle, bool enabled) {
    const auto& c = view.colors;
    const bool isHover = enabled && (view.contentHover == hit);
    UINT32 bg = c.surface;
    UINT32 borderCol = c.border;
    UINT32 fg = enabled ? c.primary : c.secondary;
    if (primaryStyle) {
        bg = enabled ? (isHover ? c.accentHover : c.accent) : c.surface;
        borderCol = enabled ? c.accent : c.border;
        fg = enabled ? c.onAccent : c.secondary;
    } else if (isHover) {
        bg = c.hover;
        borderCol = c.secondary;
    }
    brush->SetColor(D2D1::ColorF(bg));
    target->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get());
    brush->SetColor(D2D1::ColorF(borderCol));
    target->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get(), 1.f);

    const float padL = 8.f;
    const float icoW = 16.f;
    label(glyph, smallIcons.Get(), {box.left + padL, box.top, box.left + padL + icoW, box.bottom}, fg);
    label(text, caption.Get(), {box.left + padL + icoW + 2.f, box.top, box.right - 6.f, box.bottom}, fg);
    if (enabled) pushZone(box, hit.kind, hit.index);
}

void Renderer::toggleSwitch(D2D1_RECT_F box, bool on, HitResult hit, const PanelViewState& view) {
    const auto& c = view.colors;
    const bool hov = view.contentHover == hit;
    const float trackW = 40.f;
    const float trackH = 20.f;
    const float left = box.right - trackW;
    const float top = (box.top + box.bottom - trackH) * 0.5f;
    const D2D1_RECT_F track{left, top, left + trackW, top + trackH};
    const UINT32 trackBg = on ? (hov ? c.accentHover : c.accent) : (hov ? c.hover : c.surfaceAlt);
    const UINT32 trackBorder = on ? c.accent : (hov ? c.primary : c.secondary);
    brush->SetColor(D2D1::ColorF(trackBg));
    target->FillRoundedRectangle(D2D1::RoundedRect(track, 10.f, 10.f), brush.Get());
    brush->SetColor(D2D1::ColorF(trackBorder));
    target->DrawRoundedRectangle(D2D1::RoundedRect(track, 10.f, 10.f), brush.Get(), 1.2f);
    const float cx = on ? (track.right - 10.f) : (track.left + 10.f);
    const float cy = (track.top + track.bottom) * 0.5f;
    brush->SetColor(D2D1::ColorF(on ? c.onAccent : c.primary));
    target->FillEllipse(D2D1::Ellipse({cx, cy}, 6.5f, 6.5f), brush.Get());
    pushZone(track, hit.kind, hit.index);
}

void Renderer::dropdownBox(D2D1_RECT_F box, const wchar_t* text, HitResult hit, bool isOpen,
                           const PanelViewState& view, UINT32 swatchColor, bool showSwatch) {
    const auto& c = view.colors;
    const bool hov = view.contentHover == hit;
    brush->SetColor(D2D1::ColorF(isOpen ? c.selected : (hov ? c.hover : c.surfaceAlt)));
    target->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get());
    brush->SetColor(D2D1::ColorF(isOpen ? c.accent : (hov ? c.secondary : c.border)));
    target->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get(), isOpen ? 1.4f : 1.f);
    float textLeft = box.left + 8.f;
    if (showSwatch) {
        brush->SetColor(D2D1::ColorF(swatchColor));
        target->FillEllipse(D2D1::Ellipse({box.left + 13.f, (box.top + box.bottom) * 0.5f}, 4.5f, 4.5f), brush.Get());
        textLeft = box.left + 23.f;
    }
    label(text, smallTrim.Get(), {textLeft, box.top, box.right - 22.f, box.bottom}, c.primary);
    label(isOpen ? L"\uE70E" : L"\uE70D", smallIcons.Get(), {box.right - 22.f, box.top, box.right - 4.f, box.bottom},
          isOpen ? c.accent : c.secondary);
    pushZone(box, hit.kind, hit.index);
}

void Renderer::paintScrollbar(float w, float top, float bottom, float scroll, float maximumScroll, const ThemeColors& c) {
    if (maximumScroll <= 0.5f) return;
    const float trackH = bottom - top;
    if (trackH < 24.f) return;
    const float ratio = trackH / (trackH + maximumScroll);
    const float thumbH = std::clamp(trackH * ratio, 22.f, trackH);
    const float progress = std::clamp(scroll / maximumScroll, 0.f, 1.f);
    const float thumbTop = top + (trackH - thumbH) * progress;
    const D2D1_RECT_F thumb{w - 6.f, thumbTop, w - 2.5f, thumbTop + thumbH};
    brush->SetColor(D2D1::ColorF(c.secondary, 0.45f));
    target->FillRoundedRectangle(D2D1::RoundedRect(thumb, 2.f, 2.f), brush.Get());
}

void Renderer::paintTextExportBar(float w, float y, const PanelViewState& view) {
    const auto& c = view.colors;
    const D2D1_RECT_F bar{10, y, w - 10, y + 32.f};
    brush->SetColor(D2D1::ColorF(c.surface));
    target->FillRoundedRectangle(D2D1::RoundedRect(bar, 6, 6), brush.Get());
    brush->SetColor(D2D1::ColorF(c.accent));
    target->DrawRoundedRectangle(D2D1::RoundedRect(bar, 6, 6), brush.Get(), 1.2f);
    label(L"File", smallTrim.Get(), {18, y, 44, y + 32.f}, c.secondary);
    textExportRect = {44, y + 4.f, w - 68.f, y + 28.f};
    iconButton({w - 64.f, y + 4.f, w - 40.f, y + 28.f}, L"\uE73E", {HitKind::TextExportConfirm, -1}, view, true);
    iconButton({w - 36.f, y + 4.f, w - 14.f, y + 28.f}, L"\uE711", {HitKind::TextExportCancel, -1}, view);
}

void Renderer::checkbox(D2D1_RECT_F box, bool checked, bool hovered, HitKind kind, int index,
                        const ThemeColors& c, int orderNumber) {
    brush->SetColor(D2D1::ColorF(checked ? c.accent : (c.dark ? 0xCC0B0B0Cu : 0xEEFFFFFFu)));
    target->FillRoundedRectangle(D2D1::RoundedRect(box, 4, 4), brush.Get());
    brush->SetColor(D2D1::ColorF(checked ? c.accent : (hovered ? c.primary : c.secondary)));
    target->DrawRoundedRectangle(D2D1::RoundedRect(box, 4, 4), brush.Get(), 1.25f);
    if (checked) {
        if (orderNumber > 0) {
            wchar_t numBuf[16]{};
            swprintf_s(numBuf, L"%d", orderNumber);
            label(numBuf, badgeFont.Get(), box, c.onAccent);
        } else {
            label(L"\uE73E", smallIcons.Get(), box, c.onAccent);
        }
    }
    pushZone(box, kind, index);
}

Renderer::Ptr<ID2D1Bitmap> Renderer::bitmapFromWicSource(IWICBitmapSource* source) {
    if (!target || !wic || !source) return nullptr;
    Ptr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter))) return nullptr;
    if (FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return nullptr;
    Ptr<ID2D1Bitmap> bmp;
    if (FAILED(target->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bmp))) return nullptr;
    return bmp;
}

Renderer::Ptr<ID2D1Bitmap> Renderer::bitmapFromBgra(const std::vector<uint8_t>& pixels, UINT w, UINT h) {
    if (!target || pixels.empty() || w == 0 || h == 0) return nullptr;
    Ptr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(target->CreateBitmap(D2D1::SizeU(w, h), pixels.data(), w * 4, props, &bmp)))
        return nullptr;
    return bmp;
}

Renderer::Ptr<ID2D1Bitmap> Renderer::bitmapFromHBitmap(HBITMAP hbm) {
    std::vector<uint8_t> pixels;
    UINT w{}, h{};
    if (!extractHBitmapToBgra(hbm, pixels, w, h)) return nullptr;
    return bitmapFromBgra(pixels, w, h);
}

Renderer::Ptr<ID2D1Bitmap> Renderer::bitmapFromHIcon(HICON icon) {
    if (!wic || !icon) return nullptr;
    Ptr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHICON(icon, &wicBmp))) return nullptr;
    return bitmapFromWicSource(wicBmp.Get());
}

const Renderer::PreviewCacheItem* Renderer::getShelfPreview(const ShelfEntry& entry, HWND notifyHwnd) {
    const std::wstring key = entry.path.wstring();
    auto it = shelfPreviews.find(key);
    if (it != shelfPreviews.end()) return &it->second;

    PreviewCacheItem item;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    const bool exists = GetFileAttributesExW(key.c_str(), GetFileExInfoStandard, &fad) != FALSE;
    const bool isDir = exists && (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const uint64_t fileBytes = exists && !isDir
        ? (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow
        : 0;

    const std::wstring ext = lowerExt(entry.path);
    std::wstring extLabel = ext;
    if (!extLabel.empty() && extLabel[0] == L'.') extLabel.erase(0, 1);
    for (auto& ch : extLabel) ch = static_cast<wchar_t>(std::towupper(ch));

    item.isVisualPreview = exists && !isDir && isImageExtension(ext);
    item.loading = exists;
    item.missing = !exists;
    if (isDir) {
        item.subtitle = L"Folder";
    } else if (exists) {
        item.subtitle = extLabel.empty() ? formatBytes(fileBytes)
                                         : (extLabel + L"  \u2022  " + formatBytes(fileBytes));
    } else {
        item.subtitle = L"Missing";
    }

    auto [inserted, _] = shelfPreviews.emplace(key, std::move(item));

    if (previewHub && notifyHwnd) {
        struct PreviewJob {
            std::shared_ptr<AsyncPreviewHub> hub;
            std::wstring key;
            std::wstring ext;
            bool exists{};
            bool isDir{};
            uint64_t fileBytes{};
        };
        {
            std::lock_guard<std::mutex> lock(previewHub->mtx);
            previewHub->notifyHwnd = notifyHwnd;
        }
        auto* job = new PreviewJob{previewHub, key, ext, exists, isDir, fileBytes};
        const BOOL submitted = TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE, PVOID ctx) {
                std::unique_ptr<PreviewJob> j(static_cast<PreviewJob*>(ctx));
                const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                DecodedPreview out;
                out.key = j->key;
                out.isVisualPreview = j->exists && !j->isDir && isImageExtension(j->ext);

                Microsoft::WRL::ComPtr<IWICImagingFactory> localWic;
                CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&localWic));

                if (j->exists && !j->isDir && localWic && isImageExtension(j->ext)) {
                    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
                    if (SUCCEEDED(localWic->CreateDecoderFromFilename(j->key.c_str(), nullptr, GENERIC_READ,
                            WICDecodeMetadataCacheOnLoad, &decoder))) {
                        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
                        if (SUCCEEDED(decoder->GetFrame(0, &frame))) {
                            UINT origW{}, origH{};
                            frame->GetSize(&origW, &origH);
                            if (origW > 0 && origH > 0) {
                                const float maxW = 520.f, maxH = 240.f;
                                const float scale = std::min({1.f, maxW / static_cast<float>(origW), maxH / static_cast<float>(origH)});
                                const UINT dstW = std::max(1u, static_cast<UINT>(origW * scale));
                                const UINT dstH = std::max(1u, static_cast<UINT>(origH * scale));
                                bool decoded = false;
                                if (scale < 1.f) {
                                    Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
                                    if (SUCCEEDED(localWic->CreateBitmapScaler(&scaler)) &&
                                        SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
                                        decoded = decodeWicToBgra(localWic.Get(), scaler.Get(), out.bgra, out.width, out.height);
                                    }
                                } else {
                                    decoded = decodeWicToBgra(localWic.Get(), frame.Get(), out.bgra, out.width, out.height);
                                }
                                if (decoded) {
                                    out.isVisualPreview = true;
                                    wchar_t dimBuf[96]{};
                                    swprintf_s(dimBuf, L"%u \u00D7 %u  \u2022  %s", origW, origH, formatBytes(j->fileBytes).c_str());
                                    out.subtitle = dimBuf;
                                }
                            }
                        }
                    }
                }

                if (out.bgra.empty() && j->exists) {
                    Microsoft::WRL::ComPtr<IShellItemImageFactory> factoryItem;
                    if (SUCCEEDED(SHCreateItemFromParsingName(j->key.c_str(), nullptr, IID_PPV_ARGS(&factoryItem)))) {
                        HBITMAP hbm{};
                        if (!j->isDir && SUCCEEDED(factoryItem->GetImage(SIZE{280, 160}, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &hbm)) && hbm) {
                            if (extractHBitmapToBgra(hbm, out.bgra, out.width, out.height)) out.isVisualPreview = true;
                            DeleteObject(hbm);
                        }
                        if (out.bgra.empty() && SUCCEEDED(factoryItem->GetImage(SIZE{96, 96}, SIIGBF_ICONONLY | SIIGBF_RESIZETOFIT, &hbm)) && hbm) {
                            extractHBitmapToBgra(hbm, out.bgra, out.width, out.height);
                            out.isVisualPreview = false;
                            DeleteObject(hbm);
                        }
                    }
                }

                if (out.bgra.empty() && localWic) {
                    SHFILEINFOW sfi{};
                    const DWORD attrs = j->isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                    if (SHGetFileInfoW(j->key.c_str(), attrs, &sfi, sizeof(sfi),
                            SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES) && sfi.hIcon) {
                        Microsoft::WRL::ComPtr<IWICBitmap> wicBmp;
                        if (SUCCEEDED(localWic->CreateBitmapFromHICON(sfi.hIcon, &wicBmp))) {
                            decodeWicToBgra(localWic.Get(), wicBmp.Get(), out.bgra, out.width, out.height);
                            out.isVisualPreview = false;
                        }
                        DestroyIcon(sfi.hIcon);
                    }
                }

                if (SUCCEEDED(coHr)) CoUninitialize();

                HWND targetHwnd = nullptr;
                {
                    std::lock_guard<std::mutex> lock(j->hub->mtx);
                    if (j->hub->alive) {
                        j->hub->ready.push_back(std::move(out));
                        targetHwnd = j->hub->notifyHwnd;
                    }
                }
                if (targetHwnd) PostMessageW(targetHwnd, PanelPreviewReady, 0, 0);
            },
            job, nullptr);
        if (!submitted) {
            delete job;
            inserted->second.loading = false;
        }
    }
    return &inserted->second;
}

ID2D1Bitmap* Renderer::getAppIcon(const WindowTarget& winTarget) {
    const std::wstring key = !winTarget.exePath.empty() ? winTarget.exePath : winTarget.title;
    if (key.empty()) return nullptr;
    auto it = appIcons.find(key);
    if (it != appIcons.end()) return it->second.Get();

    Ptr<ID2D1Bitmap> bmp;
    if (!winTarget.exePath.empty()) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(winTarget.exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            bmp = bitmapFromHIcon(sfi.hIcon);
            DestroyIcon(sfi.hIcon);
        }
    }
    if (!bmp && winTarget.lastHwnd && IsWindow(winTarget.lastHwnd)) {
        ULONG_PTR iconVal{};
        if (!SendMessageTimeoutW(winTarget.lastHwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 30, &iconVal) || !iconVal)
            iconVal = GetClassLongPtrW(winTarget.lastHwnd, GCLP_HICON);
        if (iconVal) bmp = bitmapFromHIcon(reinterpret_cast<HICON>(iconVal));
    }
    auto [inserted, _] = appIcons.emplace(key, std::move(bmp));
    return inserted->second.Get();
}

int Renderer::hit(float x, float y, float width) {
    if (y < 0 || y >= 40) return -1;
    if (x >= 8 && x < 152) return static_cast<int>((x - 8) / 36);
    if (x >= width - 152 && x < width - 116) return 7;
    if (x >= width - 116 && x < width - 80) return 6;
    if (x >= width - 80 && x < width - 44) return 4;
    if (x >= width - 44 && x < width - 8) return 5;
    return -1;
}

HitResult Renderer::hitTest(float x, float y, float width) const {
    const int header = hit(x, y, width);
    if (header >= 0 && header < 4) return {HitKind::Tab, header};
    if (header == 4) return {HitKind::Pin, -1};
    if (header == 5) return {HitKind::Close, -1};
    if (header == 6) return {HitKind::DockSettings, -1};
    if (header == 7) return {HitKind::KeepAwake, -1};
    for (auto it = zones.rbegin(); it != zones.rend(); ++it) {
        const auto& r = it->rect;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return it->hit;
    }
    return {};
}

bool Renderer::isOverZip(float x, float y) const {
    return zipDropRect.right > zipDropRect.left &&
           x >= zipDropRect.left && x <= zipDropRect.right &&
           y >= zipDropRect.top && y <= zipDropRect.bottom;
}

void Renderer::paintDropdownPopup(float, float bodyTop, float bodyBottom, const PanelViewState& view) {
    if (view.openDropdown == SettingsDropdown::None) return;
    if (settingsAnchorRect.right <= settingsAnchorRect.left) return;
    const auto& c = view.colors;

    struct DropdownItem {
        std::wstring text;
        HitResult hit{};
        bool active{};
        bool showSwatch{};
        UINT32 swatch{};
    };
    std::vector<DropdownItem> items;

    switch (view.openDropdown) {
    case SettingsDropdown::HotkeyPreset: {
        static constexpr const wchar_t* presets[]{L"Win+Shift+E", L"Alt+Space", L"Ctrl+Alt+E"};
        for (int i = 0; i < 3; ++i) {
            items.push_back({presets[i], {HitKind::SettingsHotkeyPreset, i},
                             _wcsicmp(view.hotkeyLabel.c_str(), presets[i]) == 0, false, 0});
        }
        break;
    }
    case SettingsDropdown::AwakeMode:
        items.push_back({L"Display Power", {HitKind::SettingsAwakePower, -1},
                         view.awakeMode == AwakeMode::Power, false, 0});
        items.push_back({L"+ Anti-Idle", {HitKind::SettingsAwakeAntiIdle, -1},
                         view.awakeMode == AwakeMode::AntiIdle, false, 0});
        break;
    case SettingsDropdown::Edge:
        items.push_back({L"Left Edge", {HitKind::DockLeftEdge, -1}, view.dockLeft, false, 0});
        items.push_back({L"Right Edge", {HitKind::DockRightEdge, -1}, !view.dockLeft, false, 0});
        break;
    case SettingsDropdown::Monitor: {
        const bool isFollow = _wcsicmp(view.monitorPref.c_str(), L"FollowPointer") == 0;
        const bool isPrimary = view.monitorPref.empty() || _wcsicmp(view.monitorPref.c_str(), L"Primary") == 0;
        items.push_back({L"Primary Monitor", {HitKind::DockMonitorPrimary, -1}, isPrimary, false, 0});
        items.push_back({L"Follow Focus / Pointer", {HitKind::DockMonitorFollow, -1}, isFollow, false, 0});
        for (size_t i = 0; i < view.monitors.size(); ++i) {
            const bool active = !isFollow && !isPrimary &&
                _wcsicmp(view.monitorPref.c_str(), view.monitors[i].deviceName.c_str()) == 0;
            items.push_back({view.monitors[i].label, {HitKind::DockMonitorSpecific, static_cast<int>(i)},
                             active, false, 0});
        }
        break;
    }
    case SettingsDropdown::Width: {
        static constexpr int widths[]{300, 340, 420};
        static constexpr const wchar_t* names[]{L"Compact (300 px)", L"Standard (340 px)", L"Wide (420 px)"};
        for (int i = 0; i < 3; ++i) {
            items.push_back({names[i], {HitKind::SettingsWidthPreset, widths[i]},
                             std::abs(view.panelWidthDip - widths[i]) <= 6, false, 0});
        }
        break;
    }
    case SettingsDropdown::Theme:
        items.push_back({L"System", {HitKind::SettingsThemeSystem, -1}, view.themeMode == ThemeMode::System, false, 0});
        items.push_back({L"Dark", {HitKind::SettingsThemeDark, -1}, view.themeMode == ThemeMode::Dark, false, 0});
        items.push_back({L"Light", {HitKind::SettingsThemeLight, -1}, view.themeMode == ThemeMode::Light, false, 0});
        break;
    case SettingsDropdown::Palette: {
        static constexpr ColorPalette palettes[]{
            ColorPalette::System, ColorPalette::Obsidian, ColorPalette::Ocean,
            ColorPalette::Emerald, ColorPalette::Violet, ColorPalette::Amber, ColorPalette::Rose
        };
        for (int i = 0; i < 7; ++i) {
            items.push_back({paletteDisplayName(palettes[i]), {HitKind::SettingsPalette, i},
                             view.palette == palettes[i], true, paletteSwatchColor(palettes[i])});
        }
        break;
    }
    case SettingsDropdown::None:
        return;
    }
    if (items.empty()) return;

    const float itemH = 28.f;
    const float padV = 4.f;
    const float menuH = padV * 2.f + static_cast<float>(items.size()) * itemH;
    const float menuLeft = std::max(10.f, settingsAnchorRect.left);
    const float menuRight = settingsAnchorRect.right;
    float menuTop = settingsAnchorRect.bottom + 3.f;
    if (menuTop + menuH > bodyBottom && settingsAnchorRect.top - 3.f - menuH >= bodyTop) {
        menuTop = settingsAnchorRect.top - 3.f - menuH;
    } else if (menuTop + menuH > bodyBottom) {
        menuTop = std::max(bodyTop, bodyBottom - menuH);
    }
    const D2D1_RECT_F menuRect{menuLeft, menuTop, menuRight, menuTop + menuH};

    brush->SetColor(D2D1::ColorF(c.background));
    target->FillRoundedRectangle(D2D1::RoundedRect({menuRect.left - 1, menuRect.top - 1, menuRect.right + 1, menuRect.bottom + 1}, 7, 7),
                                 brush.Get());
    brush->SetColor(D2D1::ColorF(c.surface));
    target->FillRoundedRectangle(D2D1::RoundedRect(menuRect, 6, 6), brush.Get());
    brush->SetColor(D2D1::ColorF(c.accent));
    target->DrawRoundedRectangle(D2D1::RoundedRect(menuRect, 6, 6), brush.Get(), 1.25f);

    float iy = menuTop + padV;
    for (const auto& item : items) {
        const D2D1_RECT_F row{menuLeft + 4.f, iy, menuRight - 4.f, iy + itemH};
        const bool hov = view.contentHover == item.hit;
        if (item.active || hov) {
            brush->SetColor(D2D1::ColorF(hov ? c.hover : c.selected));
            target->FillRoundedRectangle(D2D1::RoundedRect(row, 4, 4), brush.Get());
        }
        float txtL = row.left + 8.f;
        if (item.showSwatch) {
            brush->SetColor(D2D1::ColorF(item.swatch));
            target->FillEllipse(D2D1::Ellipse({row.left + 13.f, (row.top + row.bottom) * 0.5f}, 4.5f, 4.5f), brush.Get());
            txtL = row.left + 23.f;
        }
        label(item.text.c_str(), smallTrim.Get(), {txtL, row.top, row.right - 22.f, row.bottom},
              item.active ? c.primary : (hov ? c.primary : c.secondary));
        if (item.active) {
            label(L"\uE73E", smallIcons.Get(), {row.right - 20.f, row.top, row.right - 4.f, row.bottom}, c.accent);
        }
        pushZone(row, item.hit.kind, item.hit.index);
        iy += itemH;
    }
}

void Renderer::paintDockOverlay(float w, float h, const PanelViewState& view, float& scroll, float& maximumScroll) {
    const auto& c = view.colors;
    label(L"Settings", leftTrim.Get(), {14, 46, w - 76, 70}, c.primary);
    iconTextButton({w - 76, 46, w - 10, 70}, L"\uE73E", L"Done", {HitKind::DockClose, -1}, view, true);

    const float bodyTop = 76.f;
    const float bodyBottom = h - (headerHintText(view).empty() ? 8.f : 32.f);
    const float viewHeight = std::max(1.f, bodyBottom - bodyTop);

    // Exact deterministic card layout heights so scroll reaches the very bottom cleanly.
    const float headerH = 24.f;
    const float rowH = 36.f;
    const float cardPad = 6.f;
    const float gap = 10.f;
    const float behaviorH = headerH + 5.f * rowH + cardPad;
    const float positionH = headerH + 4.f * rowH + cardPad;
    const float appearanceH = headerH + 2.f * rowH + cardPad;
    const float totalHeight = behaviorH + gap + positionH + gap + appearanceH + 12.f;

    maximumScroll = std::max(0.f, totalHeight - viewHeight);
    scroll = std::clamp(scroll, 0.f, maximumScroll);

    target->PushAxisAlignedClip({1, bodyTop - 2, w - 1, bodyBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    float y = bodyTop - scroll;

    auto drawCard = [&](const wchar_t* heading, float height) -> float {
        const D2D1_RECT_F card{10, y, w - 10, y + height};
        brush->SetColor(D2D1::ColorF(c.surface));
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 7, 7), brush.Get());
        brush->SetColor(D2D1::ColorF(c.border));
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 7, 7), brush.Get(), 1.f);
        label(heading, badgeFont.Get(), {18, y + 4, w - 18, y + headerH}, c.accent);
        const float rowStart = y + headerH;
        y += height + gap;
        return rowStart;
    };

    const float ctrlLeft = std::max(126.f, w * 0.44f);
    const float ctrlRight = w - 18.f;

    // 1. Behavior & Input
    {
        float ry = drawCard(L"BEHAVIOR & INPUT", behaviorH);

        // Toggle Shortcut
        label(L"Toggle Shortcut", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        const std::wstring hkText = view.recordingHotkey ? L"Press keys..." : view.hotkeyLabel;
        button({ctrlLeft, ry + 4.f, ctrlRight - 28.f, ry + rowH - 4.f}, hkText.c_str(),
               {HitKind::SettingsHotkeyRecord, -1}, view, view.recordingHotkey);
        const D2D1_RECT_F presetBtn{ctrlRight - 24.f, ry + 4.f, ctrlRight, ry + rowH - 4.f};
        iconButton(presetBtn, L"\uE70D", {HitKind::SettingsDropdownHotkeyPreset, -1}, view,
                   view.openDropdown == SettingsDropdown::HotkeyPreset);
        if (view.openDropdown == SettingsDropdown::HotkeyPreset) {
            settingsAnchorRect = {ctrlLeft, presetBtn.top, ctrlRight, presetBtn.bottom};
        }
        ry += rowH;

        // System Copy Capture
        label(L"Capture System Copy", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        toggleSwitch({ctrlLeft, ry, ctrlRight, ry + rowH}, view.captureClipboard,
                     {HitKind::SettingsCaptureClipboard, -1}, view);
        ry += rowH;

        // Drag Auto-Remove timer + toggle
        label(L"Drag Auto-Remove", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        const D2D1_RECT_F secBox{ctrlLeft, ry + 5.f, ctrlRight - 46.f, ry + rowH - 5.f};
        if (view.editingAutoRemoveSec) {
            autoRemoveSecRect = secBox;
            brush->SetColor(D2D1::ColorF(c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(secBox, 5, 5), brush.Get());
            brush->SetColor(D2D1::ColorF(c.accent));
            target->DrawRoundedRectangle(D2D1::RoundedRect(secBox, 5, 5), brush.Get(), 1.2f);
        } else {
            wchar_t secBuf[24]{};
            swprintf_s(secBuf, L"%d s", view.dragAutoRemoveSec);
            button(secBox, secBuf, {HitKind::SettingsDragAutoRemoveSec, -1}, view, false, true);
        }
        toggleSwitch({ctrlRight - 40.f, ry, ctrlRight, ry + rowH}, view.dragAutoRemove,
                     {HitKind::SettingsDragAutoRemoveToggle, -1}, view);
        ry += rowH;

        // Keep Screen Awake
        label(L"Keep Screen Awake", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        toggleSwitch({ctrlLeft, ry, ctrlRight, ry + rowH}, view.keepAwake,
                     {HitKind::SettingsKeepAwakeToggle, -1}, view);
        ry += rowH;

        // Awake Mode dropdown
        label(L"Awake Method", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        const D2D1_RECT_F awakeDrop{ctrlLeft, ry + 4.f, ctrlRight, ry + rowH - 4.f};
        const wchar_t* awakeTxt = (view.awakeMode == AwakeMode::AntiIdle) ? L"+ Anti-Idle" : L"Display Power";
        const bool awakeOpen = view.openDropdown == SettingsDropdown::AwakeMode;
        dropdownBox(awakeDrop, awakeTxt, {HitKind::SettingsDropdownAwakeMode, -1}, awakeOpen, view);
        if (awakeOpen) settingsAnchorRect = awakeDrop;
    }

    // 2. Position & Display
    {
        float ry = drawCard(L"POSITION & DISPLAY", positionH);

        // Screen Edge dropdown
        label(L"Dock Edge", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        const D2D1_RECT_F edgeDrop{ctrlLeft, ry + 4.f, ctrlRight, ry + rowH - 4.f};
        const bool edgeOpen = view.openDropdown == SettingsDropdown::Edge;
        dropdownBox(edgeDrop, view.dockLeft ? L"Left Edge" : L"Right Edge",
                    {HitKind::SettingsDropdownEdge, -1}, edgeOpen, view);
        if (edgeOpen) settingsAnchorRect = edgeDrop;
        ry += rowH;

        // Monitor dropdown
        label(L"Target Monitor", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        std::wstring monTxt = L"Primary Monitor";
        if (_wcsicmp(view.monitorPref.c_str(), L"FollowPointer") == 0) {
            monTxt = L"Follow Focus / Pointer";
        } else if (!view.monitorPref.empty() && _wcsicmp(view.monitorPref.c_str(), L"Primary") != 0) {
            for (const auto& m : view.monitors) {
                if (_wcsicmp(view.monitorPref.c_str(), m.deviceName.c_str()) == 0) {
                    monTxt = m.label;
                    break;
                }
            }
        }
        const D2D1_RECT_F monDrop{ctrlLeft, ry + 4.f, ctrlRight, ry + rowH - 4.f};
        const bool monOpen = view.openDropdown == SettingsDropdown::Monitor;
        dropdownBox(monDrop, monTxt.c_str(), {HitKind::SettingsDropdownMonitor, -1}, monOpen, view);
        if (monOpen) settingsAnchorRect = monDrop;
        ry += rowH;

        // Panel Width dropdown
        label(L"Panel Width", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        wchar_t widthBuf[32]{};
        if (std::abs(view.panelWidthDip - 300) <= 6) swprintf_s(widthBuf, L"Compact (300 px)");
        else if (std::abs(view.panelWidthDip - 340) <= 6) swprintf_s(widthBuf, L"Standard (340 px)");
        else if (std::abs(view.panelWidthDip - 420) <= 6) swprintf_s(widthBuf, L"Wide (420 px)");
        else swprintf_s(widthBuf, L"Custom (%d px)", view.panelWidthDip);
        const D2D1_RECT_F widthDrop{ctrlLeft, ry + 4.f, ctrlRight, ry + rowH - 4.f};
        const bool widthOpen = view.openDropdown == SettingsDropdown::Width;
        dropdownBox(widthDrop, widthBuf, {HitKind::SettingsDropdownWidth, -1}, widthOpen, view);
        if (widthOpen) settingsAnchorRect = widthDrop;
        ry += rowH;

        // Hover edge to open toggle
        label(L"Hover Edge to Open", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        toggleSwitch({ctrlLeft, ry, ctrlRight, ry + rowH}, view.hoverToOpen,
                     {HitKind::SettingsHoverOpenToggle, -1}, view);
    }

    // 3. Appearance
    {
        float ry = drawCard(L"APPEARANCE", appearanceH);

        // Theme dropdown
        label(L"Theme", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        const wchar_t* themeTxt = L"Dark";
        if (view.themeMode == ThemeMode::System) themeTxt = L"System";
        else if (view.themeMode == ThemeMode::Light) themeTxt = L"Light";
        const D2D1_RECT_F themeDrop{ctrlLeft, ry + 4.f, ctrlRight, ry + rowH - 4.f};
        const bool themeOpen = view.openDropdown == SettingsDropdown::Theme;
        dropdownBox(themeDrop, themeTxt, {HitKind::SettingsDropdownTheme, -1}, themeOpen, view);
        if (themeOpen) settingsAnchorRect = themeDrop;
        ry += rowH;

        // Palette dropdown
        label(L"Color Palette", smallTrim.Get(), {18, ry, ctrlLeft - 6.f, ry + rowH}, c.primary);
        const D2D1_RECT_F palDrop{ctrlLeft, ry + 4.f, ctrlRight, ry + rowH - 4.f};
        const bool palOpen = view.openDropdown == SettingsDropdown::Palette;
        dropdownBox(palDrop, paletteDisplayName(view.palette), {HitKind::SettingsDropdownPalette, -1},
                    palOpen, view, paletteSwatchColor(view.palette), true);
        if (palOpen) settingsAnchorRect = palDrop;
    }

    target->PopAxisAlignedClip();
    paintScrollbar(w, bodyTop, bodyBottom, scroll, maximumScroll, c);

    // Render any open dropdown floating popup above scrolled cards cleanly.
    paintDropdownPopup(w, bodyTop, bodyBottom, view);
}

void Renderer::paintShelf(HWND hwnd, float w, float h, const DropStore& store, const PanelViewState& view,
                          float& scroll, float& maximumScroll) {
    const auto& c = view.colors;
    const size_t selCount = store.selectedShelfCount();

    const D2D1_RECT_F zipRect{10, h - 46, w - 10, h - 10};
    zipDropRect = zipRect;
    const bool zipHover = !view.zipBusy && (view.dragOverZip || (view.contentHover.kind == HitKind::ShelfZip));
    const bool zipPrimary = selCount > 0 || view.dragOverZip;
    UINT32 zipBg = zipPrimary ? (zipHover ? c.accentHover : c.accent) : (zipHover ? c.hover : c.surface);
    UINT32 zipBorder = (view.dragOverZip || zipPrimary) ? c.accent : c.border;
    if (view.dragOverZip) zipBg = c.selected;
    brush->SetColor(D2D1::ColorF(zipBg));
    target->FillRoundedRectangle(D2D1::RoundedRect(zipRect, 6, 6), brush.Get());
    brush->SetColor(D2D1::ColorF(zipBorder));
    target->DrawRoundedRectangle(D2D1::RoundedRect(zipRect, 6, 6), brush.Get(), view.dragOverZip ? 1.8f : 1.f);

    wchar_t zipLabel[96]{};
    if (view.zipBusy) {
        swprintf_s(zipLabel, L"Creating .zip archive...");
    } else if (view.dragOverZip) {
        swprintf_s(zipLabel, L"Drop files to create .zip");
    } else if (selCount > 0) {
        swprintf_s(zipLabel, L"Zip (%zu) to Shelf", selCount);
    } else {
        swprintf_s(zipLabel, L"Drop files to Zip");
    }
    const UINT32 zipFg = (zipPrimary && !view.dragOverZip) ? c.onAccent : c.primary;
    label(L"\uE7B8", icons.Get(), {zipRect.left + 14, zipRect.top, zipRect.left + 40, zipRect.bottom}, zipFg);
    label(zipLabel, caption.Get(), {zipRect.left + 28, zipRect.top, zipRect.right - 10, zipRect.bottom}, zipFg);
    if (!view.zipBusy) pushZone(zipRect, HitKind::ShelfZip, -1);

    if (store.shelf.empty()) {
        label(L"Shelf", title.Get(), {8, (h - 46) / 2 - 36, w - 8, (h - 46) / 2 - 2}, c.primary);
        label(L"Drop files, folders, or images here\nDrag items out to any app", caption.Get(),
              {16, (h - 46) / 2 + 2, w - 16, (h - 46) / 2 + 46}, c.secondary);
        return;
    }

    bool hasAutoShelf = false;
    for (const auto& entry : store.shelf) {
        if (entry.origin == ItemOrigin::SystemCopy) { hasAutoShelf = true; break; }
    }

    wchar_t countBuf[96]{};
    if (selCount > 0) {
        iconButton({10, 46, 36, 70}, L"\uE711", {HitKind::ShelfCancelSelection, -1}, view);
        swprintf_s(countBuf, L"%zu/%zu sel", selCount, store.shelf.size());
        label(countBuf, smallTrim.Get(), {42, 46, w - 140, 70}, c.primary);
        iconButton({w - 137, 46, w - 109, 70}, L"\uE8C8", {HitKind::ShelfCopySelected, -1}, view, true);
    } else {
        swprintf_s(countBuf, L"%zu %s", store.shelf.size(),
                   store.shelf.size() == 1 ? L"item" : L"items");
        const bool showFilter = hasAutoShelf || view.shelfFilter != OriginFilter::All;
        label(countBuf, smallTrim.Get(), {12, 46, showFilter ? (w - 172) : (w - 108), 70}, c.secondary);
        if (showFilter) {
            button({w - 168, 46, w - 110, 70}, filterChipLabel(view.shelfFilter),
                   {HitKind::ShelfCycleFilter, -1}, view, view.shelfFilter != OriginFilter::All);
        }
    }
    const bool allSelPinned = store.allSelectedShelfPinned();
    iconButton({w - 104, 46, w - 76, 70}, allSelPinned ? L"\uE77A" : L"\uE718",
               {HitKind::ShelfPinSelected, -1}, view, allSelPinned, selCount > 0);
    iconButton({w - 71, 46, w - 43, 70}, L"\uE762", {HitKind::ShelfInvert, -1}, view);
    iconButton({w - 38, 46, w - 10, 70}, L"\uE74D", {HitKind::ShelfClear, -1}, view);

    struct LayoutCard {
        size_t storeIndex;
        float y;
        float height;
        const PreviewCacheItem* preview;
    };
    std::vector<LayoutCard> cards;
    cards.reserve(store.shelf.size());
    float totalH = 0.f;
    for (size_t i = 0; i < store.shelf.size(); ++i) {
        const auto& entry = store.shelf[i];
        if (!DropStore::matchesOriginFilter(entry.origin, view.shelfFilter)) continue;
        const auto* preview = getShelfPreview(entry, hwnd);
        const float cardH = (preview && preview->isVisualPreview && (preview->bitmap || preview->loading)) ? 152.f : 64.f;
        cards.push_back({i, totalH, cardH, preview});
        totalH += cardH + 8.f;
    }
    if (totalH > 8.f) totalH -= 8.f;

    const float listTop = 76.f;
    const float listBottom = h - (headerHintText(view).empty() ? 54.f : 80.f);
    const float viewHeight = std::max(1.f, listBottom - listTop);
    maximumScroll = std::max(0.f, totalH - viewHeight);
    scroll = std::clamp(scroll, 0.f, maximumScroll);

    if (cards.empty()) {
        label(L"No matching items", caption.Get(), {16, listTop + 24, w - 16, listTop + 56}, c.secondary);
        return;
    }

    target->PushAxisAlignedClip({1, listTop - 2, w - 1, listBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    const ULONGLONG nowTick = GetTickCount64();
    for (const auto& card : cards) {
        const float y = listTop + card.y - scroll;
        const float cardH = card.height;
        if (y + cardH < listTop) continue;
        if (y > listBottom) break;

        const size_t i = card.storeIndex;
        const int idx = static_cast<int>(i);
        const auto& entry = store.shelf[i];
        const bool isFocused = (view.focusedIndex == idx);
        const bool cardHovered = (view.contentHover.kind == HitKind::ShelfCard ||
                                  view.contentHover.kind == HitKind::ShelfToggleSelect ||
                                  view.contentHover.kind == HitKind::ShelfPinItem ||
                                  view.contentHover.kind == HitKind::ShelfRename ||
                                  view.contentHover.kind == HitKind::ShelfRemove) &&
                                 view.contentHover.index == idx;
        const D2D1_RECT_F cardRect{10, y, w - 10, y + cardH};

        brush->SetColor(D2D1::ColorF(entry.selected ? c.selected : (cardHovered ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF((entry.selected || isFocused) ? c.accent : (entry.pinned ? c.pinnedBorder : (cardHovered ? c.secondary : c.border))));
        target->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get(), (entry.selected || entry.pinned || isFocused) ? 1.5f : 1.f);
        // Origin indicator rail (left edge)
        const UINT32 originColor = originRailColor(entry.origin, c);
        brush->SetColor(D2D1::ColorF(originColor, 0.95f));
        target->FillRoundedRectangle(D2D1::RoundedRect({cardRect.left + 2.f, cardRect.top + 8.f, cardRect.left + 5.f, cardRect.bottom - 8.f}, 1.5f, 1.5f),
                                     brush.Get());
        pushZone(cardRect, HitKind::ShelfCard, idx);

        const std::wstring name = entry.effectiveName();
        const auto* preview = card.preview;
        const bool isMissing = preview && preview->missing;
        std::wstring detail = preview ? preview->subtitle : L"";
        if (entry.isRenamed()) {
            const std::wstring orig = entry.path.filename().wstring();
            detail = L"Dest: " + name + (orig.empty() ? L"" : (L" (from " + orig + L")"));
        }
        const std::wstring remStr = (!entry.pinned && entry.expireAtTick > 0)
            ? formatRemainingSecs(entry.expireAtTick, nowTick)
            : std::wstring{};
        if (!remStr.empty()) {
            detail = detail.empty() ? remStr : (detail + L"  \u2022  " + remStr);
        }

        const wchar_t* tagText = originPrefix(entry.origin);
        const float tagW = (entry.origin == ItemOrigin::Generated) ? 46.f : 32.f;

        if (preview && preview->isVisualPreview && (preview->bitmap || preview->loading)) {
            const D2D1_RECT_F thumbBox{18, y + 6, w - 16, y + 104};
            brush->SetColor(D2D1::ColorF(c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(thumbBox, 5, 5), brush.Get());
            if (preview->bitmap) {
                const D2D1_RECT_F fit = fitAspect({thumbBox.left + 4, thumbBox.top + 4, thumbBox.right - 4, thumbBox.bottom - 4},
                                                  preview->bitmap->GetSize());
                target->DrawBitmap(preview->bitmap.Get(), fit, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                label(L"\uEB9F", icons.Get(), thumbBox, c.secondary);
            }

            const D2D1_RECT_F chkRect{24, y + 12, 42, y + 30};
            const bool chkHov = view.contentHover.kind == HitKind::ShelfToggleSelect && view.contentHover.index == idx;
            checkbox(chkRect, entry.selected, chkHov, HitKind::ShelfToggleSelect, idx, c);

            const D2D1_RECT_F nameRect{18, y + 108, w - 16, y + 128};
            if (view.renamingShelfIndex == idx) activeRenameRect = nameRect;
            else label(name.c_str(), leftTrim.Get(), nameRect, entry.isRenamed() ? c.renamedTint : c.primary);
            label(tagText, badgeFont.Get(), {18, y + 127, 18 + tagW, y + 146}, originColor);
            const std::wstring sepDetail = detail.empty() ? L"" : (L"\u2022  " + detail);
            label(sepDetail.c_str(), smallTrim.Get(), {20 + tagW, y + 127, w - 16, y + 146},
                  isMissing ? 0xEF4444u : (remStr.empty() ? c.secondary : c.createdTint));
        } else {
            const D2D1_RECT_F chkRect{18, y + 23, 36, y + 41};
            const bool chkHov = view.contentHover.kind == HitKind::ShelfToggleSelect && view.contentHover.index == idx;
            checkbox(chkRect, entry.selected, chkHov, HitKind::ShelfToggleSelect, idx, c);

            const D2D1_RECT_F iconBox{42, y + 12, 82, y + 52};
            brush->SetColor(D2D1::ColorF(c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(iconBox, 5, 5), brush.Get());
            if (preview && preview->bitmap) {
                const D2D1_RECT_F fit = fitAspect({iconBox.left + 4, iconBox.top + 4, iconBox.right - 4, iconBox.bottom - 4},
                                                  preview->bitmap->GetSize());
                target->DrawBitmap(preview->bitmap.Get(), fit, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                label(isMissing ? L"\uE7BA" : L"\uE8A5", icons.Get(), iconBox, isMissing ? 0xEF4444u : c.secondary);
            }

            float nameRight = w - 16.f;
            if (cardHovered) nameRight = entry.pinned ? (w - 64.f) : (w - 88.f);
            else if (entry.pinned && entry.isRenamed()) nameRight = w - 64.f;
            else if (entry.pinned || entry.isRenamed()) nameRight = w - 42.f;

            const D2D1_RECT_F nameRect{90, y + 11, nameRight, y + 31};
            if (view.renamingShelfIndex == idx) activeRenameRect = {90, y + 10, w - 16, y + 32};
            else label(name.c_str(), leftTrim.Get(), nameRect, entry.isRenamed() ? c.renamedTint : c.primary);
            label(tagText, badgeFont.Get(), {90, y + 32, 90 + tagW, y + 52}, originColor);
            const std::wstring sepDetail = detail.empty() ? L"" : (L"\u2022  " + detail);
            label(sepDetail.c_str(), smallTrim.Get(), {92 + tagW, y + 32, w - 16, y + 52},
                  isMissing ? 0xEF4444u : (remStr.empty() ? c.secondary : c.createdTint));
        }

        const D2D1_RECT_F pinRect = entry.pinned
            ? D2D1_RECT_F{w - 36, y + 10, w - 16, y + 30}
            : D2D1_RECT_F{w - 84, y + 10, w - 64, y + 30};
        const D2D1_RECT_F renRect{w - 60, y + 10, w - 40, y + 30};
        const D2D1_RECT_F remRect{w - 36, y + 10, w - 16, y + 30};

        const bool pinHover = view.contentHover.kind == HitKind::ShelfPinItem && view.contentHover.index == idx;
        const bool renHover = view.contentHover.kind == HitKind::ShelfRename && view.contentHover.index == idx;
        const bool remHover = view.contentHover.kind == HitKind::ShelfRemove && view.contentHover.index == idx;

        if (entry.pinned || cardHovered || pinHover) {
            brush->SetColor(D2D1::ColorF(entry.pinned ? c.accent : (pinHover ? c.hover : c.surfaceAlt)));
            target->FillRoundedRectangle(D2D1::RoundedRect(pinRect, 4, 4), brush.Get());
            label(L"\uE718", smallIcons.Get(), pinRect, entry.pinned ? c.onAccent : (pinHover ? c.primary : c.secondary));
        }
        pushZone(pinRect, HitKind::ShelfPinItem, idx);

        if (cardHovered || renHover || entry.isRenamed()) {
            brush->SetColor(D2D1::ColorF(renHover ? c.hover : c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(renRect, 4, 4), brush.Get());
            label(L"\uE70F", smallIcons.Get(), renRect, renHover ? c.primary : (entry.isRenamed() ? c.renamedTint : c.secondary));
        }
        pushZone(renRect, HitKind::ShelfRename, idx);

        if (!entry.pinned) {
            if (cardHovered || remHover) {
                brush->SetColor(D2D1::ColorF(remHover ? c.accent : c.surfaceAlt));
                target->FillRoundedRectangle(D2D1::RoundedRect(remRect, 4, 4), brush.Get());
                label(L"\uE894", smallIcons.Get(), remRect, remHover ? c.onAccent : c.secondary);
            }
            pushZone(remRect, HitKind::ShelfRemove, idx);
        }
    }
    target->PopAxisAlignedClip();
    paintScrollbar(w, listTop, listBottom, scroll, maximumScroll, c);
}

void Renderer::paintClipboard(float w, float h, const DropStore& store, const PanelViewState& view,
                              float& scroll, float& maximumScroll) {
    const auto& c = view.colors;

    // Full-Text Editable Viewer Mode
    if (view.viewingClipboardIndex >= 0 &&
        static_cast<size_t>(view.viewingClipboardIndex) < store.clipboard.size()) {
        const auto& entry = store.clipboard[static_cast<size_t>(view.viewingClipboardIndex)];
        iconButton({10, 46, 38, 70}, L"\uE72B", {HitKind::ClipboardViewBack, -1}, view);
        label(L"Edit Snippet", smallTrim.Get(), {44, 46, w - 144, 70}, c.secondary);
        iconButton({w - 140, 46, w - 112, 70}, L"\uE8C8", {HitKind::ClipboardViewCopy, -1}, view, true);
        iconButton({w - 107, 46, w - 79, 70}, L"\uE70B", {HitKind::ClipboardViewToNotes, -1}, view);
        iconButton({w - 74, 46, w - 46, 70}, L"\uE74E", {HitKind::ClipboardViewSaveToFile, -1}, view);
        iconButton({w - 41, 46, w - 10, 70}, entry.pinned ? L"\uE77A" : L"\uE718",
                   {HitKind::ClipboardViewPin, -1}, view, entry.pinned);

        float boxTop = 78.f;
        if (view.textExportSource == TextExportSource::ClipboardViewer) {
            paintTextExportBar(w, 76.f, view);
            boxTop = 114.f;
        }
        const float boxBottom = h - (headerHintText(view).empty() ? 10.f : 34.f);
        const D2D1_RECT_F box{10, boxTop, w - 10, std::max(boxTop + 30.f, boxBottom)};
        clipboardViewerRect = {box.left + 4, box.top + 4, box.right - 4, box.bottom - 4};

        brush->SetColor(D2D1::ColorF(c.surfaceAlt));
        target->FillRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF(c.border));
        target->DrawRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get(), 1.f);
        return;
    }

    if (store.clipboard.empty()) {
        label(L"Clipboard", title.Get(), {8, h / 2 - 40, w - 8, h / 2 - 6}, c.primary);
        label(L"Copy or drop text here\nClick entry to edit, check in order to combine", caption.Get(),
              {16, h / 2 - 2, w - 16, h / 2 + 42}, c.secondary);
        return;
    }

    const size_t selCount = store.selectedClipboardCount();
    const bool allSelPinned = store.allSelectedClipboardPinned();
    bool hasAutoClip = false;
    for (const auto& entry : store.clipboard) {
        if (entry.origin == ItemOrigin::SystemCopy) { hasAutoClip = true; break; }
    }
    wchar_t countBuf[64]{};
    if (selCount > 0) {
        iconButton({10, 46, 36, 70}, L"\uE711", {HitKind::ClipboardCancelSelection, -1}, view);
        swprintf_s(countBuf, L"%zu/%zu", selCount, store.clipboard.size());
        label(countBuf, smallTrim.Get(), {40, 46, w - 202, 70}, c.primary);
        iconButton({w - 200, 46, w - 172, 70}, L"\uE8C8", {HitKind::ClipboardCopySelected, -1}, view, true);
        iconButton({w - 168, 46, w - 140, 70}, L"\uE70B", {HitKind::ClipboardMoveToNotes, -1}, view);
        iconButton({w - 136, 46, w - 108, 70}, L"\uE74E", {HitKind::ClipboardSaveSelectedToFile, -1}, view);
        iconButton({w - 104, 46, w - 76, 70}, allSelPinned ? L"\uE77A" : L"\uE718",
                   {HitKind::ClipboardPinSelected, -1}, view, allSelPinned);
        iconButton({w - 72, 46, w - 44, 70}, L"\uE762", {HitKind::ClipboardInvert, -1}, view);
        iconButton({w - 40, 46, w - 10, 70}, L"\uE74D", {HitKind::ClipboardClear, -1}, view);
    } else {
        swprintf_s(countBuf, L"%zu %s", store.clipboard.size(),
                   store.clipboard.size() == 1 ? L"entry" : L"entries");
        const bool showFilter = hasAutoClip || view.clipboardFilter != OriginFilter::All;
        label(countBuf, smallTrim.Get(), {12, 46, showFilter ? (w - 172) : (w - 108), 70}, c.secondary);
        if (showFilter) {
            button({w - 168, 46, w - 110, 70}, filterChipLabel(view.clipboardFilter),
                   {HitKind::ClipboardCycleFilter, -1}, view, view.clipboardFilter != OriginFilter::All);
        }
        iconButton({w - 104, 46, w - 76, 70}, L"\uE718", {HitKind::ClipboardPinSelected, -1}, view, false, false);
        iconButton({w - 71, 46, w - 43, 70}, L"\uE762", {HitKind::ClipboardInvert, -1}, view);
        iconButton({w - 38, 46, w - 10, 70}, L"\uE74D", {HitKind::ClipboardClear, -1}, view);
    }

    float listTop = 76.f;
    if (view.textExportSource == TextExportSource::ClipboardSelected ||
        view.textExportSource == TextExportSource::ClipboardItem) {
        paintTextExportBar(w, 76.f, view);
        listTop = 114.f;
    }
    std::vector<size_t> visibleIndices;
    visibleIndices.reserve(store.clipboard.size());
    for (size_t i = 0; i < store.clipboard.size(); ++i) {
        if (DropStore::matchesOriginFilter(store.clipboard[i].origin, view.clipboardFilter)) {
            visibleIndices.push_back(i);
        }
    }

    const float listBottom = h - (headerHintText(view).empty() ? 8.f : 32.f);
    const float viewHeight = std::max(1.f, listBottom - listTop);
    const float stride = 54.f;
    maximumScroll = std::max(0.f, stride * static_cast<float>(visibleIndices.size()) - 6.f - viewHeight);
    scroll = std::clamp(scroll, 0.f, maximumScroll);

    if (visibleIndices.empty()) {
        label(L"No matching entries", caption.Get(), {16, listTop + 24, w - 16, listTop + 56}, c.secondary);
        return;
    }

    target->PushAxisAlignedClip({1, listTop - 2, w - 1, listBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    const ULONGLONG nowTick = GetTickCount64();
    for (size_t vi = 0; vi < visibleIndices.size(); ++vi) {
        const float y = listTop + stride * static_cast<float>(vi) - scroll;
        if (y + 48.f < listTop) continue;
        if (y > listBottom) break;
        const size_t i = visibleIndices[vi];
        const int idx = static_cast<int>(i);
        const auto& entry = store.clipboard[i];
        const bool isFocused = (view.focusedIndex == idx);
        const bool isUrl = isHttpUrl(entry.text);
        UINT32 hexColor{};
        const bool isHex = parseHexColorSnippet(entry.text, hexColor);
        const bool cardHovered = (view.contentHover.kind == HitKind::ClipboardItem ||
                                  view.contentHover.kind == HitKind::ClipboardToggleSelect ||
                                  view.contentHover.kind == HitKind::ClipboardCopyItem ||
                                  view.contentHover.kind == HitKind::ClipboardOpenUrl ||
                                  view.contentHover.kind == HitKind::ClipboardPinItem ||
                                  view.contentHover.kind == HitKind::ClipboardSaveItemToFile ||
                                  view.contentHover.kind == HitKind::ClipboardRemove) &&
                                 view.contentHover.index == idx;
        const D2D1_RECT_F cardRect{10, y, w - 10, y + 48.f};
        brush->SetColor(D2D1::ColorF(entry.selected ? c.selected : (cardHovered ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF((entry.selected || isFocused) ? c.accent : (entry.pinned ? c.pinnedBorder : (cardHovered ? c.secondary : c.border))));
        target->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get(), (entry.selected || entry.pinned || isFocused) ? 1.5f : 1.f);
        // Origin indicator rail (left edge)
        const UINT32 originColor = originRailColor(entry.origin, c);
        brush->SetColor(D2D1::ColorF(originColor, 0.95f));
        target->FillRoundedRectangle(D2D1::RoundedRect({cardRect.left + 2.f, cardRect.top + 8.f, cardRect.left + 5.f, cardRect.bottom - 8.f}, 1.5f, 1.5f),
                                     brush.Get());
        pushZone(cardRect, HitKind::ClipboardItem, idx);

        const D2D1_RECT_F chkRect{18, y + 15, 36, y + 33};
        const bool chkHov = view.contentHover.kind == HitKind::ClipboardToggleSelect && view.contentHover.index == idx;
        const int rank = entry.selected ? store.clipboardSelectionRank(i) : 0;
        checkbox(chkRect, entry.selected, chkHov, HitKind::ClipboardToggleSelect, idx, c, rank);

        // Compute dynamic right boundary so unhovered snippets extend ALL the way to the right edge.
        float btnRight = w - 14.f;
        const float btnGap = 24.f;
        D2D1_RECT_F remRect{}, saveRect{}, pinRect{}, copyRect{}, urlRect{};
        if (!entry.pinned) {
            remRect = {btnRight - 20.f, y + 14, btnRight, y + 34};
            btnRight -= btnGap;
        }
        if (entry.pinned) {
            pinRect = {btnRight - 20.f, y + 14, btnRight, y + 34};
            btnRight -= btnGap;
            saveRect = {btnRight - 20.f, y + 14, btnRight, y + 34};
            btnRight -= btnGap;
        } else {
            saveRect = {btnRight - 20.f, y + 14, btnRight, y + 34};
            btnRight -= btnGap;
            pinRect = {btnRight - 20.f, y + 14, btnRight, y + 34};
            btnRight -= btnGap;
        }
        copyRect = {btnRight - 20.f, y + 14, btnRight, y + 34};
        btnRight -= btnGap;
        if (isUrl) {
            urlRect = {btnRight - 20.f, y + 14, btnRight, y + 34};
            btnRight -= btnGap;
        }

        const float textRight = cardHovered ? (btnRight - 2.f) : (entry.pinned ? (w - 40.f) : (w - 16.f));

        const std::wstring preview = singleLineSnippet(entry.text);
        label(preview.c_str(), leftTrim.Get(), {44, y + 6, textRight, y + 28}, c.primary);

        const wchar_t* tagText = originPrefix(entry.origin);
        const float tagW = (entry.origin == ItemOrigin::Generated) ? 46.f : 32.f;
        float metaX = 44.f;
        if (isHex) {
            brush->SetColor(D2D1::ColorF(hexColor));
            target->FillEllipse(D2D1::Ellipse({metaX + 4.5f, y + 35.f}, 4.5f, 4.5f), brush.Get());
            brush->SetColor(D2D1::ColorF(c.border));
            target->DrawEllipse(D2D1::Ellipse({metaX + 4.5f, y + 35.f}, 4.5f, 4.5f), brush.Get(), 0.8f);
            metaX += 13.f;
        }
        label(tagText, badgeFont.Get(), {metaX, y + 26, std::min(textRight, metaX + tagW), y + 44}, originColor);
        const std::wstring remStr = (!entry.pinned && entry.expireAtTick > 0)
            ? formatRemainingSecs(entry.expireAtTick, nowTick)
            : std::wstring{};
        wchar_t meta[96]{};
        if (entry.pinned) {
            swprintf_s(meta, L"\u2022  Pinned  \u2022  %zu chars", entry.text.size());
        } else if (!remStr.empty()) {
            swprintf_s(meta, L"\u2022  %zu chars  \u2022  %s", entry.text.size(), remStr.c_str());
        } else {
            swprintf_s(meta, L"\u2022  %zu chars", entry.text.size());
        }
        if (metaX + tagW + 2.f < textRight) {
            label(meta, smallTrim.Get(), {metaX + tagW + 2.f, y + 26, textRight, y + 44},
                  remStr.empty() ? c.secondary : c.createdTint);
        }

        const bool pinHover = view.contentHover.kind == HitKind::ClipboardPinItem && view.contentHover.index == idx;
        const bool saveHover = view.contentHover.kind == HitKind::ClipboardSaveItemToFile && view.contentHover.index == idx;
        const bool copyHover = view.contentHover.kind == HitKind::ClipboardCopyItem && view.contentHover.index == idx;
        const bool urlHover = view.contentHover.kind == HitKind::ClipboardOpenUrl && view.contentHover.index == idx;
        const bool remHover = view.contentHover.kind == HitKind::ClipboardRemove && view.contentHover.index == idx;

        if (entry.pinned || cardHovered || pinHover) {
            brush->SetColor(D2D1::ColorF(entry.pinned ? c.accent : (pinHover ? c.hover : c.surfaceAlt)));
            target->FillRoundedRectangle(D2D1::RoundedRect(pinRect, 4, 4), brush.Get());
            label(L"\uE718", smallIcons.Get(), pinRect, entry.pinned ? c.onAccent : (pinHover ? c.primary : c.secondary));
            pushZone(pinRect, HitKind::ClipboardPinItem, idx);
        }
        if (cardHovered || saveHover) {
            brush->SetColor(D2D1::ColorF(saveHover ? c.hover : c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(saveRect, 4, 4), brush.Get());
            label(L"\uE74E", smallIcons.Get(), saveRect, saveHover ? c.primary : c.secondary);
            pushZone(saveRect, HitKind::ClipboardSaveItemToFile, idx);
        }
        if (cardHovered || copyHover) {
            brush->SetColor(D2D1::ColorF(copyHover ? c.accent : c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(copyRect, 4, 4), brush.Get());
            label(L"\uE8C8", smallIcons.Get(), copyRect, copyHover ? c.onAccent : c.secondary);
            pushZone(copyRect, HitKind::ClipboardCopyItem, idx);
        }
        if (isUrl && (cardHovered || urlHover)) {
            brush->SetColor(D2D1::ColorF(urlHover ? c.hover : c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(urlRect, 4, 4), brush.Get());
            label(L"\uE71B", smallIcons.Get(), urlRect, urlHover ? c.autoTint : c.secondary);
            pushZone(urlRect, HitKind::ClipboardOpenUrl, idx);
        }
        if (!entry.pinned && (cardHovered || remHover)) {
            brush->SetColor(D2D1::ColorF(remHover ? c.accent : c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(remRect, 4, 4), brush.Get());
            label(L"\uE894", smallIcons.Get(), remRect, remHover ? c.onAccent : c.secondary);
            pushZone(remRect, HitKind::ClipboardRemove, idx);
        }
    }
    target->PopAxisAlignedClip();
    paintScrollbar(w, listTop, listBottom, scroll, maximumScroll, c);
}

void Renderer::paintNotes(float w, float h, const DropStore& store, const PanelViewState& view,
                          float&, float& maximumScroll) {
    const auto& c = view.colors;
    const bool hasText = !store.notes.empty();
    label(hasText ? L"Scratchpad" : L"Scratchpad  \u2022  Type or drop text",
          smallTrim.Get(), {12, 46, w - 144, 70}, c.secondary);
    iconButton({w - 140, 46, w - 112, 70}, L"\uE77F", {HitKind::NotesMoveToClipboard, -1}, view, false, hasText);
    iconButton({w - 107, 46, w - 79, 70}, L"\uE74E", {HitKind::NotesSaveToFile, -1}, view, false, hasText);
    iconButton({w - 74, 46, w - 46, 70}, L"\uE8C8", {HitKind::NotesCopy, -1}, view, false, hasText);
    iconButton({w - 41, 46, w - 10, 70}, L"\uE74D", {HitKind::NotesClear, -1}, view, false, hasText);

    float boxTop = 78.f;
    if (view.textExportSource == TextExportSource::Notes) {
        paintTextExportBar(w, 76.f, view);
        boxTop = 114.f;
    }
    const float boxBottom = h - (headerHintText(view).empty() ? 10.f : 34.f);
    const D2D1_RECT_F box{10, boxTop, w - 10, std::max(boxTop + 30.f, boxBottom)};
    notesEditorRect = {box.left + 4, box.top + 4, box.right - 4, box.bottom - 4};
    maximumScroll = 0.f;

    brush->SetColor(D2D1::ColorF(c.surfaceAlt));
    target->FillRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get());
    brush->SetColor(D2D1::ColorF(c.border));
    target->DrawRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get(), 1.f);
}

void Renderer::paintPairs(float w, float h, const DropStore& store, const PanelViewState& view,
                          float& scroll, float& maximumScroll) {
    const auto& c = view.colors;
    const float halfW = (w - 28.f) * 0.5f;
    iconTextButton({10, 46, 10 + halfW, 74}, L"\uE7F4", L"Top 2", {HitKind::PairsCaptureTop2, -1}, view, true);
    if (view.picker.active) {
        iconTextButton({18 + halfW, 46, w - 10, 74}, L"\uE711", L"Cancel", {HitKind::PairsPickCancel, -1}, view);
    } else {
        iconTextButton({18 + halfW, 46, w - 10, 74}, L"\uE710", L"Pick Pair", {HitKind::PairsPickToggle, -1}, view);
    }

    const float listBottom = h - (headerHintText(view).empty() ? 8.f : 32.f);

    const auto& monitors = view.monitors;
    auto monLabelFor = [&](const WindowTarget& wt) -> std::wstring {
        if (!wt.monitorDevice.empty()) {
            for (size_t mi = 0; mi < monitors.size(); ++mi) {
                if (_wcsicmp(wt.monitorDevice.c_str(), monitors[mi].deviceName.c_str()) == 0)
                    return L"M" + std::to_wstring(mi + 1);
            }
        }
        return L"Auto";
    };
    auto zoneLabelFor = [](const WindowTarget& wt, bool isRightSlot) -> const wchar_t* {
        switch (wt.zone) {
        case WindowZone::LeftHalf: return L"Left";
        case WindowZone::RightHalf: return L"Right";
        case WindowZone::TopHalf: return L"Top";
        case WindowZone::BottomHalf: return L"Bottom";
        case WindowZone::Full: return L"Full";
        case WindowZone::Auto: default: return isRightSlot ? L"Auto:R" : L"Auto:L";
        }
    };

    if (view.picker.active) {
        auto drawSlot = [&](D2D1_RECT_F box, const wchar_t* tag, bool filled, const WindowTarget& wt,
                            bool activeSlot, bool isRightSlot, HitKind slotKind, HitKind monKind, HitKind zoneKind) {
            const bool hov = view.contentHover.kind == slotKind;
            brush->SetColor(D2D1::ColorF(hov ? c.hover : c.surface));
            target->FillRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get());
            brush->SetColor(D2D1::ColorF(activeSlot ? c.accent : c.border));
            target->DrawRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get(), activeSlot ? 1.5f : 1.f);
            label(tag, smallTrim.Get(), {box.left + 8, box.top + 3, box.right - 8, box.top + 19},
                  activeSlot ? c.accent : c.secondary);
            pushZone(box, slotKind, -1);

            if (filled) {
                if (auto* ico = getAppIcon(wt)) {
                    target->DrawBitmap(ico, {box.left + 8, box.top + 22, box.left + 24, box.top + 38});
                    label(friendlyTargetLabel(wt).c_str(), leftTrim.Get(),
                          {box.left + 28, box.top + 20, box.right - 8, box.top + 40}, c.primary);
                } else {
                    label(friendlyTargetLabel(wt).c_str(), leftTrim.Get(),
                          {box.left + 8, box.top + 20, box.right - 8, box.top + 40}, c.primary);
                }
            } else {
                label(L"Click window", smallTrim.Get(),
                      {box.left + 8, box.top + 20, box.right - 8, box.top + 40}, c.secondary);
            }

            const float pillW = (box.right - box.left - 18.f) * 0.5f;
            const std::wstring mTxt = monLabelFor(wt);
            const wchar_t* zTxt = zoneLabelFor(wt, isRightSlot);
            button({box.left + 6, box.bottom - 24, box.left + 6 + pillW, box.bottom - 5},
                   mTxt.c_str(), {monKind, -1}, view);
            button({box.left + 12 + pillW, box.bottom - 24, box.right - 6, box.bottom - 5},
                   zTxt, {zoneKind, -1}, view);
        };

        drawSlot({10, 82, 10 + halfW, 150}, L"WINDOW 1", view.picker.hasLeft, view.picker.left,
                 !view.picker.selectingRight, false,
                 HitKind::PairsPickLeftSlot, HitKind::PairsPickLeftMonitor, HitKind::PairsPickLeftZone);
        drawSlot({18 + halfW, 82, w - 10, 150}, L"WINDOW 2", view.picker.hasRight, view.picker.right,
                 view.picker.selectingRight, true,
                 HitKind::PairsPickRightSlot, HitKind::PairsPickRightMonitor, HitKind::PairsPickRightZone);

        const bool canSave = view.picker.hasLeft && view.picker.hasRight;
        iconTextButton({10, 156, w - 10, 184}, L"\uE74E", L"Save Pair", {HitKind::PairsPickSave, -1}, view, true, canSave);

        label(L"Open Windows", smallTrim.Get(), {12, 188, w - 12, 206}, c.secondary);

        const float listTop = 208.f;
        const float viewHeight = std::max(1.f, listBottom - listTop);
        const float stride = 48.f;
        maximumScroll = std::max(0.f, stride * static_cast<float>(view.picker.liveWindows.size()) - 4.f - viewHeight);
        scroll = std::clamp(scroll, 0.f, maximumScroll);

        if (view.picker.liveWindows.empty()) {
            label(L"No open user windows found", caption.Get(), {12, listTop + 12, w - 12, listTop + 44}, c.secondary);
            return;
        }

        target->PushAxisAlignedClip({1, listTop - 2, w - 1, listBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
        for (size_t i = 0; i < view.picker.liveWindows.size(); ++i) {
            const float y = listTop + stride * static_cast<float>(i) - scroll;
            if (y + 44.f < listTop) continue;
            if (y > listBottom) break;
            const int idx = static_cast<int>(i);
            const auto& lw = view.picker.liveWindows[i];
            const bool isPicked = (view.picker.hasLeft && view.picker.left.lastHwnd == lw.hwnd) ||
                                  (view.picker.hasRight && view.picker.right.lastHwnd == lw.hwnd);
            const bool hov = view.contentHover.kind == HitKind::PairsLiveWindow && view.contentHover.index == idx;
            const D2D1_RECT_F row{10, y, w - 10, y + 44.f};
            brush->SetColor(D2D1::ColorF(isPicked ? c.selected : (hov ? c.hover : c.surface)));
            target->FillRoundedRectangle(D2D1::RoundedRect(row, 5, 5), brush.Get());
            brush->SetColor(D2D1::ColorF(isPicked ? c.accent : c.border));
            target->DrawRoundedRectangle(D2D1::RoundedRect(row, 5, 5), brush.Get(), 1.f);
            pushZone(row, HitKind::PairsLiveWindow, idx);

            if (auto* ico = getAppIcon(lw.target)) {
                target->DrawBitmap(ico, {18, y + 10, 42, y + 34});
            }
            label(friendlyTargetLabel(lw.target).c_str(), leftTrim.Get(), {50, y + 5, w - 68, y + 23}, c.primary);
            label(monLabelFor(lw.target).c_str(), smallTrim.Get(), {w - 60, y + 5, w - 16, y + 23}, c.accent);
            label(lw.target.title.c_str(), smallTrim.Get(), {50, y + 22, w - 18, y + 40}, c.secondary);
        }
        target->PopAxisAlignedClip();
        paintScrollbar(w, listTop, listBottom, scroll, maximumScroll, c);
        return;
    }

    if (store.pairs.empty()) {
        label(L"No saved window pairs", title.Get(), {12, h / 2 - 20, w - 12, h / 2 + 12}, c.primary);
        label(L"Click 'Top 2' to store your active pair,\nor 'Pick Pair' to choose any two windows.",
              caption.Get(), {16, h / 2 + 12, w - 16, h / 2 + 64}, c.secondary);
        return;
    }

    const size_t selCount = store.selectedPairCount();
    const bool allSelPinned = store.allSelectedPairsPinned();
    wchar_t countBuf[64]{};
    if (selCount > 0) {
        iconButton({10, 80, 36, 104}, L"\uE711", {HitKind::PairsCancelSelection, -1}, view);
        swprintf_s(countBuf, L"%zu/%zu sel", selCount, store.pairs.size());
        label(countBuf, smallTrim.Get(), {42, 80, w - 108, 104}, c.primary);
    } else {
        swprintf_s(countBuf, L"%zu %s", store.pairs.size(), store.pairs.size() == 1 ? L"pair" : L"pairs");
        label(countBuf, smallTrim.Get(), {12, 80, w - 108, 104}, c.secondary);
    }
    iconButton({w - 104, 80, w - 76, 104}, allSelPinned ? L"\uE77A" : L"\uE718",
               {HitKind::PairsPinSelected, -1}, view, allSelPinned, selCount > 0);
    iconButton({w - 71, 80, w - 43, 104}, L"\uE762", {HitKind::PairsInvert, -1}, view);
    iconButton({w - 38, 80, w - 10, 104}, L"\uE74D", {HitKind::PairsClear, -1}, view);

    const auto& live = view.liveWindowsCache;
    const float listTop = 110.f;
    const float viewHeight = std::max(1.f, listBottom - listTop);
    const float stride = 96.f;
    maximumScroll = std::max(0.f, stride * static_cast<float>(store.pairs.size()) - 6.f - viewHeight);
    scroll = std::clamp(scroll, 0.f, maximumScroll);

    target->PushAxisAlignedClip({1, listTop - 2, w - 1, listBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t i = 0; i < store.pairs.size(); ++i) {
        const float y = listTop + stride * static_cast<float>(i) - scroll;
        if (y + 88.f < listTop) continue;
        if (y > listBottom) break;

        const int idx = static_cast<int>(i);
        const auto& p = store.pairs[i];
        const bool cardHovered = (view.contentHover.kind == HitKind::PairsCard ||
                                  view.contentHover.kind == HitKind::PairsToggleSelect ||
                                  view.contentHover.kind == HitKind::PairsPinItem ||
                                  view.contentHover.kind == HitKind::PairsSwap ||
                                  view.contentHover.kind == HitKind::PairsRemove ||
                                  view.contentHover.kind == HitKind::PairsCardLeftMonitor ||
                                  view.contentHover.kind == HitKind::PairsCardLeftZone ||
                                  view.contentHover.kind == HitKind::PairsCardRightMonitor ||
                                  view.contentHover.kind == HitKind::PairsCardRightZone) &&
                                 view.contentHover.index == idx;

        const D2D1_RECT_F cardRect{10, y, w - 10, y + 88.f};
        const bool isFocused = (view.focusedIndex == idx);
        brush->SetColor(D2D1::ColorF(p.selected ? c.selected : (cardHovered ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF((p.selected || isFocused) ? c.accent : (p.pinned ? c.pinnedBorder : (cardHovered ? c.secondary : c.border))));
        target->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get(), (p.selected || p.pinned || isFocused) ? 1.5f : 1.f);
        pushZone(cardRect, HitKind::PairsCard, idx);

        const D2D1_RECT_F chkRect{16, y + 8, 34, y + 26};
        const bool chkHov = view.contentHover.kind == HitKind::PairsToggleSelect && view.contentHover.index == idx;
        checkbox(chkRect, p.selected, chkHov, HitKind::PairsToggleSelect, idx, c);

        const bool leftOpen = isPairWindowOpen(p.left, live);
        const bool rightOpen = isPairWindowOpen(p.right, live);
        brush->SetColor(D2D1::ColorF((leftOpen && rightOpen) ? c.success : c.secondary));
        target->FillEllipse(D2D1::Ellipse({43, y + 17}, 3.5f, 3.5f), brush.Get());

        const std::wstring titleText = p.name.empty() ? makePairName(p.left, p.right) : p.name;
        label(titleText.c_str(), leftTrim.Get(), {52, y + 6, w - 88, y + 28}, c.primary);

        const D2D1_RECT_F pinRect = p.pinned
            ? D2D1_RECT_F{w - 36, y + 7, w - 16, y + 27}
            : D2D1_RECT_F{w - 84, y + 7, w - 64, y + 27};
        const D2D1_RECT_F swapRect{w - 60, y + 7, w - 40, y + 27};
        const D2D1_RECT_F remRect{w - 36, y + 7, w - 16, y + 27};
        const bool pinHov = view.contentHover.kind == HitKind::PairsPinItem && view.contentHover.index == idx;
        const bool swapHov = view.contentHover.kind == HitKind::PairsSwap && view.contentHover.index == idx;
        const bool remHov = view.contentHover.kind == HitKind::PairsRemove && view.contentHover.index == idx;

        if (p.pinned || cardHovered || pinHov) {
            brush->SetColor(D2D1::ColorF(p.pinned ? c.accent : (pinHov ? c.hover : c.surfaceAlt)));
            target->FillRoundedRectangle(D2D1::RoundedRect(pinRect, 4, 4), brush.Get());
            label(L"\uE718", smallIcons.Get(), pinRect, p.pinned ? c.onAccent : (pinHov ? c.primary : c.secondary));
        }
        pushZone(pinRect, HitKind::PairsPinItem, idx);

        if (cardHovered || swapHov) {
            brush->SetColor(D2D1::ColorF(swapHov ? c.hover : c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(swapRect, 4, 4), brush.Get());
            label(L"\uE8AB", smallIcons.Get(), swapRect, swapHov ? c.primary : c.secondary);
        }
        pushZone(swapRect, HitKind::PairsSwap, idx);

        if (!p.pinned) {
            if (cardHovered || remHov) {
                brush->SetColor(D2D1::ColorF(remHov ? c.accent : c.surfaceAlt));
                target->FillRoundedRectangle(D2D1::RoundedRect(remRect, 4, 4), brush.Get());
                label(L"\uE894", smallIcons.Get(), remRect, remHov ? c.onAccent : c.secondary);
            }
            pushZone(remRect, HitKind::PairsRemove, idx);
        }

        const float miniW = (w - 40.f) * 0.5f;
        auto drawMini = [&](D2D1_RECT_F box, const WindowTarget& wt, bool isRightSlot,
                            HitKind monKind, HitKind zoneKind) {
            brush->SetColor(D2D1::ColorF(c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(box, 4, 4), brush.Get());
            if (auto* ico = getAppIcon(wt)) {
                target->DrawBitmap(ico, {box.left + 6, box.top + 5, box.left + 22, box.top + 21});
                label(wt.title.empty() ? friendlyTargetLabel(wt).c_str() : wt.title.c_str(),
                      smallTrim.Get(), {box.left + 26, box.top + 2, box.right - 6, box.top + 24}, c.secondary);
            } else {
                label(wt.title.empty() ? friendlyTargetLabel(wt).c_str() : wt.title.c_str(),
                      smallTrim.Get(), {box.left + 8, box.top + 2, box.right - 6, box.top + 24}, c.secondary);
            }
            const float bw = (box.right - box.left - 14.f) * 0.5f;
            const std::wstring mTxt = monLabelFor(wt);
            const wchar_t* zTxt = zoneLabelFor(wt, isRightSlot);
            button({box.left + 4, box.bottom - 22, box.left + 4 + bw, box.bottom - 3},
                   mTxt.c_str(), {monKind, idx}, view);
            button({box.left + 10 + bw, box.bottom - 22, box.right - 4, box.bottom - 3},
                   zTxt, {zoneKind, idx}, view);
        };
        drawMini({16, y + 32, 16 + miniW, y + 81}, p.left, false,
                 HitKind::PairsCardLeftMonitor, HitKind::PairsCardLeftZone);
        drawMini({24 + miniW, y + 32, w - 16, y + 81}, p.right, true,
                 HitKind::PairsCardRightMonitor, HitKind::PairsCardRightZone);
    }
    target->PopAxisAlignedClip();
    paintScrollbar(w, listTop, listBottom, scroll, maximumScroll, c);
}

void Renderer::paint(HWND hwnd, UINT dpi, const PanelViewState& view, const DropStore& store,
                     float& scroll, float& maximumScroll) {
    RECT r{};
    GetClientRect(hwnd, &r);
    const auto pixels = D2D1::SizeU(static_cast<UINT32>(r.right), static_cast<UINT32>(r.bottom));
    if (!pixels.width || !pixels.height) return;
    if (!target) {
        HRESULT hr = factory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT),
            D2D1::HwndRenderTargetProperties(hwnd, pixels), &target);
        if (FAILED(hr)) {
            hr = factory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE),
                D2D1::HwndRenderTargetProperties(hwnd, pixels), &target);
        }
        if (FAILED(hr)) return;
        if (FAILED(target->CreateSolidColorBrush(D2D1::ColorF(view.colors.primary), &brush))) {
            discard(); return;
        }
    } else if (target->GetPixelSize().width != pixels.width || target->GetPixelSize().height != pixels.height) {
        if (FAILED(target->Resize(pixels))) { discard(); return; }
    }

    const auto& c = view.colors;
    zones.clear();
    zipDropRect = {};
    activeRenameRect = {};
    clipboardViewerRect = {};
    notesEditorRect = {};
    textExportRect = {};
    autoRemoveSecRect = {};
    settingsAnchorRect = {};
    target->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
    const auto [w, h] = target->GetSize();
    target->BeginDraw();
    target->Clear(D2D1::ColorF(c.background));
    auto color = [&](UINT32 rgb) { brush->SetColor(D2D1::ColorF(rgb)); };

    color(c.border);
    const float pixel = 96.f / static_cast<float>(dpi);
    target->DrawRoundedRectangle(D2D1::RoundedRect({pixel / 2, pixel / 2, w - pixel / 2, h - pixel / 2}, 8, 8),
                                 brush.Get(), pixel);
    target->DrawLine({1, 40}, {w - 1, 40}, brush.Get(), pixel);

    struct HeaderItem { int id; float x; const wchar_t* glyph; };
    const HeaderItem headerItems[]{
        {0, 8.f, L"\uE8B7"},
        {1, 44.f, L"\uE8C8"},
        {2, 80.f, L"\uE70B"},
        {3, 116.f, L"\uE8A9"},
        {7, w - 152.f, L"\uE706"},
        {6, w - 116.f, L"\uE713"},
        {4, w - 80.f, view.pinned ? L"\uE72E" : L"\uE718"},
        {5, w - 44.f, L"\uE894"}
    };
    const int active = static_cast<int>(view.tab);
    for (const auto& hi : headerItems) {
        const bool isActiveTab = (hi.id == active && !view.dockOverlayOpen);
        const bool isTabHover = (hi.id == view.headerHover);
        const bool isDragCandidate = view.dragHovering && (hi.id == view.dragTabCandidate);
        const bool isToggleOn = (hi.id == 4 && view.pinned) ||
                                (hi.id == 6 && view.dockOverlayOpen) ||
                                (hi.id == 7 && view.keepAwake);
        if (isActiveTab || isTabHover || isDragCandidate || isToggleOn) {
            color((isTabHover || isDragCandidate) ? c.hover : c.selected);
            target->FillRoundedRectangle(D2D1::RoundedRect({hi.x + 2, 5, hi.x + 34, 35}, 5, 5), brush.Get());
        }
        const auto tint = (isActiveTab || isToggleOn)
            ? c.accent
            : (isTabHover ? c.primary : c.secondary);
        label(hi.glyph, icons.Get(), {hi.x, 0, hi.x + 36, 40}, tint);
        size_t badgeCount = 0;
        if (hi.id == 0) badgeCount = store.shelf.size();
        else if (hi.id == 1) badgeCount = store.clipboard.size();
        else if (hi.id == 3) badgeCount = store.pairs.size();
        if (badgeCount > 0) {
            wchar_t bBuf[8]{};
            if (badgeCount > 99) swprintf_s(bBuf, L"99+");
            else swprintf_s(bBuf, L"%zu", badgeCount);
            const float bw = badgeCount > 9 ? 18.f : 13.f;
            const D2D1_RECT_F badgeRect{hi.x + 34.f - bw, 4.f, hi.x + 34.f, 16.f};
            color(isActiveTab ? c.accent : c.surfaceAlt);
            target->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, 5.f, 5.f), brush.Get());
            label(bBuf, badgeFont.Get(), badgeRect, isActiveTab ? c.onAccent : c.secondary);
        }
        if (isActiveTab) {
            color(c.accent);
            target->FillRectangle({hi.x + 11, 37, hi.x + 25, 39}, brush.Get());
        }
    }

    maximumScroll = 0.f;
    if (view.dockOverlayOpen) {
        paintDockOverlay(w, h, view, scroll, maximumScroll);
    } else {
        switch (view.tab) {
        case Tab::Shelf:
            paintShelf(hwnd, w, h, store, view, scroll, maximumScroll);
            break;
        case Tab::Clipboard:
            paintClipboard(w, h, store, view, scroll, maximumScroll);
            break;
        case Tab::Notes:
            paintNotes(w, h, store, view, scroll, maximumScroll);
            break;
        case Tab::Pairs:
            paintPairs(w, h, store, view, scroll, maximumScroll);
            break;
        }
    }

    const std::wstring bottomMsg = headerHintText(view);
    if (!bottomMsg.empty()) {
        const float statusBottom = (!view.dockOverlayOpen && view.tab == Tab::Shelf) ? (h - 52.f) : (h - 6.f);
        const float statusTop = statusBottom - 22.f;
        brush->SetColor(D2D1::ColorF(c.surface));
        target->FillRoundedRectangle(D2D1::RoundedRect({10, statusTop, w - 10, statusBottom}, 4, 4), brush.Get());
        brush->SetColor(D2D1::ColorF(c.border));
        target->DrawRoundedRectangle(D2D1::RoundedRect({10, statusTop, w - 10, statusBottom}, 4, 4), brush.Get(), 1.f);
        label(bottomMsg.c_str(), smallTrim.Get(), {16, statusTop, w - 16, statusBottom}, c.primary);
    }

    if (FAILED(target->EndDraw())) {
        discard();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}
