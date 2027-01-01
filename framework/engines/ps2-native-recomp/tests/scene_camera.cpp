// The game's camera between two pictures (runtime/src/gs/gpu/camera.hpp) with a made-up scene, no game and no graphics needed: ninja ps2scenecameratest
#include "gs/gpu/camera.hpp"

#include <cstdio>
#include <random>

using namespace ps2::gs::gpu;

namespace {

int g_failed = 0;
void check(bool good, const char *what) {
    if (!good) ++g_failed, std::printf("FAILED: %s\n", what);
}

struct View {   // what gpu.cpp gives it (its struct Camera)
    bool fits = false;
    double m[11] = {}, z[4] = {}, deep = 1;
    bool at(double x, double y, double depth, double &px, double &py, double &pz) const {
        const double e[4] = {x / 4096, y / 4096, 1, depth / deep}, d = 1 + m[8] * e[0] + m[9] * e[1] + m[10] * e[3];
        double u = e[0], v = e[1], w = 0;
        if (d < 0.2) return false;
        for (int i = 0; i < 4; ++i) u += m[i] * e[i], v += m[4 + i] * e[i], w += z[i] * e[i];
        return px = u / d * 4096, py = v / d * 4096, pz = w / d * deep, true;
    }
};

// a camera at (x, y, z) turned by two angles, with the scale and depth numbers of the real game's
camera::Place place(double x, double y, double z, double turn, double tilt, float wide = 595.2f) {
    camera::Place p;
    const float screen[16] = {wide, 0, 0, 0, 0, 694.4f, 0, 0, 2048, 2048, -254.894f, 1, 0, 0, 16770300.0f, 0};
    std::memcpy(p.m, screen, sizeof screen);
    const double c = std::cos(turn), s = std::sin(turn), a = std::cos(tilt), b = std::sin(tilt);
    const double r[3][3] = {{c, s * b, s * a}, {0, a, -b}, {-s, c * b, c * a}};
    for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) p.m[16 + i * 4 + k] = static_cast<float>(r[i][k]);
    for (int k = 0; k < 3; ++k) p.m[28 + k] = static_cast<float>(-(x * r[0][k] + y * r[1][k] + z * r[2][k]));
    p.m[19] = p.m[23] = p.m[27] = std::nanf("");   // (the game leaves these as they are)
    p.m[31] = 1;
    return p;
}

bool seen(const camera::Place &p, const double *w, double &x, double &y, double &z) {   // a point of the scene on the screen, in sixteenths of a pixel
    double v[4] = {0, 0, 0, 1}, h[4] = {};
    for (int k = 0; k < 3; ++k) v[k] = w[0] * p.m[16 + k] + w[1] * p.m[20 + k] + w[2] * p.m[24 + k] + p.m[28 + k];
    for (int k = 0; k < 4; ++k) for (int i = 0; i < 4; ++i) h[k] += v[i] * p.m[i * 4 + k];
    if (h[3] < 5) return false;
    return x = h[0] / h[3] * 16, y = h[1] / h[3] * 16, z = h[2] / h[3], true;
}

}

int main() {
    std::mt19937 random(7);
    const auto any = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(random); };
    // where a point was, from where it is: against the point itself seen by both cameras
    double worst = 0, depth = 0;
    int points = 0;
    for (int n = 0; n < 200; ++n) {
        const double x = any(-500, 500), y = any(-100, 100), z = any(-500, 500), turn = any(-3, 3), tilt = any(-0.5, 0.5);
        const camera::Place now = place(x, y, z, turn, tilt), was = place(x + any(-3, 3), y + any(-3, 3), z + any(-3, 3), turn + any(-0.05, 0.05), tilt + any(-0.05, 0.05), n % 2 ? 595.2f : 600.0f);
        const int ox = 28672, oy = 29440, qx = 28672, qy = 29448;   // (the two pictures may lie half a line apart)
        View c;
        check(camera::between(now, ox, oy, was, qx, qy, 1 << 24, c) && c.fits, "there is a camera between the two");
        for (int k = 0; k < 200; ++k) {
            const double w[3] = {x + any(-200, 200), y + any(-200, 200), z + any(-200, 200)};
            double ax = 0, ay = 0, az = 0, bx = 0, by = 0, bz = 0, px = 0, py = 0, pz = 0;
            if (!seen(now, w, ax, ay, az) || !seen(was, w, bx, by, bz) || std::fabs(ax - 32768) > 16384 || std::fabs(ay - 32768) > 16384) continue;
            if (!c.at(ax - ox, ay - oy, az, px, py, pz)) continue;
            worst = std::max({worst, std::fabs(px + qx - bx), std::fabs(py + qy - by)}), depth = std::max(depth, std::fabs(pz - bz) / bz), ++points;
        }
    }
    std::printf("%d points: %.4f sixteenths of a pixel off at most, depth %.2g\n", points, worst, depth);
    check(points > 5000 && worst < 1.0 && depth < 1e-4, "a point is where the other camera sees it");
    // how a camera went
    const camera::Place home = place(10, 20, 30, 0.3, 0.1);
    const camera::Step none = camera::step_of(home, home), turned = camera::step_of(home, place(10, 20, 30, 0.3 + 0.1, 0.1)), went = camera::step_of(home, place(13, 24, 30, 0.3, 0.1)), nearer = camera::step_of(home, place(10, 20, 30, 0.3, 0.1, 900));
    check(none.turn < 0.05 && none.way < 0.01 && none.lens == 1, "a camera that stands still");
    check(std::fabs(went.way - 5) < 0.01 && went.turn < 0.05, "a camera that goes 5 units");
    check(turned.turn > 5 && turned.turn < 5.8 && turned.way < 0.01, "a camera that turns by 0.1");
    check(std::fabs(nearer.lens - 900 / 595.2) < 1e-3, "another lens");
    // which of them are cuts: steps seen in the game
    const auto shots = [](std::initializer_list<camera::Step> steps, const char *is, const char *what) {
        camera::Shots s;
        std::uint64_t n = 10;
        for (const camera::Step &k : steps) {
            const bool cut = *is++ == 'x';
            check(s.cut(n, n + 1, k) == cut, what);
            check(s.cut(n, n + 1, k) == cut, "the same two pictures once more: the same answer");
            check(s.cut(n, n + 1000, k) == cut, "the second one whole at last, under another number: the same answer");
            ++n;
        }
    };
    shots({{0.04, 0, 1}, {0.04, 0, 1}, {48.79, 49.6, 1.10}, {0.03, 0, 1}}, "..x.", "the opening: from the sky to the camp fire");
    shots({{0.01, 0, 1}, {17.68, 53.8, 1.32}, {0.1, 0.1, 1}}, ".x.", "the Highroad: a short cut");
    shots({{0.20, 0.9, 1}, {179.96, 0.8, 1}, {0.2, 0.9, 1}, {179.93, 0.5, 1}}, ".x.x", "a room left and entered again");
    shots({{0.20, 0.9, 1}, {60, 50, 1}, {18, 40, 1}, {12, 30, 1}, {0.2, 0.9, 1}}, ".xxx.", "three cuts in a row");
    shots({{0.1, 0.2, 1}, {0.6, 0.8, 1}, {1.26, 1.4, 1}, {1.4, 1.3, 1}, {0.1, 0.1, 1}}, ".....", "a camera that follows, and stops");
    shots({{0.1, 27, 1}, {0.12, 26, 1}, {0.13, 25, 1}, {0.14, 24, 1}}, "x...", "one that flies in, from the first picture on");
    shots({{3, 0.1, 1}, {20, 0.1, 1}, {3, 0.1, 1}}, ".x.", "a cut to where it only looks another way");
    shots({{3, 0.1, 1}, {14, 0.1, 1}, {15, 0.1, 1}}, "...", "a camera that swings round, faster and faster");
    shots({{12, 0.1, 1}, {50, 0.1, 1}}, ".x", "a camera that turns fast from the first picture on, and then a cut");
    shots({{40, 0.1, 1}, {60, 0.1, 1}}, "xx", "more than a quarter of a turn is always another shot");
    shots({{0.1, 30, 1}, {0.1, 40, 1}, {0.1, 120, 1}}, "x.x", "and so is more than 100 units");
    shots({{0.1, 0.1, 1}, {0.1, 0.1, 1.2}, {0.1, 0.1, 1}}, ".x.", "another lens at once");
    shots({{0.1, 0.1, 1.05}, {0.1, 0.1, 1.12}, {0.1, 0.1, 1.6}}, "..x", "a lens that zooms, and one that jumps");
    {
        camera::Shots s;
        s.cut(1, 2, {0.1, 0.5, 1}), s.lost(2, 3);
        check(!s.cut(3, 4, {1.0, 14, 1}), "a battle begins after pictures with no camera");
    }
    // what is a camera at all
    check(camera::sound(home) && !camera::sound(camera::Place{}), "a camera, and memory that nothing was written to");
    camera::Place small = home;
    for (int k = 16; k < 28; ++k) small.m[k] *= 0.9f;
    check(!camera::sound(small), "a body that is drawn smaller has no camera's matrices");
    // matrices that cannot be undone, as before a scene has begun
    View c;
    check(!camera::between(camera::Place{}, 0, 0, home, 0, 0, 1 << 24, c), "no camera: none is made up");
    std::printf(g_failed ? "%d FAILED\n" : "all good\n", g_failed);
    return g_failed ? 1 : 0;
}
