// How many pictures in between a PC can make (runtime/src/gs/gpu/allowance.hpp), with made-up PCs, no game and no graphics needed: ninja ps2allowancetest
#include "gs/gpu/allowance.hpp"

#include <cstdio>

using ps2::gs::gpu::Allowance;
using ps2::gs::gpu::Stalls;

namespace {
int g_failed = 0;
void check(bool good, const char *what) { if (!good) ++g_failed, std::printf("FAILED: %s\n", what); }

// A graphics card that takes `game` of its time for the game's own pictures and `each` seconds for one in between. What is over the full time the game loses.
struct Pc {
    double game = 0.3, each = 0.003, stall = 0;
    bool elsewhere = false;   // something else holds the game up, and the card is idle
    double lost = 0, shown = 0, seconds = 0;
    void run(Allowance &a, double wanted, double time) {
        for (double t = 0; t < time; t += 0.25) {
            const double ask = std::min(a.limit(), wanted), room = std::max(0.0, 1 - game), can = std::min(ask, (room + 0.12) / each);   // (a little more than there is room for gets in the game's way)
            const double load = game + can * each;
            Allowance::Span s;
            s.wanted = wanted, s.made = can, s.card = std::min(1.0, load), s.thread = 0.4;
            s.lost = std::max(0.0, load - 1) * 0.25 * 50;
            if (elsewhere) s.lost = 1.8, s.card = 0.2;
            if (stall > 0) s.lost = 8, s.nothing = true, stall -= 1;
            a.next(s), lost += s.nothing || elsewhere ? 0 : s.lost, shown += can * 0.25, seconds += 0.25;
        }
    }
};
}

int main() {
    {
        Allowance a;
        Pc pc;
        pc.run(a, 60, 20);
        check(a.limit() == 60 && pc.lost == 0 && pc.shown > 59 * 20, "a PC with time to spare: all 60, from the beginning");
        Pc fast;
        Allowance b;
        fast.each = 0.0005, fast.run(b, 1000, 40);
        check(fast.lost / 40 < 0.5 && b.limit() > 700, "unlimited: as many as there is room for");
    }
    {
        Allowance a;
        Pc pc;
        pc.game = 0.7, pc.run(a, 1000, 120);
        std::printf("a card with room for 100: %.1f a second, the game lost %.2f of 50 vblanks a second\n", pc.shown / 120, pc.lost / 120);
        check(pc.lost / 120 < 0.25 && pc.shown / 120 > 60, "a card with little room: fewer, and the game keeps its speed");
        pc.game = 0.2, pc.lost = pc.shown = 0, pc.run(a, 1000, 60);
        check(pc.shown / 60 > 120, "a lighter place: more again by itself");
    }
    {
        Allowance a;
        Pc pc;
        pc.game = 0.99, pc.each = 0.02, pc.run(a, 60, 120);
        std::printf("a card with no room: %.1f a second, the game lost %.2f of 50 vblanks a second\n", pc.shown / 120, pc.lost / 120);
        check(pc.lost / 120 < 0.5, "a card with no room: none, but for a try now and then, and the game hardly feels it");
        pc.game = 0.2, pc.each = 0.003, pc.run(a, 60, 12);
        check(a.limit() == 60, "and when there is room they are all back within seconds");
    }
    {
        Allowance a;
        Pc pc;
        pc.run(a, 60, 5), pc.elsewhere = true, pc.run(a, 60, 300);
        check(a.limit() == 60, "something else holds the game up (a window that is not seen): there are as many as before");
        pc.elsewhere = false, pc.stall = 8, pc.run(a, 60, 3);
        check(a.limit() == 60, "a stall says nothing");
    }
    {
        Allowance a;
        Allowance::Span s;
        s.wanted = 1000, s.made = 90, s.card = 0.6, s.thread = 0.9;
        for (int i = 0; i < 40; ++i) a.next(s);
        const double before = a.limit();
        s.lost = 1.8, a.next(s);
        check(a.limit() >= 50 && a.limit() < before, "a bad quarter of a second: fewer, not none");
        s.lost = 0;
        for (int i = 0; i < 60; ++i) a.next(s);
        const double again = a.limit();
        s.lost = 2.2, s.gap = 3.2, s.made = 25, a.next(s);
        check(a.limit() >= again, "one hitch of the game's own, as it goes into its pause");
        s.lost = 2.2, s.gap = 1.6, a.next(s);
        check(a.limit() > 40 && a.limit() < again, "many slow vblanks: fewer, by how many there were of late");
        s.gap = 0, s.lost = 0, s.card = 0.95, s.made = 20, a.next(s), a.next(s);
        check(a.limit() > 0, "hardly any of them for half a second (a pause is left)");
        s.lost = 3, s.card = 0.95, s.made = 40;
        for (int i = 0; i < 6; ++i) a.next(s);
        check(a.limit() == 0, "bad for longer: none");
        s.card = 0.2, s.thread = 0.2, s.made = 0;
        for (int i = 0; i < 40; ++i) a.next(s);
        check(a.limit() > 0, "and they come back though something else still holds the game up");
    }
    {
        Allowance a;
        Allowance::Span s;
        s.wanted = 1000, s.made = 60, s.card = 0.8, s.building = true;
        for (int i = 0; i < 100; ++i) a.next(s);
        check(a.limit() == 60, "no more while the draw programs are being built and the card has its hands full");
        s.card = 0.3, s.thread = 0.4;
        for (int i = 0; i < 40; ++i) a.next(s);
        check(a.limit() > 200, "but where there is much room");
    }
    {
        // (what a quarter of a second says, a few times over)
        const auto say = [](Allowance &a, int times, double lost, double card, double made) { Allowance::Span s; s.wanted = 1000, s.lost = lost, s.card = card, s.made = made; for (int i = 0; i < times; ++i) a.next(s); };
        Allowance::Span stall;
        stall.wanted = 1000, stall.lost = 8, stall.card = 1, stall.nothing = true;
        Allowance a;
        a.next(stall);
        check(a.limit() == 60, "a stall says nothing, though the card is full");
        say(a, 2, 1.2, 0.95, 60);
        check(a.limit() < 60, "two bad quarters of a second, each of them not bad enough alone");
        Allowance b;
        say(b, 9, 0.4, 0.95, 60);
        check(b.limit() < 60, "a little too slow for two seconds");
        Allowance c;
        say(c, 12, 0, 0.95, 20);
        check(c.limit() < 60, "the card does not get further: fewer, though the game is in time");
        Allowance d;
        say(d, 1, 2, 0.2, 60);
        check(d.limit() == 60 && *d.why(), "no more while something else holds the game up, and it says so");
        say(d, 40, 0.6, 0.2, 60), say(d, 8, 0, 0.2, 60);
        const double before = d.limit();
        say(d, 4, 0, 0.75, 60);
        check(d.limit() >= before, "what the game lost by something else is not held against them later");
        Allowance e;
        say(e, 40, 0, 0.3, 200);
        say(e, 2, 3, 0.95, 200);
        const double less = e.limit();
        say(e, 9, 0, 0.8, less);
        check(less < 130 && e.limit() > less && e.limit() < 200, "near to where it was too much it goes on slowly");
        const auto none = [&](Allowance &x) { int n = 0; while (x.limit() > 0 && n < 100) say(x, 1, 3, 0.95, 40), ++n; for (n = 0; x.limit() <= 0 && n < 100; ++n) say(x, 1, 0, 0.2, 0); return n; };
        Allowance f;
        const int first = none(f), second = none(f);
        say(f, 100, 0, 0.3, 60);
        const int later = none(f);
        check(first <= 5 && second > first && later == first, "none for a second; for longer when that was too soon; and after a good while for a second again");
        for (int i = 0; i < 6; ++i) none(f);
        check(none(f) <= 33, "never for longer than eight seconds");
    }
    {
        // Alt+Tab: there are none when another window comes to the front, and the PC has room: they come back meanwhile. What the game loses as the windows change is not held against them, and the number stays
        const auto say = [](Allowance &a, int times, double lost, double card, double made, bool excused, bool nothing) { Allowance::Span s; s.wanted = 200, s.lost = lost, s.gap = 1, s.card = card, s.made = made, s.excused = excused, s.nothing = nothing; for (int i = 0; i < times; ++i) a.next(s); };
        Allowance a;
        say(a, 12, 5, 1, 30, false, false);
        check(a.limit() == 0, "a full card: none");
        say(a, 12, 0, 0.3, 0, true, false);
        check(a.limit() >= 30, "and with another window in front they come back when there is room");
        Allowance b;
        say(b, 30, 0, 0.3, 200, false, false);
        const double before = b.limit();
        say(b, 4, 6, 1, 200, true, false), say(b, 40, 9, 1, 0, false, true);
        check(before > 150 && b.limit() == before, "a window that changes, or that nobody sees: the number of before");
        say(b, 4, 0, 0.3, 200, true, false);
        check(b.limit() >= before, "and back in front it may go up at once");
        Allowance c;
        say(c, 12, 5, 1, 30, false, false), say(c, 40, 9, 1, 0, false, true), say(c, 1, 0, 0.3, 0, true, false);
        check(c.limit() > 0, "the time without any goes on while nobody sees the window");
    }
    {
        Stalls s;
        check(!s.single(0.02, 10) && s.single(0.4, 11) && !s.single(0.1, 11.2) && !s.single(0.1, 13) && s.single(0.4, 20), "one long gap is a stall, many are the PC");
    }
    {
        // The shattering screen on a chip inside a processor: 6 of 12 vblanks each quarter of a second, and nearly all of the loss is one gap of 5
        Allowance a;
        Allowance::Span s;
        s.wanted = 1000, s.lost = 6, s.gap = 6, s.card = 0.95, s.made = 40;
        a.next(s);
        check(a.limit() == 60, "a long gap once is a hitch");
        for (int i = 0; i < 6; ++i) a.next(s);
        check(a.limit() == 0, "one in each quarter of a second is a chip that is too slow for them");
    }
    {
        // The card is full while another window is in front: that is not a card that does not get further. And small gaps, one in each quarter of a second, are no hitches
        Allowance a;
        Allowance::Span s;
        s.wanted = 1000, s.card = 0.95, s.made = 10, s.excused = true;
        for (int i = 0; i < 16; ++i) a.next(s);
        check(a.limit() == 60, "few of them while another window is in front say nothing");
        Allowance b;
        Allowance::Span t;
        t.wanted = 60, t.made = 60, t.card = 0.75, t.gap = 2.6, t.lost = 1.6;
        for (int i = 0; i < 3; ++i) b.next(t);
        check(b.limit() < 60, "the same small gap again and again counts");
    }
    for (const double each : {0.05, 0.03, 0.02}) {
        // A slow graphics chip: each picture in between takes it that long, and each vblank of a heavy place more than 60 ms with them. The game has its speed again, for there are none but for a try now and then
        Allowance a;
        Stalls stalls;
        double now = 0, since = 0, from = 0, gap = 0, came = 0, stalled = -99, made = 0, card = 0, v10 = 0;
        long v = 0;
        while (now < 40) {
            const double n = a.limit() / 50, work = 0.015 + n * each;
            now += std::max(0.02, work), ++v, made += n, card += work;
            if (stalls.single(now - came, now)) stalled = now;
            gap = std::max(gap, now - came), came = now;
            if (now < 10) v10 = static_cast<double>(v);
            const double t = now - since;
            if (t < 0.25) continue;
            Allowance::Span s;
            s.seconds = t, s.lost = t * 50 - (static_cast<double>(v) - from), s.gap = gap * 50, s.wanted = 1000, s.card = std::min(1.0, card / t), s.thread = 0.3, s.made = made / t, s.nothing = now < stalled + t;
            a.next(s), since = now, from = static_cast<double>(v), gap = made = card = 0;
        }
        const double speed = (static_cast<double>(v) - v10) / 30;
        std::printf("a chip that takes %.0f ms for one: %.1f of 50 vblanks a second\n", each * 1000, speed);
        check(speed > 46, "a slow chip: the number goes down, and the game has its speed");
    }
    std::printf("allowance: %d failed\n", g_failed);
    return g_failed != 0;
}
