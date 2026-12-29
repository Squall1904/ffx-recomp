// The game's sound on 5.1 or 7.1 speakers (PS2_SURROUND). The sound chip makes stereo, but on the way there the runtime knows more than
// the two channels say: which voices are speech and what the chip's own echo adds (iop/spu2.cpp, stems). So nothing has to be guessed
// about those two: speech goes to the centre, the echo around the player. What is left (music, effects, films) stays in front as the game
// placed it, and only what differs between its left and right, the width of the recording, is also heard softly at the sides and behind.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace ps2sound {

// What the pipe carries for each frame: the whole mix (what stereo plays), the speech in it, the echo in it; left and right of each.
// With PS2_SURROUND_PLACED also the sounds that have a place around the player, as they are in the mix, and made for each speaker instead (iop/spu2.hpp, kStems).
constexpr int kStemChannels = 6, kPlacedChannels = 14;

struct SurroundLevels {
    float center = 1.25f;  // speech, against its level in each of the two front speakers
    float sides = 0.6f;    // the width of the rest, at the sides
    float rear = 0.5f;     // and behind
    float echo = 0.7f;     // the echo at the sides and behind (in front it plays at 0.6)
    float bass = 0.25f;    // the lowest bass on the subwoofer channel, which receivers play 10 dB louder than the others
};

class Surround {
public:
    explicit Surround(int channels, const SurroundLevels &levels = {}, bool placed = false) : channels_(channels), stems_(placed ? kPlacedChannels : kStemChannels), v_(levels),
        both_width_(std::sqrt(levels.sides * levels.sides + levels.rear * levels.rear)), both_echo_(levels.echo * std::sqrt(2.0f)) {
        // a low-pass of the 4th order at 80 Hz: twice the same Butterworth of the 2nd (Audio EQ Cookbook, R. Bristow-Johnson)
        const double w = 2.0 * 3.14159265358979 * 80.0 / 48000.0, alpha = std::sin(w) / std::sqrt(2.0), a0 = 1.0 + alpha;
        b0_ = (1.0 - std::cos(w)) / 2.0 / a0, a1_ = -2.0 * std::cos(w) / a0, a2_ = (1.0 - alpha) / a0;
    }

    int stems() const { return stems_; }
    // How loud the speech, all that is around the player and the subwoofer are, against the mix as it is made (1): from the next frame on, without a click
    void trim(float speech, float around, float bass) { want_[0] = speech, want_[1] = around, want_[2] = bass; }

    // in: stems() per frame; out: FL FR C LFE BL BR (6) or FL FR C LFE BL BR SL SR (8), SDL's order.
    void run(const std::int16_t *in, std::int16_t *out, std::size_t frames) {
        for (std::size_t n = 0; n < frames; ++n, in += stems_, out += channels_) {
            for (int k = 0; k < 3; ++k) trim_[k] = std::abs(want_[k] - trim_[k]) < 1e-4f ? want_[k] : trim_[k] + (want_[k] - trim_[k]) * 0.002f;   // (about 10 ms)
            const float speech_l = in[2], speech_r = in[3], echo_l = in[4], echo_r = in[5];
            static constexpr std::int16_t kNone[8] = {};
            const std::int16_t *const p = stems_ == kPlacedChannels ? in + 6 : kNone;   // left and right in the mix; front, back, side: left and right of each
            const float rest_l = in[0] - speech_l - echo_l - p[0], rest_r = in[1] - speech_r - echo_r - p[1];
            // what both sides of the speech have in common goes to the centre; a voice that stands to one side keeps the rest of it there
            const float mid = speech_l * speech_r <= 0.0f ? 0.0f : speech_l > 0.0f ? std::min(speech_l, speech_r) : std::max(speech_l, speech_r);
            const float width = (rest_l - rest_r) * 0.5f;
            line_[at_][0] = width, line_[at_][1] = echo_l, line_[at_][2] = echo_r;
            const auto past = [&](int frames_ago, int what) { return line_[(at_ + kLine - frames_ago) & (kLine - 1)][what]; };
            const float side_l = v_.sides * past(kSideDelay, 0) + v_.echo * echo_l, side_r = -v_.sides * past(kSideDelay, 0) + v_.echo * echo_r;
            const float back_l = v_.rear * past(kRearDelay, 0) + v_.echo * past(kEchoDelay, 1), back_r = -v_.rear * past(kRearDelay, 0) + v_.echo * past(kEchoDelay, 2);
            out[0] = s16(rest_l + (speech_l - mid) * trim_[0] + 0.6f * echo_l + p[2]);
            out[1] = s16(rest_r + (speech_r - mid) * trim_[0] + 0.6f * echo_r + p[3]);
            out[2] = s16(v_.center * mid * trim_[0]);
            out[3] = s16(trim_[2] * v_.bass * static_cast<float>(low((in[0] + in[1]) * 0.5)));
            if (channels_ == 8) {
                out[4] = s16((back_l + p[4]) * trim_[1]), out[5] = s16((back_r + p[5]) * trim_[1]), out[6] = s16((side_l + p[6]) * trim_[1]), out[7] = s16((side_r + p[7]) * trim_[1]);
            } else {
                // one pair for the sides and the back: each sound once, as loud as the two pairs together (both copies in one speaker would thin it out: they are 6 and 12 ms apart)
                const float around = both_width_ * past(kSideDelay, 0);
                out[4] = s16((around + both_echo_ * past(kEchoDelay, 1) + p[4]) * trim_[1]), out[5] = s16((-around + both_echo_ * past(kEchoDelay, 2) + p[5]) * trim_[1]);
            }
            at_ = (at_ + 1) & (kLine - 1);
        }
    }

private:
    static constexpr int kLine = 1024;                                              // a power of two
    static constexpr int kSideDelay = 480, kRearDelay = 768, kEchoDelay = 576;      // 10, 16 and 12 ms: heard after the front, which keeps the place of a sound there
    static std::int16_t s16(float v) { return static_cast<std::int16_t>(std::lrintf(std::clamp(v, -32768.0f, 32767.0f))); }
    double low(double x) {
        for (auto &z : z_) {
            const double y = b0_ * x + z[0];
            z[0] = 2.0 * b0_ * x - a1_ * y + z[1];
            z[1] = b0_ * x - a2_ * y;
            x = y;
        }
        return x;
    }
    int channels_, stems_;
    float want_[3] = {1, 1, 1}, trim_[3] = {1, 1, 1};   // speech, around, bass
    SurroundLevels v_;
    float both_width_, both_echo_;   // 5.1: the sides and the back in one pair
    float line_[kLine][3] = {};
    int at_ = 0;
    double b0_, a1_, a2_, z_[2][2] = {};
};

}  // namespace ps2sound
