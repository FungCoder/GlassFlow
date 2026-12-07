#pragma once
#include <windows.h>
#include <exception>
#include <string>

namespace gf {
struct Settings {
    int x = INT_MIN, y = INT_MIN;
    bool topmost = true, locked = false, light = false, autoTheme = true;
    bool opaque = false;
    uint64_t adapter = 0; // 0: physical interfaces; UINT64_MAX: all interfaces.
};
std::wstring executablePath();
std::wstring errorMessage(DWORD code);
std::string toUtf8(const std::wstring& value);
std::wstring exceptionText(const std::exception& error);
bool isElevated();
bool systemLightTheme();
bool systemTransparency();
inline constexpr wchar_t settingsRegistryKey[] = L"Software\\GlassFlow";
Settings loadSettings(const wchar_t* registryKey = settingsRegistryKey);
void saveSettings(const Settings& settings, const wchar_t* registryKey = settingsRegistryKey);
bool startupEnabled();
bool setStartup(bool enabled, std::wstring& error);
bool elevatedStartupEnabled();
bool setElevatedStartup(bool enabled, std::wstring& error);
bool launchElevated(HWND owner, const wchar_t* arguments, std::wstring& error);
void logError(const std::wstring& message);
}
