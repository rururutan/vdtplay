#include "movie.h"
#include "settings.h"
#include <roapi.h>
#include <algorithm>
#include <commdlg.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <optional>
#include <shellapi.h>
#include <string>
#include <windowsx.h>

namespace {
HWND window;
Preferences prefs;
std::filesystem::path configPath;
Movie movie;
std::wstring name;
int zoom = 3, dpi = 96;
BOOL dark = TRUE;
bool playing = false, muted = false, loop = false, drag = false, resume = false;
bool autoPlay = true, closeAtEnd = false;
std::optional<int> commandZoom;
std::optional<bool> commandLoop;
bool parseArgs(int argc, const wchar_t *const *argv, std::wstring &file) {
    bool options = true;
    for (int i = 1; i < argc; ++i) {
        const wchar_t *arg = argv[i];
        if (!options || arg[0] != L'-') {
            if (!file.empty() || !*arg)
                return false;
            file = arg;
        } else if (!wcscmp(arg, L"--"))
            options = false;
        else if (!_wcsicmp(arg, L"-open"))
            autoPlay = false;
        else if (!_wcsicmp(arg, L"-play"))
            autoPlay = true;
        else if (!_wcsicmp(arg, L"-close"))
            closeAtEnd = true;
        else if (!_wcsicmp(arg, L"-loop"))
            commandLoop = true;
        else if (!_wcsicmp(arg, L"-noloop"))
            commandLoop = false;
        else if (arg[1] >= L'1' && arg[1] <= L'4' && !arg[2])
            commandZoom = arg[1] - L'0';
        else
            return false;
    }
    return true;
}
ULONGLONG origin = 0;
int pos = 0;
HWAVEOUT device{};
WAVEHDR buffer{};
int px(int n) { return MulDiv(n, dpi, 96); }
int duration() { return movie.ticks * 1000 / 60; }
void repaint() { InvalidateRect(window, nullptr, FALSE); }
void stopAudio() {
    if (!device)
        return;
    waveOutReset(device);
    waveOutUnprepareHeader(device, &buffer, sizeof buffer);
    waveOutClose(device);
    device = nullptr;
}
void play(bool start) {
    stopAudio();
    playing = start && duration() > 0;
    if (!playing) {
        repaint();
        return;
    }
    if (pos >= duration())
        pos = 0;
    origin = GetTickCount64() - pos;
    size_t offset = size_t(pos) * movie.rate / 1000 * movie.channels;
    if (!muted && offset < movie.audio.size()) {
        WORD c = WORD(movie.channels);
        DWORD rate = movie.rate;
        WAVEFORMATEX fmt{WAVE_FORMAT_PCM, c, rate, rate * c * 2, WORD(c * 2), 16, 0};
        if (!waveOutOpen(&device, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL)) {
            buffer = {};
            buffer.lpData = (char *)(movie.audio.data() + offset);
            buffer.dwBufferLength = DWORD((movie.audio.size() - offset) * 2);
            if (waveOutPrepareHeader(device, &buffer, sizeof buffer) ||
                waveOutWrite(device, &buffer, sizeof buffer))
                stopAudio();
        }
    }
    repaint();
}
void theme() {
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    repaint();
}
void systemTheme() {
    DWORD light = 0, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    dark = prefs.appearance == Appearance::System ? !light : prefs.appearance == Appearance::Dark;
    theme();
}
void resize() {
    if (!IsZoomed(window)) {
        RECT r{0, 0, std::max(px(550), movie.width * zoom + px(48)),
               std::max(px(390), movie.height * zoom + px(160))};
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi);
        RECT area = mi.rcWork, old;
        GetWindowRect(window, &old);
        int w = std::min(r.right - r.left, area.right - area.left);
        int h = std::min(r.bottom - r.top, area.bottom - area.top);
        SetWindowPos(window, nullptr, std::clamp(old.left, area.left, area.right - w),
                     std::clamp(old.top, area.top, area.bottom - h), w, h, SWP_NOZORDER);
    }
    repaint();
}
void openFile(const std::filesystem::path &path) {
    try {
        auto next = loadMovie(path);
        play(false);
        movie = std::move(next);
        name = path.filename().wstring();
        pos = 0;
        resize();
        play(autoPlay);
    } catch (const std::exception &) {
        MessageBoxW(window, L"ファイルを読み込めません。形式、サイズ、破損の有無を確認してください。",
                    L"VDTplay", MB_ICONWARNING);
    }
}
void choose() {
    wchar_t file[32768]{};
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.hwndOwner = window;
    of.lpstrFile = file;
    of.nMaxFile = 32768;
    of.lpstrFilter = L"X68000 動画 (VDT / V16 / VPK / SVD / SVX / MCS / CGA / VTR)"
                     L"\0*.vdt;*.v16;*.vpk;*.svd;*.svx;*.mcs;*.cga;*.vtr\0すべてのファイル\0*.*\0";
    of.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&of))
        openFile(file);
}
enum Action { Open, Settings, Play, Stop, Mute, Loop, One, Two, Three, Four, Seek, Total };
RECT boxes[Total];
void layout(int w, int h) {
    boxes[Open] = {px(16), px(8), px(54), px(44)};
    boxes[Settings] = {w - px(54), px(8), w - px(16), px(44)};
    for (int i = Play; i <= Four; i++) {
        int x = i < One ? px(16 + 44 * (i - Play)) : w - px(16 + 42 * (Four - i + 1));
        boxes[i] = {x, h - px(49), x + px(38), h - px(13)};
    }
    boxes[Seek] = {px(20), h - px(84), w - px(20), h - px(54)};
}
void paint(HDC target = nullptr) {
    PAINTSTRUCT ps;
    HDC screen = target ? target : BeginPaint(window, &ps);
    RECT client;
    GetClientRect(window, &client);
    int w = client.right, h = client.bottom;
    layout(w, h);
    HDC dc = CreateCompatibleDC(screen);
    auto bitmap = CreateCompatibleBitmap(screen, w, h);
    auto old = SelectObject(dc, bitmap);
    auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
    auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    COLORREF panel = dark ? RGB(28, 31, 39) : RGB(250, 251, 254);
    COLORREF surface = dark ? RGB(46, 51, 63) : RGB(231, 236, 244);
    COLORREF ink = dark ? RGB(235, 239, 248) : RGB(26, 34, 48);
    COLORREF accent = dark ? RGB(117, 226, 204) : RGB(0, 108, 95);
    auto box = [&](RECT r, COLORREF color, int radius = 0) {
        SetDCBrushColor(dc, color);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, px(radius), px(radius));
    };
    auto label = [&](RECT r, const wchar_t *str, COLORREF color, int size = 14, bool icon = false) {
        auto font = CreateFontW(-px(size), 0, 0, 0, FW_MEDIUM, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                CLEARTYPE_QUALITY, 0, icon ? L"Segoe Fluent Icons" : L"Yu Gothic UI");
        auto prev = SelectObject(dc, font);
        SetTextColor(dc, color);
        DrawTextW(dc, str, -1, &r,
                  DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, prev);
        DeleteObject(font);
    };
    box(client, panel);
    RECT view{0, px(52), w, h - px(88)};
    box(view, dark ? RGB(13, 15, 20) : RGB(215, 223, 235));
    if (movie.frames.empty()) {
        int mid = (view.top + view.bottom) / 2;
        label({0, mid - px(50), w, mid}, L"VDTplay", ink, 32);
        label({0, mid, w, mid + px(36)}, L"VDT・V16・VPK・SVD・SVX・MCS・CGA・VTR をここにドロップ", ink, 15);
    } else {
        auto it = std::upper_bound(movie.frames.begin(), movie.frames.end(), pos * 60LL / 1000,
                                   [](long long t, const Frame &f) { return t < f.tick; });
        const auto &frame = *(it - 1);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), movie.width, -movie.height, 1, 32, BI_RGB};
        double scale = std::min(
            {double(zoom), double(w) / movie.width, double(view.bottom - view.top) / movie.height});
        int dw = int(movie.width * scale), dh = int(movie.height * scale);
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, (w - dw) / 2, (view.top + view.bottom - dh) / 2, dw, dh, 0, 0, movie.width,
                      movie.height, frame.pixels.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    }
    label({px(64), 0, w - px(64), px(52)}, name.empty() ? L"X68000  /  MOVIE PLAYER" : name.c_str(), ink,
          15);
    const wchar_t *captions[] = {L"\uE8DA",
                                 L"\uE713",
                                 playing ? L"\uE769" : L"\uE768",
                                 L"\uE71A",
                                 muted ? L"\uE74F" : L"\uE767",
                                 L"\uE8EE",
                                 L"1×",
                                 L"2×",
                                 L"3×",
                                 L"4×"};
    for (int i = 0; i < Seek; i++) {
        bool selected = i == One + zoom - 1 || i == Play || (i == Loop && loop);
        box(boxes[i], selected ? accent : surface, 14);
        bool symbol = i < One;
        label(boxes[i], captions[i], selected ? panel : ink, symbol ? 17 : 14, symbol);
    }
    wchar_t time[64];
    int s = pos / 1000, t = duration() / 1000;
    swprintf_s(time, L"%d:%02d  /  %d:%02d", s / 60, s % 60, t / 60, t % 60);
    label({boxes[Loop].right, h - px(49), boxes[One].left, h - px(13)}, time, ink);
    int y = h - px(69), left = boxes[Seek].left, right = boxes[Seek].right;
    int x = left + MulDiv(right - left, pos, std::max(1, duration()));
    box({left, y - px(2), right, y + px(2)}, surface, 4);
    box({left, y - px(2), x, y + px(2)}, accent, 4);
    box({x - px(6), y - px(6), x + px(6), y + px(6)}, accent, 12);
    BitBlt(screen, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    if (!target)
        EndPaint(window, &ps);
}
void action(int a) {
    if (a == Open)
        choose();
    else if (a == Settings) {
        auto previous = prefs;
        if (editPreferences(window, dark, prefs, configPath)) {
            if (!commandLoop.has_value() && prefs.loop != previous.loop)
                loop = prefs.loop;
            if (!commandZoom && prefs.zoom != previous.zoom) {
                zoom = prefs.zoom;
                resize();
            }
            systemTheme();
        }
    } else if (a == Play) {
        if (movie.frames.empty())
            choose();
        else
            play(!playing);
    } else if (a == Stop) {
        pos = 0;
        play(false);
    } else if (a == Loop) {
        loop = !loop;
        repaint();
    } else if (a == Mute) {
        muted = !muted;
        play(playing);
    } else if (a >= One && a <= Four) {
        zoom = a - One + 1;
        resize();
    }
}
void seek(int x) {
    auto r = boxes[Seek];
    pos = MulDiv(std::clamp<LONG>(x, r.left, r.right) - r.left, duration(), r.right - r.left);
    repaint();
}
LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        window = hwnd;
        dpi = GetDpiForWindow(hwnd);
        systemTheme();
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, 1, 15, nullptr);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize = {px(528), px(300)};
        return 0;
    case WM_DPICHANGED: {
        dpi = HIWORD(wp);
        auto r = (RECT *)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER);
        return 0;
    }
    case WM_MOVE:
        if (!IsIconic(hwnd) && !IsZoomed(hwnd)) {
            RECT rect;
            if (GetWindowRect(hwnd, &rect))
                prefs.position = {rect.left, rect.top};
        }
        return 0;
    case WM_SETTINGCHANGE:
        if (window)
            systemTheme();
        return 0;
    case WM_DROPFILES: {
        wchar_t file[32768]{};
        DragQueryFileW((HDROP)wp, 0, file, 32768);
        DragFinish((HDROP)wp);
        openFile(file);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE)
            return SendMessageW(hwnd, WM_CLOSE, 0, 0);
        if (wp >= '1' && wp <= '4')
            action(One + int(wp) - '1');
        if (wp == VK_OEM_COMMA && GetKeyState(VK_CONTROL) < 0)
            action(Settings);
        if (wp == 'O')
            action(Open);
        if (wp == 'M')
            action(Mute);
        if (wp == 'L')
            action(Loop);
        if (wp == VK_SPACE)
            action(Play);
        if (wp == VK_HOME)
            action(Stop);
        if (wp == VK_LEFT || wp == VK_RIGHT) {
            pos = std::clamp(pos + (wp == VK_RIGHT ? 1000 : -1000), 0, duration());
            play(playing && pos < duration());
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        for (int i = 0; i < Total; i++)
            if (PtInRect(&boxes[i], pt)) {
                if (i == Seek) {
                    resume = playing;
                    play(false);
                    drag = true;
                    SetCapture(hwnd);
                    seek(pt.x);
                } else
                    action(i);
                break;
            }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (drag)
            seek(GET_X_LPARAM(lp));
        return 0;
    case WM_LBUTTONUP:
        if (drag)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        if (drag) {
            drag = false;
            play(resume && pos < duration());
        }
        return 0;
    case WM_TIMER:
        if (playing) {
            pos = int(GetTickCount64() - origin);
            if (pos >= duration()) {
                pos = duration();
                play(loop);
                if (!loop && closeAtEnd) {
                    DestroyWindow(hwnd);
                    return 0;
                }
            }
            repaint();
        }
        return 0;
    case WM_PRINT:
    case WM_PRINTCLIENT:
        paint((HDC)wp);
        return 0;
    case WM_PAINT:
        paint();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        stopAudio();
        if (prefs.fixed && !configPath.empty())
            savePreferences(configPath, prefs);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring file;
    bool valid = args && parseArgs(argc, args, file);
    LocalFree(args);
    if (!valid) {
        MessageBoxW(nullptr,
                    L"引数を確認してください。動画は1本指定できます。\n\n"
                    L"VDTplay.exe [-open | -play] [-close] [-loop | -noloop] [-1 | -2 | -3 | -4] [ファイル]",
                    L"VDTplay", MB_ICONWARNING);
        return 2;
    }
    const HRESULT initialized = RoInitialize(RO_INIT_SINGLETHREADED);
    struct Runtime {
        HRESULT hr;
        ~Runtime() {
            if (SUCCEEDED(hr))
                RoUninitialize();
        }
    } runtime{initialized};
#ifndef CHECK_UI
    configPath = settingsPath();
    prefs = loadPreferences(configPath);
#else
    prefs.zoom = 2;
    prefs.loop = file.empty();
#endif
    zoom = commandZoom.value_or(prefs.zoom);
    loop = commandLoop.value_or(prefs.loop);
#ifdef CHECK_UI
    if (file.empty())
        return zoom == 2 && !loop && prefs.loop ? 0 : 7;
#endif
    GraphicsRuntime graphics;
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpszClassName = L"VDTplayWindow";
    cls.lpfnWndProc = proc;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    cls.hCursor = LoadCursor(nullptr, IDC_ARROW);
    cls.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassW(&cls);
    if (!CreateWindowW(cls.lpszClassName, L"VDTplay", WS_OVERLAPPEDWINDOW, prefs.position.x,
                       prefs.position.y, 640, 540, nullptr, nullptr, instance, nullptr))
        return 1;
    resize();
#ifdef CHECK_UI
    muted = true;
    openFile(file);
    if (autoPlay) {
        if (!playing)
            return 8;
        SendMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
        return IsWindow(window) ? 9 : 0;
    }
    if (playing || pos != 0 || movie.frames.empty() || zoom != 4 || !loop || !closeAtEnd)
        return 3;
    pos = 2200;
    for (int factor = 1; factor <= 4; ++factor) {
        dark = factor % 2 == 0;
        action(One + factor - 1);
        RECT r;
        GetClientRect(window, &r);
        HDC screen = GetDC(window);
        HDC dc = CreateCompatibleDC(screen);
        auto bmp = CreateCompatibleBitmap(screen, r.right, r.bottom);
        auto old = SelectObject(dc, bmp);
        paint(dc);
        int left = (r.right - movie.width * factor) / 2;
        int top = (px(52) + r.bottom - px(88) - movie.height * factor) / 2;
        auto &frame = movie.frames[pos * 60 / 4000];
        for (int y = 0; y < movie.height; y += 9)
            for (int x = 0; x < movie.width; x += 7) {
                auto c = frame.pixels[y * movie.width + x];
                if (GetPixel(dc, left + x * factor, top + y * factor) != RGB(c >> 16, c >> 8, c))
                    return 2;
            }
        SelectObject(dc, old);
        if (GetEnvironmentVariableW(L"VDT_DUMP", nullptr, 0)) {
            CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
            Gdiplus::Bitmap(bmp, nullptr).Save(L"ui.png", &png);
        }
        DeleteObject(bmp);
        DeleteDC(dc);
        ReleaseDC(window, screen);
    }
    action(Play);
    origin = GetTickCount64() - duration();
    SendMessageW(window, WM_TIMER, 1, 0);
    if (!playing || pos != 0 || !IsWindow(window))
        return 4;
    action(Loop);
    action(Stop);
    if (!IsWindow(window) || playing)
        return 5;
    action(Play);
    origin = GetTickCount64() - duration();
    SendMessageW(window, WM_TIMER, 1, 0);
    return IsWindow(window) ? 6 : 0;
#endif
    ShowWindow(window, show);
    if (!file.empty())
        openFile(file);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
