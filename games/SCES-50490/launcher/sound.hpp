// The launcher's sound: the campsite's wind, fire, ribbon and pyreflies, one beep for everything that is pressed, and the start of the game. All of it is made here from the samples of the player's own disc
// (stage.hpp), sample by sample, so that a test can have it as a file (tests/campsite.cpp) where the launcher sends it to the sound card (sound_out.inc). No music. Plain C++.
// The balance was found by ear on a prototype; kMix is the only place to change it. Nothing starts at once: everything comes from silence.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>

#include "stage_play.hpp"

namespace sound {
constexpr double kRate = 48000;
constexpr struct {
    double wind = .82, gust = .53, fire = .62, crackle = 1.55, ribbon = .085, fly = .17, flock = .025, menu = .27, begin = .2, woosh = .18;
    double wind_low = 140, wind_high = 5200;   // Hz: what is left of the wind below and above
    double fly_near = 85, fly_far = 1.2;       // a pyrefly this far away has its full loudness; how fast it falls behind that
    double start = 2.5;                        // seconds until everything has faded in
} kMix{};
constexpr double kVol = 2.0 / 32767;           // the console's voice volumes

struct Clip { std::vector<float> v; double loop = 0; };   // loop: where it goes back to
inline Clip decode(const stage::Sample &s) {
    static const int kFilter[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
    Clip c;
    c.v.reserve(s.blocks.size() / 16 * 28), c.loop = s.loop * 28.0;
    int p = 0, q = 0;
    for (std::size_t k = 0; k + 16 <= s.blocks.size(); k += 16) {
        const int shift = std::min(s.blocks[k] & 15, 12), *f = kFilter[std::min(4, s.blocks[k] >> 4 & 7)];
        for (std::size_t j = 2; j < 16; ++j)
            for (const int x : {s.blocks[k + j] & 15, s.blocks[k + j] >> 4}) {
                const int v = std::clamp((((x > 7 ? x - 16 : x) * 4096) >> shift) + ((p * f[0] + q * f[1] + 32) >> 6), -32768, 32767);
                q = p, p = v, c.v.push_back(static_cast<float>(v) / 32768.0f);
            }
    }
    return c;
}
struct Player {   // a clip at some speed
    const Clip *clip = nullptr;
    double at = 0, rate = 1;
    bool loops = true, over = false;
    float next() {
        const std::size_t n = clip ? clip->v.size() : 0;
        if (over || !n) return 0;
        while (at >= static_cast<double>(n)) {
            if (!loops) { over = true; return 0; }
            at -= static_cast<double>(n) - clip->loop;
        }
        const std::size_t i = static_cast<std::size_t>(at);
        const float a = clip->v[i], b = i + 1 < n ? clip->v[i + 1] : loops ? clip->v[static_cast<std::size_t>(clip->loop)] : 0.0f;
        const float r = a + (b - a) * static_cast<float>(at - static_cast<double>(i));
        at += rate;
        return r;
    }
};
struct Glide {   // a value that goes towards another one: `slow` seconds for two thirds of the way
    double now = 0, to = 0, k = 1;
    void go(double target, double slow) { to = target, k = 1 - std::exp(-1 / (std::max(slow, 1e-4) * kRate)); }
    double next() { return now += (to - now) * k; }
};
struct Filter {   // two poles, two zeros
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    enum Kind { kLow, kHigh, kBand };
    void bell(double hz, double q, double db) {   // more or less of what is near a pitch
        const double w = 2 * stage::kPi * hz / kRate, c = std::cos(w), a = std::sin(w) / (2 * q), g = std::pow(10, db / 40), n = 1 + a / g;
        b0 = (1 + a * g) / n, b1 = a1 = -2 * c / n, b2 = (1 - a * g) / n, a2 = (1 - a / g) / n;
    }
    void set(Kind kind, double hz, double q) {   // q: of kLow and kHigh in dB, as in a browser, where this was tuned
        const double w = 2 * stage::kPi * std::min(hz, kRate * .49) / kRate, c = std::cos(w), a = std::sin(w) / (2 * (kind == kBand ? q : std::pow(10, q / 20))), n = 1 + a;
        if (kind == kLow) b0 = b2 = (1 - c) / 2 / n, b1 = (1 - c) / n;
        else if (kind == kHigh) b0 = b2 = (1 + c) / 2 / n, b1 = -(1 + c) / n;
        else b0 = a / n, b1 = 0, b2 = -a / n;
        a1 = -2 * c / n, a2 = (1 - a) / n;
    }
    double next(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1, x1 = x, y2 = y1, y1 = std::fabs(y) < 1e-18 ? 0 : y;
        return y;
    }
};
// A place around the head: what each ear hears of it. The sound comes later to the ear that is turned away, duller and a little less loud (the head as a ball: a delay and one shelf for each ear), and a head
// and its ears give every sound a colour: fuller at 200 Hz, less at 1400 and 6300 (as measured heads have it on the whole, the one in browsers among them, with which the campsite was tuned)
class Ears {
public:
    Ears() { colour[0].set(Filter::kHigh, 42, 0), colour[1].bell(200, .65, 4.6), colour[2].bell(1350, 1.0, -4.2), colour[3].bell(6300, 1.6, -5.5); }
    void place(const std::array<double, 3> &p, double full, double fall, bool at_once = false) {   // right, down, away
        const double d = std::max(1e-6, std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]));
        const double gain = full / (full + fall * (std::max(d, full) - full)), side = std::asin(std::clamp(p[0] / d, -1.0, 1.0));   // the angle to the plane between the ears
        for (int e = 0; e < 2; ++e) {
            const double away = stage::kPi / 2 - (e ? side : -side);   // between this ear and the sound
            const double shelf = 1.05 + .95 * std::cos(away / (150.0 / 180 * stage::kPi) * stage::kPi), late = away < stage::kPi / 2 ? -std::cos(away) : away - stage::kPi / 2;
            loud[e].go(gain * std::pow(10, (e ? 1.75 : -1.75) * std::clamp(p[0] / d, -1.0, 1.0) / 20), .06), alpha[e].go(shelf, .06), delay[e].go((late + 1) * .0875 / 343 * kRate, .06);
            if (at_once || first) loud[e].now = loud[e].to, alpha[e].now = alpha[e].to, delay[e].now = delay[e].to;
        }
        first = false;
    }
    void next(double x, double &left, double &right) {
        for (Filter &f : colour) x = f.next(x);
        line[write & 127] = static_cast<float>(x);
        for (int e = 0; e < 2; ++e) {
            const double d = delay[e].next(), i = std::floor(d), f = d - i;
            const double v = line[(write - static_cast<unsigned>(i)) & 127] * (1 - f) + line[(write - static_cast<unsigned>(i) - 1) & 127] * f;
            const double a = alpha[e].next(), w = 343 / .0875 / kRate, n = 1 + w;   // (1 + a s / 2w0) / (1 + s / 2w0), by the bilinear transform
            const double y = ((w + a) * v + (w - a) * x1[e] - (w - 1) * y1[e]) / n;
            x1[e] = v, y1[e] = y;
            (e ? right : left) += y * loud[e].next() * .82;   // (as loud as the browser's own)
        }
        ++write;
    }
private:
    Glide loud[2], alpha[2], delay[2];
    Filter colour[4];
    float line[128] = {};
    double x1[2] = {}, y1[2] = {};
    unsigned write = 0;
    bool first = true;
};

// A cry of a pyrefly: what the game plays when a body turns into pyreflies is four voices of three samples that swell and fall, one recording without an end. Each: its sample, its speed and how that
// wavers, when it begins, and how loud it is about every second and a half
struct Cry { const char *sample; double rate, waver, slow, from; std::array<double, 5> loud; };
constexpr Cry kCries[] = {{"cry_high", .89, .035, 3.1, 0, {1500, 2900, 5000, 1700, 2700}}, {"cry_high", .865, .025, 2.3, .7, {800, 3300, 4300, 3600, 1300}},
                          {"cry_deep", .286, .01, 1.3, 0, {300, 4300, 4700, 4100, 2500}}, {"cry_wide", .37, .012, 4.7, 0, {500, 1400, 1300, 900, 1100}}};
inline Clip cries(const std::map<std::string, Clip> &clips) {
    constexpr double len = 6.2, join = .7;
    std::vector<double> d(static_cast<std::size_t>(len * kRate));
    for (const Cry &c : kCries) {
        const auto clip = clips.find(c.sample);
        if (clip == clips.end()) continue;
        Player p{&clip->second};
        for (std::size_t i = static_cast<std::size_t>(c.from * kRate); i < d.size(); ++i) {
            const double t = static_cast<double>(i) / kRate, x = t / len * 4, k = std::floor(x), f = stage::soft(x - k);
            const std::size_t j = static_cast<std::size_t>(k);
            p.rate = c.rate + c.waver * std::sin(t / c.slow * 2 * stage::kPi + c.rate * 40);
            d[i] += p.next() * (c.loud[j] + (c.loud[std::min<std::size_t>(j + 1, 4)] - c.loud[j]) * f) * std::min(1.0, (t - c.from) / .15) * kVol;
        }
    }
    Clip r;
    const std::size_t x = static_cast<std::size_t>(join * kRate), n = d.size() - x;
    for (std::size_t i = 0; i < n; ++i) r.v.push_back(static_cast<float>(i < x ? d[i] * std::sqrt(static_cast<double>(i) / x) + d[n + i] * std::sqrt(1 - static_cast<double>(i) / x) : d[i]));
    return r;
}

// Everything that is heard. The window tells it what is seen (tell), what is pressed (beep, begin, hush) and how loud; mix fills the next part of the sound card's buffer, on a thread of its own
class Mixer {
public:
    // stage: may be nothing (no disc yet): then there is only what the window plays, if a sound is given for it. start: the sound of Play, from the HD Remaster when the player has it
    void load(std::shared_ptr<const stage::Stage> s, Clip start_sound) {   // (takes a while: not on the window's thread)
        auto n = std::make_shared<Loaded>();
        n->stage = std::move(s), n->start = std::move(start_sound);
        if (n->stage) for (const auto &[name, e] : n->stage->samples) n->clips[name] = decode(e);
        n->cry = cries(n->clips);
        if (n->start.v.empty() && !n->cry.v.empty()) {   // no HD Remaster: a cry of the pyreflies that comes up quickly and goes away, over a second
            n->start.v.resize(static_cast<std::size_t>(1.3 * kRate));
            Player p{&n->cry, 1.9 * kRate, 1.26}, q{&n->cry, 2.6 * kRate, .84};
            for (std::size_t i = 0; i < n->start.v.size(); ++i) {
                const double t = static_cast<double>(i) / kRate;
                n->start.v[i] = static_cast<float>((p.next() + .8 * q.next()) * stage::soft(t / .09) * (1 - stage::soft((t - .25) / 1.05)));
            }
        }
        std::lock_guard<std::mutex> l(lock);
        coming = std::move(n), fresh = true;
    }
    void volume(double v) { loud = v * v; }   // 0 to 1; the ear hears half as loud where the slider is at half
    void beep() { ++beeps; }
    void begin() { ++begins; }                // Play: the start of the game, the way in, and everything else goes away
    void back() { ++backs; }                  // it did not start: all is as before
    void tell(double picture, double burn, bool shown) { pic = picture, fire_clock = burn, playing = shown; }   // shown: the campsite is on the window
    void mix(float *out, std::size_t frames, double picture_rate = 30) {   // left and right in turn
        if (fresh) take();
        for (std::size_t done = 0; done < frames; done += 480) part(out + done * 2, std::min<std::size_t>(480, frames - done), picture_rate);
    }

private:
    struct Loaded { std::shared_ptr<const stage::Stage> stage; std::map<std::string, Clip> clips; Clip cry, start; };
    std::mutex lock;
    std::shared_ptr<Loaded> coming, L;
    std::atomic<bool> fresh{false}, playing{false};
    std::atomic<double> loud{.16}, pic{0}, fire_clock{0};
    std::atomic<int> beeps{0}, begins{0}, backs{0};
    int beeped = 0, begun = 0, backed = 0;

    double scene = -1;   // seconds since the campsite began, -1: it has not
    bool heard = false;  // it is on the window
    double told = -1, seen = 0, burn = 0;
    Glide out_gain, world;
    double sinks = -1;   // until the campsite falls silent after Play
    // the wind
    struct Blow { Player p; Glide left, right; const stage::Curve *c = nullptr; };
    std::vector<Blow> winds;
    struct Gust { Player p; const stage::Curve *c; double from, began; Glide left, right; };
    std::vector<Gust> gusts;
    std::vector<std::pair<double, const stage::Curve *>> gust_from;
    int gust_no = 0;
    Filter air[2][2];
    // the fire
    Player fire, roar;
    Glide low, wood;
    Filter wood_high;
    struct Grain { Player p; double at, len; };
    std::vector<Grain> grains;
    double next_grain = 0;
    Ears fire_at, cloth_at, swarm_at[3];
    // the ribbon and the pyreflies
    Player cloth, swarm[3];
    Glide cloth_loud, swarm_loud[3];
    Filter cloth_band, spirits[2];
    struct Voice { Player p; Glide loud; Ears at; int flight = -1; double r = 1, leaving = -1; };
    std::vector<std::unique_ptr<Voice>> flies;
    // what is pressed
    struct Beep { Player p; double t; int part; };
    std::vector<Beep> beeps_on;
    Player starting;
    bool start_on = false;
    struct Woosh { Player p[2]; Filter band, top; };
    Woosh woosh[2];
    double woosh_t = -1;
    Glide woosh_loud;

    const Clip *clip(const char *name) const { const auto i = L->clips.find(name); return i == L->clips.end() ? nullptr : &i->second; }
    void take() {
        std::lock_guard<std::mutex> l(lock);
        L = coming, fresh = false, scene = -1;
        winds.clear(), gusts.clear(), gust_from.clear(), grains.clear(), flies.clear(), beeps_on.clear(), start_on = false, woosh_t = -1;
    }
    void raise() {   // the campsite is there: everything begins, in silence
        const stage::Stage &s = *L->stage;
        scene = 0, gust_no = 0, next_grain = 0;
        winds.clear(), gusts.clear(), gust_from.clear(), grains.clear(), flies.clear();
        for (const stage::Curve &c : s.wind) {
            const std::vector<float> &p = c.points;
            if (!c.gust) { Blow b; b.p = {clip(c.sample.c_str()), 0, p[1]}, b.c = &c, winds.push_back(std::move(b)); continue; }
            for (std::size_t i = 4; i + 144 <= p.size(); i += 4)   // a gust begins where its loudness jumps up: 7.2 seconds from there
                if (const double was = p[i - 2] + p[i - 1], is = p[i + 2] + p[i + 3]; is > 300 && is > was * 2.5) gust_from.push_back({p[i], &c});
            if (gust_from.empty()) gust_from.push_back({p[0], &c});
        }
        for (auto &side : air) side[0].set(Filter::kHigh, kMix.wind_low, .5), side[1].set(Filter::kLow, kMix.wind_high, .5);
        fire = {clip("fire"), 0, .0585}, roar = {clip("roar"), 0, .34}, wood_high.set(Filter::kHigh, 220, .5);
        fire_at.place({stage::kFire[0], stage::kFire[1], stage::kFire[2]}, 66, 1, true);
        cloth = {clip("air_right"), 0, 1.15}, cloth_band.set(Filter::kBand, 1800, .65), cloth_at.place({-3, -14, 88}, 88, 1, true);
        for (auto &f : spirits) f.set(Filter::kLow, 2600, .5);
        static const double kSwarm[3][4] = {{-150, -40, 860, .71}, {60, -20, 860, .93}, {220, -50, 860, 1.21}};
        for (int i = 0; i < 3; ++i) swarm[i] = {&L->cry, std::fmod(i * 1.7 * kRate, static_cast<double>(std::max<std::size_t>(1, L->cry.v.size()))), kSwarm[i][3]}, swarm_loud[i] = {}, swarm_at[i].place({kSwarm[i][0], kSwarm[i][1], kSwarm[i][2]}, 860, 1, true);
        low = wood = cloth_loud = {};
    }
    static double value(const stage::Curve &c, double t, int what) {   // 1 pitch, 2 left, 3 right
        const std::vector<float> &p = c.points;
        std::size_t i = 4;
        while (i + 4 < p.size() && p[i] < t) i += 4;
        const double f = std::clamp((t - p[i - 4]) / std::max(1e-6, static_cast<double>(p[i] - p[i - 4])), 0.0, 1.0);
        return p[i - 4 + static_cast<std::size_t>(what)] + (p[i + static_cast<std::size_t>(what)] - p[i - 4 + static_cast<std::size_t>(what)]) * f;
    }
    void step() {   // a hundred times a second: where everything goes from here
        const stage::Stage &s = *L->stage;
        for (Blow &b : winds) {   // there and back again, so that it never jumps
            const double from = b.c->points[0], len = b.c->points[b.c->points.size() - 4] - from;
            double x = std::fmod(scene, 2 * len);
            if (x > len) x = 2 * len - x;
            b.p.rate += (value(*b.c, from + x, 1) - b.p.rate) * .08;
            b.left.go(value(*b.c, from + x, 2) * kVol, .12), b.right.go(value(*b.c, from + x, 3) * kVol, .12);
        }
        if (!gust_from.empty() && scene >= 1.5 + gust_no * 12.6) {
            const auto &[from, c] = gust_from[static_cast<std::size_t>(gust_no) % gust_from.size()];
            gusts.push_back({{clip(c->sample.c_str()), 0, value(*c, from, 1)}, c, from, scene, {}, {}}), ++gust_no;
        }
        for (Gust &g : gusts) {
            const double x = scene - g.began, up = kVol * kMix.gust * std::min(1.0, x / .5) * std::clamp((8.4 - x) / .7, 0.0, 1.0), at = g.from + std::max(0.0, x - .5);
            g.left.go(value(*g.c, at, 2) * up, .05), g.right.go(value(*g.c, at, 3) * up, .05);
        }
        const double h = stage::flame(burn);
        low.go(kMix.fire * (.72 + .43 * h), .16), wood.go(kMix.crackle * (.64 + .58 * h * h), .09), roar.rate += (.31 + .07 * h - roar.rate) * .1;
        while (next_grain < scene + .3) {
            const double len = 1.1 + 1.3 * stage::some(next_grain * 7.3);
            Grain g{{clip("crackle"), 0, .64 + .14 * stage::some(next_grain * 3.1)}, next_grain, len};
            if (g.p.clip) g.p.at = std::floor(stage::some(next_grain * 11.7) * static_cast<double>(g.p.clip->v.size() - 1));
            grains.push_back(g), next_grain += len;
        }
        const double f = std::clamp((stage::flap(s, seen) - 1.65) / 2.35, 0.0, 1.0);
        cloth_loud.go(kMix.ribbon * f * f, .045);
        for (int i = 0; i < 3; ++i) swarm_loud[i].go(kMix.flock * (.35 + .65 * stage::noise(scene * .23 + i * 31)), .3);
        const int loop = stage::round_of(s);
        const double x = std::fmod(seen, loop);
        std::vector<bool> live(s.flights.size());
        for (std::size_t i = 0; i < s.flights.size(); ++i) {
            const stage::Flight &e = s.flights[i];
            for (int again = 0; again < (x < stage::kJoin ? 2 : 1); ++again) {
                const double q = again ? x + loop : x, w = x >= stage::kJoin ? 1 : again ? 1 - x / stage::kJoin : x / stage::kJoin;
                if (q < e.from || q > e.to) continue;
                live[i] = true;
                const auto p = stage::along(e, q), o = stage::along(e, q - 4);
                const double fast = std::sqrt(std::pow(p[0] - o[0], 2) + std::pow(p[1] - o[1], 2) + std::pow(p[2] - o[2], 2)) / 4;
                Voice *v = nullptr;
                for (auto &k : flies) if (k->flight == static_cast<int>(i) && k->leaving < 0) v = k.get();
                if (!v) {
                    flies.push_back(std::make_unique<Voice>()), v = flies.back().get();
                    v->flight = static_cast<int>(i), v->r = .84 + .36 * std::fmod(static_cast<double>(i) * .618, 1);
                    v->p = {&L->cry, std::fmod(static_cast<double>(i) * 2.17 * kRate, static_cast<double>(std::max<std::size_t>(1, L->cry.v.size()))), v->r};
                }
                v->at.place(p, kMix.fly_near, kMix.fly_far);
                v->p.rate += (v->r * (1 + .05 * std::min(1.0, fast / .8)) - v->p.rate) * .065;
                v->loud.go(kMix.fly * w * (.25 + .75 * stage::noise(scene * .38 + static_cast<double>(i) * 17)) * (.4 + .6 * std::min(1.0, fast / .6)) * std::min(1.0, (q - e.from + 3) / 12), .12);
            }
        }
        for (auto &v : flies) if (v->leaving < 0 && !live[static_cast<std::size_t>(v->flight)]) v->loud.go(0, .35), v->leaving = scene;
        stage::drop_if(flies, [&](const auto &v) { return v->leaving >= 0 && scene - v->leaving > 2.5; });
        stage::drop_if(gusts, [&](const Gust &g) { return scene - g.began > 8.5; });
        stage::drop_if(grains, [&](const Grain &g) { return scene > g.at + g.len + .1; });
    }
    void part(float *out, std::size_t n, double picture_rate) {
        const double dt = static_cast<double>(n) / kRate;
        out_gain.go(loud, .05);
        if (const double p = pic; p != told) told = seen = p, burn = fire_clock;   // (between two pictures of the window it goes on by itself)
        else seen += dt * picture_rate, burn += dt;
        const bool campsite = playing && L && L->stage;
        if (campsite && scene < 0) raise(), world = {}, world.go(1, .45), heard = true;
        else if (scene >= 0 && campsite != heard) heard = campsite, world.go(heard ? 1 : 0, .4);   // (it is not on the window for a while: softly away, and back)
        if (const int b = beeps; b != beeped) {
            beeped = b;
            if (L && clip("beep") && (beeps_on.empty() || beeps_on.back().t > .045)) beeps_on.push_back({{clip("beep"), 0, .6863}, 0, 0}), beeps_on.push_back({{clip("beep"), 0, .7727}, -.0125, 1});
        }
        if (const int b = begins; b != begun) {
            begun = b;
            if (L) {
                if (!L->start.v.empty()) starting = {&L->start, 0, 1, false}, start_on = true;
                sinks = .25, woosh_t = 0, woosh_loud = {1, 1, 1};
                for (int s = 0; s < 2; ++s) woosh[s].p[0] = {clip(s ? "air_left" : "air_right"), (s ? .35 : .1) * kRate, s ? 1.04 : .92}, woosh[s].p[1] = {clip(s ? "air_right" : "air_left"), (s ? .7 : .6) * kRate, s ? .85 : .79}, woosh[s].band = woosh[s].top = {}, woosh[s].top.set(Filter::kLow, 2400, .5);
            }
        }
        if (const int b = backs; b != backed) backed = b, sinks = -1, heard = true, world.go(1, .45), woosh_loud.go(0, .12);
        if (sinks >= 0 && (sinks -= dt) < 0) world.go(0, .6);   // (a sixth is left when the picture is black, after three seconds nothing one could hear)
        if (scene >= 0 && L->stage) step();
        for (std::size_t i = 0; i < n; ++i) {
            double l = 0, r = 0;
            if (scene >= 0) scenery(l, r, scene + static_cast<double>(i) / kRate);
            const double w = world.next();
            l *= w, r *= w;
            for (Beep &b : beeps_on) {   // the menu's own: a short tone that rises and falls away
                if ((b.t += 1 / kRate) < 0) continue;
                const double len = b.part ? .1 : .12, x = b.t / len;
                if (x >= 1) continue;
                b.p.rate = b.part ? .7727 + .8416 * std::clamp((b.t - .008) / .078, 0.0, 1.0) : .6863 + 1.1462 * std::clamp((b.t - .006) / .1, 0.0, 1.0);
                const double v = b.p.next() * 1960 * (1 - x) * std::min(1.0, b.t / .003) * kVol * kMix.menu;
                l += v, r += v;
            }
            if (start_on) {
                const double v = starting.next() * kMix.begin;
                l += v, r += v, start_on = !starting.over;
            }
            if (woosh_t >= 0) way_in(l, r);
            const double g = out_gain.next();
            out[i * 2] = static_cast<float>(l * g), out[i * 2 + 1] = static_cast<float>(r * g);
        }
        stage::drop_if(beeps_on, [](const Beep &b) { return b.t > .13; });
        if (scene >= 0) scene += dt;
    }
    void scenery(double &l, double &r, double t) {
        double a[2] = {};
        for (Blow &b : winds) { const double v = b.p.next() * kMix.wind; a[0] += v * b.left.next(), a[1] += v * b.right.next(); }
        for (Gust &g : gusts) { const double v = g.p.next(); a[0] += v * g.left.next(), a[1] += v * g.right.next(); }
        double left = air[0][1].next(air[0][0].next(a[0])), right = air[1][1].next(air[1][0].next(a[1]));
        double burning = (fire.next() * 280 + roar.next() * 505) * kVol * low.next(), crackling = 0;
        for (Grain &g : grains) if (const double x = t - g.at; x >= 0 && x < g.len + .08) crackling += g.p.next() * 1800 * kVol * std::min({1.0, x / .08, (g.len + .08 - x) / .08});
        burning += wood_high.next(crackling * wood.next());
        fire_at.next(burning, left, right);
        cloth_at.next(cloth_band.next(cloth.next()) * cloth_loud.next(), left, right);
        double sl = 0, sr = 0;
        for (int i = 0; i < 3; ++i) swarm_at[i].next(swarm[i].next() * swarm_loud[i].next(), sl, sr);
        for (auto &v : flies) v->at.next(v->p.next() * v->loud.next(), sl, sr);
        left += spirits[0].next(sl) * 1.33, right += spirits[1].next(sr) * 1.33;   // (what the head takes away of tones as high as theirs: as loud as they were tuned)
        const double up = std::min(1.0, t / kMix.start);   // everything comes from silence
        l += left * up, r += right * up;
    }
    // The way in: air going past, from two of the wind's samples in each ear at speeds of their own, so that nothing is heard to repeat. It swells with the camera's speed and opens from the middle to both
    // sides, as when one goes forward. The picture is black after 1.3 seconds, but the sound goes on for a moment as if one were still moving, then it falls behind
    void way_in(double &l, double &r) {
        constexpr double top = .95, hold = 2, end = stage::kGone;
        const double x = woosh_t;
        if ((woosh_t += 1 / kRate) >= end) { woosh_t = -1; return; }
        const double swell = std::pow(stage::soft(x / top), 1.4) * (1 - stage::soft((x - hold) / (end - hold))), away = woosh_loud.next();
        for (int s = 0; s < 2; ++s) {
            const double side = s ? 1 : -1, y = x + side * .2, breath = 1 + .3 * stage::soft((y - .8) / .8) * (stage::noise(y * 1.15 + 3) - .5);
            if (static_cast<int>(x * kRate) % 64 == 0) {
                const Filter was = woosh[s].band;
                woosh[s].band.set(Filter::kBand, 260 + 620 * swell * breath, .7);
                woosh[s].band.x1 = was.x1, woosh[s].band.x2 = was.x2, woosh[s].band.y1 = was.y1, woosh[s].band.y2 = was.y2;
            }
            const double v = woosh[s].top.next(woosh[s].band.next((woosh[s].p[0].next() + woosh[s].p[1].next()) * .71)) * kMix.woosh * swell * breath * away;
            const double pan = (side * (.15 + .6 * stage::soft(x / 1.3)) + 1) / 4 * stage::kPi;   // (as loud in all places)
            l += v * std::cos(pan), r += v * std::sin(pan);
        }
    }
};
}  // namespace sound
