#pragma once
#include <cstdint>
#include <filesystem>
#include <windows.h>

#include <objidl.h>

#include <gdiplus.h>

#include <vector>


using ImageData = std::vector<uint32_t>;
struct Frame {
    int tick;
    ImageData pixels;
};
struct Movie {
    int width = 128, height = 120, ticks = 0, rate = 0, channels = 1;
    std::vector<Frame> frames;
    std::vector<short> audio;
};
Movie loadMovie(const std::filesystem::path &path);
struct GraphicsRuntime {
    ULONG_PTR token{};
    GraphicsRuntime() {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&token, &input, nullptr);
    }
    ~GraphicsRuntime() { Gdiplus::GdiplusShutdown(token); }
};
