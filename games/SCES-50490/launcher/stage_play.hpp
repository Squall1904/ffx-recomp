// How things come and go in the launcher's window, and what happens after Play. Plain C++.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace stage {
template <class T, class F> void drop_if(std::vector<T> &v, F f) { v.erase(std::remove_if(v.begin(), v.end(), f), v.end()); }
constexpr double kPi = 3.14159265358979323846;
inline double soft(double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3 - 2 * x); }

// After Play, in seconds from the click: the word comes apart, the picture begins to go dark, is black
constexpr double kMelt = 1.15, kDarkFrom = .45, kDarkFor = .85;
}  // namespace stage
