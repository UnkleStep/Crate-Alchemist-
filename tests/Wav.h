// Tiny WAV reader for the tests (PCM 16/24/32-bit and 32-bit float).
#pragma once
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

struct WavData { double sampleRate = 0; std::vector<std::vector<float>> channels; };

inline WavData readWav(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("can't open " + path);
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), {});
    auto u16 = [&](size_t p) { return uint32_t(b[p]) | uint32_t(b[p + 1]) << 8; };
    auto u32 = [&](size_t p) { return u16(p) | u16(p + 2) << 16; };
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4)) throw std::runtime_error("not a WAV: " + path);
    size_t p = 12; int fmt = 1, ch = 1, bits = 16; WavData w;
    while (p + 8 <= b.size()) {
        uint32_t sz = u32(p + 4);
        if (!std::memcmp(b.data() + p, "fmt ", 4)) { fmt = int(u16(p + 8)); ch = int(u16(p + 10)); w.sampleRate = u32(p + 12); bits = int(u16(p + 22)); if (fmt == 0xFFFE) fmt = int(u16(p + 32)); }
        if (!std::memcmp(b.data() + p, "data", 4)) {
            size_t bytes = bits / 8, n = std::min<size_t>(sz, b.size() - p - 8) / (bytes * ch);
            w.channels.assign(ch, std::vector<float>(n));
            const uint8_t* d = b.data() + p + 8;
            for (size_t i = 0; i < n; i++)
                for (int c = 0; c < ch; c++) {
                    const uint8_t* s = d + (i * ch + c) * bytes;
                    float v = 0;
                    if (fmt == 3 && bits == 32) std::memcpy(&v, s, 4);
                    else if (bits == 16) v = int16_t(s[0] | s[1] << 8) / 32768.0f;
                    else if (bits == 24) v = (int32_t(uint32_t(s[0]) << 8 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 24) >> 8) / 8388608.0f;
                    else if (bits == 32) v = float(int32_t(uint32_t(s[0]) | uint32_t(s[1]) << 8 | uint32_t(s[2]) << 16 | uint32_t(s[3]) << 24) / 2147483648.0);
                    w.channels[c][i] = v;
                }
            return w;
        }
        p += 8 + sz + (sz & 1);
    }
    throw std::runtime_error("no audio data in " + path);
}
