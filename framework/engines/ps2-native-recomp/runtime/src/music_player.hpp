// The game's songs from another recording (music.cpp has the settings). The sound program of Final Fantasy X (IOPSOUND.IRX) keeps the song it plays in a record that
// lies before its table of voices: the bar and the beat it is at, its volume, its number. The recording follows that record: it starts and stops with it, stands still
// while it does, and is as loud as the game says. The voices the program plays the song with are left out of the mix. This is in both sound sides (twin.cpp), and the
// place in a recording is known to both.
#pragma once
#include "music_bank.hpp"
#include <array>
#include <cmath>
#include <numbers>

extern "C" {   // music.cpp
bool music_wanted();
int music_level_wanted();   // how loud the player wants the music, percent: the game's own and this
bool music_song(std::uint32_t number, const char **name, float *gain);   // which track a song is, and how loud it is beside the game's own sound
std::uint32_t *music_place(std::uint32_t number);                        // the sample it is at
void music_says(std::uint32_t number, const char *name, std::uint32_t from, bool twin);
}

namespace ps2::music {

class Player {
public:
    static constexpr std::uint32_t kRecord = 0xE40, kBar = 0x10, kBeat = 0x14, kVolume = 0x1C, kNumber = 0x374, kNone = 0xFFFFFFFFu, kFullVolume = 0x1FF000;

    // Each batch, before the voices. table: the sound program's table of voices (0: another program). heard: this side plays the music.
    template <class Read> void look(std::uint32_t table, bool heard, unsigned frames, Read ram) {
        const bool on = table > kRecord && music_wanted() && open();
        const std::uint32_t song = table - kRecord, number = on ? ram(song + kNumber) : kNone;
        if (on != on_) on_ = on, asked_ = kNone;
        if (!on && !(level_ > 0)) { replaces_ = false; return; }
        if (number != asked_) {
            asked_ = number, next_ = nullptr;
            const char *name = nullptr;
            if (number != kNone && music_song(number, &name, &next_gain_))
                for (const Track &t : bank_.tracks())
                    if (t.name == name) next_ = &t;
            if (number != kNone || !on) replaces_ = next_ != nullptr;   // (a song that ended: what still sounds of its notes stays as it is)
            const std::uint32_t bar = ram(song + kBar);   // kNone: a song that starts; one the game goes on with has the place it stopped at
            next_from_ = on && next_ && bar >= 2 && bar != kNone ? *music_place(number) : 0;
            still_ = 0;
        }
        if (heard && !heard_ && track_ && track_ == next_) seek(*music_place(asked_));   // (the other side played it meanwhile)
        heard_ = heard;
        std::uint32_t now = kNone;
        if (on) now = ram(song + kBar) << 16 ^ ram(song + kBeat);
        still_ = now == beat_ ? still_ + frames : 0;
        beat_ = now;
        const bool plays = next_ && heard && still_ < 12000;   // (the slowest song's beats are 25 ms apart; 250 ms without one: it is held)
        if (next_ && next_ != track_ && !(level_ > 0)) {
            track_ = next_, playing_ = asked_, gain_ = next_gain_;
            seek(next_from_ < track_->samples ? next_from_ : 0);
            music_says(asked_, track_->name.c_str(), at_, kTwin);
        }
        goal_ = plays && track_ == next_ ? gain_ * static_cast<float>(std::min(ram(song + kVolume), kFullVolume)) / static_cast<float>(kFullVolume) : 0.0f;
        const bool ended = on && asked_ == kNone;
        rate_ = 1.0f - std::exp(-1.0f / (48000.0f * (ended ? 0.08f : 0.008f)));
    }
    bool active() const { return replaces_ || kept_; }
    // What is left of a voice of the song, of 16. In 10 ms, or at once with its first note.
    int keep(int voice, bool song, bool starts) {
        std::uint8_t &gone = gone_[static_cast<std::size_t>(voice)];
        const bool out = song && (replaces_ || (asked_ == kNone && on_ && gone && !starts));
        if (starts) gone = out ? 16 : 0;
        else if (out ? gone < 16 : gone > 0) gone = static_cast<std::uint8_t>(out ? gone + 1 : gone - 1);
        kept_ = false;
        for (std::uint8_t g : gone_) kept_ |= g != 0;
        return 16 - gone;
    }
    void mix(std::int32_t (*to)[2], unsigned frames, float loud) {
        if (!track_ || (!(level_ > 0) && !(goal_ > 0))) return;
        for (unsigned n = 0; n < frames; ++n) {
            level_ += (goal_ - level_) * rate_;
            float l = 0, r = 0;
            const auto &h = filter()[phase_];
            for (unsigned k = 0; k < kTaps; ++k) l += h[k] * line_[(head_ + k) % kTaps][0], r += h[k] * line_[(head_ + k) % kTaps][1];
            to[n][0] += static_cast<std::int32_t>(std::lrintf(l * level_ * loud)), to[n][1] += static_cast<std::int32_t>(std::lrintf(r * level_ * loud));
            for (phase_ += track_->rate / 300; phase_ >= kPhases; phase_ -= kPhases) pull();
        }
        if (!(goal_ > 0) && level_ < 0.0005f) level_ = 0;
        *music_place(playing_) = at_;
    }

private:
    static constexpr unsigned kTaps = 24, kPhases = 160;   // (44100 to 48000: 147 to 160)
#ifdef PS2_TWIN_SIDE
    static constexpr bool kTwin = true;
#else
    static constexpr bool kTwin = false;
#endif
    static const std::array<std::array<float, kTaps>, kPhases> &filter() {
        static const auto table = [] {
            std::array<std::array<float, kTaps>, kPhases> f{};
            for (unsigned p = 0; p < kPhases; ++p) {
                double sum = 0;
                for (unsigned k = 0; k < kTaps; ++k) {
                    const double x = static_cast<double>(k) - (kTaps / 2 - 1) - static_cast<double>(p) / kPhases, w = x / (kTaps / 2.0), a = std::numbers::pi * x * 0.95;
                    const double v = (std::abs(a) < 1e-9 ? 1.0 : std::sin(a) / a) * (std::abs(w) >= 1 ? 0.0 : 0.42 + 0.5 * std::cos(std::numbers::pi * w) + 0.08 * std::cos(2 * std::numbers::pi * w));
                    f[p][k] = static_cast<float>(v), sum += v;
                }
                for (float &v : f[p]) v = static_cast<float>(v / sum);
            }
            return f;
        }();
        return table;
    }
    bool open() {
        if (!tried_) tried_ = true, opened_ = bank_.open();
        return opened_;
    }
    void seek(std::uint32_t sample) {
        at_ = sample, block_ = kNone, phase_ = 0, head_ = 0;
        for (auto &l : line_) l[0] = l[1] = 0;
        for (unsigned k = 0; k < kTaps / 2; ++k) pull();
    }
    void pull() {
        std::int16_t s[2] = {};
        if (at_ < track_->samples) {
            if (at_ / 64 != block_ && !bank_.block(*track_, block_ = at_ / 64, samples_)) std::memset(samples_, 0, sizeof samples_);
            s[0] = samples_[at_ % 64 * 2], s[1] = samples_[at_ % 64 * 2 + 1];
            at_ = track_->loop_end && at_ >= track_->loop_end ? track_->loop_start : at_ + 1;
        }
        line_[head_][0] = s[0], line_[head_][1] = s[1];
        head_ = (head_ + 1) % kTaps;
    }

    Bank bank_;
    bool tried_ = false, opened_ = false, on_ = false, heard_ = false, replaces_ = false, kept_ = false;
    const Track *track_ = nullptr, *next_ = nullptr;
    std::uint32_t asked_ = kNone, playing_ = 0, next_from_ = 0, at_ = 0, block_ = kNone, beat_ = kNone, still_ = 0;
    unsigned phase_ = 0, head_ = 0;
    float level_ = 0, goal_ = 0, gain_ = 0, next_gain_ = 0, rate_ = 0;
    float line_[kTaps][2] = {};
    std::int16_t samples_[128] = {};
    std::uint8_t gone_[48] = {};
};

}  // namespace ps2::music
