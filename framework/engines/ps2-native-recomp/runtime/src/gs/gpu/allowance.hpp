#pragma once

#include <algorithm>

// How many pictures in between this PC can make beside the game (gpu.cpp, mid). The game comes first: when it falls behind because of them there are fewer at once, down to none for a moment, and as soon as there is room
// again there are more, up to what was asked for. The setting stays what the player chose. (Until 1.0.17 they stopped for seconds, and after the third time until the next start; and all that made the game slow
// counted, Alt+Tab and the pause too.) They are to blame only when the graphics card or the thread that draws is full, and a stall or a change of the window says nothing. Only arithmetic: tests/allowance.cpp.
namespace ps2::gs::gpu {

// A stall is something single: a state is loaded, a menu opens, and it says nothing about this PC. Many long gaps one after the other are the PC itself: a slow graphics chip, on which each vblank of a heavy place takes that
// long (until 2026-12-31 each of them was excused, and the number of the pictures in between never went down there).
class Stalls {
public:
    // The time since the last vblank, in seconds: whether it was such a single stall
    bool single(double gap, double now) {
        if (gap <= 0.06) return false;   // (three vblanks)
        const bool alone = now - last_ > 2 + gap;
        last_ = now;
        return alone;
    }

private:
    double last_ = -1e9;
};

class Allowance {
public:
    struct Span {                        // what happened since the last time, about a quarter of a second
        double seconds = 0.25;
        double lost = 0, full = 50;      // the vblanks that the game is short of; how many a second it should make
        double gap = 0;                  // the longest time between two of them, in vblanks: one alone in a second and a half is a hitch of the game's own (it goes into its pause, a place is loaded), and not what too many pictures in between do
        double card = -1, thread = 0;    // how much of the graphics card's time was taken (-1: it does not say), and of the drawing thread's
        double made = 0, wanted = 0;     // the pictures in between a second, and how many were asked for
        bool nothing = false;            // it says nothing: a stall, a window that nobody sees
        bool excused = false;            // the window changes, or another one is in front: what is lost now is not because of them (but there may be more of them again)
        bool building = false;           // the draw programs are being built, and the card takes longer over everything meanwhile: more only where there is much room
    };
    static constexpr double kLeast = 30;   // (they show the game's own pictures too, 25 or 30 a second: fewer than that are worse than none)

    void next(const Span &s) {
        why_ = "", peak_ = std::max(s.made, peak_ * (1 - 0.2 * s.seconds));
        // (where each quarter of a second has such a gap it is no hitch: that is how a slow graphics chip loses them)
        const double hitch = hitch_ > 1.5 ? std::max(0.0, s.gap - 1) : 0, lost = std::max(std::min(s.lost, 0.0), s.lost - hitch);
        hitch_ = s.gap > 1.8 ? 0 : hitch_ + s.seconds;
        if (s.nothing || (s.excused && lost > 0.5)) {   // (the number stays; and where there are none the time until the next try goes on)
            lost_ = time_ = recent_ = few_ = 0;
            if (limit_ <= 0) wait_ -= s.seconds;
            return;
        }
        lost_ += lost, time_ += s.seconds, recent_ = recent_ * 0.5 + lost;
        const bool card = s.card >= 0.7, busy = card || s.thread >= 0.8;
        const bool late = recent_ > std::max(1.5, 0.12 * s.seconds * s.full) || (time_ >= 2 && lost_ > 0.025 * time_ * s.full);
        few_ = limit_ > 0 && !s.excused && s.card >= 0.9 && s.made < kLeast - 3 && s.wanted > kLeast ? few_ + s.seconds : 0;   // (the card does not get further, and what is shown comes late)
        if (time_ >= 2 || late) lost_ = time_ = 0;
        since_ += s.seconds;
        if (limit_ <= 0) {   // (it is the game alone: when it is late with a full card there is no room for them)
            if (late) why_ = busy ? "the PC is full without them" : kElsewhere;
            if (!(late && busy) && (wait_ -= s.seconds) <= 0) limit_ = kLeast, recent_ = 0;
            return;
        }
        if ((late && busy) || few_ >= 2) {
            why_ = card || few_ >= 2 ? "the graphics card is full" : "the drawing thread is full";
            const bool least = limit_ <= kLeast * 1.1;
            fail_ = std::max(kLeast, std::min(limit_, std::max(peak_, 1.0))), since_ = recent_ = few_ = 0;
            limit_ = least ? 0 : std::max(kLeast, fail_ * 0.6);
            if (least) pause_ = std::min(kLongest, pause_ > 0 ? pause_ * 2 : 1), wait_ = pause_;
            return;
        }
        if (since_ > 3) fail_ = fail_ * (1 + 0.3 * s.seconds);   // (it may be another place by now)
        if (since_ > 20) pause_ = 0;
        if (late) { why_ = kElsewhere; return; }
        if (s.card >= 0.95 || (s.building && (s.card >= 0.8 || s.thread >= 0.8))) return;   // (no more than there are)
        limit_ = std::min(std::max(s.wanted, kLeast), limit_ * (limit_ < 0.75 * fail_ ? 1 + (s.building ? 0.3 : 0.8) * s.seconds : 1 + 0.02 * s.seconds));
    }
    double limit() const { return limit_; }   // so many a second at most; 0: none
    const char *why() const { return why_; }

private:
    static constexpr double kLongest = 8;     // (seconds without any, where they never fit)
    static constexpr const char *kElsewhere = "neither the graphics card nor the drawing thread is full: something else holds the game up";
    double limit_ = 60, fail_ = 1e9, since_ = 0, wait_ = 0, pause_ = 0, lost_ = 0, time_ = 0, recent_ = 0, few_ = 0, peak_ = 0, hitch_ = 9;   // (hitch: the time since the last long gap; peak: how many there were at most of late)
    const char *why_ = "";
};

}
