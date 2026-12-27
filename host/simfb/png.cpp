// SPDX-License-Identifier: GPL-3.0-or-later
#include "ring.h"
#include <algorithm>
#include <cstdio>

namespace launcher {
namespace {
void be(Frame& bytes, uint32_t n) {
    for (int shift : {24, 16, 8, 0}) bytes.push_back(static_cast<uint8_t>(n >> shift));
}

void chunk(Frame& file, const char* tag, const Frame& bytes) {
    be(file, static_cast<uint32_t>(bytes.size()));
    const auto start = file.size();
    file.insert(file.end(), tag, tag + 4);
    file.insert(file.end(), bytes.begin(), bytes.end());
    uint32_t crc = ~0u;
    for (size_t i = start; i < file.size(); ++i) {
        crc ^= file[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    be(file, ~crc);
}
} // namespace

Frame encode_png(const Frame& pixels) {
    require(pixels.size() == SFB_STRIDE * SFB_HEIGHT, "empty display");
    Frame png{137, 80, 78, 71, 13, 10, 26, 10}, header, raw;
    be(header, SFB_WIDTH);
    be(header, SFB_HEIGHT);
    header.insert(header.end(), {8, 6, 0, 0, 0});
    chunk(png, "IHDR", header);
    raw.reserve(pixels.size() + SFB_HEIGHT);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        if (i % SFB_STRIDE == 0) raw.push_back(0);
        raw.push_back(pixels[i + 2]);
        raw.push_back(pixels[i + 1]);
        raw.push_back(pixels[i]);
        raw.push_back(pixels[i + 3]);
    }
    // zlib with uncompressed DEFLATE blocks, no extra runtime DLL.
    Frame data{0x78, 0x01};
    for (size_t pos = 0; pos < raw.size();) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        data.push_back(pos + n == raw.size());
        for (size_t v : {n, n ^ 65535u}) {
            data.push_back(static_cast<uint8_t>(v));
            data.push_back(static_cast<uint8_t>(v >> 8));
        }
        data.insert(data.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    }
    uint32_t a = 1, b = 0;
    for (auto byte : raw) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    be(data, (b << 16) | a);
    chunk(png, "IDAT", data);
    chunk(png, "IEND", {});
    return png;
}

void screenshot(const Path& path, const Frame& pixels) {
    const auto png = encode_png(pixels);
    auto* output = std::fopen(path.string().c_str(), "wbx");
    require(output != nullptr, "expected a new screenshot path");
    const auto written = std::fwrite(png.data(), 1, png.size(), output);
    const int rc = std::fclose(output);
    require(written == png.size() && !rc, "screenshot write failed");
}
} // namespace launcher
