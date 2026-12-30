#include "settings.h"
#include "resource.h"
#include "movie.h"
#include <fstream>
#include <iostream>
#include <roapi.h>

namespace {
bool accept;
void CALLBACK driveDialog(HWND, UINT, UINT_PTR timer, DWORD) {
    HWND dlg = GetActiveWindow();
    if (!dlg || !GetDlgItem(dlg, IDC_SYSTEM))
        return;
    KillTimer(nullptr, timer);
    CheckRadioButton(dlg, IDC_SYSTEM, IDC_LIGHT, accept ? IDC_DARK : IDC_LIGHT);
    CheckRadioButton(dlg, IDC_OS, IDC_FIXED, accept ? IDC_FIXED : IDC_OS);
    CheckRadioButton(dlg, IDC_ZOOM1, IDC_ZOOM4, accept ? IDC_ZOOM4 : IDC_ZOOM1);
    CheckRadioButton(dlg, IDC_LOOP_OFF, IDC_LOOP_ON, accept ? IDC_LOOP_ON : IDC_LOOP_OFF);
    if (GetEnvironmentVariableW(L"VDT_DUMP", nullptr, 0)) {
        RECT rect;
        GetWindowRect(dlg, &rect);
        HDC ref = GetDC(dlg), dc = CreateCompatibleDC(ref);
        auto bmp = CreateCompatibleBitmap(ref, rect.right - rect.left, rect.bottom - rect.top);
        auto old = SelectObject(dc, bmp);
        SendMessageW(dlg, WM_PRINT, WPARAM(dc), PRF_CLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
        SelectObject(dc, old);
        CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
        Gdiplus::Bitmap(bmp, nullptr).Save(accept ? L"settings-dark.png" : L"settings-light.png", &png);
        DeleteObject(bmp);
        DeleteDC(dc);
        ReleaseDC(dlg, ref);
    }
    SendMessageW(dlg, WM_COMMAND, accept ? IDOK : IDCANCEL, 0);
}
int check() {
    GraphicsRuntime graphics;
    auto path = std::filesystem::current_path() /
                (L"test-settings-" + std::to_wstring(GetCurrentProcessId()) + L".json");
    std::cerr << "Checking invalid JSON fallback\n";
    std::ofstream(path) << "{broken";
    auto prefs = loadPreferences(path);
    if (prefs.fixed || prefs.appearance != Appearance::System || prefs.zoom != 3 || prefs.loop)
        return 1;
    std::cerr << "Checking invalid zoom fallback\n";
    std::ofstream(path) << R"({"theme":"light","zoom":9})";
    prefs = loadPreferences(path);
    if (prefs.zoom != 3 || prefs.loop || prefs.appearance != Appearance::Light)
        return 7;
    prefs.position = {-720, 160};
    for (bool ok : {true, false}) {
        accept = ok;
        std::cerr << (ok ? "Checking OK\n" : "Checking Cancel\n");
        if (!SetTimer(nullptr, 0, 50, driveDialog))
            return 8;
        if (editPreferences(nullptr, ok, prefs, path) != ok)
            return 2;
        std::cerr << "Checking saved preferences\n";
        auto saved = loadPreferences(path);
        if (!saved.fixed || saved.appearance != Appearance::Dark || saved.position.x != -720 ||
            saved.position.y != 160 || prefs.appearance != Appearance::Dark || !prefs.fixed ||
            saved.zoom != 4 || !saved.loop || prefs.zoom != 4 || !prefs.loop)
            return 3;
    }
    std::cerr << "Checking OS placement save and reload\n";
    prefs.fixed = false;
    prefs.appearance = Appearance::Light;
    if (!savePreferences(path, prefs))
        return 4;
    auto saved = loadPreferences(path);
    std::filesystem::remove(path);
    return saved.position.x == CW_USEDEFAULT && !saved.fixed && saved.appearance == Appearance::Light
               ? 0
               : 5;
}
} // namespace
int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto hr = RoInitialize(RO_INIT_SINGLETHREADED);
    if (FAILED(hr)) {
        std::cerr << "RoInitialize failed: " << std::hex << hr << '\n';
        return 6;
    }
    int result = check();
    if (result)
        std::cerr << "Settings check failed with code " << result << '\n';
    RoUninitialize();
    return result;
}
