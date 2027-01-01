// The even way of a body (runtime/src/gs/gpu/even.hpp), with made-up movements, no game and no graphics needed: ninja ps2eventest
#include "gs/gpu/even.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

using namespace ps2::gs::gpu;

namespace {
int g_failed = 0;
bool g_same = true;   // (each way goes down as fast as it goes right)
void check(bool good, const char *what) { if (!good) ++g_failed, std::printf("FAILED: %s\n", what); }
struct Seen { double uneven = 0, was_uneven = 0, far = 0, last = 0; };   // the change of the step from one picture to the next, on average; before; how far it was from the game's place at most, and at the end
Seen go(const std::vector<float> &at, float most, std::size_t from = 8) {
    even::Track t;
    std::vector<double> drawn{at[0]};
    Seen s;
    for (std::size_t i = 1; i < at.size(); ++i) t = even::next(t, at[i] - at[i - 1], at[i - 1] - at[i], most), g_same = g_same && std::fabs(t.x + t.y) < 1e-4 && std::fabs(t.vx + t.vy) < 1e-4, drawn.push_back(at[i] + t.x), s.far = std::max(s.far, static_cast<double>(std::sqrt(t.x * t.x + t.y * t.y)));
    for (std::size_t i = from; i + 1 < at.size(); ++i) s.uneven += std::fabs(drawn[i + 1] - 2 * drawn[i] + drawn[i - 1]), s.was_uneven += std::fabs(at[i + 1] - 2 * at[i] + at[i - 1]);
    s.last = std::fabs(t.x);
    return s;
}
}

int main() {
    {
        std::vector<float> at;
        for (int i = 0; i < 60; ++i) at.push_back(static_cast<float>(i) * 7);
        const Seen s = go(at, 12);
        check(s.far < 1e-3 && s.uneven < 1e-2, "an even way stays as it is, without delay");
    }
    {
        std::vector<float> at;   // (a step of the game is 2.7 sixteenths of a pixel, and it goes 2.6 of them a picture: 3, 2, 3, 3, 2)
        for (int i = 0; i < 80; ++i) at.push_back(static_cast<float>(std::floor(i * 2.6) * 2.7));
        const Seen s = go(at, 12);
        check(s.uneven < s.was_uneven * 0.35, "whole steps become an even way");
        check(s.far < 4, "and it is never a step and a half from the game's place");
    }
    {
        std::vector<float> at;   // (it begins at once, goes fast and stops at once)
        for (int i = 0; i < 60; ++i) at.push_back(i < 15 ? 0.0f : i < 35 ? static_cast<float>(i - 15) * 300 : 6000.0f);
        const Seen s = go(at, 12);
        check(s.far <= 12.001, "who moves otherwise than before stays within the bounds");
        check(s.last < 0.5, "and stands where the game has them when they stand");
    }
    {
        const even::Track a = even::next({1, 2, 3, 4, true}, 5, 6, 12), b = even::next({1, 2, 3, 4, true}, 5, 6, 12);
        check(a.x == b.x && a.y == b.y && a.vx == b.vx, "two parts that share a corner keep it");
        const even::Track n = even::next({}, 5, 6, 12);
        check(n.known && n.x == 0 && n.y == 0 && n.vx == 5, "who is new begins where the game has them");
    }
    {
        std::vector<float> at;   // (somebody close to the camera goes 10 pixels a picture and stops at once: less than a pixel past the place, and there within three pictures)
        for (int i = 0; i < 40; ++i) at.push_back(static_cast<float>(std::min(i, 20)) * 10);
        even::Track t;
        float past = 0, later = 0;
        for (std::size_t i = 1; i < at.size(); ++i) { t = even::next(t, at[i] - at[i - 1], 0, even::most_of(4000)); if (i > 20) past = std::max(past, std::fabs(t.x)); if (i > 23) later = std::max(later, std::fabs(t.x)); }
        check(past < 1 && later < 0.25f, "a sudden stop close to the camera");
    }
    check(even::most_of(17) > 0.7 && even::most_of(17) < 0.8 && even::most_of(0) == 0.25f && even::most_of(4000) == 0.9f && even::most_of(0.0 / 1.0 - 5) == 0.25f, "the bounds, by how near the body is");
    check(g_same, "down and right are the same");
    {
        std::vector<float> at;
        for (int i = 0; i < 60; ++i) at.push_back(i < 10 ? static_cast<float>(i) * 5 : 50 + static_cast<float>(i - 10) * 7);
        check(go(at, 12).last < 0.1, "who goes faster than at first is where the game has them again soon");
    }
    std::printf("even: %d failed\n", g_failed);
    return g_failed != 0;
}
