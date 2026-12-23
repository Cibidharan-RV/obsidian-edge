#include "AppSettings.h"
#include <dwmapi.h>
#include <algorithm>
#include <cwctype>
#include <vector>

namespace {
UINT32 blendColor(UINT32 base, UINT32 overlay, float alpha) {
    const int br = static_cast<int>((base >> 16) & 0xFF);
    const int bg = static_cast<int>((base >> 8) & 0xFF);
    const int bb = static_cast<int>(base & 0xFF);
    const int or_ = static_cast<int>((overlay >> 16) & 0xFF);
    const int og = static_cast<int>((overlay >> 8) & 0xFF);
    const int ob = static_cast<int>(overlay & 0xFF);
    const auto mix = [&](int a, int b) -> UINT32 {
        return static_cast<UINT32>(std::clamp(static_cast<int>(a + (b - a) * alpha), 0, 255));
    };
    return (mix(br, or_) << 16) | (mix(bg, og) << 8) | mix(bb, ob);
}

std::wstring trimLower(std::wstring s) {
    while (!s.empty() && std::iswspace(s.front())) s.erase(0, 1);
    while (!s.empty() && std::iswspace(s.back())) s.pop_back();
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring keyNameForVk(UINT vk) {
    if (vk >= 'A' && vk <= 'Z') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= '0' && vk <= '9') return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F12) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    switch (vk) {
    case VK_SPACE: return L"Space";
    case VK_TAB: return L"Tab";
    case VK_RETURN: return L"Enter";
    case VK_BACK: return L"Backspace";
    case VK_INSERT: return L"Insert";
    case VK_DELETE: return L"Delete";
    case VK_HOME: return L"Home";
    case VK_END: return L"End";
    case VK_PRIOR: return L"PageUp";
    case VK_NEXT: return L"PageDown";
    case VK_OEM_3: return L"`";
    case VK_OEM_MINUS: return L"-";
    case VK_OEM_PLUS: return L"=";
    case VK_OEM_4: return L"[";
    case VK_OEM_6: return L"]";
    case VK_OEM_5: return L"\\";
    case VK_OEM_1: return L";";
    case VK_OEM_7: return L"'";
    case VK_OEM_COMMA: return L",";
    case VK_OEM_PERIOD: return L".";
    case VK_OEM_2: return L"/";
    default: break;
    }
    wchar_t name[32]{};
    const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), name, 32) > 0) return name;
    return {};
}
}

bool isSystemLightTheme() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value != 0;
    }
    return false;
}

UINT32 readSystemAccentColor() {
    DWORD abgr = 0;
    DWORD size = sizeof(abgr);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM",
            L"AccentColor", RRF_RT_REG_DWORD, nullptr, &abgr, &size) == ERROR_SUCCESS && abgr != 0) {
        const UINT32 r = abgr & 0xFFu;
        const UINT32 g = (abgr >> 8) & 0xFFu;
        const UINT32 b = (abgr >> 16) & 0xFFu;
        return (r << 16) | (g << 8) | b;
    }
    DWORD argb = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque)) && (argb & 0xFFFFFFu) != 0) {
        return argb & 0xFFFFFFu;
    }
    return 0x2563EBu;
}

UINT32 paletteSwatchColor(ColorPalette palette) {
    switch (palette) {
    case ColorPalette::System: return readSystemAccentColor();
    case ColorPalette::Obsidian: return 0xE53935u;
    case ColorPalette::Ocean: return 0x3B82F6u;
    case ColorPalette::Emerald: return 0x10B981u;
    case ColorPalette::Violet: return 0x8B5CF6u;
    case ColorPalette::Amber: return 0xF59E0Bu;
    case ColorPalette::Rose: return 0xEC4899u;
    }
    return 0xE53935u;
}

ThemeColors resolveThemeColors(ThemeMode mode, ColorPalette palette) {
    const bool useLight = (mode == ThemeMode::Light) || (mode == ThemeMode::System && isSystemLightTheme());
    UINT32 accent = paletteSwatchColor(palette);

    // Ensure System accent remains readable against dark/light backgrounds
    const int lum = static_cast<int>(((accent >> 16) & 0xFF) * 299 +
                                     ((accent >> 8) & 0xFF) * 587 +
                                     (accent & 0xFF) * 114) / 1000;
    if (!useLight && lum < 55) accent = blendColor(accent, 0xFFFFFFu, 0.35f);
    if (useLight && lum > 205) accent = blendColor(accent, 0x000000u, 0.30f);

    ThemeColors c;
    c.dark = !useLight;
    c.accent = accent;
    c.accentHover = useLight ? blendColor(accent, 0x000000u, 0.12f) : blendColor(accent, 0xFFFFFFu, 0.14f);
    c.onAccent = (lum > 185 && useLight) ? 0x111114u : 0xFFFFFFu;
    c.success = useLight ? 0x16A34Au : 0x4CAF50u;
    c.renamedTint = useLight ? 0xB45309u : 0xFFD54Fu;
    c.dropTint = useLight ? 0x059669u : 0x34D399u;
    c.autoTint = useLight ? 0x0284C7u : 0x38BDF8u;
    c.createdTint = useLight ? 0xD97706u : 0xFBBF24u;

    if (!useLight) {
        c.background = 0x0B0B0Cu;
        c.border = 0x242429u;
        c.surface = 0x141417u;
        c.surfaceAlt = 0x0E0E11u;
        c.hover = 0x1E1E24u;
        c.primary = 0xF4F4F5u;
        c.secondary = 0x8E8E93u;
        c.selected = blendColor(0x141417u, accent, 0.18f);
        c.pinnedBorder = blendColor(0x242429u, accent, 0.45f);
    } else {
        c.background = 0xF4F4F7u;
        c.border = 0xD2D2DCu;
        c.surface = 0xFFFFFFu;
        c.surfaceAlt = 0xEAEAEFu;
        c.hover = 0xE3E3ECu;
        c.primary = 0x18181Bu;
        c.secondary = 0x60606Au;
        c.selected = blendColor(0xFFFFFFu, accent, 0.14f);
        c.pinnedBorder = blendColor(0xD2D2DCu, accent, 0.50f);
    }
    return c;
}

const wchar_t* themeModeKey(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::System: return L"System";
    case ThemeMode::Dark: return L"Dark";
    case ThemeMode::Light: return L"Light";
    }
    return L"Dark";
}

ThemeMode parseThemeMode(const std::wstring& s) {
    const auto t = trimLower(s);
    if (t == L"light") return ThemeMode::Light;
    if (t == L"system") return ThemeMode::System;
    return ThemeMode::Dark;
}

const wchar_t* paletteKey(ColorPalette palette) {
    switch (palette) {
    case ColorPalette::System: return L"System";
    case ColorPalette::Obsidian: return L"Obsidian";
    case ColorPalette::Ocean: return L"Ocean";
    case ColorPalette::Emerald: return L"Emerald";
    case ColorPalette::Violet: return L"Violet";
    case ColorPalette::Amber: return L"Amber";
    case ColorPalette::Rose: return L"Rose";
    }
    return L"Obsidian";
}

const wchar_t* paletteDisplayName(ColorPalette palette) {
    return paletteKey(palette);
}

ColorPalette parseColorPalette(const std::wstring& s) {
    const auto t = trimLower(s);
    if (t == L"system") return ColorPalette::System;
    if (t == L"ocean" || t == L"blue") return ColorPalette::Ocean;
    if (t == L"emerald" || t == L"green") return ColorPalette::Emerald;
    if (t == L"violet" || t == L"purple") return ColorPalette::Violet;
    if (t == L"amber" || t == L"gold") return ColorPalette::Amber;
    if (t == L"rose" || t == L"pink") return ColorPalette::Rose;
    return ColorPalette::Obsidian;
}

bool parseHotkeyString(const std::wstring& str, HotkeySpec& out) {
    HotkeySpec parsed;
    size_t start = 0;
    while (start < str.size()) {
        const size_t plus = str.find(L'+', start);
        const std::wstring token = trimLower(plus == std::wstring::npos
            ? str.substr(start)
            : str.substr(start, plus - start));
        if (!token.empty()) {
            if (token == L"win" || token == L"super") parsed.modifiers |= MOD_WIN;
            else if (token == L"ctrl" || token == L"control") parsed.modifiers |= MOD_CONTROL;
            else if (token == L"alt") parsed.modifiers |= MOD_ALT;
            else if (token == L"shift") parsed.modifiers |= MOD_SHIFT;
            else if (token == L"space") parsed.vk = VK_SPACE;
            else if (token == L"tab") parsed.vk = VK_TAB;
            else if (token == L"enter" || token == L"return") parsed.vk = VK_RETURN;
            else if (token == L"backspace") parsed.vk = VK_BACK;
            else if (token == L"insert") parsed.vk = VK_INSERT;
            else if (token == L"delete" || token == L"del") parsed.vk = VK_DELETE;
            else if (token == L"home") parsed.vk = VK_HOME;
            else if (token == L"end") parsed.vk = VK_END;
            else if (token == L"pageup" || token == L"pgup") parsed.vk = VK_PRIOR;
            else if (token == L"pagedown" || token == L"pgdn") parsed.vk = VK_NEXT;
            else if (token == L"`" || token == L"~") parsed.vk = VK_OEM_3;
            else if (token.size() >= 2 && token[0] == L'f') {
                const int fn = _wtoi(token.c_str() + 1);
                if (fn >= 1 && fn <= 12) parsed.vk = static_cast<UINT>(VK_F1 + fn - 1);
            } else if (token.size() == 1) {
                const wchar_t ch = static_cast<wchar_t>(std::towupper(token[0]));
                if ((ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9')) parsed.vk = static_cast<UINT>(ch);
            }
        }
        if (plus == std::wstring::npos) break;
        start = plus + 1;
    }
    if (!parsed.valid()) return false;
    out = parsed;
    return true;
}

std::wstring formatHotkeyString(const HotkeySpec& spec) {
    if (!spec.valid()) return L"None";
    std::wstring s;
    auto add = [&](const wchar_t* part) {
        if (!s.empty()) s += L"+";
        s += part;
    };
    if (spec.modifiers & MOD_WIN) add(L"Win");
    if (spec.modifiers & MOD_CONTROL) add(L"Ctrl");
    if (spec.modifiers & MOD_ALT) add(L"Alt");
    if (spec.modifiers & MOD_SHIFT) add(L"Shift");
    const std::wstring key = keyNameForVk(spec.vk);
    if (!key.empty()) add(key.c_str());
    return s;
}

const wchar_t* awakeModeKey(AwakeMode mode) {
    return mode == AwakeMode::AntiIdle ? L"AntiIdle" : L"Power";
}

AwakeMode parseAwakeMode(const std::wstring& s) {
    const auto t = trimLower(s);
    if (t == L"antiidle" || t == L"mouse" || t == L"nudge") return AwakeMode::AntiIdle;
    return AwakeMode::Power;
}
