// A bank of music in FMOD's FSB5 format with IMA ADPCM samples: the sound of a track, looped, two channels, read as it plays.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

extern "C" bool music_bank_read(std::uint64_t at, void *to, std::size_t bytes);   // music.cpp: from the bank, wherever it is

namespace ps2::music {

struct Track {
    std::string name;
    std::uint32_t rate = 0, channels = 0, samples = 0, loop_start = 0, loop_end = 0;   // (loop_end: the last sample of the loop; 0: no loop)
    std::uint64_t at = 0;
};

class Bank {
public:
    const std::vector<Track> &tracks() const { return tracks_; }
    bool open() {
        tracks_.clear();
        std::uint32_t h[7];
        if (!music_bank_read(0, h, sizeof h) || std::memcmp(h, "FSB5", 4) || h[1] != 1 || h[6] != 7 || h[2] > 4096 || h[3] > (1u << 20) || h[4] > (1u << 20)) return false;
        std::vector<std::uint8_t> d(60 + h[3] + h[4]);
        if (!music_bank_read(0, d.data(), d.size())) return false;
        const std::size_t names = 60 + h[3];
        std::size_t q = 60;
        const auto u32 = [&](std::size_t a) { std::uint32_t v = 0; if (a + 4 <= d.size()) std::memcpy(&v, &d[a], 4); return v; };
        for (std::uint32_t k = 0; k < h[2]; ++k) {
            if (q + 8 > names) return tracks_.clear(), false;
            const std::uint64_t v = u32(q) | std::uint64_t{u32(q + 4)} << 32;
            q += 8;
            Track t;
            static constexpr std::uint32_t kRates[] = {4000, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000};
            t.rate = kRates[std::min<std::uint64_t>(v >> 1 & 15, 9)], t.channels = static_cast<std::uint32_t>(v >> 5 & 1) + 1;
            t.at = names + h[4] + (v >> 6 & 0xFFFFFFFu) * 16, t.samples = static_cast<std::uint32_t>(v >> 34);
            for (bool more = v & 1; more;) {
                if (q + 4 > names) return tracks_.clear(), false;
                const std::uint32_t c = u32(q), size = c >> 1 & 0xFFFFFFu;
                more = c & 1, q += 4;
                if (c >> 25 == 3) t.loop_start = u32(q), t.loop_end = u32(q + 4);
                q += size;
            }
            for (std::size_t a = names + u32(names + 4 * k); a < d.size() && d[a]; ++a) t.name += static_cast<char>(d[a]);
            if (t.name.size() > 8 && t.name.ends_with("_oneshot")) t.loop_end = 0;   // (their "loop" is the whole track)
            if (t.loop_end >= t.samples || t.loop_start >= t.loop_end) t.loop_start = t.loop_end = 0;
            tracks_.push_back(std::move(t));
        }
        return true;
    }
    // 64 samples (left, right, ...) of a track, block `n` of it
    bool block(const Track &t, std::uint32_t n, std::int16_t (&out)[128]) {
        std::uint8_t b[72];
        const std::uint32_t size = 36 * t.channels;
        if (t.channels > 2 || !music_bank_read(t.at + std::uint64_t{n} * size, b, size)) return false;
        static constexpr std::int8_t kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
        static constexpr std::int16_t kStep[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
        for (std::uint32_t c = 0; c < t.channels; ++c) {
            std::int32_t s = static_cast<std::int16_t>(b[c * 4] | b[c * 4 + 1] << 8), step = std::min<int>(b[c * 4 + 2], 88);
            for (int i = 0; i < 64; ++i) {
                out[i * 2 + c] = static_cast<std::int16_t>(s);
                if (t.channels == 1) out[i * 2 + 1] = out[i * 2];
                const std::uint32_t at4 = 4 * t.channels + static_cast<std::uint32_t>(i / 8) * 4 * t.channels + c * 4 + static_cast<std::uint32_t>(i % 8 / 2);
                const int code = b[at4] >> (i & 1 ? 4 : 0) & 15, k = kStep[step];
                const int d = (k >> 3) + (code & 1 ? k >> 2 : 0) + (code & 2 ? k >> 1 : 0) + (code & 4 ? k : 0);
                s = std::clamp(code & 8 ? s - d : s + d, -32768, 32767);
                step = std::clamp(step + kIndex[code], 0, 88);
            }
        }
        return true;
    }

private:
    std::vector<Track> tracks_;
};

}  // namespace ps2::music
