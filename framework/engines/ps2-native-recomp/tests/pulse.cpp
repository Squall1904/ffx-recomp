// The clock of the pictures in between (runtime/src/gs/gpu/pulse.hpp), with made-up vblanks, no game and no graphics needed: ninja ps2pulsetest
#include "gs/gpu/pulse.hpp"

#include <cstdio>
#include <random>

using namespace ps2::gs::gpu;

namespace {
int g_failed = 0;
void check(bool good, const char *what) { if (!good) ++g_failed, std::printf("FAILED: %s\n", what); }
Pulse::Time after(double seconds) { return Pulse::Time{} + std::chrono::hours(1) + std::chrono::duration_cast<Pulse::Time::duration>(std::chrono::duration<double>(seconds)); }
struct Seen { double least = 9, most = -9, off = 0; };   // the steps of a refresh each 2.5 ms, in vblanks, in the second half; how far the clock is from where it should be at the end
// `rate` vblanks a second come, each up to `spread` seconds late, and the clock stays `behind` of them
Seen run(double rate, double spread, double seconds = 20, double stall_at = -1, double stall = 0) {
    std::mt19937 random(7);
    std::uniform_real_distribution<double> late(0, spread);
    Pulse p;
    Seen s;
    double last = 0, next = 0, came = 0;
    int v = 0;
    for (double t = 0; t < seconds; t += 0.0025) {
        for (; next + came <= t; ++v, next = v / rate + (stall_at >= 0 && v / rate > stall_at ? stall : 0), came = late(random)) if (v) { if (!p.runs()) p.set(v - 0.9, after(t)); else p.seen(v - 0.9, after(t), 50); }
        if (!p.runs()) continue;
        const double at = p.at(after(t), 50);
        if (last && t > seconds / 2) s.least = std::min(s.least, at - last), s.most = std::max(s.most, at - last);
        last = at, s.off = at - (v - 0.9);
    }
    return s;
}
}

int main() {
    {
        const Seen s = run(50, 0);
        check(s.least > 0.123 && s.most < 0.127, "vblanks in time (as near as the 2.5 ms of this test): even steps");
    }
    {
        const Seen s = run(50, 0.006);
        check(s.least > 0.119 && s.most < 0.131, "vblanks up to 6 ms late: steps within a twentieth, none back");
        check(std::fabs(s.off) < 1.2, "and it stays with them");
    }
    {
        const Seen s = run(44, 0.004, 40);
        check(s.least > 0.095 && s.most < 0.125 && std::fabs(s.off) < 1.3, "a game that is slower than it should be: the clock goes as slowly");
    }
    {
        const Seen s = run(50, 0.002, 20, 12, 0.7);
        check(s.least >= 0 && s.most < 0.20, "the game stands for a while: the clock stands too, and never goes back");
    }
    {
        // (the game nearly stands: four vblanks in 150 ms, twenty times, and in time between them)
        Pulse p;
        double t = 0, last = -1, back = 0, off = 0;
        int v = 0;
        for (int n = 0; n < 400; ++n) {
            const double gap = n % 20 < 4 ? 0.0375 : 0.02;
            for (double q = 0; q < gap; q += 0.004) if (p.runs()) { const double at = p.at(after(t + q), 50); if (last >= 0) back = std::max(back, last - at); last = at; }
            t += gap, ++v;
            if (p.lost(v - 0.9, after(t), 50)) p.set(v - 0.9, after(t)); else p.seen(v - 0.9, after(t), 50);
            off = std::max(off, std::fabs(p.at(after(t), 50) - (v - 0.9)));
        }
        check(back <= 0 && off < 2.5, "stalls again and again: never back, and never far off");
        check(p.lost(v - 30, after(t), 50) && p.lost(v + 6, after(t), 50) && !p.lost(v - 3, after(t), 50), "a state that was loaded: it begins anew");
    }
    {
        Lead l;
        std::mt19937 random(3);
        std::uniform_real_distribution<double> took(0.002, 0.004);
        for (int i = 0; i < 20000; ++i) l.took(took(random));
        check(l.seconds() > 0.0033 && l.seconds() < 0.0044, "nine of ten refreshes are ready in time");
        for (int i = 0; i < 20000; ++i) l.took(1);
        check(l.seconds() <= 0.008, "a hitch does not put all of them off");
        for (int i = 0; i < 100; ++i) l.took(0.002);
        check(l.seconds() < 0.0035, "and what took long a while ago is forgotten within a second");
    }
    {
        Pulse p;
        p.set(100, after(0));
        for (int i = 1; i <= 30; ++i) p.seen(101 + i, after(i * 0.02), 50);
        check(131 - p.at(after(0.6), 50) < 0.35, "a vblank behind: it has caught up most of that within half a second");
        const double at = p.at(after(0.6), 50);
        check(p.at(after(9), 50) - at < 2.6, "no vblank comes any more: it stands still");
        p.seen(at - 2, after(0.6), 50);
        check(p.at(after(0.62), 50) == at, "far ahead: it waits");
        p.set(7, after(1));
        check(std::fabs(p.at(after(1.02), 50) - 8) < 1e-6, "begun anew it goes at the game's own speed");
        p.set(0, after(2)), p.seen(3.9, after(2), 50);
        check(p.at(after(2.02), 50) < 1.51, "never more than half as fast again");
        p.set(0, after(3));
        for (int i = 0; i < 2000; ++i) p.seen(p.at(after(3 + i * 0.02), 50) + 3, after(3 + i * 0.02), 50);
        p.seen(p.at(after(43), 50), after(43), 50);
        check(p.speed() < 1.11, "what it was behind for long does not make it run on");
    }
    std::printf("pulse: %d failed\n", g_failed);
    return g_failed != 0;
}
