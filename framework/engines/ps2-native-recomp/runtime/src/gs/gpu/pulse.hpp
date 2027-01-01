#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>

// The clock of the pictures in between (gpu.cpp, mid): which vblank of the game it is now, as a number that goes on evenly. The game's vblanks come some milliseconds early or late; the clock follows them by going a
// little faster or slower, never by a jump: until 2026-12-31 each of them moved it by up to a tenth, and where more than a hundred refreshes a second are shown it went back at times. Only arithmetic: tests/pulse.cpp.
namespace ps2::gs::gpu {

class Pulse {
public:
    using Time = std::chrono::steady_clock::time_point;
    bool runs() const { return time_ != Time{}; }
    void set(double v, Time now) { v_ = v, time_ = now, speed_ = 1, drift_ = 0; }
    void stop() { time_ = {}; }
    // Whether it is so far off that it has to begin anew: a state was loaded, or the game went on without it
    bool lost(double target, Time now, double hz) const { const double off = target - at(now, hz); return !runs() || off > 4 || off < -12; }
    double at(Time t, double hz) const {   // (when no vblank comes any more the clock stands still: the game is loading, or was held)
        const double gone = std::chrono::duration<double>(t - time_).count() * hz;
        return v_ + std::min(gone, kAlone) * speed_;
    }
    // A vblank came, and the clock should be at `target` now
    void seen(double target, Time now, double hz) {
        v_ = at(now, hz), time_ = now;
        const double off = target - v_;
        // (sooner further behind than nearer: a refresh whose pairs are not there yet stands still)
        drift_ = std::clamp(drift_ + off * 0.0006, -0.5, 0.1);
        speed_ = off < -1.5 ? 0 : std::clamp(1 + drift_ + off * (off < 0 ? 0.08 : 0.05), 0.3, 1.5);   // (far ahead, after a stall: it waits, and does not go back)
    }
    double speed() const { return speed_; }

private:
    static constexpr double kAlone = 1.7;
    double v_ = 0, speed_ = 1, drift_ = 0;   // drift: what the game is slower or faster than its own rate, as far as is known
    Time time_{};
};

// How long before its time a refresh has to be begun, so that nine of ten are ready when they are due: what is shown is the scene at the moment it comes on the screen, and not some milliseconds before
class Lead {
public:
    void took(double seconds) { s_ = std::clamp(s_ * (seconds > s_ ? 1.09 : 0.99), 0.0003, 0.008); }   // (from its beginning until it could be shown)
    double seconds() const { return s_; }

private:
    double s_ = 0.002;
};

}
