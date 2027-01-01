// What the launcher's campsite does over time, the same for the eye (scene.inc) and the ear (sound.hpp): the fire, how the ribbon and the pyreflies move, and what happens after Play. Plain C++.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

#include "stage.hpp"

namespace stage {
template <class T, class F> void drop_if(std::vector<T> &v, F f) { v.erase(std::remove_if(v.begin(), v.end(), f), v.end()); }
constexpr double kPi = 3.14159265358979323846;
constexpr int kJoin = 40;   // the last pictures go over into the first ones: from the last back to the first with no jump
static_assert(kFewest > kJoin + 1);
inline double soft(double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3 - 2 * x); }
inline double some(double x) { const double s = std::sin(x * 127.1 + 3.7) * 43758.5453; return s - std::floor(s); }   // 0 to 1, always the same for the same x
inline double noise(double x) { const double i = std::floor(x), f = x - i, u = f * f * (3 - 2 * f); return some(i) * (1 - u) + some(i + 1) * u; }

// The camp fire: its place in the camera's space (right, down, away), where the game draws it: 48 degrees to the right, outside the picture. `burn`: seconds
constexpr double kFire[3] = {48.8, 9.6, 44.1}, kGlow = 8;
inline double flame(double burn) { return std::clamp((.5 * noise(burn * 1.7) + .3 * noise(burn * 4.9 + 50) + .2 * noise(burn * 11.3 + 90) - .2) * 1.6, 0.0, 1.0); }

inline int round_of(const Stage &s) { return static_cast<int>(s.pictures) - 1 - kJoin; }   // how many pictures until everything comes again
// Where a pyrefly is in picture x of the recording
inline std::array<double, 3> along(const Flight &f, double x) {
    const double q = std::clamp((x - f.from) / 4, 0.0, static_cast<double>(f.path.size() / 3) - 1.001), i = std::floor(q), r = q - i;
    const std::size_t k = static_cast<std::size_t>(i) * 3;
    std::array<double, 3> p{};
    for (std::size_t e = 0; e < 3; ++e) p[e] = f.path[k + e] + (f.path[k + 3 + e] - f.path[k + e]) * r;
    return p;
}
// How fast the ribbon's end moves at picture t, in dots of the console's picture for each picture
inline double flap(const Stage &s, double t) {
    const std::size_t n = s.pictures ? s.ribbon.size() / 3 / s.pictures : 0;
    if (n < 8) return 0;
    const int loop = round_of(s);
    double sum = 0;
    for (int i = -1; i < 2; ++i) {
        const int k = ((static_cast<int>(std::floor(t)) + i) % loop + loop) % loop;
        const float *a = &s.ribbon[(static_cast<std::size_t>(k) * n + 6) * 3], *b = a + n * 3;
        sum += std::min(4.0, std::hypot(static_cast<double>(b[0] - a[0]), static_cast<double>(b[1] - a[1])));
    }
    return sum / 3;
}

// After Play, in seconds from the click: the word comes apart, the picture begins to go dark, is black, the camera goes on behind it, and the last sound is gone
constexpr double kMelt = 1.15, kDarkFrom = .45, kDarkFor = .85, kGone = 4.5;
// The camera's way in: `kFar` straight to the middle of the picture after `kThere` seconds, when it is black; it goes on at the same pace. kRamp: until it is at that pace
constexpr double kFar = 3.8, kThere = 1.3, kRamp = .8;
inline double way_in(double t) {
    const auto f = [](double x) { return x < kRamp ? kRamp * (std::pow(x / kRamp, 3) - std::pow(x / kRamp, 4) / 2) : x - kRamp / 2; };
    return kFar * f(std::clamp(t, 0.0, kThere + .7)) / f(kThere);
}
}  // namespace stage
