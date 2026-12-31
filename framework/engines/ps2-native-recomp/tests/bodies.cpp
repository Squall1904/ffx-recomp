// Who is who in two pictures (runtime/src/gs/gpu/bodies.hpp), with made-up bodies, no game and no graphics needed: ninja ps2bodiestest
#include "gs/gpu/bodies.hpp"

#include <cstdio>
#include <functional>
#include <string>

using namespace ps2::gs::gpu;

namespace {

int g_failed = 0;
void check(bool good, const char *what) {
    if (!good) ++g_failed, std::printf("FAILED: %s\n", what);
}
struct Run { std::uint64_t key = 0; std::uint32_t count = 0, place = 0; };

// The matrices of a body at (x, y, z) before the camera, turned by an angle, as the game sends them: a thousandth of its size, with the lens in the first two columns and the distance once more in the fourth
camera::Place body(double x, double y, double z, double turn = 0, double wide = 1.768) {
    static std::uint64_t id = 100;
    camera::Place p;
    p.id = ++id;
    const double c = std::cos(turn), s = std::sin(turn), high = wide * 7 / 6, r[4][3] = {{c / 1000, 0, s / 1000}, {0, 0.001, 0}, {-s / 1000, 0, c / 1000}, {x, y, z}};
    for (int i = 0; i < 4; ++i) p.m[16 + i * 4] = static_cast<float>(r[i][0] * wide), p.m[17 + i * 4] = static_cast<float>(r[i][1] * high), p.m[18 + i * 4] = static_cast<float>(r[i][2]), p.m[19 + i * 4] = static_cast<float>(r[i][2] + (i == 3 ? 2 : 0));
    return p;
}
// The scene's camera, `right` to the right of where it began
camera::Place view(double right) {
    static std::uint64_t id = 1000000;
    camera::Place p;
    p.id = ++id;
    p.m[0] = 707.2f, p.m[5] = 825.1f, p.m[8] = p.m[9] = 2048, p.m[11] = 1, p.m[16] = p.m[21] = p.m[26] = p.m[31] = 1, p.m[28] = static_cast<float>(-right);
    return p;
}
struct Shown { std::vector<Run> runs; std::vector<camera::Place> places; std::int32_t camera = -1; };
void add(Shown &p, const camera::Place &at, std::initializer_list<std::uint64_t> parts) {
    p.places.push_back(at);
    for (const std::uint64_t key : parts) p.runs.push_back({key, static_cast<std::uint32_t>(10 + key), static_cast<std::uint32_t>(p.places.size() - 1)});
}
using Few = std::function<void(const std::vector<std::int32_t> &, const std::vector<std::int32_t> &)>;
std::vector<std::int32_t> pairs(const Shown &last, const Shown &now, double size = 100, const Few &few = [](auto &, auto &) {}) {
    std::vector<std::int32_t> with(now.runs.size(), -1);
    static bodies::Pairs who;   // (one for all of them: nothing of the pictures before may stay in it)
    const bodies::Scene<Run> a{last.runs, last.places, last.camera}, b{now.runs, now.places, now.camera};
    who.find(a, b, with, few), who.placed(a, b, with, [&](std::uint32_t) { return size; });
    return with;
}
using Is = std::vector<std::int32_t>;
using bodies::put;

}

int main() {
    {
        const camera::Spot s = camera::spot(body(10, -5, 80, 0.7)), other = camera::spot(body(10, -5, 80, 0.7, 2.048));
        check(s.is && std::fabs(s.at[0] - 10) < 1e-3 && std::fabs(s.at[1] + 5) < 1e-3 && std::fabs(s.at[2] - 80) < 1e-3, "where a body is, the lens taken off");
        check(std::fabs(other.at[0] - 10) < 1e-3 && std::fabs(other.at[1] + 5) < 1e-3, "with another lens in the same place");
        check(std::fabs(s.pixels - 707.2 / 80) < 0.01, "how large it is on the screen");
        check(!camera::spot(camera::Place{}).is, "memory that nothing was written to is nowhere");
    }
    {   // two soldiers of the same parts, who come in the other order in the second picture
        Shown last, now;
        add(last, body(-20, 0, 100), {1, 2, 3}), add(last, body(20, 0, 100), {1, 2, 3});
        add(now, body(19, 0, 100), {1, 2, 3}), add(now, body(-19, 0, 100), {1, 2, 3});
        check(pairs(last, now) == Is{3, 4, 5, 0, 1, 2}, "two soldiers: each is the one who stood there");
    }
    {   // two boots of the same make, that change sides on the screen as he walks: the order of the parts tells them
        Shown last, now;
        add(last, body(0, 0, 60), {7, 1, 1, 9}), add(now, body(1, 0, 60), {7, 1, 1, 9});
        check(pairs(last, now) == Is{0, 1, 2, 3}, "two boots: by their order");
    }
    {   // one of them is not drawn: whoever knows the corners has to say which
        Shown last, now;
        add(last, body(0, 0, 60), {7, 1, 1, 9}), add(now, body(1, 0, 60), {7, 1, 9});
        int asked = 0;
        const Is with = pairs(last, now, 100, [&](auto &l, auto &m) { asked += l == Is{1, 2} && m == Is{1}; });
        check(asked == 1 && with == Is{0, -1, 3}, "one boot of two: it is asked for");
    }
    {   // a part of the same name with other corners (its beginning was lost): it may not be taken by its order, whoever compares the corners is asked
        Shown last, now;
        add(last, body(0, 0, 60), {7, 9}), add(now, body(1, 0, 60), {7, 9});
        now.runs[1].count = 5;
        int asked = 0;
        const Is with = pairs(last, now, 100, [&](auto &l, auto &m) { asked += l == Is{1} && m == Is{1}; });
        check(asked == 1 && with == Is{0, -1}, "other corners under the same name");
    }
    {   // two parts of one name and of different length: still by their order
        Shown last, now;
        add(last, body(0, 0, 60), {1, 1}), add(now, body(1, 0, 60), {1, 1});
        last.runs[0].count = now.runs[0].count = 5;
        check(pairs(last, now) == Is{0, 1}, "a long and a short part of one name");
    }
    {   // two came out of the place of one: only one of them was there
        Shown last, now;
        add(last, body(0, 0, 60), {1, 2}), add(now, body(1, 0, 60), {1, 2}), add(now, body(2, 0, 60), {1, 2});
        check(pairs(last, now) == Is{0, 1, -1, -1}, "one body is not two others at once");
    }
    {   // the end of the picture came late: the same matrices once more. It is one body
        Shown last, now;
        const camera::Place at = body(0, 0, 60), to = body(1, 0, 60);
        add(last, at, {1, 2, 3, 4}), add(last, at, {5, 6, 7, 8}), add(now, to, {1, 2}), add(now, to, {3, 4, 5, 6, 7, 8});
        check(pairs(last, now) == Is{0, 1, 2, 3, 4, 5, 6, 7}, "a body in two halves of a picture");
    }
    {   // parts without a name count for nobody
        Shown last, now;
        add(last, body(0, 0, 60), {1, 0, 0, 0, 0, 0}), add(now, body(1, 0, 60), {1});
        check(pairs(last, now) == Is{0}, "parts without a name");
    }
    {   // the camera flies 40 to the side past one who stands still: he was not put anywhere
        Shown last, now;
        last.places.push_back(view(0)), now.places.push_back(view(40)), last.camera = now.camera = 0;
        add(last, body(20, 0, 100), {1, 2}), add(now, body(-20, 0, 100), {1, 2});
        check(pairs(last, now) == Is{0, 1}, "a fast camera, and one who stands still");
    }
    {   // the camera goes past two that stand still: on the screen the one comes to where the other was
        Shown last, now;
        last.places.push_back(view(0)), now.places.push_back(view(15)), last.camera = now.camera = 0;
        add(last, body(0, 0, 100), {1, 2}), add(last, body(15, 0, 100), {1, 2});
        add(now, body(-15, 0, 100), {1, 2}), add(now, body(0, 0, 100), {1, 2});
        check(pairs(last, now) == Is{0, 1, 2, 3}, "two that stand still and a camera that goes");
        last.runs.push_back({5, 15, 0}), now.runs.push_back({5, 15, 0});
        check(pairs(last, now) == Is{0, 1, 2, 3, -1}, "the scene is no body");
    }
    {   // a man of other parts is another man, however near
        Shown last, now;
        add(last, body(0, 0, 100), {1, 2, 3, 4, 5, 6}), add(last, body(10, 0, 100), {11, 12, 13, 14, 15, 6});
        add(now, body(9, 0, 100), {1, 2, 3, 4, 5, 6}), add(now, body(1, 0, 100), {11, 12, 13, 14, 15, 6});
        check(pairs(last, now) == Is{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, "two who change places: by what they are made of");
    }
    {   // half of the parts are the same, and they stand close
        Shown last, now;
        add(last, body(0, 0, 100), {1, 2, 3, 4}), add(last, body(4, 0, 100), {1, 2, 5, 6});
        add(now, body(3, 0, 100), {1, 2, 3, 4}), add(now, body(1, 0, 100), {1, 2, 5, 6});
        check(pairs(last, now) == Is{0, 1, 2, 3, 4, 5, 6, 7}, "two in the same coat who pass each other");
    }
    {   // put somewhere else, or only fast
        Shown last, now, fast;
        add(last, body(0, -17, 138), {1, 2}), add(now, body(-32, 2, 70), {1, 2}), add(fast, body(12, -17, 138), {1, 2});
        check(pairs(last, now) == Is{put(0), put(1)}, "a guard who is put at his post");
        check(pairs(last, fast) == Is{0, 1}, "one who runs");
        Shown up, down;
        add(up, body(0, 12, 60), {1}), add(down, body(12, 0, 60), {1});
        check(pairs(up, down, 20) == Is{0}, "the end of a sword");
        Shown near, far;
        add(near, body(0, 0, 40), {1, 2}), add(far, body(0, 0, 90), {1, 2});
        check(pairs(near, far, 90) == Is{put(0), put(1)}, "one who is put further away, in the same direction");
        Shown whale, dives;
        add(whale, body(0, 0, 200), {1, 2}), add(dives, body(30, 0, 200), {1, 2});
        check(pairs(whale, dives, 400) == Is{0, 1}, "a great one goes further than a man in a picture");
    }
    {   // the same, from the other picture
        Is back;
        bodies::turn_round({2, -1, put(0)}, 4, back);
        check(back == Is{put(2), -1, 0, -1}, "seen from the other picture");
    }
    {   // poses: a man of thirty parts with a sword, and another one by his side. By how much each bends, picture by picture
        const auto parts = [](std::uint64_t first, int n) { std::vector<std::uint64_t> l; for (int i = 0; i < n; ++i) l.push_back(first + static_cast<std::uint64_t>(i)); return l; };
        const auto play = [&](const std::vector<std::vector<double>> &bends, bool twice = false, double size = 150, double apart = 20) {   // which of the three were cut in each picture
            bodies::Pairs who;
            std::string all;
            Shown last;
            std::uint64_t no = 0;
            for (std::size_t n = 0; n <= bends.size(); ++n, ++no) {
                Shown now;
                for (const auto &[at, l] : {std::pair{body(0, 0, 100), parts(1, 30)}, std::pair{body(5, 0, 100), parts(100, 9)}, std::pair{body(apart, 0, 100), parts(200, 30)}}) {
                    now.places.push_back(at);
                    for (const std::uint64_t key : l) now.runs.push_back({key, 12, static_cast<std::uint32_t>(now.places.size() - 1)});
                }
                for (int again = 0; n && again < (twice ? 2 : 1); ++again) {
                    Is with(now.runs.size(), -1);
                    const bodies::Scene<Run> a{last.runs, last.places, -1}, b{now.runs, now.places, -1};
                    std::vector<double> pixels;
                    for (std::size_t k = 0; k < 3; ++k) pixels.push_back(bends[n - 1][k] * camera::spot(now.places[k]).pixels);
                    who.find(a, b, with, [](auto &, auto &) {}), who.posed(b, with, pixels, no, no + 1, [&](std::uint32_t) { return size; });
                    if (again || !twice) all += bodies::is_put(with[0]) ? '1' : '.', all += bodies::is_put(with[30]) ? '1' : '.', all += bodies::is_put(with[39]) ? '1' : '.', all += ' ';
                }
                last = std::move(now);
            }
            return all;
        };
        check(play({{0, 0, 0.3}, {2.2, 3, 0.4}, {0, 0, 0.3}}) == "... 11. ... ", "he is in another pose at once, his sword with him, and the other one is not");
        check(play({{0, 0, 0.3}, {2.2, 3, 0.4}, {0, 0, 0.3}}, true) == "... 11. ... ", "the same when each picture is paired twice");
        check(play({{0.1, 0, 0}, {0.5, 1, 0}, {2.4, 4, 0}, {3.5, 6, 0}, {1, 1, 0}}) == "... ... ... ... ... ", "a blow that he swings for");
        check(play({{0, 0, 0}, {0.9, 1, 0}, {0.9, 1, 0}}) == "... ... ... ", "he begins to run");
        check(play({{0, 0, 0}, {2.2, 0, 0}, {2.2, 0, 0}}, false, 900) == "... ... ... ", "a crane that begins to turn");
        check(play({{0, 0, 0}, {2.2, 0, 0.5}, {0, 0, 0}}, false, 150, 0.5) == "... 111 ... ", "somebody who is two bodies in one place goes as one");
        check(play({{0, 0, 0}, {1.3, 0, 0}, {0, 0, 0}}, false, 50) == "... ... ... ", "one who turns round quickly, but goes all the way");
        check(play({{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0.5, 0, 0}, {2.4, 0, 0}}) == "... ... ... ... ... ... ... ... ... ... ", "after many pictures it is still the one before that counts");
        {   // a thing of few parts with nobody near it
            bodies::Pairs who;
            Shown last, now;
            add(last, body(0, 0, 100), {1, 2, 3}), add(now, body(0, 0, 100), {1, 2, 3});
            Is with(3, -1);
            const bodies::Scene<Run> a{last.runs, last.places, -1}, b{now.runs, now.places, -1};
            who.find(a, b, with, [](auto &, auto &) {}), who.posed(b, with, {5 * camera::spot(now.places[0]).pixels}, 1, 2, [](std::uint32_t) { return 50.0; });
            check(with == Is{0, 1, 2}, "a wheel that begins to spin");
        }
        check(play({{0, 0, 3}, {0.1, 0, 0}, {2.2, 0, 0}, {0, 0, 0}}) == "..1 ... 11. ... ", "each by what it did itself in the picture before");
        check(play({{2.2, 0, 0}, {2.2, 0, 0}, {0, 0, 0}, {2.2, 0, 0}}) == "11. ... ... 11. ", "one that goes on moving is not cut again, until it has stood still");
        {   // three in a row, each within reach of the next: only who is in the same place goes with him, not the next one of the next
            bodies::Pairs who;
            Shown last, now;
            for (Shown *p : {&last, &now}) for (int k = 0; k < 3; ++k) { p->places.push_back(body(k * 1.5, 0, 100)); for (const std::uint64_t key : parts(100 * static_cast<std::uint64_t>(k) + 1, 30)) p->runs.push_back({key, 12, static_cast<std::uint32_t>(k)}); }
            Is with(now.runs.size(), -1);
            const bodies::Scene<Run> a{last.runs, last.places, -1}, b{now.runs, now.places, -1};
            who.find(a, b, with, [](auto &, auto &) {}), who.posed(b, with, {2.2 * camera::spot(now.places[0]).pixels, 0, 0}, 1, 2, [](std::uint32_t) { return 150.0; });
            check(bodies::is_put(with[0]) && bodies::is_put(with[30]) && !bodies::is_put(with[60]), "who stands in the same place, and nobody further");
        }
        check(play({{0, 5, 0}, {0, 5, 0}}) == "... ... ", "a sword alone that turns fast");
    }
    check(pairs({}, {}).empty(), "nothing at all");
    std::printf(g_failed ? "%d FAILED\n" : "all good\n", g_failed);
    return g_failed ? 1 : 0;
}
