#include "settings.h"
#include "resource.h"
#include <dwmapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <winrt/Windows.Data.Json.h>
#include <fstream>
#include <cmath>

using namespace winrt::Windows::Data::Json;

std::filesystem::path settingsPath() {
    PWSTR root = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &root)))
        return {};
    std::filesystem::path path(root);
    CoTaskMemFree(root);
    return path / L"VDTplay" / L"settings.json";
}

Preferences loadPreferences(const std::filesystem::path &path) {
    try {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        auto size = input.tellg();
        if (size <= 0 || size > 65536)
            return {};
        std::string data(size_t(size), '\0');
        if (!input.seekg(0).read(data.data(), size))
            return {};
        auto json = JsonObject::Parse(winrt::to_hstring(data));
        Preferences prefs;
        auto theme = json.GetNamedString(L"theme", L"system");
        if (theme == L"dark")
            prefs.appearance = Appearance::Dark;
        else if (theme == L"light")
            prefs.appearance = Appearance::Light;
        prefs.fixed = json.GetNamedString(L"position", L"os") == L"fixed";
        double zoom = json.GetNamedNumber(L"zoom", 3);
        if (zoom >= 1 && zoom <= 4 && zoom == std::floor(zoom))
            prefs.zoom = int(zoom);
        prefs.loop = json.GetNamedBoolean(L"loop", false);
        double x = json.GetNamedNumber(L"x", CW_USEDEFAULT);
        double y = json.GetNamedNumber(L"y", CW_USEDEFAULT);
        if (prefs.fixed && std::abs(x) < 1000000 && std::abs(y) < 1000000)
            prefs.position = {LONG(x), LONG(y)};
        return prefs;
    } catch (const winrt::hresult_error &) {
        return {};
    }
}

bool savePreferences(const std::filesystem::path &path, const Preferences &prefs) {
    if (path.empty())
        return false;
    try {
        JsonObject json;
        auto theme = prefs.appearance == Appearance::Dark    ? L"dark"
                     : prefs.appearance == Appearance::Light ? L"light"
                                                             : L"system";
        json.SetNamedValue(L"theme", JsonValue::CreateStringValue(theme));
        json.SetNamedValue(L"zoom", JsonValue::CreateNumberValue(prefs.zoom));
        json.SetNamedValue(L"loop", JsonValue::CreateBooleanValue(prefs.loop));
        json.SetNamedValue(L"position", JsonValue::CreateStringValue(prefs.fixed ? L"fixed" : L"os"));
        if (prefs.fixed && prefs.position.x != CW_USEDEFAULT) {
            json.SetNamedValue(L"x", JsonValue::CreateNumberValue(prefs.position.x));
            json.SetNamedValue(L"y", JsonValue::CreateNumberValue(prefs.position.y));
        }
        std::filesystem::create_directories(path.parent_path());
        auto temp = path;
        temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        output << winrt::to_string(json.Stringify()) << '\n';
        output.close();
        if (output && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
            return true;
        DeleteFileW(temp.c_str());
    } catch (const winrt::hresult_error &) {
        return false;
    } catch (const std::filesystem::filesystem_error &) {
        return false;
    }
    return false;
}

namespace {
struct Dialog {
    BOOL dark;
    Preferences &prefs;
    const std::filesystem::path &path;
    HBRUSH background;
};

INT_PTR CALLBACK dialogProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto state = reinterpret_cast<Dialog *>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<Dialog *>(lp);
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &state->dark, sizeof(BOOL));
        if (state->dark) {
            for (int id = IDC_SYSTEM; id <= IDC_LOOP_ON; ++id)
                SetWindowTheme(GetDlgItem(hwnd, id), L"", L"");
        }
        CheckRadioButton(hwnd, IDC_SYSTEM, IDC_LIGHT, IDC_SYSTEM + int(state->prefs.appearance));
        CheckRadioButton(hwnd, IDC_OS, IDC_FIXED, state->prefs.fixed ? IDC_FIXED : IDC_OS);
        CheckRadioButton(hwnd, IDC_ZOOM1, IDC_ZOOM4, IDC_ZOOM1 + state->prefs.zoom - 1);
        CheckRadioButton(hwnd, IDC_LOOP_OFF, IDC_LOOP_ON, state->prefs.loop ? IDC_LOOP_ON : IDC_LOOP_OFF);
        return TRUE;
    }
    if (!state)
        return FALSE;
    if (message == WM_DRAWITEM && (wp == IDOK || wp == IDCANCEL)) {
        const auto &item = *reinterpret_cast<DRAWITEMSTRUCT *>(lp);
        const HDC dc = item.hDC;
        int saved = SaveDC(dc);
        auto rect = item.rcItem;
        const bool dark = state->dark;
        const bool primary = wp == IDOK;
        auto color = primary ? (dark ? RGB(117, 226, 204) : RGB(0, 108, 95))
                             : (dark ? RGB(46, 51, 63) : RGB(231, 236, 244));
        int unit = MulDiv(2, GetDpiForWindow(hwnd), 96);
        FillRect(dc, &rect, state->background);
        if (item.itemState & ODS_SELECTED)
            InflateRect(&rect, -unit, -unit);
        SelectObject(dc, GetStockObject(NULL_PEN));
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, color);
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, unit * 7, unit * 7);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, primary == dark ? RGB(26, 34, 48) : RGB(235, 239, 248));
        wchar_t label[32]{};
        GetWindowTextW(item.hwndItem, label, 32);
        DrawTextW(dc, label, -1, &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
            InflateRect(&rect, -unit * 2, -unit * 2);
            DrawFocusRect(dc, &rect);
        }
        RestoreDC(dc, saved);
        return TRUE;
    }
    if (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC || message == WM_CTLCOLORBTN) {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetBkMode(dc, TRANSPARENT);
        SetBkColor(dc, state->dark ? RGB(28, 31, 39) : RGB(250, 251, 254));
        SetTextColor(dc, state->dark ? RGB(235, 239, 248) : RGB(26, 34, 48));
        return reinterpret_cast<INT_PTR>(state->background);
    }
    if (message == WM_COMMAND && LOWORD(wp) == IDOK) {
        auto next = state->prefs;
        next.appearance = IsDlgButtonChecked(hwnd, IDC_DARK)    ? Appearance::Dark
                          : IsDlgButtonChecked(hwnd, IDC_LIGHT) ? Appearance::Light
                                                                : Appearance::System;
        next.fixed = IsDlgButtonChecked(hwnd, IDC_FIXED) != 0;
        for (int id = IDC_ZOOM1; id <= IDC_ZOOM4; ++id)
            if (IsDlgButtonChecked(hwnd, id))
                next.zoom = id - IDC_ZOOM1 + 1;
        next.loop = IsDlgButtonChecked(hwnd, IDC_LOOP_ON) != 0;
        if (!savePreferences(state->path, next)) {
            MessageBoxW(hwnd, L"設定ファイルを保存できません。保存先を確認してください。", L"VDTplay",
                        MB_ICONWARNING);
            return TRUE;
        }
        state->prefs = next;
        EndDialog(hwnd, IDOK);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
} // namespace

bool editPreferences(HWND owner, BOOL dark, Preferences &prefs, const std::filesystem::path &path) {
    Dialog state{dark, prefs, path, CreateSolidBrush(dark ? RGB(28, 31, 39) : RGB(250, 251, 254))};
    auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS), owner,
                                  dialogProc, reinterpret_cast<LPARAM>(&state));
    DeleteObject(state.background);
    return result == IDOK;
}
