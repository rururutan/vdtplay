#include "movie.h"
#include <fstream>
#include <iostream>

// Tiny two-color MACS schedule. Only plane zero changes. The other three
// planes always keep the previous contents of the active page.
int main() {
    std::vector<BYTE> file(14);
    memcpy(file.data(), "MACSDATA", 8);
    file[8] = 1;
    auto word = [&](int value) {
        file.push_back(BYTE(value >> 8));
        file.push_back(BYTE(value));
    };
    auto reference = [&](int command) {
        word(command);
        word(0);
        auto pos = file.size();
        word(0);
        return pos;
    };
    auto bindAddress = [&](size_t pos) {
        file[pos + 1] = BYTE(file.size() - 14);
    };
    auto wait = [&] { word(2); word(1); };
    auto flip = [&] { word(5); wait(); };

    word(1);
    auto palette = reference(7);
    auto first = reference(3);
    flip(); // The display is initially off.
    word(8);
    wait(); // Page 1, white except for byte 1 on line 2.
    flip(); // Page 0, still black.
    auto delta = reference(3);
    flip(); // Page 1 retains its original image outside the patch.
    word(4); word(0); word(0);
    word(6); // Copy page 1 to page 0, even though page 0 is visible.
    wait();
    auto clear = reference(3);
    wait(); // Page 0 is now black.
    flip(); // Both page selectors toggle to 1.
    word(0);

    bindAddress(palette);
    word(2); word(0); word(0xffff);
    auto finish = [&] {
        for (int i = 0; i < 3; ++i)
            file.insert(file.end(), {2, 6, 0}); // Keep an entire bitplane.
        file.push_back(0);
    };
    bindAddress(first);
    file.insert(file.end(), {0x0a, 246,              // two all-one lines
                             0x22, 252, 1, 0,       // all ones, patch byte 1
                             6, 253});
    finish();
    bindAddress(delta);
    file.insert(file.end(), {0x12, 252, 0, 0, 6, 255});
    finish();
    bindAddress(clear);
    file.insert(file.end(), {0x18, 0x18, 0x18, 6, 253});
    finish();

    file[13] = BYTE(file.size());
    const auto path = std::filesystem::path("macs-page-test.mcs");
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(file.data()), file.size());
    auto movie = loadMovie(path);
    std::filesystem::remove(path);
    if (movie.frames.size() != 7)
        return 1;
    for (int i = 0; i < 7; ++i) {
        for (int p = 0; p < 65536; ++p) {
            int y = p / 256, x = p % 256;
            bool white = (i == 1 || i == 3 || i == 4 || i == 6) && y < 3;
            if ((y == 2 && x >= 8 && x < 16) || (i >= 3 && y == 0 && x < 8))
                white = false;
            if (movie.frames[i].pixels[p] != (white ? 0xffffffu : 0u)) {
                std::cerr << "Frame " << i << " at (" << x << ", " << y << ")\n";
                return 2;
            }
        }
    }
}
