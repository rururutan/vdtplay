#pragma once
#include <windows.h>
#include <filesystem>

enum class Appearance { System, Dark, Light };
struct Preferences {
    Appearance appearance = Appearance::System;
    bool fixed = false;
    int zoom = 3;
    bool loop = false;
    POINT position{CW_USEDEFAULT, CW_USEDEFAULT};
};

std::filesystem::path settingsPath();
Preferences loadPreferences(const std::filesystem::path &path);
bool savePreferences(const std::filesystem::path &path, const Preferences &prefs);
bool editPreferences(HWND owner, BOOL dark, Preferences &prefs, const std::filesystem::path &path);
