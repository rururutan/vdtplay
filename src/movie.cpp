#include "movie.h"
#include <algorithm>
#include <source_location>
#include <array>
#include <cmath>
#include <fstream>
#include <shlwapi.h>
#include <span>
#include <wrl/client.h>

namespace {
using Bytes = std::span<const BYTE>;
void require(bool ok, std::source_location loc = std::source_location::current()) {
    if (!ok)
        throw std::runtime_error("Invalid or unsupported movie data at line " +
                                 std::to_string(loc.line()));
}
struct Reader {
    Bytes data;
    Bytes take(size_t n) {
        require(n <= data.size());
        auto r = data.first(n);
        data = data.subspan(n);
        return r;
    }
    int byte() { return take(1)[0]; }
    int word() {
        auto p = take(2);
        return p[0] * 256 + p[1];
    }
    int number() {
        int h = word();
        require(h < 32768);
        return h * 65536 + word();
    }
};
uint32_t rgb(int w) {
    auto channel = [w](int shift) { return (((w >> shift) & 31) * 2 + (w & 1)) * 255 / 63; };
    return (channel(6) << 16) | (channel(11) << 8) | channel(1);
}

struct Adpcm {
    int level = 0, index = 0;
    short sample(int n) {
        static constexpr int changes[] = {-1, -1, -1, -1, 2, 4, 6, 8};
        static constexpr int steps[] = {
            16,  17,  19,  21,  23,  25,  28,  31,  34,  37,  41,   45,   50,   55,   60,  66,  73,
            80,  88,  97,  107, 118, 130, 143, 157, 173, 190, 209,  230,  253,  279,  307, 337, 371,
            408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552};
        int s = steps[index];
        int d = s / 8 + ((n & 1) ? s / 4 : 0) + ((n & 2) ? s / 2 : 0) + ((n & 4) ? s : 0);
        level = std::clamp(level + ((n & 8) ? -d : d), -2048, 2047);
        index = std::clamp(index + changes[n & 7], 0, 48);
        return short(level * 16);
    }
    void append(Movie &m, Bytes src) {
        require(m.audio.size() + 2 * src.size() <= 64000000);
        for (int b : src) {
            m.audio.push_back(sample(b & 15));
            m.audio.push_back(sample(b >> 4));
        }
    }
};

// VPK 1.04 uses Nasu ADPCM for packed 16-bit audio. The predictor is
// continuous across frames and independent for each channel. Unlike the
// built-in ADPCM, the signed product is rounded down after multiplication.
struct VpkAdpcm {
    int level = 0, index = 0;
    short sample(int code) {
        static constexpr int changes[] = {-1, -1, -1, -1, 2, 4, 6, 8};
        static constexpr auto steps = [] {
            std::array<int, 81> values{
                16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
                88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371,
                408, 449, 494, 544, 598, 658, 724, 796, 875, 963, 1060, 1166, 1282, 1411, 1552,
                1707, 1877, 2065, 2272, 2499, 2749};
            for (size_t i = 55; i < values.size(); ++i)
                values[i] = values[i - 1] * 11 / 10;
            return values;
        }();
        int magnitude = code & 7;
        int delta = steps[index] * (2 * magnitude + 1);
        level = std::clamp(level + (((code & 8) ? -delta : delta) >> 3), -32768, 32767);
        index = std::clamp(index + changes[magnitude], 0, int(steps.size()) - 1);
        return short(level);
    }
};

// SiV stores only the entropy-coded scan. Obtain standard tables from
// the Windows JPEG encoder, then restore sampling factors and byte stuffing.
using Stream = Microsoft::WRL::ComPtr<IStream>;
std::vector<BYTE> jpegHeader(int quality, int type) {
    using namespace Gdiplus;
    Stream stream;
    require(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)));
    const CLSID jpeg = {0x557cf401, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    // SiV type 1 at quality 100 uses unit quantization for both tables.
    ULONG q = type == 1 && quality == 100 ? 100 : std::clamp(100 - quality, 1, 100);
    EncoderParameters params{};
    params.Count = 1;
    params.Parameter[0] = {EncoderQuality, 1, EncoderParameterValueTypeLong, &q};
    Bitmap blank(128, 120);
    require(blank.Save(stream.Get(), &jpeg, &params) == Ok);
    std::vector<BYTE> buf(4096);
    ULONG n = 0;
    stream->Seek({}, STREAM_SEEK_SET, nullptr);
    stream->Read(buf.data(), 4096, &n);
    for (size_t i = 2; i + 12 < n;) {
        int len = buf[i + 2] * 256 + buf[i + 3];
        if (buf[i + 1] == 0xc0)
            buf[i + 11] = type == 1 ? 0x11 : type == 2 ? 0x21 : 0x22;
        i += 2;
        require(len >= 2 && i + len <= n);
        if (buf[i - 1] == 0xda) {
            buf.resize(i + len);
            return buf;
        }
        i += len;
    }
    throw std::runtime_error("JPEG header");
}
ImageData picture(Bytes scan, const std::vector<BYTE> &header) {
    ImageData out(header.empty() ? scan.size() / 2 : 128 * 120);
    if (header.empty()) {
        Reader r{scan};
        for (auto &p : out)
            p = rgb(r.word());
    } else {
        auto bytes = header;
        for (auto b : scan) {
            bytes.push_back(b);
            if (b == 255)
                bytes.push_back(0);
        }
        bytes.insert(bytes.end(), {255, 217});
        Stream stream;
        stream.Attach(SHCreateMemStream(bytes.data(), UINT(bytes.size())));
        require(stream.Get() != nullptr);
        Gdiplus::Bitmap bmp(stream.Get());
        Gdiplus::Rect box(0, 0, 128, 120);
        Gdiplus::BitmapData d{};
        require(bmp.LockBits(&box, Gdiplus::ImageLockModeRead, PixelFormat32bppRGB, &d) == Gdiplus::Ok);
        for (int y = 0; y < 120; y++)
            memcpy(out.data() + 128 * y, (BYTE *)d.Scan0 + y * d.Stride, 512);
        bmp.UnlockBits(&d);
        for (auto &p : out)
            p ^= 0xffffff;
    }
    return out;
}
// VPK 1.04 codes refer to the already overwritten prefix or to the
// previous frame in the same buffer. D switches to word-aligned literals.
ImageData unpackVpk(Bytes data, ImageData &page) {
    Reader r{data};
    constexpr int offsets[] = {-256, -129, -128, -127, -2, -1, 0, 1, 2, 127, 128, 129, 256};
    int i = 0;
    for (;;) {
        int pair = r.byte();
        for (int code : {pair >> 4, pair & 15}) {
            if (code == 14) {
                require(i == 15360);
                return page;
            }
            require(code <= 13 && i < 15360);
            if (code == 13) {
                int value;
                do {
                    require(i < 15360);
                    value = r.word();
                    page[i++] = rgb(value & ~1);
                } while (!(value & 1));
                break;
            }
            int src = i + offsets[code];
            require(src >= 0 && src < 15360);
            page[i] = page[src];
            ++i;
        }
    }
}

Movie vtr(Reader r) {
    Movie m;
    r.take(5);
    int count = r.word(), voice = r.word(), mode = r.byte(), kind = r.byte();
    require(count > 0 && count <= 8000 && kind == 3 && (mode == 4 || mode == 2));
    m.width = 96;
    m.height = 92;
    m.rate = mode == 4 ? 15600 : 7800;
    require(voice * 120 % m.rate == 0);
    int step = voice * 120 / m.rate;
    require(step > 0 && step <= 60);
    for (int i = 0; i < count; ++i) {
        uint32_t colors[256];
        auto color = [](int v) {
            return ((v >> 8) * 0x1100) + ((v >> 4 & 15) * 0x110000) + (v & 15) * 17;
        };
        for (int j = 0; j < 256; j += 2) {
            int a = r.byte(), b = r.byte(), c = r.byte();
            colors[j] = color(a * 16 + (b >> 4));
            colors[j + 1] = color((b & 15) * 256 + c);
        }
        ImageData frame(96 * 92);
        for (auto &v : frame)
            v = colors[r.byte()];
        m.frames.push_back({i * step, std::move(frame)});
    }
    m.ticks = count * step;
    Adpcm{}.append(m, r.take(size_t(count) * voice));
    return m;
}

// RPC separates GRB colors from the bitstream. A flagged color seeds
// change points on subsequent scanlines. Every change point, including
// inherited ones, has a horizontal run length encoded in the bitstream.
void rpc(Reader r, ImageData &out, int width) {
    int size = r.number();
    r.take(4);
    Reader colors{r.take(size)};
    int bitCount = 0, byte = 0;
    auto bit = [&]() {
        if (!bitCount) {
            byte = r.byte();
            bitCount = 8;
        }
        return byte >> --bitCount & 1;
    };
    constexpr uint32_t marker = 1u << 24;
    int total = int(out.size());
    for (int i = 0; i < total;) {
        uint32_t color = out[i] & ~marker;
        if (!(out[i] & marker)) {
            int word = colors.word();
            color = rgb(word & ~1);
            int next = i;
            if (word & 1)
                do {
                    int dx = bit() * 2;
                    dx += bit();
                    dx = dx == 3 ? (bit() ? 2 : -2) : dx - 1;
                    require(width + dx > 0);
                    next += width + dx;
                    require(next > i && next < total);
                    out[next] = color | marker;
                } while (bit());
        }
        int n = 1;
        while (bit()) {
            require(n < 20);
            ++n;
        }
        int run = 1;
        while (n--)
            run = run * 2 + bit();
        --run;
        require(run <= total - i);
        std::fill_n(out.begin() + i, run, color);
        i += run;
    }
    require(colors.data.empty());
}

ImageData cgaFrame(Bytes data, Movie &m) {
    Reader r{data};
    int format = r.number();
    r.take(4);
    if (format == 0x47523635)
        r.take(4);
    int w = r.word(), h = r.word();
    bool raw = format == 0x47523635;
    if (!raw) {
        ++w;
        ++h;
    }
    require(w > 0 && h > 0 && w <= 1024 && h <= 1024);
    if (m.frames.empty()) {
        m.width = w;
        m.height = h;
    }
    require(m.width == w && m.height == h && (m.frames.size() + 1) * w * h <= 128000000);
    ImageData out(w * h);
    if (raw) {
        for (auto &p : out)
            p = rgb(r.word());
    } else if (format == 0x5352501a) {
        int n = r.number();
        require(n <= w * h);
        Reader colors{r.take(2 * n)};
        int i = 0;
        while (n--) {
            int value = colors.word();
            int run = (value & 1) ? r.byte() + 2 : 1;
            require(i + run <= w * h);
            std::fill_n(out.begin() + i, run, rgb(value & ~1));
            i += run;
        }
        require(i == w * h);
    } else if (format == 0x5250431a)
        rpc(r, out, w);
    else
        require(false);
    return out;
}

Movie cga(Bytes file) {
    Movie m;
    size_t end = Reader{file}.number();
    require(end >= 8 && end < file.size());
    auto meta = file.subspan(end);
    auto field = [&](std::string_view name) {
        auto it = std::search(meta.begin(), meta.end(), name.begin(), name.end());
        require(it != meta.end());
        return Reader{meta.subspan(it - meta.begin() + name.size())};
    };
    auto md = field("mdhd");
    md.take(12);
    int scale = md.number();
    auto times = field("stts");
    times.take(4);
    require(times.number() == 1);
    int count = times.number(), delta = times.number();
    require(scale && count > 0 && count <= 10000 && delta > 0 && delta <= scale);
    auto sizes = field("stsz"), offsets = field("stco");
    sizes.take(4);
    offsets.take(4);
    int fixed = sizes.number();
    require(sizes.number() == count && offsets.number() == count);
    auto tick = [&](int i) { return int((60LL * i * delta + scale / 2) / scale); };
    for (int i = 0; i < count; ++i) {
        size_t off = offsets.number(), len = fixed ? fixed : sizes.number();
        require(off >= 8 && off <= end && len <= end - off);
        m.frames.push_back({tick(i), cgaFrame(file.subspan(off, len), m)});
    }
    m.ticks = tick(count);
    require(m.ticks > 0);
    if (std::string_view((const char *)meta.data(), meta.size()).find("X68K-PCMDATA") !=
        std::string_view::npos) {
        auto pcm = field("X68K-PCMDATA");
        pcm.take(6);
        int n = pcm.number();
        Adpcm{}.append(m, pcm.take(n));
        m.rate = 15625;
    }
    return m;
}

// A legacy conversion of compressed SiV treated the entire variable-length
// stream (including sizes and audio) as a series of raw 128x120 images.
// Undo its word duplication and bottom padding, stopping at the final packet.
std::vector<BYTE> recoverExpandedSiv(Reader input, int count, int voice) {
    std::vector<BYTE> payload;
    auto ensure = [&](size_t needed) {
        while (payload.size() < needed) {
            auto block = input.take(192 * 128 * 2);
            for (size_t i = 0; i < 192 * 120 * 2; i += 6) {
                require(block[i] == block[i + 2] && block[i + 1] == block[i + 3]);
                payload.insert(payload.end(), block.begin() + i + 2, block.begin() + i + 6);
            }
        }
    };
    size_t offset = 0;
    for (int i = 0; i < count; ++i) {
        ensure(offset + 4);
        int len = Reader{Bytes(payload).subspan(offset)}.number();
        require(len > 0 && len <= 30720);
        offset += 4 + len + voice;
        ensure(offset);
    }
    payload.resize(offset);
    return payload;
}

Movie siv(Reader r, bool packed = false) {
    Reader sizes{};
    int entries = 0, bytes = 0, packedChannels = 0;
    if (packed) {
        r.take(6);
        int headerSize = r.number();
        require(r.word() == 4);
        entries = r.word();
        // The high two bits describe the audio, not a signed size.
        int high = r.word();
        int flags = high >> 14;
        require(flags != 1);
        packedChannels = flags ? flags - 1 : 0;
        bytes = (high & 0x3fff) * 65536 + r.word();
        r.take(31);
        require(headerSize <= int(r.data.size()) && headerSize >= 3);
        sizes = {r.data.subspan(headerSize)};
    }
    Movie m;
    auto id = r.take(3);
    bool sjv = !packed && !memcmp(id.data(), "SjV", 3);
    require(sjv || !memcmp(id.data(), "SiV", 3));
    while (r.byte() != 10) {
    }
    int poster = r.number();
    if (sjv) {
        // SVDFORM7: upper word zero means the original fixed byte count.
        if (poster >> 16) {
            m.height = poster >> 16;
            m.width = poster & 0xffff;
            require(m.width > 0 && m.width <= 512 && m.width % 16 == 0 && m.height <= 384);
            poster = m.width * m.height * 2;
        } else {
            require(poster == 49152);
            m.width = 192;
            m.height = 128;
        }
    }
    r.take(poster);
    int quality = r.number(), type = r.number(), voice = r.number();
    require(type <= 3 && voice <= 1000000);
    r.take(voice);
    int step = r.number(), mode = r.number(), count = r.number();
    require(step > 0 && step <= 60 && count > 0 && count <= 8000);
    std::vector<BYTE> restored;
    if (sjv && type) {
        require(m.width == 192 && m.height == 128 && r.data.size() % 49152 == 0);
        restored = recoverExpandedSiv(r, count, voice);
        r = Reader{restored};
        m.width = 128;
        m.height = 120;
    }
    int frameBytes = m.width * m.height * 2;
    if (sjv && !type)
        require(size_t(count) * (frameBytes + voice) <= r.data.size());
    ImageData page;
    if (packed) {
        require(entries == count && type == 0 && sizes.data.size() == r.data.size());
        if (packedChannels) {
            require((mode >> 8) == packedChannels && voice > 0 && voice % 4 == 0 &&
                    bytes == voice / 4 && bytes % packedChannels == 0);
        } else {
            require(bytes == voice);
        }
        r.take(count * 2);
        page.resize(15360);
    }
    Adpcm decoder;
    VpkAdpcm channels[2];
    bool adpcm = mode == 2 || mode == 4 || (sjv && mode == 3);
    if (adpcm) {
        m.rate = voice * 120 / step;
    } else if (mode) {
        constexpr int rates[] = {32000, 44100, 48000, 16000, 22050, 24000};
        m.channels = mode >> 8;
        require((m.channels == 1 || m.channels == 2) && (mode & 255) < (sjv ? 6 : 3) &&
                voice % (2 * m.channels) == 0);
        m.rate = rates[mode & 255];
    }
    require(!mode || (m.rate >= 4000 && m.rate <= 48000));
    auto header = type ? jpegHeader(quality, type) : std::vector<BYTE>{};
    for (int i = 0; i < count; i++) {
        int size = packed ? sizes.word() : type ? r.number() : frameBytes;
        require(size > 0 && size <= (packed ? 65535 : frameBytes));
        m.frames.push_back(
            {i * step, packed ? unpackVpk(r.take(size), page) : picture(r.take(size), header)});
        auto sound = r.take(packed ? bytes : voice);
        if (packedChannels) {
            require(m.audio.size() + 2 * sound.size() <= 64000000);
            // One byte per channel holds two consecutive samples, high nibble first.
            for (size_t offset = 0; offset < sound.size(); offset += packedChannels)
                for (int shift : {4, 0})
                    for (int c = 0; c < packedChannels; ++c)
                        m.audio.push_back(channels[c].sample((sound[offset + c] >> shift) & 15));
        } else if (adpcm)
            decoder.append(m, sound);
        else if (mode) {
            require(m.audio.size() + sound.size() / 2 <= 64000000);
            Reader pcm{sound};
            while (!pcm.data.empty())
                m.audio.push_back(short(pcm.word()));
        }
    }
    m.ticks = step * count;
    return m;
}

using Page = std::array<BYTE, 32768>;
void draw(Page &page, Reader r) {
    int row = 0;
    for (;;) {
        int op = r.byte();
        if (!op) {
            require(row == 1024);
            return;
        }
        if (op == 2) {
            require(row % 256 == 0);
            continue;
        }
        require(!(op & 1) && op >= 6 && op <= 54);
        int count = 1;
        if (op < 16) {
            int x = r.byte();
            // A zero byte in the unchanged-line command spans all 256 rows.
            count = op == 6 ? (x ? x : 256) : op == 14 ? (264 - x) / 12 : (258 - x) / 6;
        }
        require(count > 0 && row + count <= 1024);
        for (int j = 0; j < count; j++, row++) {
            auto line = page.data() + 32 * row;
            int base = op < 16 ? op : op & ~7;
            // 06/10h keep the active page. All other bases replace the
            // entire line before the optional byte patches are applied.
            if (base == 0x08 || base == 0x18)
                memset(line, 0, 32);
            else if (base == 0x0a || base == 0x20)
                memset(line, 0xff, 32);
            else if (base == 0x0e || base == 0x30) {
                require(row >= 256);
                memcpy(line, line - 8192, 32);
            } else if (base == 0x0c || base == 0x28) {
                require(row % 256 != 0);
                memcpy(line, line - 32, 32);
            }
            if (op < 16 || !(op & 7))
                continue;
            bool single = (op & 7) == 2;
            int x = r.byte(), runs = single ? (258 - x) / 6 : x + 1;
            for (int k = 0; k < runs; k++) {
                int pos = r.byte(), len = single ? 1 : (256 - r.byte()) / 2;
                require(pos + len <= 32);
                if ((op & 7) == 6)
                    memset(line + pos, r.byte(), len);
                else
                    memcpy(line + pos, r.take(len).data(), len);
            }
        }
    }
}
Movie macs(Bytes file) {
    Movie m;
    m.width = m.height = 256;
    m.rate = 15625;
    Page pages[2]{};
    int active = 1, visible = 0, base = 14;
    bool on = false;
    uint32_t palette[16]{};
    Reader r{file};
    r.take(14);
    auto address = [&]() {
        size_t p = size_t(base) + r.number();
        require(p <= file.size());
        return Reader{file.subspan(p)};
    };
    auto audioPos = [&]() { return size_t(m.ticks) * m.rate / 60; };
    for (int commands = 0; commands < 20000; commands++) {
        switch (r.word()) {
        case 0:
            require(!m.frames.empty());
            return m;
        case 1:
            base = int(file.size() - r.data.size() - 2);
            break;
        case 2: {
            int ticks = r.word();
            require(m.frames.size() < 2000 && m.ticks + ticks <= 108000 && ticks > 0);
            ImageData image(65536);
            if (on)
                for (int i = 0; i < 65536; i++) {
                    int color = 0;
                    for (int p = 0; p < 4; p++)
                        color |= ((pages[visible][p * 8192 + i / 8] >> (7 - i % 8)) & 1) << p;
                    image[i] = palette[color];
                }
            m.frames.push_back({m.ticks, std::move(image)});
            m.ticks += ticks;
            break;
        }
        case 3:
            draw(pages[active], address());
            break;
        case 4:
            active = r.word();
            visible = r.word();
            require(active < 2 && visible < 2);
            break;
        case 5:
            // SET_POSITION can assign both roles to the same page.
            active ^= 1;
            visible ^= 1;
            break;
        case 6:
            pages[active] = pages[active ^ 1];
            break;
        case 7: {
            auto colors = address();
            // A raw 16-color palette can begin with black.
            auto header = colors;
            int count = header.word();
            require(count <= 16);
            if (count)
                colors = header;
            else
                count = 16;
            for (int i = 0; i < count; i++)
                palette[i] = rgb(colors.word());
            break;
        }
        case 8:
            on = true;
            break;
        case 9:
            on = false;
            break;
        case 10: {
            auto src = address();
            m.audio.resize(audioPos());
            Adpcm{}.append(m, src.take(r.number()));
            break;
        }
        case 11:
            m.audio.resize(audioPos());
            break;
        case 12:
            r.word();
            break;
        default:
            require(false);
        }
    }
    throw std::runtime_error("MACS schedule");
}
} // namespace
Movie loadMovie(const std::filesystem::path &path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    auto n = f.tellg();
    require(n >= 14 && n <= 256 * 1024 * 1024);
    std::vector<BYTE> data(static_cast<size_t>(n));
    require(bool(f.seekg(0).read((char *)data.data(), n)));
    if (!memcmp(data.data(), "MACSDATA", 8))
        return macs(data);
    if (!memcmp(data.data(), "VPK001", 6))
        return siv({data}, true);
    if (!memcmp(data.data(), "VTR3\x1a", 5))
        return vtr({data});
    if (!memcmp(data.data() + 4, "mdat", 4))
        return cga(data);
    return siv({data});
}
