// The pyreflies at the word Play: the game's own ones on new paths. Each repeats a stretch of one recorded flight, every wisp it leaves behind with the wisp's own shapes, colours and life. Nothing flies about
// until the word is pointed at: then they come up along its line, one now and one then, and go again. When it is pressed the word itself dissolves into them, and only then do they spread. Everything fades in
// and out. No two are alike and no two pointings: when one comes and where, which flight it repeats and from where on, how it is turned, how large, bright and quick it is, its colour, its way and how long it
// lives are thrown anew. Plain C++: tests/campsite.cpp measures it.
#pragma once
#include <chrono>

#include "stage_play.hpp"

namespace scene {
struct LightCorner { float p[3], st[2], c[4]; };

class Motes {
public:
    static constexpr int kOn = 6, kOut = 44;    // about so many are there at once while the word is pointed at; into so many it comes apart
    static constexpr double kApart = 7.5;       // no new one comes nearer to another than this (dots of the console's picture; the line is about a hundred long)
    static constexpr double kWide = 1.444;      // a dot of that picture is so much wider than high
    struct Birth { double at, x, y; };
    std::vector<Birth> *births = nullptr;       // (tests) where and when each one came, in seconds of its clock
    unsigned long long fixed = 0;               // (tests) the seed of the next pointing; 0: another one each time

    explicit Motes(double cam_x = 435.508, double cam_y = 629.067) : cam{cam_x, cam_y} {}
    double chance() {   // 0 to 1 (splitmix64)
        unsigned long long z = seed += 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull, z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return static_cast<double>((z ^ (z >> 31)) >> 11) / 9007199254740992.0;
    }
    void anew() {
        static unsigned long long times = 0;   // (the clock alone can say the same twice: Windows' goes in steps)
        seed = fixed ? fixed++ * 0xD1342543DE82EF95ull : seed ^ (static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()) + (++times << 48)) * 0xD1342543DE82EF95ull;
    }
    // left, right, top: the line under the word, in the console's picture
    void step(const stage::Stage &s, double dt, double left, double right, double top, bool over, bool hidden, double since_play) {
        gather += ((over ? 1 : 0) - gather) * (1 - std::exp(-dt * 4.5)), seen += ((hidden ? 0 : 1) - seen) * (1 - std::exp(-dt * 9)), since = since_play;
        if (over && !pointed) anew(), born = false, pause = 0;
        pointed = over;
        if (!over && calm.empty() && free.empty()) return;
        learn(s);
        if (lib.empty()) return;
        part = std::min(part + dt * 30, 4.0);
        for (; part >= 1; part -= 1, clock += 1 / 30.0) {
            if (over && since < 0) come(left, right, top);
            for (Mote &m : calm) {
                stay(m, left, right, top);
                m.on = m.lit * gather * stage::soft(m.age / m.in) * stage::soft((m.end - m.age) / m.out) * flicker(m);
                one(m);
            }
            stage::drop_if(calm, [&](const Mote &m) { return (m.age >= m.end || (!over && gather < .01)) && m.wisps.empty(); });
            stage::drop_if(free, [](const Mote &m) { return m.age >= m.end && m.wisps.empty(); });
            for (Mote &m : free) {
                if (since * 30 < m.start) continue;
                m.head += m.bend * std::sin(m.age * m.beat + m.phase);
                const double k = .3 + .7 * stage::soft((m.age - m.freed) / 24);
                m.vx += ((m.gx + m.speed * std::cos(m.head) / kWide) * k - m.vx) * .14, m.vy += ((m.gy + m.speed * std::sin(m.head)) * k - m.vy) * .14;
                m.on += (m.lit * stage::soft((m.age - m.freed + (m.freed > 0 ? 99 : 0)) / m.in) * stage::soft((m.end - m.age) / m.out) * flicker(m) - m.on) * .3;
                if (m.age >= m.end) m.on = 0;
                one(m);
            }
        }
    }
    // The word comes apart: `from` are places in its letters, more than are needed. From each that is taken a pyrefly rises, at a moment of its own while the word dissolves; the ones at the line go with them
    void burst(const stage::Stage &s, std::vector<std::array<double, 2>> from) {
        learn(s);
        if (lib.empty() || from.empty()) return;
        double mx = 0, my = 0;
        for (const auto &p : from) mx += p[0] / static_cast<double>(from.size()), my += p[1] / static_cast<double>(from.size());
        for (size_t i = from.size(); i > 1; --i) std::swap(from[i - 1], from[static_cast<size_t>(chance() * static_cast<double>(i))]);
        const auto away = [&](Mote &m, double least, double most) {   // outwards and up, each its own way
            const double a = std::atan2(m.y - my, (m.x - mx) * kWide) + (chance() - .5) * 2.6, v = least * std::pow(most / least, chance());
            m.gx = v * std::cos(a) / kWide, m.gy = v * std::sin(a) * .6 - .12 - .75 * chance() * chance(), m.speed = .08 + .5 * chance();
        };
        std::vector<std::array<double, 2>> taken;
        for (const auto &p : from) {
            if (taken.size() >= static_cast<size_t>(kOut)) break;
            if (std::any_of(taken.begin(), taken.end(), [&](const auto &t) { return std::hypot((t[0] - p[0]) * kWide, t[1] - p[1]) < 1.8; })) continue;   // (not twice from the same spot)
            taken.push_back(p);
            Mote m = mote(p[0], p[1]);
            m.size = .3 + .65 * chance() * (.5 + .5 * chance()), m.lit = 1.1 + 1.5 * chance();
            m.start = 2 + chance() * stage::kMelt * 26, m.in = 4 + 9 * chance(), m.out = 14 + 26 * chance(), m.end = 34 + 80 * chance();
            away(m, .15, 1.5), free.push_back(std::move(m));
            if (births) births->push_back({m.start / 30, p[0], p[1]});
        }
        for (Mote &m : calm) {
            m.start = 0, m.freed = m.age, m.end = std::max(m.age, 1.0) + 40 + 60 * chance(), m.lit = std::max(1.2 + .9 * chance(), m.lit);
            away(m, .2, 1.1), free.push_back(std::move(m));
        }
        calm.clear();
    }
    void back() { free.clear(), calm.clear(), gather = 0, since = -1, pointed = false; }
    size_t count() const { return calm.size() + free.size(); }
    std::vector<double> living() const {   // (tests) where the ones are that can be seen at the line
        std::vector<double> r;
        for (const Mote &m : calm) if (m.age < m.end && m.on > .05) r.push_back(m.x);
        return r;
    }
    void draw(const stage::Stage &s, int kind, std::vector<LightCorner> &to) const {
        const double all = 1.25 * seen;
        const auto each = [&](const Mote &m) {
            if (kind == 5) for (const Wisp &w : m.wisps) {
                const std::vector<int> &life = *w.life;
                const double n = static_cast<double>(life.size()) - 1, a = std::min(w.age + part * w.tempo, n - .001), i = std::floor(a);
                put(s, to, m, life[static_cast<size_t>(i)], life[static_cast<size_t>(i) + 1], a - i, w.X, w.Y, w.x, w.y, w.size, w.turn, w.on * all * stage::soft((a + 1) / 6) * stage::soft((n - a) / 12));
            } else if (m.on > .003) for (const Heart &h : lib[static_cast<size_t>(m.f)].heart)
                if (h.kind == kind) put(s, to, m, h.j, h.j, 0, h.X, h.Y, m.px + (m.x - m.px) * part, m.py + (m.y - m.py) * part, m.size, m.turn, m.on * all * .8);
        };
        for (const Mote &m : calm) each(m);
        for (const Mote &m : free) each(m);
    }

private:
    using u32 = stage::u32;
    struct Heart { int kind, j; double X, Y; };
    struct Born { std::vector<int> life; double X, Y; };
    struct Kept { std::vector<std::vector<Born>> born; std::vector<Heart> heart; double pace = 1, light = 0; };   // of one long flight: the wisps it sent out picture by picture, their places as seen from the pyrefly; and its light, where it is brightest. pace: how many of its pictures go by in one
    struct Wisp { const std::vector<int> *life; double X, Y, x, y, age, tempo, size, turn, on; };
    struct Mote {
        int f = 0;                                        // which flight,
        double q = 0, pace = 1, tempo = 1;                // where in it, how quickly it leaves wisps, how quickly those live
        double turn = 0, side = 1, size = 1, tint[3] = {1, 1, 1};
        double x = 0, y = 0, px = 0, py = 0, vx = 0, vy = 0;
        double head = 0, speed = 0, bend = 0, beat = 0, phase = 0, gx = 0, gy = 0;   // where it is going, how it winds; and the way out after Play
        double on = 0, lit = 1, deep = 0, blink = 0;      // how bright it is and may be; how it flickers
        double age = 0, start = 0, end = 1, in = 8, out = 16, freed = 0;             // in pictures, 30 a second
        std::vector<Wisp> wisps;
    };
    double cam[2];
    std::vector<Kept> lib;
    const stage::Stage *of = nullptr;
    std::vector<Mote> calm, free;
    double gather = 0, seen = 1, part = 0, clock = 0, since = -1;
    bool pointed = false, born = false;   // born: the first one is there
    double pause = 0;                     // pictures in which none comes, after one has
    unsigned long long seed = 0x5EED;

    double flicker(const Mote &m) const { return 1 - m.deep * (.5 + .5 * std::sin(m.age * m.blink + m.phase * 3)); }
    // Whether one comes now: the fewer there are, the likelier, and never by the clock; but not two in the same moment
    void come(double left, double right, double top) {
        const double there = static_cast<double>(std::count_if(calm.begin(), calm.end(), [](const Mote &m) { return m.age < m.end; }));
        if (--pause > 0 || chance() > 1 - std::exp(-(born ? std::min(3.6, 1.15 * std::max(0.0, kOn + 2.4 - there)) : 7) / 30)) return;
        const double c = (left + right) / 2, w = (right - left) * .47;
        for (int i = 0; i < 12; ++i) {
            const double x = c + w * (chance() * 2 - 1), y = top - 1 - 10 * std::pow(chance(), 1.4);
            if (std::any_of(calm.begin(), calm.end(), [&](const Mote &m) { return std::fabs(m.x - x) < kApart; })) continue;
            calm.push_back(mote(x, y));
            born = true, pause = 3 + 5 * chance();
            if (births) births->push_back({clock, x, y});
            return;
        }
    }
    void stay(Mote &m, double left, double right, double top) {   // it winds about near the line, and gives way to the others
        m.head += m.bend * std::sin(m.age * m.beat + m.phase);
        double vx = m.speed * std::cos(m.head) / kWide, vy = m.speed * .7 * std::sin(m.head);
        vx += std::max(0.0, left + 2 - m.x) * .05 - std::max(0.0, m.x - right + 2) * .05, vy += std::max(0.0, top - 13 - m.y) * .05 - std::max(0.0, m.y - top - .5) * .08;
        for (const Mote &o : calm) if (const double d = m.x - o.x; &o != &m && o.age < o.end && std::fabs(d) < kApart) vx += (d < 0 ? -1 : 1) * (kApart - std::fabs(d)) * .09;
        m.vx += (vx - m.vx) * .12, m.vy += (vy - m.vy) * .12;
    }
    void learn(const stage::Stage &s) {
        if (of == &s) return;
        of = &s, lib.clear(), calm.clear(), free.clear();
        std::vector<bool> comes(s.light_kind.size());
        for (u32 i = 0; i + 1 < s.pictures; ++i) for (u32 j = s.light_at[i]; j < s.light_at[i + 1]; ++j) if (s.light_next[j] >= 0) comes[s.light_at[i + 1] + static_cast<u32>(s.light_next[j])] = true;
        for (const stage::Flight &f : s.flights) {
            if (f.to - f.from < 60 || f.path[2] >= 130) continue;
            Kept k;
            double most = 0;
            size_t all = 0;
            double light = 0;   // the white light of all it leaves behind
            for (u32 q = f.from + 1; q < f.to; ++q) {
                const auto e = stage::along(f, q);
                const double X = 256 + e[0] * cam[0] / e[2], Y = 208 + e[1] * cam[1] / e[2];
                std::vector<Born> born;
                std::vector<Heart> heart;
                double sum = 0;
                for (u32 j = s.light_at[q]; j < s.light_at[q + 1]; ++j) {
                    const int kind = s.light_kind[j];
                    if (kind != 5 && kind > 1) continue;
                    const auto m = middle(s, j);
                    if (std::hypot(m[0] - X, m[1] - Y) > 16) continue;
                    if (kind < 2) { heart.push_back({kind, static_cast<int>(j), X, Y}), sum += s.light_colour[j * size_t{4} + 3]; continue; }
                    if (comes[j]) continue;
                    Born b{{}, X, Y};
                    for (u32 i = j, p = q;;) {
                        b.life.push_back(static_cast<int>(i));
                        if (p + 1 >= s.pictures || s.light_next[i] < 0 || b.life.size() > 44) break;
                        i = s.light_at[p + 1] + static_cast<u32>(s.light_next[i]), ++p;
                    }
                    if (b.life.size() <= 13) continue;
                    for (const int i : b.life) { const stage::u8 *c = &s.light_colour[static_cast<size_t>(i) * 4]; light += static_cast<double>(c[3]) * std::min({c[0], c[1], c[2]}); }
                    born.push_back(std::move(b));
                }
                if (sum > most) most = sum, k.heart = heart;
                all += born.size(), k.born.push_back(std::move(born));
            }
            k.pace = k.born.empty() ? 0 : static_cast<double>(all) / static_cast<double>(k.born.size());
            k.light = light / static_cast<double>(std::max<size_t>(1, k.born.size()));
            if (all) lib.push_back(std::move(k));
        }
        // the ones that leave the most light behind (many are thin and green), several of them for their different colours; and as fast that each leaves as much as was found right for Play: a new wisp and a
        // third in a picture
        std::sort(lib.begin(), lib.end(), [](const Kept &a, const Kept &b) { return a.light > b.light; });
        while (lib.size() > 6 || (lib.size() > 1 && lib.back().light < lib.front().light * .4)) lib.pop_back();
        for (Kept &k : lib) k.pace = std::clamp(1.32 / k.pace, 1.0, 4.0);
    }
    Mote mote(double x, double y) {
        static const double kTints[5][3] = {{1, 1, 1}, {1.2, .95, .72}, {1.15, .8, 1.05}, {.78, .98, 1.25}, {1.1, 1.1, .92}};   // as it is, gold, rose, blue, pale
        Mote m;
        double all = 0;
        for (const Kept &k : lib) all += std::sqrt(k.light);
        for (int i = 0; i < 4; ++i) {   // (not all of them from the same flight)
            double z = chance() * all;
            m.f = 0;
            while (m.f + 1 < static_cast<int>(lib.size()) && (z -= std::sqrt(lib[static_cast<size_t>(m.f)].light)) > 0) ++m.f;
            if (std::count_if(calm.begin(), calm.end(), [&](const Mote &o) { return o.f == m.f && o.age < o.end; }) < 2) break;
        }
        const Kept &k = lib[static_cast<size_t>(m.f)];
        m.q = chance() * static_cast<double>(k.born.size()), m.pace = k.pace * (.6 + .85 * chance()), m.tempo = .72 + .68 * chance();
        m.turn = chance() * 2 * stage::kPi, m.side = chance() < .5 ? -1 : 1, m.size = .4 + .6 * chance();
        const double *const a = kTints[static_cast<size_t>(chance() * 5)], much = chance();
        for (size_t e = 0; e < 3; ++e) m.tint[e] = (1 + (a[e] - 1) * much) * (.92 + .16 * chance());
        m.x = m.px = x, m.y = m.py = y;
        m.head = chance() * 2 * stage::kPi, m.speed = .04 + .42 * chance() * chance(), m.bend = .015 + .075 * chance(), m.beat = .03 + .09 * chance(), m.phase = chance() * 2 * stage::kPi;
        m.lit = .5 + .65 * chance(), m.deep = .5 * chance() * chance(), m.blink = .12 + .3 * chance();
        m.in = 7 + 15 * chance(), m.out = 14 + 24 * chance(), m.end = 46 + 96 * chance();
        return m;
    }
    void one(Mote &m) {   // a picture further
        m.px = m.x, m.py = m.y, m.x += m.vx, m.y += m.vy, ++m.age;
        const Kept &k = lib[static_cast<size_t>(m.f)];
        const double was = m.q;
        m.q += m.pace;
        for (Wisp &w : m.wisps) w.age += w.tempo;
        stage::drop_if(m.wisps, [](const Wisp &w) { return w.age >= static_cast<double>(w.life->size()) - 1; });
        if (m.on > .02) for (double q = std::floor(was) + 1; q <= m.q; ++q) for (const Born &b : k.born[static_cast<size_t>(q) % k.born.size()])
            m.wisps.push_back({&b.life, b.X, b.Y, m.x, m.y, 0, m.tempo * (.85 + .3 * chance()), m.size * (.8 + .4 * chance()), m.turn + (chance() - .5) * 1.1, m.on});
        m.q = std::fmod(m.q, static_cast<double>(k.born.size()));
    }
    static std::array<double, 2> middle(const stage::Stage &s, size_t j) { const stage::i16 *a = &s.light_xy[j * 6]; return {(a[0] + (a[2] + a[4]) / 2.0) / 16, (a[1] + (a[3] + a[5]) / 2.0) / 16}; }
    // light j on its way to n (f of it), as it lies about X, Y, laid about x, y: z as large, turned and mirrored
    static void put(const stage::Stage &s, std::vector<LightCorner> &to, const Mote &m, int j, int n, double f, double X, double Y, double x, double y, double z, double turn, double al) {
        const size_t J = static_cast<size_t>(j), N = static_cast<size_t>(n);
        const stage::u8 *c = &s.light_colour[J * 4], *d = &s.light_colour[N * 4], *u = &s.light_st[J * 4];
        const double h = (c[3] + (d[3] - c[3]) * f) / 128 * al;
        if (h <= .001) return;
        const auto a = middle(s, J), b = middle(s, N);
        const stage::i16 *e = &s.light_xy[J * 6];
        const double co = std::cos(turn), si = std::sin(turn);
        const auto laid = [&](double dx, double dy) { dx *= kWide * m.side; return std::array<double, 2>{(dx * co - dy * si) * z / kWide, (dx * si + dy * co) * z}; };
        const auto at = laid(a[0] + (b[0] - a[0]) * f - X, a[1] + (b[1] - a[1]) * f - Y), ax = laid(e[2] / 16.0, e[3] / 16.0), bx = laid(e[4] / 16.0, e[5] / 16.0);
        for (const int k : {0, 1, 2, 1, 3, 2}) {
            const int p = k & 1, q = k >> 1;
            to.push_back({{static_cast<float>(x + at[0] + (p - .5) * ax[0] + (q - .5) * bx[0]), static_cast<float>(y + at[1] + (p - .5) * ax[1] + (q - .5) * bx[1]), 0}, {u[p] / 240.0f, u[2 + q] / 240.0f},
                          {static_cast<float>(c[0] / 128.0 * m.tint[0]), static_cast<float>(c[1] / 128.0 * m.tint[1]), static_cast<float>(c[2] / 128.0 * m.tint[2]), static_cast<float>(h)}});
        }
    }
};
}  // namespace scene
