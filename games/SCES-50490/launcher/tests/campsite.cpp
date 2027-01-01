// No game data: checks the launcher's campsite with one made up here. The file goes out and comes back the same; one that is cut short or damaged is refused and never read past its end; the rules in
// assets/launcher/stage.txt are understood; the console's sound format is decoded; the mixer starts from silence, stays within bounds, falls silent after Play and comes back when the
// game did not start; and the pyreflies at Play come at random moments and places, never in a row, and hardly ever twice nearly alike.
// Build and run (any compiler with C++17): clang++ -std=c++17 -O1 -g -fsanitize=address,undefined tests/campsite.cpp -o campsite && ./campsite ../assets/launcher/stage.txt
// (prints "campsite test: all N checks passed", or the ones that failed). With a second name it also writes 20 seconds of the made-up campsite's sound there (.wav); a third,
// a stage.bin, is measured in the place of the made-up pyreflies.
#include "../stage_make.hpp"
#include "../sound.hpp"
#include "../motes.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {
int failed = 0, checks = 0;
void check(bool ok, const std::string &message) {
    ++checks;
    if (!ok) ++failed, std::fprintf(stderr, "FAIL: %s\n", message.c_str());
}
using stage::u8;
using stage::u32;

stage::Sample tone(int blocks, int step) {   // a triangle wave, as the console keeps its sounds: filter 0, so that every value stands for itself
    stage::Sample s;
    int v = 0, d = step;
    for (int b = 0; b < blocks; ++b) {
        s.blocks.push_back(0), s.blocks.push_back(b == blocks - 1 ? 3 : 2);
        for (int j = 0; j < 14; ++j) {
            int two[2];
            for (int &x : two) {
                x = v & 15, v += d;
                if (v > 6 || v < -6) d = -d;
            }
            s.blocks.push_back(static_cast<u8>(two[0] | two[1] << 4));
        }
    }
    return s;
}
stage::Stage made_up() {
    stage::Stage s;
    s.made_from = "a test";
    s.pictures = 120;
    for (int i = 0; i < 4; ++i) s.corners.push_back({float(i & 1) * 512, float(i >> 1) * 416, 1000, 1, float(i & 1), float(i >> 1), {128, 128, 128, 128}, 255, {0, 0, 127}});
    s.index = {0, 1, 2, 2, 1, 3};
    stage::Part part;
    part.texture = 7, part.count = 6, s.parts.push_back(part);
    s.textures.push_back({7, 2, 2, std::vector<u8>(16, 200)});
    s.water = s.glitter = {7};
    s.flows.push_back({2, 1, {7, 7, 7}}), s.parts[0].flow = 1;
    s.pulses.push_back({2, 2, 60, 4, std::vector<u8>(15 * 2 * 4, 99)}), s.pulses.push_back({0, 1, 0, 2, std::vector<u8>(60 * 4, 50)});
    s.light_at.push_back(0);
    for (u32 i = 0; i < s.pictures; ++i) {
        for (const int v : {100, 100, 16, 0, 0, 16}) s.light_xy.push_back(static_cast<stage::i16>(v));
        s.light_z.push_back(5), s.light_kind.push_back(2), s.light_next.push_back(i + 1 < s.pictures ? 0 : -1);
        for (int k = 0; k < 4; ++k) s.light_colour.push_back(90), s.light_st.push_back(static_cast<u8>(k & 1 ? 240 : 0));
        s.light_at.push_back(i + 1);
    }
    for (auto &c : s.cloth) {
        c.st.assign(16, .5f), c.colour.assign(32, 128), c.triangles = {0, 1, 2, 5, 6, 7};
    }
    for (u32 i = 0; i < s.pictures; ++i)
        for (int k = 0; k < 16; ++k) s.ribbon.push_back(float(100 + k + (i % 7) * 3)), s.ribbon.push_back(50), s.ribbon.push_back(900);
    s.cloth_texture = 7;
    stage::Flight f;
    f.from = 10, f.to = 90;
    for (int i = 0; i <= 20; ++i) f.path.push_back(float(i * 4 - 40)), f.path.push_back(-5), f.path.push_back(90);
    s.flights.push_back(f);
    stage::Person p;
    p.who = "one", p.corners = 3, p.keys = 2, p.length = 60, p.places.assign(18, 1000), p.corner_of = {0, 1, 2}, p.st.assign(6, 0), p.colour.assign(12, 128), p.normal.assign(9, 0), p.index = {0, 1, 2}, p.groups.push_back({7, 0, 3, 0});
    s.people.push_back(p);
    int step = 1;
    for (const char *name : {"wind_low", "wind_high", "air_left", "air_right", "gust", "fire", "roar", "crackle", "beep", "cry_high", "cry_deep", "cry_wide"}) s.samples[name] = tone(200, 1 + step++ % 4);
    for (const char *name : {"wind_low", "wind_high", "air_left", "air_right", "gust"}) {
        stage::Curve c;
        c.sample = name, c.gust = name[0] == 'g';
        for (int i = 0; i < 100; ++i) for (const float v : {float(i) * .3f, .8f, c.gust && i % 50 < 25 ? 0.f : 4000.f, 5000.f * float(!c.gust || i % 50 >= 25)}) c.points.push_back(v);
        s.wind.push_back(c);
    }
    return s;
}
std::vector<char> bytes_of(const stage::Stage &s) {
    std::FILE *f = std::tmpfile();
    check(f && stage::write(f, s), "the file is written");
    std::vector<char> r(static_cast<std::size_t>(std::ftell(f)));
    std::rewind(f), check(std::fread(r.data(), 1, r.size(), f) == r.size(), "and read back"), std::fclose(f);
    return r;
}
bool reads(const std::vector<char> &b, std::size_t n, stage::Stage &s) {
    std::FILE *f = std::tmpfile();
    if (n) std::fwrite(b.data(), 1, n, f);
    std::rewind(f);
    const bool ok = stage::read(f, s);
    std::fclose(f);
    return ok;
}

void files() {
    const stage::Stage s = made_up();
    check(stage::sound(s), "the made-up campsite is a valid one");
    const std::vector<char> b = bytes_of(s);
    stage::Stage back;
    check(reads(b, b.size(), back), "a whole file is read");
    check(bytes_of(back) == b, "and is the same when it is written again");
    int wrong = 0;
    for (std::size_t n = 0; n < b.size(); n += n < 400 ? 1 : 977) if (stage::Stage t; reads(b, n, t)) ++wrong;
    check(!wrong, "a file that is cut short is refused (" + std::to_string(wrong) + " were not)");
    std::mt19937 dice(1);
    for (int i = 0; i < 1500; ++i) {   // (a single bit, or three bytes anywhere: also where it is only a colour, or how fast the wind is played)
        std::vector<char> d = b;
        if (i % 3 == 0) d[dice() % d.size()] ^= static_cast<char>(1 << dice() % 8);
        else for (int k = 0; k < 3; ++k) d[dice() % (i & 1 ? d.size() : 3000)] = static_cast<char>(dice());
        if (stage::Stage t; d != b && reads(d, d.size(), t)) ++wrong;
    }
    check(!wrong, "a damaged file is refused, wherever the damage is (" + std::to_string(wrong) + " were not)");
    stage::Stage few = s;
    few.pictures = 40;
    check(!stage::sound(few), "too few pictures for a round are refused");
    for (int k = 0; k < 6; ++k) {
        stage::Stage odd = s;
        if (k == 0) odd.flows[0].textures.clear();
        if (k == 1) odd.flows[0].textures[1] = 12345;
        if (k == 2) odd.parts[0].flow = 2;
        if (k == 3) odd.pulses[0].from = 3;
        if (k == 4) odd.pulses[0].every = 7;
        if (k == 5) odd.pulses[1].colour.pop_back();
        check(!stage::sound(odd), "what moves and has not all it needs is refused (" + std::to_string(k) + ")");
    }
    for (int k = 0; k < 7; ++k) {   // what took the launcher down where it was drawn or heard, though every place in a list was one
        stage::Stage odd = s;
        if (k == 0) odd.wind[0].points[41] = -3;
        if (k == 1) odd.wind[0].points[41] = std::nanf("");
        if (k == 2) odd.wind[1].points[40] = 1e30f;
        if (k == 3) odd.water.clear(), odd.parts[0].kind = stage::kWater;
        if (k == 4) odd.glitter.clear(), odd.parts[0].kind = stage::kGlitter;
        if (k == 5) odd.flights[0].path[7] = std::nanf("");
        if (k == 6) odd.ribbon[9] = INFINITY;
        check(!stage::sound(odd), "what cannot be heard or drawn is refused (" + std::to_string(k) + ")");
    }
}
void rules(const char *path) {
    std::ifstream f(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(f)), {});
    stage::Rules r;
    check(!text.empty() && stage::read_rules(text, r), "the rules are read");
    check(r.pictures == 801 && r.still == 60 && r.people.size() == 4 && r.by_place.size() >= 17 && r.actors[3] == 12020, "and have everything");
    stage::Rules none;
    check(!stage::read_rules("pictures 801 60\n", none), "rules without a camera are refused");
    if (stage::Rules bad; true) check(!stage::read_rules(text + "\ndepth x\n", bad), "and so is a line that is not a number");
    // the engine's pictures: nothing, half of one, and one that says it is enormous
    const auto from = [](std::vector<u8> v) { return [v = std::move(v), at = std::size_t{0}](void *to, std::size_t n) mutable { if (v.size() - at < n) return false; std::memcpy(to, v.data() + at, n), at += n; return true; }; };
    stage::Picture p;
    stage::u64 head[5] = {0x4B454550, 1, 2, 1, 3};
    std::vector<u8> half(sizeof head + 50);
    std::memcpy(half.data(), head, sizeof head);
    check(!stage::next_picture(from({}), p) && !stage::next_picture(from(half), p), "half a picture is none");
    head[4] = ~0ull, std::memcpy(half.data(), head, sizeof head);
    check(!stage::next_picture(from(half), p), "and an impossible one is refused");
    stage::Maker maker(r, [](u32, stage::Texture &) { return false; });
    stage::Stage out;
    maker.add_held({}), maker.add_seated({});
    check(!maker.finish(out) && !maker.why.empty(), "a run that ended early makes no campsite, and says why");
}

struct Heard { double loud = 0, top = 0; bool fine = true; };
Heard hear(sound::Mixer &m, double seconds, double &picture, std::vector<float> *keep = nullptr, bool shown = true) {
    Heard h;
    std::vector<float> b(960);
    const int n = static_cast<int>(seconds * 100);
    for (int i = 0; i < n; ++i) {
        m.tell(picture, picture / 30, shown), picture += .3;
        m.mix(b.data(), 480);
        for (const float v : b) h.loud += double(v) * v, h.top = std::max(h.top, double(std::fabs(v))), h.fine = h.fine && std::isfinite(v);
        if (keep) keep->insert(keep->end(), b.begin(), b.end());
    }
    h.loud = std::sqrt(h.loud / (n * 960.0));
    return h;
}
void sounds(const char *wav) {
    stage::Sample one;
    one.blocks = {0x00, 0, 0x71, 0x8F};
    one.blocks.resize(16);
    const sound::Clip c = sound::decode(one);
    check(c.v.size() == 28 && c.v[0] == .125f && c.v[1] == .875f && c.v[2] == -.125f && c.v[3] == -1, "a block of the console's sound is decoded");
    sound::Mixer m;
    double at = 0;
    check(hear(m, .5, at).top == 0, "with nothing loaded there is silence");
    m.beep(), m.begin();
    check(hear(m, .5, at).top == 0, "whatever is pressed");
    m.back();
    m.load(std::make_shared<stage::Stage>(made_up()), {}), m.volume(1);
    std::vector<float> all;
    const Heard first = hear(m, .05, at, &all), full = hear(m, 20, at, &all);
    check(first.top < full.top * .2, "everything comes from silence");
    check(full.fine && full.loud > .0005 && full.top < 1, "and stays within bounds (" + std::to_string(full.loud) + ", at most " + std::to_string(full.top) + ")");
    double jump = 0;
    for (std::size_t i = 2; i < all.size(); ++i) jump = std::max(jump, double(std::fabs(all[i] - all[i - 2])));
    check(jump < .35, "with no jump (" + std::to_string(jump) + ")");
    hear(m, 2.5, at, nullptr, false);
    check(hear(m, .5, at, nullptr, false).top < full.top * .02, "while something else is on the window it is silent");
    hear(m, 2, at);
    check(hear(m, 2, at).loud > full.loud * .3, "and it comes back with the campsite");
    m.begin();
    hear(m, stage::kGone + .6, at);
    check(hear(m, .5, at).top < full.top * .01, "after Play it falls silent");
    m.back(), hear(m, 3, at);
    check(hear(m, 2, at).loud > full.loud * .3, "and comes back when the game did not start");
    m.volume(0), hear(m, 1, at);
    check(hear(m, .5, at).top < 1e-4, "at volume 0 there is nothing");
    if (wav) {
        std::ofstream f(wav, std::ios::binary);
        const u32 bytes = static_cast<u32>(all.size() * 4), head[11] = {0x46464952, bytes + 36, 0x45564157, 0x20746D66, 16, 3 | 2 << 16, 48000, 48000 * 8, 8 | 32 << 16, 0x61746164, bytes};
        f.write(reinterpret_cast<const char *>(head), sizeof head), f.write(reinterpret_cast<const char *>(all.data()), bytes);
    }
}
void motion() {
    const stage::Stage s = made_up();
    bool in = true;
    for (int i = 0; i < 5000; ++i) { const double f = stage::flame(i * .037); in = in && f >= 0 && f <= 1; }
    check(in, "the fire is between out and full");
    check(stage::along(s.flights[0], 10)[0] == -40 && std::fabs(stage::along(s.flights[0], 90)[0] - 40) < .01, "a pyrefly begins and ends where it was seen");
    in = true;
    for (double t = -50; t < 500; t += .7) { const double f = stage::flap(s, t); in = in && f >= 0 && f <= 4; }
    check(in, "the ribbon moves at every time");
    check(stage::way_in(0) == 0 && std::fabs(stage::way_in(stage::kThere) - stage::kFar) < 1e-9 && stage::way_in(9) == stage::way_in(5), "the way in begins here, is in the middle when the picture is black, and stops");
}
// A campsite with one flight that leaves a wisp behind in every picture, each of them for 20 pictures
stage::Stage flying() {
    stage::Stage s;
    s.pictures = 120, s.light_at.push_back(0);
    stage::Flight f;
    f.from = 10, f.to = 90;
    for (int i = 0; i <= 20; ++i) f.path.push_back(float(i - 10)), f.path.push_back(-5), f.path.push_back(90);
    for (int i = 0; i < 120; ++i) {
        const int first = std::max(0, i - 19);
        for (int b = first; b <= i; ++b) {
            const auto p = stage::along(f, std::clamp(b, 10, 90));
            for (const double v : {256 + p[0] * 435.508 / p[2] - 4, 208 + p[1] * 629.067 / p[2] - 4 + (i - b) * .5, 8.0, 0.0, 0.0, 8.0}) s.light_xy.push_back(static_cast<stage::i16>(v * 16));
            s.light_kind.push_back(5), s.light_z.push_back(9), s.light_next.push_back(static_cast<stage::i16>(i + 1 < 120 && b > i - 19 ? b - std::max(0, i - 18) : -1));
            for (int k = 0; k < 4; ++k) s.light_colour.push_back(90), s.light_st.push_back(static_cast<u8>(k & 1 ? 240 : 0));
        }
        s.light_at.push_back(static_cast<u32>(s.light_kind.size()));
    }
    s.flights.push_back(f);
    return s;
}
double uneven(std::vector<double> v) {   // how far a list of numbers from 0 to 1 is from being spread evenly at random: the largest difference to it (Kolmogorov and Smirnov), as a multiple of what is usual
    std::sort(v.begin(), v.end());
    double most = 0;
    for (size_t i = 0; i < v.size(); ++i) most = std::max({most, std::fabs(v[i] - double(i) / v.size()), std::fabs(v[i] - double(i + 1) / v.size())});
    return most * std::sqrt(double(v.size()));
}
void pyreflies(const char *file) {
    stage::Stage s = flying();
    if (file) if (std::FILE *f = std::fopen(file, "rb")) check(stage::read(f, s), "the campsite is read"), std::fclose(f);
    constexpr double left = 380, right = 484, top = 380, seconds = 4;
    scene::Motes m;
    std::vector<scene::Motes::Birth> births;
    m.births = &births, m.fixed = 1;   // (the same 600 pointings each time the test runs: chance itself would fail it now and then)
    std::vector<double> where, where_first, first, waits, gaps, there;
    std::vector<std::vector<scene::Motes::Birth>> all;
    std::vector<scene::LightCorner> drawn;
    double nearest = 1e9, jump = 0, before = 0, brightest = 0;
    int together = 0, moments = 0;
    for (int n = 0; n < 600; ++n) {   // pointed at for four seconds, then not for four
        births.clear(), before = 0;
        double t0 = -1;
        for (int i = 0; i < 60 * 8; ++i) {
            m.step(s, 1 / 60.0, left, right, top, i < 60 * seconds, false, -1);
            if (births.size() && t0 < 0) t0 = i / 60.0, first.push_back(t0);
            const std::vector<double> x = m.living();
            if (i == 60 * 3) {
                there.push_back(double(x.size()));
                std::vector<double> o = x;
                std::sort(o.begin(), o.end());
                if (o.size() > 2) { double mean = (o.back() - o.front()) / (o.size() - 1), d = 0; for (size_t k = 1; k < o.size(); ++k) d += std::pow(o[k] - o[k - 1] - mean, 2); gaps.push_back(std::sqrt(d / (o.size() - 1)) / mean); }
            }
            for (size_t a = 0; a < x.size(); ++a) for (size_t b = 0; b < a; ++b) nearest = std::min(nearest, std::fabs(x[a] - x[b]));
            drawn.clear(), m.draw(s, 5, drawn);
            double light = 0;
            for (const auto &c : drawn) light += c.c[3] / 6;
            jump = std::max(jump, std::fabs(light - before)), before = light, brightest = std::max(brightest, light);
        }
        check(drawn.empty() && m.count() == 0, "when Play is not pointed at any more they are gone");
        for (size_t i = 0; i < births.size(); ++i) {
            where.push_back((births[i].x - left) / (right - left) / .94 - .03 / .94);
            if (!i) where_first.push_back(where.back());
            if (i) waits.push_back(births[i].at - births[i - 1].at), ++moments, together += births[i].at - births[i - 1].at < .034;
        }
        all.push_back(births);
    }
    const auto mean = [](const std::vector<double> &v) { double r = 0; for (const double x : v) r += x; return r / std::max<size_t>(1, v.size()); };
    const auto wide = [&](const std::vector<double> &v) { const double a = mean(v); double r = 0; for (const double x : v) r += (x - a) * (x - a); return std::sqrt(r / std::max<size_t>(1, v.size())); };
    int alike = 0;
    for (size_t a = 0; a < all.size(); ++a) for (size_t b = 0; b < a; ++b) {   // the first three of two pointings at nearly the same places
        bool same = all[a].size() > 2 && all[b].size() > 2;
        for (size_t k = 0; same && k < 3; ++k) same = std::fabs(all[a][k].x - all[b][k].x) < 2;
        alike += same;
    }
    std::printf("  pyreflies: %zu in 600 pointings; %.1f at once (%.1f to and fro); the first after %.2f s (%.2f to and fro); %.2f s between two (%.2f), %.1f%% within a thirtieth\n"
                "  places: at most %.1f%% from evenly at random, the first ones %.2f (1.36 is the limit), nearest two %.1f dots; gaps between those at once vary by %.0f%%; largest step of the light in a sixtieth %.1f of %.0f; alike: %d of 179700 pairs of pointings\n",
                where.size(), mean(there), wide(there), mean(first), wide(first), mean(waits), wide(waits), 100.0 * together / moments, 100 * uneven(where) / std::sqrt(double(where.size())), uneven(where_first), nearest, 100 * mean(gaps), jump, brightest, alike);
    check(mean(there) > 4 && mean(there) < 7.5, "about as many as before are there at once");
    check(uneven(where) / std::sqrt(double(where.size())) < .04 && uneven(where_first) < 1.36, "they come anywhere on the line");
    check(!together && wide(waits) > .4 * mean(waits) && wide(first) > .05, "at any moment, but no two in the same one");
    check(mean(gaps) > .35, "and are no row");
    check(nearest > 3, "no two are at the same place");
    check(alike < 40, "two pointings hardly ever begin nearly alike");
    // Play: the word comes apart
    std::vector<double> x, t;
    int twice = 0;
    for (int n = 0; n < 60; ++n) {
        std::vector<std::array<double, 2>> from;
        m.anew();
        while (from.size() < 3 * scene::Motes::kOut) from.push_back({left + 20 + 60 * m.chance(), top - 40 + 26 * m.chance()});
        births.clear(), m.burst(s, from);
        for (size_t i = 0; i < births.size(); ++i) {
            x.push_back((births[i].x - left - 20) / 60), t.push_back((births[i].at * 30 - 2) / (stage::kMelt * 26));
            for (size_t k = 0; k < i; ++k) twice += std::hypot((births[i].x - births[k].x) * scene::Motes::kWide, births[i].y - births[k].y) < 1.8;
        }
        for (int i = 0; i < 60 * 9; ++i) m.step(s, 1 / 60.0, left, right, top, false, true, i / 60.0);
        check(m.count() == 0, "and they go");
    }
    std::printf("  Play: %.0f from the word each time; places %.2f, moments %.2f from evenly at random\n", x.size() / 60.0, uneven(x), uneven(t));
    check(x.size() > 60 * 38 && uneven(x) < 1.36 && uneven(t) < 1.36 && !twice, "the word comes apart at random places and moments, none twice");
    scene::Motes one, two;
    one.anew(), two.anew();
    const double first_one = one.chance();
    check(first_one != two.chance() && (one.anew(), one.chance() != first_one), "but the player gets others every time");
    m.fixed = 5, m.anew();
    const double a = m.chance();
    m.fixed = 5, m.anew();
    check(a == m.chance(), "a test can have the same ones again");
}
}  // namespace

int main(int argc, char **argv) {
    files(), rules(argc > 1 ? argv[1] : "../assets/launcher/stage.txt"), motion(), sounds(argc > 2 ? argv[2] : nullptr), pyreflies(argc > 3 ? argv[3] : nullptr);
    if (failed) return std::printf("campsite test: %d of %d checks failed\n", failed, checks), 1;
    std::printf("campsite test: all %d checks passed\n", checks);
}
