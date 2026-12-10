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
    default: return {};
    }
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
    return true;
}

void Renderer::discard() {
    brush.Reset();
    target.Reset();
    shelfPreviews.clear();
    appIcons.clear();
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

Renderer::Ptr<ID2D1Bitmap> Renderer::bitmapFromHBitmap(HBITMAP hbm) {
    if (!target || !hbm) return nullptr;
    BITMAP bm{};
    if (!GetObjectW(hbm, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return nullptr;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = bm.bmWidth;
    bmi.bmiHeader.biHeight = -bm.bmHeight;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    std::vector<uint8_t> pixels(static_cast<size_t>(bm.bmWidth) * static_cast<size_t>(bm.bmHeight) * 4);
    HDC screenDc = GetDC(nullptr);
    const int lines = GetDIBits(screenDc, hbm, 0, static_cast<UINT>(bm.bmHeight), pixels.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, screenDc);
    if (!lines) return nullptr;

    bool anyAlpha = false;
    for (size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0) { anyAlpha = true; break; }
    }
    if (!anyAlpha) {
        for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    }

    Ptr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(target->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(bm.bmWidth), static_cast<UINT32>(bm.bmHeight)),
            pixels.data(), static_cast<UINT32>(bm.bmWidth * 4), props, &bmp)))
        return nullptr;
    return bmp;
}

Renderer::Ptr<ID2D1Bitmap> Renderer::bitmapFromHIcon(HICON icon) {
    if (!wic || !icon) return nullptr;
    Ptr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHICON(icon, &wicBmp))) return nullptr;
    return bitmapFromWicSource(wicBmp.Get());
}

const Renderer::PreviewCacheItem* Renderer::getShelfPreview(const ShelfEntry& entry) {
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

    if (exists && !isDir && wic && isImageExtension(ext)) {
        Ptr<IWICBitmapDecoder> decoder;
        if (SUCCEEDED(wic->CreateDecoderFromFilename(key.c_str(), nullptr, GENERIC_READ,
                WICDecodeMetadataCacheOnLoad, &decoder))) {
            Ptr<IWICBitmapFrameDecode> frame;
            if (SUCCEEDED(decoder->GetFrame(0, &frame))) {
                UINT origW{}, origH{};
                frame->GetSize(&origW, &origH);
                if (origW > 0 && origH > 0) {
                    const float maxW = 520.f, maxH = 240.f;
                    const float scale = std::min({1.f, maxW / static_cast<float>(origW), maxH / static_cast<float>(origH)});
                    const UINT dstW = std::max(1u, static_cast<UINT>(origW * scale));
                    const UINT dstH = std::max(1u, static_cast<UINT>(origH * scale));
                    if (scale < 1.f) {
                        Ptr<IWICBitmapScaler> scaler;
                        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
                            SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
                            item.bitmap = bitmapFromWicSource(scaler.Get());
                        }
                    } else {
                        item.bitmap = bitmapFromWicSource(frame.Get());
                    }
                    if (item.bitmap) {
                        item.isVisualPreview = true;
                        wchar_t dimBuf[96]{};
                        swprintf_s(dimBuf, L"%u \u00D7 %u  \u2022  %s", origW, origH, formatBytes(fileBytes).c_str());
                        item.subtitle = dimBuf;
                    }
                }
            }
        }
    }

    if (!item.bitmap && exists) {
        Ptr<IShellItemImageFactory> factoryItem;
        if (SUCCEEDED(SHCreateItemFromParsingName(key.c_str(), nullptr, IID_PPV_ARGS(&factoryItem)))) {
            HBITMAP hbm{};
            if (!isDir && SUCCEEDED(factoryItem->GetImage(SIZE{280, 160}, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &hbm)) && hbm) {
                item.bitmap = bitmapFromHBitmap(hbm);
                DeleteObject(hbm);
                if (item.bitmap) item.isVisualPreview = true;
            }
            if (!item.bitmap && SUCCEEDED(factoryItem->GetImage(SIZE{96, 96}, SIIGBF_ICONONLY | SIIGBF_RESIZETOFIT, &hbm)) && hbm) {
                item.bitmap = bitmapFromHBitmap(hbm);
                DeleteObject(hbm);
            }
        }
    }

    if (!item.bitmap) {
        SHFILEINFOW sfi{};
        const DWORD attrs = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        if (SHGetFileInfoW(key.c_str(), attrs, &sfi, sizeof(sfi),
                SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES) && sfi.hIcon) {
            item.bitmap = bitmapFromHIcon(sfi.hIcon);
            DestroyIcon(sfi.hIcon);
        }
    }

    if (item.subtitle.empty()) {
        if (isDir) {
            item.subtitle = L"Folder";
        } else if (exists) {
            item.subtitle = extLabel.empty() ? formatBytes(fileBytes)
                                             : (extLabel + L"  \u2022  " + formatBytes(fileBytes));
        } else {
            item.subtitle = entry.path.parent_path().filename().wstring();
            if (item.subtitle.empty()) item.subtitle = L"File";
        }
    }

    auto [inserted, _] = shelfPreviews.emplace(key, std::move(item));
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

void Renderer::paintDockOverlay(float w, float h, const PanelViewState& view, float& scroll, float& maximumScroll) {
    const auto& c = view.colors;
    label(L"Settings", leftTrim.Get(), {14, 46, w - 76, 70}, c.primary);
    button({w - 70, 46, w - 10, 70}, L"Done", {HitKind::DockClose, -1}, view, true);

    const float bodyTop = 76.f;
    const float bodyBottom = h - (headerHintText(view).empty() ? 8.f : 32.f);
    const float viewHeight = std::max(1.f, bodyBottom - bodyTop);

    const size_t monitorCount = 2 + view.monitors.size();
    const float contentHeight = 410.f + static_cast<float>(monitorCount) * 42.f;
    maximumScroll = std::max(0.f, contentHeight - viewHeight);
    scroll = std::clamp(scroll, 0.f, maximumScroll);

    target->PushAxisAlignedClip({1, bodyTop - 2, w - 1, bodyBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    float y = bodyTop - scroll;

    // 1. Toggle Shortcut
    label(L"Toggle Shortcut", smallTrim.Get(), {14, y, w - 14, y + 18}, c.secondary);
    y += 20.f;
    const std::wstring hkText = view.recordingHotkey
        ? L"Press key combo... (Esc cancels)"
        : view.hotkeyLabel;
    button({10, y, w - 10, y + 30}, hkText.c_str(), {HitKind::SettingsHotkeyRecord, -1}, view, view.recordingHotkey);
    y += 35.f;
    const float halfW = (w - 28.f) * 0.5f;
    static constexpr const wchar_t* presets[]{L"Win+Shift+E", L"Alt+Space"};
    button({10, y, 10 + halfW, y + 26}, presets[0], {HitKind::SettingsHotkeyPreset, 0}, view,
           _wcsicmp(view.hotkeyLabel.c_str(), presets[0]) == 0);
    button({18 + halfW, y, w - 10, y + 26}, presets[1], {HitKind::SettingsHotkeyPreset, 1}, view,
           _wcsicmp(view.hotkeyLabel.c_str(), presets[1]) == 0);
    y += 36.f;

    // 1b. System Copy Capture
    label(L"System Copy Capture", smallTrim.Get(), {14, y, w - 14, y + 18}, c.secondary);
    y += 20.f;
    button({10, y, w - 10, y + 28},
           view.captureClipboard ? L"Auto-Capture System Copy: ON" : L"Auto-Capture System Copy: OFF",
           {HitKind::SettingsCaptureClipboard, -1}, view, view.captureClipboard);
    y += 38.f;

    // 1c. Keep Screen Awake Mode
    label(L"Keep Screen Awake Mode", smallTrim.Get(), {14, y, w - 14, y + 18}, c.secondary);
    y += 20.f;
    button({10, y, 10 + halfW, y + 28}, L"Display Power", {HitKind::SettingsAwakePower, -1}, view,
           view.awakeMode == AwakeMode::Power);
    button({18 + halfW, y, w - 10, y + 28}, L"+ Anti-Idle", {HitKind::SettingsAwakeAntiIdle, -1}, view,
           view.awakeMode == AwakeMode::AntiIdle);
    y += 38.f;

    // 2. Theme Mode
    label(L"Theme", smallTrim.Get(), {14, y, w - 14, y + 18}, c.secondary);
    y += 20.f;
    const float thirdW = (w - 32.f) / 3.f;
    button({10, y, 10 + thirdW, y + 28}, L"System", {HitKind::SettingsThemeSystem, -1}, view,
           view.themeMode == ThemeMode::System);
    button({16 + thirdW, y, 16 + 2 * thirdW, y + 28}, L"Dark", {HitKind::SettingsThemeDark, -1}, view,
           view.themeMode == ThemeMode::Dark);
    button({22 + 2 * thirdW, y, w - 10, y + 28}, L"Light", {HitKind::SettingsThemeLight, -1}, view,
           view.themeMode == ThemeMode::Light);
    y += 38.f;

    // 3. Color Palette
    label(L"Color Palette", smallTrim.Get(), {14, y, w - 14, y + 18}, c.secondary);
    y += 20.f;
    static constexpr ColorPalette palettes[]{
        ColorPalette::System, ColorPalette::Obsidian, ColorPalette::Ocean,
        ColorPalette::Emerald, ColorPalette::Violet, ColorPalette::Amber, ColorPalette::Rose
    };
    // Row 1: System (full width pill with live system swatch)
    {
        const D2D1_RECT_F sysRect{10, y, w - 10, y + 30};
        const bool active = view.palette == ColorPalette::System;
        const bool hov = view.contentHover.kind == HitKind::SettingsPalette && view.contentHover.index == 0;
        brush->SetColor(D2D1::ColorF(active ? c.selected : (hov ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(sysRect, 5, 5), brush.Get());
        brush->SetColor(D2D1::ColorF(active ? c.accent : c.border));
        target->DrawRoundedRectangle(D2D1::RoundedRect(sysRect, 5, 5), brush.Get(), active ? 1.5f : 1.f);
        brush->SetColor(D2D1::ColorF(paletteSwatchColor(ColorPalette::System)));
        target->FillEllipse(D2D1::Ellipse({26, y + 15}, 6.f, 6.f), brush.Get());
        label(L"Match System Accent", leftTrim.Get(), {40, y + 2, w - 38, y + 28}, c.primary);
        if (active) label(L"\uE73E", smallIcons.Get(), {w - 34, y + 2, w - 14, y + 28}, c.accent);
        pushZone(sysRect, HitKind::SettingsPalette, 0);
        y += 35.f;
    }
    // Row 2: 6 color swatches
    {
        const float swW = (w - 20.f - 5.f * 5.f) / 6.f;
        for (int i = 1; i <= 6; ++i) {
            const float sx = 10.f + static_cast<float>(i - 1) * (swW + 5.f);
            const D2D1_RECT_F box{sx, y, sx + swW, y + 28};
            const bool active = view.palette == palettes[i];
            const bool hov = view.contentHover.kind == HitKind::SettingsPalette && view.contentHover.index == i;
            brush->SetColor(D2D1::ColorF(active ? c.selected : (hov ? c.hover : c.surface)));
            target->FillRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get());
            brush->SetColor(D2D1::ColorF(active ? c.accent : c.border));
            target->DrawRoundedRectangle(D2D1::RoundedRect(box, 5, 5), brush.Get(), active ? 1.6f : 1.f);
            brush->SetColor(D2D1::ColorF(paletteSwatchColor(palettes[i])));
            target->FillEllipse(D2D1::Ellipse({(box.left + box.right) * 0.5f, (box.top + box.bottom) * 0.5f}, 7.f, 7.f),
                                brush.Get());
            pushZone(box, HitKind::SettingsPalette, i);
        }
        y += 38.f;
    }

    // 4. Screen Edge
    label(L"Screen Edge", smallTrim.Get(), {14, y, w - 14, y + 18}, c.secondary);
    y += 20.f;
    button({10, y, 10 + halfW, y + 28}, L"Left Edge", {HitKind::DockLeftEdge, -1}, view, view.dockLeft);
    button({18 + halfW, y, w - 10, y + 28}, L"Right Edge", {HitKind::DockRightEdge, -1}, view, !view.dockLeft);
    y += 38.f;

    // 5. Monitor
    label(L"Monitor", smallTrim.Get(), {14, y, w - 14, y + 18}, c.secondary);
    y += 20.f;
    const bool isFollow = _wcsicmp(view.monitorPref.c_str(), L"FollowPointer") == 0;
    const bool isPrimary = view.monitorPref.empty() || _wcsicmp(view.monitorPref.c_str(), L"Primary") == 0;
    for (size_t i = 0; i < monitorCount; ++i) {
        HitResult rowHit{};
        std::wstring text;
        bool active = false;
        if (i == 0) {
            rowHit = {HitKind::DockMonitorPrimary, -1};
            text = L"Primary Monitor (Main)";
            active = isPrimary;
        } else if (i == 1) {
            rowHit = {HitKind::DockMonitorFollow, -1};
            text = L"Follow Pointer";
            active = isFollow;
        } else {
            const int mIdx = static_cast<int>(i - 2);
            rowHit = {HitKind::DockMonitorSpecific, mIdx};
            text = view.monitors[static_cast<size_t>(mIdx)].label;
            active = !isFollow && !isPrimary &&
                _wcsicmp(view.monitorPref.c_str(), view.monitors[static_cast<size_t>(mIdx)].deviceName.c_str()) == 0;
        }
        const D2D1_RECT_F rowRect{10, y, w - 10, y + 36.f};
        const bool hov = view.contentHover == rowHit;
        brush->SetColor(D2D1::ColorF(active ? c.selected : (hov ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF(active ? c.accent : c.border));
        target->DrawRoundedRectangle(D2D1::RoundedRect(rowRect, 6, 6), brush.Get(), active ? 1.5f : 1.f);
        label(text.c_str(), leftTrim.Get(), {20, y + 3, w - 42, y + 33}, active ? c.primary : c.secondary);
        if (active) label(L"\uE73E", smallIcons.Get(), {w - 36, y + 3, w - 14, y + 33}, c.accent);
        pushZone(rowRect, rowHit.kind, rowHit.index);
        y += 42.f;
    }

    target->PopAxisAlignedClip();
}

void Renderer::paintShelf(float w, float h, const DropStore& store, const PanelViewState& view,
                          float& scroll, float& maximumScroll) {
    const auto& c = view.colors;
    const size_t selCount = store.selectedShelfCount();

    const D2D1_RECT_F zipRect{10, h - 46, w - 10, h - 10};
    zipDropRect = zipRect;
    const bool zipHover = view.dragOverZip || (view.contentHover.kind == HitKind::ShelfZip);
    const bool zipPrimary = selCount > 0 || view.dragOverZip;
    UINT32 zipBg = zipPrimary ? (zipHover ? c.accentHover : c.accent) : (zipHover ? c.hover : c.surface);
    UINT32 zipBorder = (view.dragOverZip || zipPrimary) ? c.accent : c.border;
    if (view.dragOverZip) zipBg = c.selected;
    brush->SetColor(D2D1::ColorF(zipBg));
    target->FillRoundedRectangle(D2D1::RoundedRect(zipRect, 6, 6), brush.Get());
    brush->SetColor(D2D1::ColorF(zipBorder));
    target->DrawRoundedRectangle(D2D1::RoundedRect(zipRect, 6, 6), brush.Get(), view.dragOverZip ? 1.8f : 1.f);

    wchar_t zipLabel[96]{};
    if (view.dragOverZip) {
        swprintf_s(zipLabel, L"Drop files to create .zip");
    } else if (selCount > 0) {
        swprintf_s(zipLabel, L"Zip Selected (%zu) to Shelf", selCount);
    } else {
        swprintf_s(zipLabel, L"Drop files here to Zip");
    }
    label(zipLabel, caption.Get(), zipRect, (zipPrimary && !view.dragOverZip) ? c.onAccent : c.primary);
    pushZone(zipRect, HitKind::ShelfZip, -1);

    if (store.shelf.empty()) {
        label(L"Shelf", title.Get(), {8, (h - 46) / 2 - 36, w - 8, (h - 46) / 2 - 2}, c.primary);
        label(L"Drop files, folders, or images here\nDrag items out to any app", caption.Get(),
              {16, (h - 46) / 2 + 2, w - 16, (h - 46) / 2 + 46}, c.secondary);
        return;
    }

    wchar_t countBuf[96]{};
    if (selCount > 0) {
        swprintf_s(countBuf, L"%zu/%zu sel", selCount, store.shelf.size());
    } else {
        swprintf_s(countBuf, L"%zu %s", store.shelf.size(),
                   store.shelf.size() == 1 ? L"item" : L"items");
    }
    label(countBuf, smallTrim.Get(), {12, 46, 116, 70}, selCount > 0 ? c.primary : c.secondary);
    const bool allSelPinned = store.allSelectedShelfPinned();
    button({120, 46, 174, 70}, allSelPinned ? L"Unpin" : L"Pin",
           {HitKind::ShelfPinSelected, -1}, view, allSelPinned, selCount > 0);
    button({180, 46, 240, 70}, L"Invert", {HitKind::ShelfInvert, -1}, view);
    button({246, 46, w - 10, 70}, L"Clear", {HitKind::ShelfClear, -1}, view);

    struct LayoutCard {
        float y;
        float height;
        const PreviewCacheItem* preview;
    };
    std::vector<LayoutCard> cards;
    cards.reserve(store.shelf.size());
    float totalH = 0.f;
    for (const auto& entry : store.shelf) {
        const auto* preview = getShelfPreview(entry);
        const float cardH = (preview && preview->isVisualPreview && preview->bitmap) ? 152.f : 64.f;
        cards.push_back({totalH, cardH, preview});
        totalH += cardH + 8.f;
    }
    if (totalH > 8.f) totalH -= 8.f;

    const float listTop = 76.f;
    const float listBottom = h - (headerHintText(view).empty() ? 54.f : 80.f);
    const float viewHeight = std::max(1.f, listBottom - listTop);
    maximumScroll = std::max(0.f, totalH - viewHeight);
    scroll = std::clamp(scroll, 0.f, maximumScroll);

    target->PushAxisAlignedClip({1, listTop - 2, w - 1, listBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t i = 0; i < store.shelf.size(); ++i) {
        const float y = listTop + cards[i].y - scroll;
        const float cardH = cards[i].height;
        if (y + cardH < listTop) continue;
        if (y > listBottom) break;

        const int idx = static_cast<int>(i);
        const auto& entry = store.shelf[i];
        const bool cardHovered = (view.contentHover.kind == HitKind::ShelfCard ||
                                  view.contentHover.kind == HitKind::ShelfToggleSelect ||
                                  view.contentHover.kind == HitKind::ShelfPinItem ||
                                  view.contentHover.kind == HitKind::ShelfRename ||
                                  view.contentHover.kind == HitKind::ShelfRemove) &&
                                 view.contentHover.index == idx;
        const D2D1_RECT_F cardRect{10, y, w - 10, y + cardH};

        brush->SetColor(D2D1::ColorF(entry.selected ? c.selected : (cardHovered ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF(entry.selected ? c.accent : (entry.pinned ? c.pinnedBorder : (cardHovered ? c.secondary : c.border))));
        target->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get(), (entry.selected || entry.pinned) ? 1.4f : 1.f);
        pushZone(cardRect, HitKind::ShelfCard, idx);

        const std::wstring name = entry.effectiveName();
        const auto* preview = cards[i].preview;
        std::wstring subtitle = preview ? preview->subtitle : L"";
        if (entry.isRenamed()) {
            const std::wstring orig = entry.path.filename().wstring();
            subtitle = L"Dest: " + name + (orig.empty() ? L"" : (L" (from " + orig + L")"));
        }

        if (preview && preview->isVisualPreview && preview->bitmap) {
            const D2D1_RECT_F thumbBox{16, y + 6, w - 16, y + 104};
            brush->SetColor(D2D1::ColorF(c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(thumbBox, 5, 5), brush.Get());
            const D2D1_RECT_F fit = fitAspect({thumbBox.left + 4, thumbBox.top + 4, thumbBox.right - 4, thumbBox.bottom - 4},
                                              preview->bitmap->GetSize());
            target->DrawBitmap(preview->bitmap.Get(), fit, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

            const D2D1_RECT_F chkRect{22, y + 12, 40, y + 30};
            const bool chkHov = view.contentHover.kind == HitKind::ShelfToggleSelect && view.contentHover.index == idx;
            checkbox(chkRect, entry.selected, chkHov, HitKind::ShelfToggleSelect, idx, c);

            const D2D1_RECT_F nameRect{16, y + 108, w - 16, y + 128};
            if (view.renamingShelfIndex == idx) activeRenameRect = nameRect;
            else label(name.c_str(), leftTrim.Get(), nameRect, entry.isRenamed() ? c.renamedTint : c.primary);
            label(subtitle.c_str(), smallTrim.Get(), {16, y + 127, w - 16, y + 146}, c.secondary);
        } else {
            const D2D1_RECT_F chkRect{16, y + 23, 34, y + 41};
            const bool chkHov = view.contentHover.kind == HitKind::ShelfToggleSelect && view.contentHover.index == idx;
            checkbox(chkRect, entry.selected, chkHov, HitKind::ShelfToggleSelect, idx, c);

            const D2D1_RECT_F iconBox{40, y + 12, 80, y + 52};
            brush->SetColor(D2D1::ColorF(c.surfaceAlt));
            target->FillRoundedRectangle(D2D1::RoundedRect(iconBox, 5, 5), brush.Get());
            if (preview && preview->bitmap) {
                const D2D1_RECT_F fit = fitAspect({iconBox.left + 4, iconBox.top + 4, iconBox.right - 4, iconBox.bottom - 4},
                                                  preview->bitmap->GetSize());
                target->DrawBitmap(preview->bitmap.Get(), fit, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                label(L"\uE8A5", icons.Get(), iconBox, c.secondary);
            }

            const D2D1_RECT_F nameRect{88, y + 11, w - 88, y + 31};
            if (view.renamingShelfIndex == idx) activeRenameRect = {88, y + 10, w - 16, y + 32};
            else label(name.c_str(), leftTrim.Get(), nameRect, entry.isRenamed() ? c.renamedTint : c.primary);
            label(subtitle.c_str(), smallTrim.Get(), {88, y + 32, w - 16, y + 52}, c.secondary);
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
}

void Renderer::paintClipboard(float w, float h, const DropStore& store, const PanelViewState& view,
                              float& scroll, float& maximumScroll) {
    const auto& c = view.colors;

    // Full-Text Viewer Mode
    if (view.viewingClipboardIndex >= 0 &&
        static_cast<size_t>(view.viewingClipboardIndex) < store.clipboard.size()) {
        const auto& entry = store.clipboard[static_cast<size_t>(view.viewingClipboardIndex)];
        button({10, 46, 68, 70}, L"\u2190 Back", {HitKind::ClipboardViewBack, -1}, view);
        button({74, 46, 134, 70}, L"Copy", {HitKind::ClipboardViewCopy, -1}, view, true);
        button({140, 46, 224, 70}, L"\u2192 Notes", {HitKind::ClipboardViewToNotes, -1}, view);
        button({230, 46, w - 10, 70}, entry.pinned ? L"Unpin" : L"Pin",
               {HitKind::ClipboardViewPin, -1}, view, entry.pinned);

        const float boxBottom = h - (headerHintText(view).empty() ? 10.f : 34.f);
        const D2D1_RECT_F box{10, 78, w - 10, boxBottom};
        clipboardViewerRect = {box.left + 4, box.top + 4, box.right - 4, box.bottom - 4};

        brush->SetColor(D2D1::ColorF(c.surfaceAlt));
        target->FillRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF(c.border));
        target->DrawRoundedRectangle(D2D1::RoundedRect(box, 6, 6), brush.Get(), 1.f);
        return;
    }

    if (store.clipboard.empty()) {
        label(L"Clipboard", title.Get(), {8, h / 2 - 40, w - 8, h / 2 - 6}, c.primary);
        label(L"Copy or drop text here\nClick entry to view/select, check in order to combine", caption.Get(),
              {16, h / 2 - 2, w - 16, h / 2 + 42}, c.secondary);
        return;
    }

    const size_t selCount = store.selectedClipboardCount();
    const bool allSelPinned = store.allSelectedClipboardPinned();
    wchar_t countBuf[64]{};
    if (selCount > 0) {
        swprintf_s(countBuf, L"%zu/%zu", selCount, store.clipboard.size());
        label(countBuf, smallTrim.Get(), {12, 46, 66, 70}, c.primary);
        button({68, 46, 118, 70}, L"Copy", {HitKind::ClipboardCopySelected, -1}, view, true);
        button({122, 46, 184, 70}, L"\u2192Notes", {HitKind::ClipboardMoveToNotes, -1}, view);
        button({188, 46, 232, 70}, allSelPinned ? L"Unp" : L"Pin",
               {HitKind::ClipboardPinSelected, -1}, view, allSelPinned);
        button({236, 46, 272, 70}, L"Inv", {HitKind::ClipboardInvert, -1}, view);
        button({276, 46, w - 10, 70}, L"Clr", {HitKind::ClipboardClear, -1}, view);
    } else {
        swprintf_s(countBuf, L"%zu %s", store.clipboard.size(),
                   store.clipboard.size() == 1 ? L"entry" : L"entries");
        label(countBuf, smallTrim.Get(), {12, 46, 116, 70}, c.secondary);
        button({120, 46, 174, 70}, L"Pin", {HitKind::ClipboardPinSelected, -1}, view, false, false);
        button({180, 46, 240, 70}, L"Invert", {HitKind::ClipboardInvert, -1}, view);
        button({246, 46, w - 10, 70}, L"Clear", {HitKind::ClipboardClear, -1}, view);
    }

    const float listTop = 76.f;
    const float listBottom = h - (headerHintText(view).empty() ? 8.f : 32.f);
    const float viewHeight = std::max(1.f, listBottom - listTop);
    const float stride = 54.f;
    maximumScroll = std::max(0.f, stride * static_cast<float>(store.clipboard.size()) - 6.f - viewHeight);
    scroll = std::clamp(scroll, 0.f, maximumScroll);

    target->PushAxisAlignedClip({1, listTop - 2, w - 1, listBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t i = 0; i < store.clipboard.size(); ++i) {
        const float y = listTop + stride * static_cast<float>(i) - scroll;
        if (y + 48.f < listTop) continue;
        if (y > listBottom) break;
        const int idx = static_cast<int>(i);
        const auto& entry = store.clipboard[i];
        const bool cardHovered = (view.contentHover.kind == HitKind::ClipboardItem ||
                                  view.contentHover.kind == HitKind::ClipboardToggleSelect ||
                                  view.contentHover.kind == HitKind::ClipboardPinItem ||
                                  view.contentHover.kind == HitKind::ClipboardRemove) &&
                                 view.contentHover.index == idx;
        const D2D1_RECT_F cardRect{10, y, w - 10, y + 48.f};
        brush->SetColor(D2D1::ColorF(entry.selected ? c.selected : (cardHovered ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF(entry.selected ? c.accent : (entry.pinned ? c.pinnedBorder : (cardHovered ? c.secondary : c.border))));
        target->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get(), (entry.selected || entry.pinned) ? 1.4f : 1.f);
        pushZone(cardRect, HitKind::ClipboardItem, idx);

        const D2D1_RECT_F chkRect{18, y + 15, 36, y + 33};
        const bool chkHov = view.contentHover.kind == HitKind::ClipboardToggleSelect && view.contentHover.index == idx;
        const int rank = entry.selected ? store.clipboardSelectionRank(i) : 0;
        checkbox(chkRect, entry.selected, chkHov, HitKind::ClipboardToggleSelect, idx, c, rank);

        const std::wstring preview = singleLineSnippet(entry.text);
        label(preview.c_str(), leftTrim.Get(), {44, y + 6, w - 64, y + 28}, c.primary);
        wchar_t meta[48]{};
        swprintf_s(meta, entry.pinned ? L"Pinned  \u2022  %zu chars" : L"%zu chars", entry.text.size());
        label(meta, smallTrim.Get(), {44, y + 26, w - 64, y + 44}, c.secondary);

        const D2D1_RECT_F pinRect = entry.pinned
            ? D2D1_RECT_F{w - 34, y + 14, w - 14, y + 34}
            : D2D1_RECT_F{w - 58, y + 14, w - 38, y + 34};
        const D2D1_RECT_F remRect{w - 34, y + 14, w - 14, y + 34};
        const bool pinHover = view.contentHover.kind == HitKind::ClipboardPinItem && view.contentHover.index == idx;
        const bool remHover = view.contentHover.kind == HitKind::ClipboardRemove && view.contentHover.index == idx;

        if (entry.pinned || cardHovered || pinHover) {
            brush->SetColor(D2D1::ColorF(entry.pinned ? c.accent : (pinHover ? c.hover : c.surfaceAlt)));
            target->FillRoundedRectangle(D2D1::RoundedRect(pinRect, 4, 4), brush.Get());
            label(L"\uE718", smallIcons.Get(), pinRect, entry.pinned ? c.onAccent : (pinHover ? c.primary : c.secondary));
        }
        pushZone(pinRect, HitKind::ClipboardPinItem, idx);

        if (!entry.pinned) {
            if (cardHovered || remHover) {
                brush->SetColor(D2D1::ColorF(remHover ? c.accent : c.surfaceAlt));
                target->FillRoundedRectangle(D2D1::RoundedRect(remRect, 4, 4), brush.Get());
                label(L"\uE894", smallIcons.Get(), remRect, remHover ? c.onAccent : c.secondary);
            }
            pushZone(remRect, HitKind::ClipboardRemove, idx);
        }
    }
    target->PopAxisAlignedClip();
}

void Renderer::paintNotes(float w, float h, const DropStore& store, const PanelViewState& view,
                          float& scroll, float& maximumScroll) {
    const auto& c = view.colors;
    if (store.notes.empty()) {
        label(L"Notes", title.Get(), {8, h / 2 - 40, w - 8, h / 2 - 6}, c.primary);
        label(L"Drop text, links, or files here to append", caption.Get(),
              {16, h / 2 - 2, w - 16, h / 2 + 28}, c.secondary);
        return;
    }

    label(L"Scratchpad", smallTrim.Get(), {12, 46, 114, 70}, c.secondary);
    button({116, 46, 184, 70}, L"\u2192 Clip", {HitKind::NotesMoveToClipboard, -1}, view);
    button({190, 46, 246, 70}, L"Copy", {HitKind::NotesCopy, -1}, view);
    button({252, 46, w - 10, 70}, L"Clear", {HitKind::NotesClear, -1}, view);

    const float textTop = 78.f;
    const float textBottom = h - (headerHintText(view).empty() ? 8.f : 32.f);
    const float viewHeight = std::max(1.f, textBottom - textTop);

    Ptr<IDWriteTextLayout> layout;
    if (SUCCEEDED(write->CreateTextLayout(store.notes.data(), static_cast<UINT32>(store.notes.size()),
            body.Get(), std::max(1.f, w - 32.f), 10000000.f, &layout))) {
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        maximumScroll = std::max(0.f, metrics.height - viewHeight);
        scroll = std::clamp(scroll, 0.f, maximumScroll);
        target->PushAxisAlignedClip({8, textTop, w - 8, textBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
        brush->SetColor(D2D1::ColorF(c.primary));
        target->DrawTextLayout({16, textTop - scroll}, layout.Get(), brush.Get());
        target->PopAxisAlignedClip();
    }
}

void Renderer::paintPairs(float w, float h, const DropStore& store, const PanelViewState& view,
                          float& scroll, float& maximumScroll) {
    const auto& c = view.colors;
    const float halfW = (w - 28.f) * 0.5f;
    button({10, 46, 10 + halfW, 74}, L"Capture Top 2", {HitKind::PairsCaptureTop2, -1}, view, true);
    if (view.picker.active) {
        button({18 + halfW, 46, w - 10, 74}, L"Cancel Picker", {HitKind::PairsPickCancel, -1}, view);
    } else {
        button({18 + halfW, 46, w - 10, 74}, L"+ Pick Pair", {HitKind::PairsPickToggle, -1}, view);
    }

    const float listBottom = h - (headerHintText(view).empty() ? 8.f : 32.f);

    const auto monitors = enumerateMonitors();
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
        button({10, 156, w - 10, 184}, L"Save Pair", {HitKind::PairsPickSave, -1}, view, true, canSave);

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
        return;
    }

    if (store.pairs.empty()) {
        label(L"No saved window pairs", title.Get(), {12, h / 2 - 20, w - 12, h / 2 + 12}, c.primary);
        label(L"Click 'Capture Top 2' to store your active pair,\nor '+ Pick Pair' to choose any two windows.",
              caption.Get(), {16, h / 2 + 12, w - 16, h / 2 + 64}, c.secondary);
        return;
    }

    const size_t selCount = store.selectedPairCount();
    const bool allSelPinned = store.allSelectedPairsPinned();
    wchar_t countBuf[64]{};
    if (selCount > 0) {
        swprintf_s(countBuf, L"%zu/%zu sel", selCount, store.pairs.size());
    } else {
        swprintf_s(countBuf, L"%zu %s", store.pairs.size(), store.pairs.size() == 1 ? L"pair" : L"pairs");
    }
    label(countBuf, smallTrim.Get(), {12, 80, 116, 104}, selCount > 0 ? c.primary : c.secondary);
    button({120, 80, 174, 104}, allSelPinned ? L"Unpin" : L"Pin",
           {HitKind::PairsPinSelected, -1}, view, allSelPinned, selCount > 0);
    button({180, 80, 240, 104}, L"Invert", {HitKind::PairsInvert, -1}, view);
    button({246, 80, w - 10, 104}, L"Clear", {HitKind::PairsClear, -1}, view);

    const auto live = enumerateOpenWindows();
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
        brush->SetColor(D2D1::ColorF(p.selected ? c.selected : (cardHovered ? c.hover : c.surface)));
        target->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get());
        brush->SetColor(D2D1::ColorF(p.selected ? c.accent : (p.pinned ? c.pinnedBorder : (cardHovered ? c.secondary : c.border))));
        target->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 6, 6), brush.Get(), (p.selected || p.pinned) ? 1.4f : 1.f);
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
}

void Renderer::paint(HWND hwnd, UINT dpi, const PanelViewState& view, const DropStore& store,
                     float& scroll, float& maximumScroll) {
    RECT r{};
    GetClientRect(hwnd, &r);
    const auto pixels = D2D1::SizeU(static_cast<UINT32>(r.right), static_cast<UINT32>(r.bottom));
    if (!pixels.width || !pixels.height) return;
    if (!target) {
        if (FAILED(factory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE),
                D2D1::HwndRenderTargetProperties(hwnd, pixels), &target))) return;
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
            paintShelf(w, h, store, view, scroll, maximumScroll);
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
