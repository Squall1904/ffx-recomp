#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// The game's own camera, for the pictures in between (gpu.cpp, mid). With the corners of a model the game sends VU1 the matrices that they go through (gs/mesh.hpp). Those that most of a picture went
// through are the camera's, for a scene is mostly what stands still: from the camera in two pictures follows, exactly, where everything that stands still was, and whether it is the same shot at all.
// Only arithmetic: tests/scene_camera.cpp.
namespace ps2::gs::gpu::camera {

// A set of matrices (mesh::Name::matrix), and how many corners of the picture went by it
struct Place { std::uint64_t id = 0; std::uint32_t corners = 0; float m[32] = {}; };

// How the camera went from one picture to another: by how many degrees it turned, how far it went, and how much nearer its lens is (the greater width over the smaller one)
struct Step { double turn = 0, way = 0, lens = 1; };
inline Step step_of(const Place &was, const Place &now) {
    Step s;
    double same = 0, at[2][3] = {};
    for (int n = 0; n < 2; ++n) {
        const float *m = (n ? now : was).m + 16;
        for (int k = 0; k < 3; ++k) at[n][k] = -(static_cast<double>(m[12]) * m[k * 4] + static_cast<double>(m[13]) * m[k * 4 + 1] + static_cast<double>(m[14]) * m[k * 4 + 2]);
    }
    for (int k = 0; k < 12; ++k) if (k % 4 != 3) same += static_cast<double>(was.m[16 + k]) * now.m[16 + k];
    s.turn = std::acos(std::clamp((same - 1) / 2, -1.0, 1.0)) * 57.29577951308232;
    s.way = std::sqrt((at[0][0] - at[1][0]) * (at[0][0] - at[1][0]) + (at[0][1] - at[1][1]) * (at[0][1] - at[1][1]) + (at[0][2] - at[1][2]) * (at[0][2] - at[1][2]));
    if (was.m[0] != 0 && now.m[0] != 0) s.lens = std::max(std::fabs(was.m[0] / now.m[0]), std::fabs(now.m[0] / was.m[0]));
    return s;
}
// Where a body is, by its own matrices: from the camera, to the right, down and away from it, in the game's lengths (a grown man is about 17 high), and how many pixels one such length is there. The
// people's matrices have the lens in them already (their first columns are longer than the third), the scene's have it beside them.
struct Spot { double at[3] = {}, pixels = 0; bool is = false; };
inline Spot spot(const Place &p) {
    const float *const m = p.m + 16;
    double n[3] = {};
    for (int k = 0; k < 3; ++k) n[k] = std::sqrt(static_cast<double>(m[k]) * m[k] + static_cast<double>(m[4 + k]) * m[4 + k] + static_cast<double>(m[8 + k]) * m[8 + k]);
    Spot s;
    if (!(n[0] > 0) || !(n[1] > 0) || !(n[2] > 0) || !std::isfinite(m[12]) || !std::isfinite(m[13]) || !std::isfinite(m[14])) return s;
    s.at[0] = m[12] * n[2] / n[0], s.at[1] = m[13] * n[2] / n[1], s.at[2] = m[14], s.is = true;
    if (m[14] > 0) s.pixels = (p.m[0] != 0 ? std::fabs(static_cast<double>(p.m[0])) : 400.0) * n[0] / n[2] / m[14];
    return s;
}
// How far it went from one picture to the other, the camera's own way taken off (without cameras: it stands still, as before a painted room)
inline double went(const Spot &was, const Place *camera_was, const Spot &now, const Place *camera_now) {
    double far = 0, at[2][3];
    for (int n = 0; n < 2; ++n) {
        const Spot &b = n ? now : was;
        const Place *const camera = camera_was && camera_now ? n ? camera_now : camera_was : nullptr;
        for (int c = 0; c < 3; ++c) {
            at[n][c] = camera ? 0 : b.at[c];
            if (camera) for (int k = 0; k < 3; ++k) at[n][c] += (b.at[k] - camera->m[16 + 12 + k]) * camera->m[16 + c * 4 + k];
        }
    }
    for (int c = 0; c < 3; ++c) far += (at[0][c] - at[1][c]) * (at[0][c] - at[1][c]);
    return std::sqrt(far);
}
inline void times(const double *a, const double *b, double *to) {   // 4 by 4, by rows
    double r[16];
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    std::memcpy(to, r, sizeof r);
}
inline bool undone(const double *a, double *to) {   // the inverse
    double m[4][8] = {};
    for (int i = 0; i < 4; ++i) { for (int j = 0; j < 4; ++j) m[i][j] = a[i * 4 + j]; m[i][4 + i] = 1; }
    for (int i = 0; i < 4; ++i) {
        int k = i;
        for (int j = i + 1; j < 4; ++j) if (std::fabs(m[j][i]) > std::fabs(m[k][i])) k = j;
        if (m[k][i] == 0) return false;
        if (k != i) for (int j = 0; j < 8; ++j) std::swap(m[i][j], m[k][j]);
        const double d = 1 / m[i][i];
        for (int j = 0; j < 8; ++j) m[i][j] *= d;
        for (int q = 0; q < 4; ++q) if (q != i) { const double f = m[q][i]; for (int j = 0; j < 8; ++j) m[q][j] -= f * m[i][j]; }
    }
    for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) to[i * 4 + j] = m[i][4 + j];
    return true;
}

// Whether a picture goes on with the shot of the one before it. A camera on its way turns by a degree or two in a picture, and by a little more or less than in the one before (rooms walked through and
// scenes looked at, 2026-12-30: 1.4 degrees and 1.4 units at most, 14 units as it flies in at the start of a battle); a cut is 18 to 180 degrees or 50 units, out of nothing.
// The answer is kept for each pair of pictures: a picture whose end came late is paired once more, and what went before it is the same as the first time.
class Shots {
public:
    void lost(std::uint64_t from, std::uint64_t to) { keep({from, to, {}, false, false}); }   // two pictures without a camera in both
    bool cut(std::uint64_t from, std::uint64_t to, const Step &s) {
        const Seen *b = nullptr;   // how the first of the two came out of the one before it
        for (const Seen &e : seen_) if (e.to == from && e.to && e.camera) b = &e;
        const Step none{3, 4, 1};
        const Step &before = b && !b->cut ? b->step : none;
        // (after what was taken for a cut a step like it is a camera that flies fast, and it was none)
        const bool same = b && b->cut && b->step.turn < 15 && alike(s.turn, b->step.turn, 1) && alike(s.way, b->step.way, 1) && s.lens < 1.1;
        const bool is = !same && (s.turn > 45 || s.way > 100 || s.lens > 1.5 || (s.turn > 4 && s.turn > before.turn * 5 + 2) || (s.way > 8 && s.way > before.way * 5 + 4) || (s.lens > 1.1 && before.lens < 1.02));
        keep({from, to, s, true, is});
        return is;
    }

private:
    struct Seen { std::uint64_t from = 0, to = 0; Step step; bool camera = false, cut = false; };
    static bool alike(double a, double b, double by) { return a <= b * 1.5 + by && b <= a * 1.5 + by; }
    void keep(const Seen &n) {
        for (Seen &e : seen_) if (e.from == n.from && e.to == n.to) { e = n; return; }
        seen_[next_++ % 8] = n;
    }
    Seen seen_[8];
    unsigned next_ = 0;
};

// Whether a set of matrices can be a camera's: it turns and moves the scene, and leaves its size alone (a body that is drawn smaller, or memory that nothing was written to yet, is none)
inline bool sound(const Place &p) {
    const float *m = p.m + 16;
    for (int i = 0; i < 3; ++i) {
        double one = 0, next = 0;
        for (int k = 0; k < 3; ++k) one += static_cast<double>(m[i * 4 + k]) * m[i * 4 + k], next += static_cast<double>(m[i * 4 + k]) * m[(i + 1) % 3 * 4 + k];
        if (!(std::fabs(one - 1) < 0.02) || !(std::fabs(next) < 0.02)) return false;
    }
    return p.m[0] != 0 && p.m[5] != 0 && p.m[11] > 0;
}

// The camera as the pairing wants it (Camera, gpu.cpp): from the screen of the one picture to that of the other, as the two sets of matrices have it. What goes with the same matrices as the one set in the
// one picture and as the other in the other (the scene with the camera's, a body with its own) goes that way exactly.
template <class Camera> bool between(const Place &now, int nx, int ny, const Place &was, int wx, int wy, double deep, Camera &c) {
    double a[16], b[16], k[16];
    for (int n = 0; n < 2; ++n) {
        double scene[16], screen[16];
        const Place &p = n ? was : now;
        for (int i = 0; i < 16; ++i) screen[i] = p.m[i], scene[i] = p.m[16 + i];
        scene[3] = scene[7] = scene[11] = 0, scene[15] = 1;   // (the game leaves the last of each row as it is)
        times(scene, screen, n ? b : a);
    }
    if (!undone(a, a)) return false;
    times(a, b, k);   // (x, y, depth, 1) on the one screen, in pixels -> the same on the other, before it is divided
    const double from[16] = {256, 0, 0, 0, 0, 256, 0, 0, nx / 16.0, ny / 16.0, 0, 1, 0, 0, deep, 0};               // (Camera::at's x / 4096, y / 4096, 1, depth / deep)
    const double to[16] = {1 / 256.0, 0, 0, 0, 0, 1 / 256.0, 0, 0, 0, 0, 1 / deep, 0, -wx / 4096.0, -wy / 4096.0, 0, 1};
    times(from, k, k), times(k, to, k);
    const double one = k[11];
    if (!(one > 1e-6)) return false;
    Camera r;
    r.deep = deep, r.fits = true;
    for (int i = 0; i < 4; ++i) r.m[i] = k[i * 4] / one - (i == 0), r.m[4 + i] = k[i * 4 + 1] / one - (i == 1), r.z[i] = k[i * 4 + 2] / one;
    r.m[8] = k[3] / one, r.m[9] = k[7] / one, r.m[10] = k[15] / one;
    for (const double v : r.m) if (!std::isfinite(v)) return false;
    c = r;
    return true;
}

}
