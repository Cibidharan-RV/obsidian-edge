#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

enum class ThemeMode { System, Dark, Light };
enum class ColorPalette { System, Obsidian, Ocean, Emerald, Violet, Amber, Rose };
enum class AwakeMode { Power, AntiIdle };

struct ThemeColors {
    UINT32 background{};
    UINT32 border{};
    UINT32 surface{};
    UINT32 surfaceAlt{};
    UINT32 hover{};
    UINT32 selected{};
    UINT32 pinnedBorder{};
    UINT32 primary{};
    UINT32 secondary{};
    UINT32 accent{};
    UINT32 accentHover{};
    UINT32 onAccent{};
    UINT32 renamedTint{};
    UINT32 dropTint{};
    UINT32 autoTint{};
    UINT32 createdTint{};
    UINT32 success{};
    bool dark{true};
};

struct HotkeySpec {
    UINT modifiers{}; // MOD_ALT, MOD_CONTROL, MOD_SHIFT, MOD_WIN
    UINT vk{};
    bool valid() const { return vk != 0; }
    bool operator==(const HotkeySpec&) const = default;
};

bool isSystemLightTheme();
UINT32 readSystemAccentColor();
ThemeColors resolveThemeColors(ThemeMode mode, ColorPalette palette);

const wchar_t* themeModeKey(ThemeMode mode);
ThemeMode parseThemeMode(const std::wstring& s);

const wchar_t* paletteKey(ColorPalette palette);
const wchar_t* paletteDisplayName(ColorPalette palette);
UINT32 paletteSwatchColor(ColorPalette palette);
ColorPalette parseColorPalette(const std::wstring& s);

bool parseHotkeyString(const std::wstring& str, HotkeySpec& out);
std::wstring formatHotkeyString(const HotkeySpec& spec);

const wchar_t* awakeModeKey(AwakeMode mode);
AwakeMode parseAwakeMode(const std::wstring& s);
