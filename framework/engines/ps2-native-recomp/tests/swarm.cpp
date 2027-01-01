// Which light is which (runtime/src/gs/gpu/swarm.hpp), with made-up swarms, no game and no graphics needed: ninja ps2swarmtest
#include "gs/gpu/swarm.hpp"

#include <cstdio>
#include <random>

using namespace ps2::gs::gpu;
using swarm::Light;

namespace {
int g_failed = 0;
void check(bool good, const char *what) { if (!good) ++g_failed, std::printf("FAILED: %s\n", what); }

// (one of which no more is said is a square that lies straight)
std::vector<Light> squares(std::vector<Light> l) {
    for (Light &e : l) if (e.across[0] == 0 && e.across[1] == 0) e.across[0] = e.down[1] = e.size;
    return l;
}
void look(swarm::Pairs &pairs, const std::vector<Light> &a, const std::vector<Light> &b, std::vector<std::int32_t> &with, std::vector<char> (&of_swarm)[2]) { pairs.find(squares(a), squares(b), with, of_swarm); }

// The tail of a pyrefly: at each picture a new square at its head, and each of the others goes on by about as far as they are apart, a little larger, in the next of the 64 cells of its sheet
struct Tail {
    struct One { double x, y, dx, dy, size; int cell, id, age; };
    std::vector<One> all;
    std::mt19937 random{11};
    double head_x = 100, head_y = 80;
    int ids = 0;
    bool cells = true;
    void step() {
        std::uniform_real_distribution<double> a(-0.4, 0.4);
        for (One &o : all) o.x += o.dx, o.y += o.dy, o.size += 0.4, o.cell = cells ? (o.cell + 1) % 64 : o.cell, ++o.age;
        head_x += 1.0, head_y += 0.6;
        all.push_back({head_x, head_y, a(random), 1.1 + a(random), 8 + 4 * a(random), static_cast<int>(random() % 64), ids++, 0});
        if (all.size() > 80) all.erase(all.begin() + static_cast<std::ptrdiff_t>(random() % 20));
    }
    std::vector<Light> show(const std::vector<int> &order, const std::vector<Light> *known = nullptr, const std::vector<int> *of = nullptr) const {
        std::vector<Light> l;
        for (const int i : order) {
            const One &o = all[static_cast<std::size_t>(i)];
            Light e;
            e.kind = 5, e.x = static_cast<float>(o.x), e.y = static_cast<float>(o.y), e.size = static_cast<float>(o.size), e.s = static_cast<float>(o.cell % 8) / 8, e.t = static_cast<float>(o.cell / 8) / 8;
            e.colour[0] = 200 - o.age, e.colour[3] = 100;
            if (known && of) for (std::size_t n = 0; n < of->size(); ++n) if ((*of)[n] == o.id) e.dx = (*known)[n].dx, e.dy = (*known)[n].dy, e.known = (*known)[n].known;
            l.push_back(e);
        }
        return l;
    }
};
struct Result { int right = 0, wrong = 0, open = 0, fresh = 0, stolen = 0; };
Result run(bool shuffled, bool cells) {
    Tail tail;
    tail.cells = cells;
    swarm::Pairs pairs;
    std::vector<std::int32_t> with;
    std::vector<char> of_swarm[2];
    for (int i = 0; i < 90; ++i) tail.step();
    std::vector<Light> last;
    std::vector<int> last_id;
    Result r;
    for (int n = 0; n < 40; ++n) {
        std::vector<int> order(tail.all.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
        if (shuffled) for (int k = 0; k < 6; ++k) std::swap(order[tail.random() % order.size()], order[tail.random() % order.size()]);
        std::vector<Light> now = tail.show(order);
        std::vector<int> id;
        for (const int i : order) id.push_back(tail.all[static_cast<std::size_t>(i)].id);
        if (!last.empty()) {
            look(pairs, last, now, with, of_swarm);
            for (std::size_t j = 0; j < now.size(); ++j) {
                const bool had = std::find(last_id.begin(), last_id.end(), id[j]) != last_id.end();
                if (with[j] < 0) ++(had ? r.open : r.fresh);
                else if (last_id[static_cast<std::size_t>(with[j])] == id[j]) ++r.right;
                else ++(had ? r.wrong : r.stolen);
                if (with[j] >= 0) now[j].dx = now[j].x - last[static_cast<std::size_t>(with[j])].x, now[j].dy = now[j].y - last[static_cast<std::size_t>(with[j])].y, now[j].known = true;
            }
        }
        last = now, last_id = id, tail.step();
    }
    return r;
}
}

int main() {
    for (int k = 0; k < 4; ++k) {
        const Result r = run(k & 1, k & 2);
        std::printf("%s, %s: %d right, %d wrong, %d of before not found, %d new ones, %d of those given another one's place\n", k & 1 ? "in another order" : "in one order", k & 2 ? "cells that go on" : "one cell each", r.right, r.wrong, r.open, r.fresh, r.stolen);
        check(r.wrong * 200 <= r.right && r.open * 100 <= r.right && r.stolen <= 4, "each light is itself in the next picture");
    }
    {
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a(5), b(5);
        for (int i = 0; i < 5; ++i) a[static_cast<std::size_t>(i)].x = b[static_cast<std::size_t>(i)].x = static_cast<float>(i) * 20, a[static_cast<std::size_t>(i)].kind = b[static_cast<std::size_t>(i)].kind = 1, a[static_cast<std::size_t>(i)].size = b[static_cast<std::size_t>(i)].size = 8;
        look(pairs, a, b, with, of_swarm);
        check(with[2] == 2 && !of_swarm[0][2] && !of_swarm[1][2], "a few of a kind are found too, but are no swarm: who is not found may still be known by other signs");
        b[2].y += 300;
        look(pairs, a, b, with, of_swarm);
        check(with[2] == -1 && !of_swarm[1][2] && with[3] == 3, "and one of them that is somewhere else is not the same");
        b[2].y -= 300;
        a.resize(8), b.resize(8);
        for (int i = 5; i < 8; ++i) a[static_cast<std::size_t>(i)] = b[static_cast<std::size_t>(i)] = a[0], a[static_cast<std::size_t>(i)].x = b[static_cast<std::size_t>(i)].x = static_cast<float>(i) * 20;
        b[3].kind = 2, b[6].x += 200;
        look(pairs, a, b, with, of_swarm);
        check(with[2] == 2 && with[7] == 7 && with[3] == -1 && with[6] == -1, "another kind is another one, and nobody jumps across the picture");
        check(of_swarm[0][3] && of_swarm[1][6] && !of_swarm[1][3], "who was looked for");
    }
    {
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        const auto some = [](int n) { std::vector<Light> l(static_cast<std::size_t>(n)); for (int i = 0; i < n; ++i) l[static_cast<std::size_t>(i)].kind = 3, l[static_cast<std::size_t>(i)].x = static_cast<float>(i) * 100, l[static_cast<std::size_t>(i)].size = 20; return l; };
        const auto find = [&](const std::vector<Light> &a, const std::vector<Light> &b) { look(pairs, a, b, with, of_swarm); };
        std::vector<Light> a = some(16), b = some(8);
        for (std::size_t i = 0; i < 8; ++i) a[i].kind = 1;
        for (std::size_t i = 0; i < 8; ++i) b[i].x = a[i + 8].x;
        find(a, b);
        check(with[0] == 8 && with[7] == 15, "a kind that is gone does not hide the others");
        a = some(12), b = some(12);
        for (std::size_t i = 0; i < 12; ++i) a[i].x = static_cast<float>(i) * 10, a[i].dx = 30, b[i].x = a[i].x + 30;
        find(a, b);
        check(with[0] == 0 && with[11] == 11, "a row that goes three places on in a picture");
        a = some(8), b = some(8), a[0].known = a[1].known = true, a[0].size = b[0].size = 8, b[0].y = 8, b[1].x += 5, b[1].colour[0] = 200;
        find(a, b);
        check(with[0] == -1 && with[1] == -1 && with[2] == 2, "too far for its size, and too far and of another colour: another one");
        a = some(8), b = some(8), a[1].x = 1, a[1].size = 30, b[0].x = 3, b[1].x = 500, b[1].y = 90, a[3].x = 201, a[3].colour[1] = 90, b[2].x = 203, b[3].y = 90;
        a[0].x = 0, a[2].x = 200;
        find(a, b);
        check(with[0] == 0 && with[2] == 2, "not the nearest one, but the one of its size, and of its colour");
        a = some(8), b = some(8), a[1].x = 0, b[0].y = 90, b[1].x = 0;
        find(a, b);
        check(with[1] == 1, "two in one place: the one that comes as late in the game's list");
        const auto cell = [](Light &l, int column, int row) { l.s = static_cast<float>(column) / 8, l.t = static_cast<float>(row) / 8; };
        a = some(8), b = some(8);
        for (int i = 0; i < 8; ++i) cell(a[static_cast<std::size_t>(i)], i, 0), cell(b[static_cast<std::size_t>(i)], (i + 1) % 8, i == 7 || i == 2);
        b[2].x += 6;   // (in the very same place it would be taken all the same: the last round)
        find(a, b);
        check(with[2] == -1 && with[1] == 1 && with[7] == 7, "the next cell of the sheet, and the next row only at the end of one");
        for (int i = 0; i < 8; ++i) cell(a[static_cast<std::size_t>(i)], i % 4, 0), cell(b[static_cast<std::size_t>(i)], i % 4 + (i & 1 ? 1 : 3), 0);
        find(a, b);
        check(with[0] == 0 && with[1] == 1, "no usual step where half of them go on by one cell and half by three");
        a = some(8), b = some(8);
        for (int i = 0; i < 8; ++i) { const std::size_t n = static_cast<std::size_t>(i); cell(a[n], i % 4, 0), cell(b[n], i % 4 + (i == 2 ? 3 : 1), 0); if (i > 2) b[n].y = 300; }
        find(a, b);
        check(with[0] == 0 && with[2] == 2, "nor where most of them are new");
    }
    for (const int columns : {8, 6}) {   // (and a sheet of 6, where those that stay are shown from a place that is on no grid, and are half of all)
        // The forest of Macalania: each light is two squares in one place, half a sheet of 8 columns apart, that go on by a cell a picture; and among them are some that stay in the first cell, shown from a little inside it
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::mt19937 random(5);
        std::uniform_real_distribution<float> place(0, 300), a_little(-1.5f, 1.5f);
        struct One { float x, y, dx, dy; int cell; bool stays; };
        std::vector<One> all;
        for (int i = 0; i < 90; ++i) all.push_back({place(random), place(random), a_little(random), a_little(random), i % 20 < 2 ? 1 : 2, columns == 6 ? i % 2 == 1 : i % 4 == 3});
        const auto show = [&] {
            std::vector<Light> l;
            for (const One &o : all) for (int k = 0; k < (o.stays ? 1 : 2); ++k) {
                const int cell = (o.cell + columns / 2 * k) % columns, row = (o.cell + columns / 2 * k) / columns % 2;
                Light e;
                e.kind = 9, e.x = o.x, e.y = o.y, e.size = k ? 12.0f : 10.0f, e.s = o.stays ? columns == 6 ? 0.021f : 0.03125f : static_cast<float>(cell) / static_cast<float>(columns), e.t = o.stays ? 0 : static_cast<float>(row) / 2, e.colour[3] = k ? 57 : 30;
                l.push_back(e);
            }
            return l;
        };
        int wrong = 0, open = 0, right = 0;
        std::vector<Light> last = show();
        for (int n = 0; n < 24; ++n) {
            for (One &o : all) o.x += o.dx, o.y += o.dy, o.cell = (o.cell + 1) % (2 * columns);
            const std::vector<Light> now = show();
            look(pairs, last, now, with, of_swarm);
            for (std::size_t j = 0; j < now.size(); ++j) ++(with[j] < 0 ? open : with[j] == static_cast<std::int32_t>(j) ? right : wrong);
            last = now;
        }
        std::printf("%d columns, two squares a light, and some that stay in their cell: %d right, %d wrong, %d not found\n", columns, right, wrong, open);
        check(wrong * 100 <= right && open * 100 <= right, "each of them is itself, whatever cell it shows");
    }
    for (const bool resting : {false, true}) {
        // One light alone in its cell: the others say by how much it goes on, and the nearer one that would have gone on by three is not it. Also on a sheet of 6 columns where more than half stay in a cell, shown from a place on no grid
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        const float wide = resting ? 1.0f / 6 : 0.125f;
        std::vector<Light> a(14), b(14);
        for (int i = 0; i < 14; ++i) { Light &l = a[static_cast<std::size_t>(i)], &m = b[static_cast<std::size_t>(i)]; l.kind = m.kind = 4, l.x = m.x = static_cast<float>(i) * 60, l.size = m.size = 12, l.s = static_cast<float>(i % 3) * wide, m.s = l.s + wide; }
        a[13].s = wide * 3, b[13].s = wide * 4, b[13].x += 4, b[12].x = a[13].x + 1, b[12].s = resting ? wide * 5 : wide * 7;
        for (int i = 0; resting && i < 16; ++i) { Light l; l.kind = 4, l.size = 12, l.x = static_cast<float>(i) * 60, l.y = 200, l.s = 0.021f, a.push_back(l), b.push_back(l); }
        look(pairs, a, b, with, of_swarm);
        check(with[13] == 13 && with[12] == -1 && with[0] == 0 && with.back() == static_cast<std::int32_t>(b.size()) - 1, "one alone in its cell goes on as the others do");
    }
    {
        // Two sizes in one place, and the large one comes to where the small one was: what goes on by a cell is said by size and colour too, not only by the place
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a, b;
        for (int i = 0; i < 12; ++i) for (int k = 0; k < 2; ++k) {
            Light l;
            l.kind = 6, l.x = static_cast<float>(i) * 80, l.size = k ? 24 : 10, l.s = static_cast<float>(i % 2 + 2 * k) / 8, a.push_back(l);
            l.x += k ? 0.0f : 4.0f, l.s += 0.125f, b.push_back(l);
        }
        look(pairs, a, b, with, of_swarm);
        bool all = true;
        for (std::size_t i = 0; i < b.size(); ++i) all = all && with[i] == static_cast<std::int32_t>(i);
        check(all, "the usual step is that of the same lights, not of the nearest");
    }
    {
        // The camera goes unevenly, by 9 pixels more and 9 less at each other picture: 150 small lights, each with a little way of its own, further off than any of them is looked for
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::mt19937 random(8);
        std::uniform_real_distribution<float> place(0, 400), a_little(-1, 1), wide(6, 20);
        std::vector<Light> all(150);
        std::vector<std::pair<float, float>> own;
        for (Light &l : all) l.kind = &l < &all[60] ? 2 : 3, l.x = place(random), l.y = place(random), l.size = wide(random), l.colour[3] = static_cast<int>(random() % 128), own.emplace_back(a_little(random), a_little(random));
        int right = 0, wrong = 0, open = 0;
        std::vector<Light> last = all;
        for (int n = 0; n < 12; ++n) {
            const float x = n % 2 ? 7.0f : -2.0f, y = n % 3 ? 0.0f : 8.0f;
            for (std::size_t i = 0; i < all.size(); ++i) all[i].x += x + own[i].first, all[i].y += y + own[i].second;
            look(pairs, last, all, with, of_swarm);
            for (std::size_t j = 0; j < all.size() && n; ++j) ++(with[j] < 0 ? open : with[j] == static_cast<std::int32_t>(j) ? right : wrong);
            for (std::size_t i = 0; i < all.size(); ++i) all[i].dx = x + own[i].first, all[i].dy = y + own[i].second, all[i].known = true;
            last = all;
        }
        std::printf("a camera that goes unevenly: %d right, %d wrong, %d not found\n", right, wrong, open);
        check(wrong * 50 <= right && open * 50 <= right, "all of them off by the same is the camera");
    }
    {
        // Those that went out rest in the last cell of the last row, many of them, and nobody sees them. The others go on from the end of a row to the next one
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a, b;
        for (int i = 0; i < 90; ++i) {
            const int cell = i % 3 ? 31 : i % 2 ? 7 + 8 * (i % 9 / 3) : i % 31, after = std::min(cell + 1, 31);
            Light l;
            l.kind = 8, l.x = static_cast<float>(i % 10) * 50, l.y = static_cast<float>(i / 10) * 50, l.size = 14, l.colour[3] = cell == 31 ? 0 : 80;
            l.s = static_cast<float>(cell % 8) / 8, l.t = static_cast<float>(cell / 8) / 4, a.push_back(l);
            l.s = static_cast<float>(after % 8) / 8, l.t = static_cast<float>(after / 8) / 4, b.push_back(l);
        }
        look(pairs, a, b, with, of_swarm);
        int right = 0;
        for (std::size_t i = 0; i < b.size(); ++i) right += with[i] == static_cast<std::int32_t>(i);
        check(right == 90, "from the end of a row to the next one, though many rest in the last cell");
    }
    {
        // The sparks of a torch: they rise by 7 pixels a picture and are 6 wide, and at first nobody knows that
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a(20), b;
        for (std::size_t i = 0; i < a.size(); ++i) a[i].kind = 1, a[i].x = static_cast<float>(i % 5) * 60, a[i].y = static_cast<float>(i / 5) * 60, a[i].size = 6, a[i].s = static_cast<float>(i % 6) / 8;
        b = a;
        for (Light &l : b) l.y -= 7, l.x += 1, l.s += 0.125f;
        look(pairs, a, b, with, of_swarm);
        bool all = true;
        for (std::size_t i = 0; i < b.size(); ++i) all = all && with[i] == static_cast<std::int32_t>(i);
        check(all, "one that is seen for the first time may go further than it is wide");
        for (Light &l : a) l.known = true;
        look(pairs, a, b, with, of_swarm);
        check(with[3] == -1, "but not one whose way is known");
    }
    {
        // Flames: at the foot of each rest three sparks in the first cell, close to each other. What burns above them in the last cell but two of a row goes on by one, though the sparks at the foot are nearer than where it goes
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a, b;
        for (int i = 0; i < 12; ++i) for (int k = 0; k < 5; ++k) {
            Light l;
            l.kind = 2, l.x = static_cast<float>(i) * 70, l.y = 100, l.size = 9, l.colour[3] = 60;
            if (k < 3) { l.x += static_cast<float>(k), l.s = 0.03125f, a.push_back(l), b.push_back(l); continue; }
            l.y -= 4, l.s = static_cast<float>(k == 3 ? 5 : 1 + i % 4) / 8, l.t = 0.5f * static_cast<float>(k == 4), a.push_back(l);
            l.y -= 7, l.s += 0.125f, b.push_back(l);
        }
        look(pairs, a, b, with, of_swarm);
        bool all = true;
        for (std::size_t i = 0; i < b.size(); ++i) all = all && with[i] >= 0 && a[static_cast<std::size_t>(with[i])].y - b[i].y == (i % 5 < 3 ? 0.0f : 7.0f);
        check(all, "what rests at the foot of a flame does not say where the flame goes");
    }
    {
        // Of those in the first cell 12 stay there for one more picture and 7 go on; and one more seems to go on by five, where another one has begun
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a, b;
        for (int i = 0; i < 20; ++i) {
            Light l;
            l.kind = 2, l.x = static_cast<float>(i) * 60, l.size = 12, a.push_back(l);
            l.x += i < 19 ? 2.0f : 7.0f, l.s = i < 12 ? 0.0f : i < 19 ? 0.125f : 0.625f, b.push_back(l);
        }
        look(pairs, a, b, with, of_swarm);
        bool all = true;
        for (std::size_t i = 0; i < 19; ++i) all = all && with[i] == static_cast<std::int32_t>(i);
        check(all && with[19] == -1, "what a good part of a cell does is right too, and what one does is not");
    }
    {
        // The core of a large pyrefly, 87 pixels wide, among the sparks of its tail, which are drawn alike: they go on by a cell and it does not. It goes 12 pixels a picture; first nobody knows that, then it is known
        for (const bool known : {false, true}) {
            swarm::Pairs pairs;
            std::vector<std::int32_t> with;
            std::vector<char> of_swarm[2];
            std::vector<Light> a, b;
            for (int i = 0; i < 24; ++i) {
                Light l;
                l.kind = 3, l.x = static_cast<float>(i) * 40, l.y = 300, l.size = 12, l.s = static_cast<float>(i % 6) / 8, a.push_back(l);
                l.x += 1, l.s += 0.125f, b.push_back(l);
            }
            Light core;
            core.kind = 3, core.x = 226, core.y = 185, core.size = 87, core.s = 0.375f, core.known = known, core.dx = known ? -11.5f : 0, core.dy = known ? 4.5f : 0;
            a.push_back(core), core.x = 215, core.y = 189, core.size = 94, b.push_back(core);
            look(pairs, a, b, with, of_swarm);
            check(with[24] == 24, known ? "a large light whose way is known is itself, whatever the small ones of its kind do" : "a large light goes further than a small one, and is still itself");
        }
        // But one that stood still is not the one 29 pixels beside it, though both are 213 wide
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a(8), b(8);
        for (int i = 0; i < 8; ++i) a[static_cast<std::size_t>(i)].kind = b[static_cast<std::size_t>(i)].kind = 3, a[static_cast<std::size_t>(i)].x = b[static_cast<std::size_t>(i)].x = static_cast<float>(i) * 300, a[static_cast<std::size_t>(i)].size = b[static_cast<std::size_t>(i)].size = 213, a[static_cast<std::size_t>(i)].known = true;
        b[3].x += 29;
        look(pairs, a, b, with, of_swarm);
        check(with[2] == 2 && with[3] == -1, "a large light whose way is known does not leap");
    }
    {
        // A patch of light under water that comes at the camera: it grows by a quarter a picture, and goes by a quarter further than the last time
        swarm::Pairs pairs;
        std::vector<std::int32_t> with;
        std::vector<char> of_swarm[2];
        std::vector<Light> a, b;
        for (int i = 0; i < 7; ++i) {
            Light l;
            l.kind = 5, l.x = static_cast<float>(i) * 900, l.y = 100, l.size = 538, l.known = true, l.dx = i ? 0.0f : 44, l.dy = i ? 0.0f : -36, a.push_back(l);
            l.x += i ? 0.0f : 58, l.y += i ? 0.0f : -48, l.size = i ? 538.0f : 667, b.push_back(l);
        }
        a.push_back(a[1]), a.back().x = 7000, a.back().y = 0, a.back().known = false, b.push_back(a.back()), b.back().x += 60, b.back().y += 45, b.back().size = 667;
        look(pairs, a, b, with, of_swarm);
        check(with[0] == 0, "one that goes fast may go by a part more than the last time");
        check(with[7] == 7, "and a very large one that is new to us may be far from where it was");
    }
    {
        // The great lights of room 222: two rectangles that turn about one middle, 42 by 79 and 68 by 40, one from a little further inside its cell; what is around them is wide for the one and tall for the other, and as they
        // turn the greater sides become alike and change places. The numbers are those of three pictures of the game
        const auto light = [](float x, float y, float s, float ax, float ay, float dx, float dy) {
            Light l;
            const float px[4] = {0, ax, dx, ax + dx}, py[4] = {0, ay, dy, ay + dy};
            const float x0 = *std::min_element(px, px + 4), x1 = *std::max_element(px, px + 4), y0 = *std::min_element(py, py + 4), y1 = *std::max_element(py, py + 4);
            l.kind = 6, l.x = x + (x0 + x1) / 2, l.y = y + (y0 + y1) / 2, l.size = std::max(x1 - x0, y1 - y0), l.s = s, l.t = 0.501f, l.across[0] = ax, l.across[1] = ay, l.down[0] = dx, l.down[1] = dy;
            return l;
        };
        std::vector<Light> pictures[2] = {{light(259.8f, 139.8f, 0.0078f, 18.8f, 37.9f, -65.9f, 44.3f), light(236.9f, 139.1f, 0.0039f, 30.3f, 61.5f, -32.9f, 22.2f)},
                                          {light(253.3f, 145.6f, 0.0078f, 16.5f, 40.6f, -70.4f, 38.3f), light(228.6f, 140.4f, 0.0039f, 28.7f, 69.6f, -34.5f, 19.6f)}};
        check(pictures[0][0].size - pictures[0][1].size < 2 && pictures[1][1].size > pictures[1][0].size, "the greater side changes from the one to the other");
        for (int what = 0; what < 5; ++what) {   // as they are; both from one place of the sheet; both of one shape, one turned by a quarter; and both the same but for the place, along the sheet and down
            std::vector<Light> a = pictures[0], b = pictures[1];
            for (std::vector<Light> *l : {&a, &b}) {
                if (what == 1) (*l)[1].s = (*l)[0].s;
                if (what == 2) (*l)[1] = (*l)[0], (*l)[1].across[0] = -(*l)[0].across[1], (*l)[1].across[1] = (*l)[0].across[0], (*l)[1].down[0] = -(*l)[0].down[1], (*l)[1].down[1] = (*l)[0].down[0];
                if (what == 3) { const float s = (*l)[1].s; (*l)[1] = (*l)[0], (*l)[1].s = s; }
                if (what == 4) (*l)[1] = (*l)[0], (*l)[1].t += 0.0039f;
                if (what > 1) (*l)[1].x -= 1.5f;   // (where they go, so that the other one is nearer)
                for (int i = 0; i < 6; ++i) { Light o = (*l)[0]; o.x += 1000 + 300 * static_cast<float>(i), l->push_back(o); }
            }
            swarm::Pairs pairs;
            std::vector<std::int32_t> with;
            std::vector<char> of_swarm[2];
            look(pairs, a, b, with, of_swarm);
            const char *const says[5] = {"two that turn about one middle are not taken for each other", "nor when only their sides tell them apart", "nor when only the way they are turned does", "nor when only their place in the sheet does", "nor when that is further down in it"};
            check(with[0] == 0 && with[1] == 1, says[what]);
        }
        // one that would have to be pulled out of shape is another one, however near; one that grows alike on all sides is not
        for (const float grows : {0.0f, 1.0f}) {
            std::vector<Light> a(8), b(8);
            for (std::size_t i = 0; i < 8; ++i) a[i].kind = b[i].kind = 6, a[i].x = b[i].x = static_cast<float>(i) * 300, a[i].size = b[i].size = 80;
            for (Light *l : {&a[3], &b[3]}) l->across[0] = 80, l->down[1] = 20;
            b[3].down[1] = 40, b[3].across[0] = grows > 0 ? 160.0f : 80.0f, b[3].size = grows > 0 ? 160.0f : 80.0f;
            swarm::Pairs pairs;
            std::vector<std::int32_t> with;
            std::vector<char> of_swarm[2];
            look(pairs, a, b, with, of_swarm);
            check((with[3] == 3) == (grows > 0), grows > 0 ? "one that grows alike on all sides is still itself" : "one that would be pulled out of shape is another one");
        }
    }
    {
        // What the common way is: 120 lights that go 9 pixels further than expected, and what may not be taken for it
        std::mt19937 random(21);
        std::uniform_real_distribution<float> place(0, 400);
        const auto shift = [&](const std::vector<Light> &a, const std::vector<Light> &b) { swarm::Pairs p; std::vector<std::int32_t> with; std::vector<char> of_swarm[2]; look(p, a, b, with, of_swarm); return p.shift(); };
        const auto some = [&](int n) { std::vector<Light> l(static_cast<std::size_t>(n)); for (Light &e : l) e.kind = 1, e.x = place(random), e.y = place(random), e.size = 10; return l; };
        const auto moved = [](std::vector<Light> l, float x) { for (Light &e : l) e.x += x; return l; };
        const auto is = [](std::pair<float, float> s, float x) { return std::fabs(s.first - x) < 0.3f && std::fabs(s.second) < 0.3f; };
        const std::vector<Light> a = some(120), b = moved(a, 9);
        check(is(shift(a, b), 9), "all of them 9 pixels further");
        for (int what = 0; what < 2; ++what) {   // (others stand 5 pixels before each of them, twice as many: of another size, or of another colour)
            std::vector<Light> more = a;
            for (int k = 0; k < 2; ++k) for (Light e : a) { e.x += 4, (what ? e.colour[1] = 90 : 0), e.size = what ? 10.0f : 30.0f, more.push_back(e); }
            check(is(shift(more, b), 9), what ? "what has another colour does not count" : "what has another size does not count");
        }
        std::vector<Light> thick = a, stays = b;
        for (int i = 0; i < 20; ++i) { Light e; e.kind = 1, e.x = 600 + static_cast<float>(i % 6) * 0.3f, e.y = 100 + static_cast<float>(i / 6) * 0.3f, e.size = 10, thick.push_back(e), stays.push_back(e); }
        check(is(shift(thick, stays), 9), "a thick heap that stays has one voice each, not twenty");
        std::vector<Light> two = some(30), after = two;
        for (Light e : some(100)) e.kind = 2, two.push_back(e), e.x += 9, after.push_back(e);
        check(is(shift(two, after), 9), "each kind is asked");
        check(is(shift(a, some(120)), 0), "all of them new: there is no common way");
        std::vector<Light> half = a;
        for (std::size_t i = 0; i < 70; ++i) half[i].x += 8;
        check(is(shift(a, half), 0), "half of them go and half stay: they are looked for where they were expected");
        check(is(shift(some(10), some(10)), 0), "a few say nothing");
        std::vector<Light> strange = some(30);
        for (std::size_t i = 0; i < 30; ++i) if (i < 5) strange[i] = a[i], strange[i].x += 9; else strange[i].kind = 7;
        check(is(shift(a, strange), 0), "nor do five among many of another kind");
        const std::vector<Light> few = some(10);
        check(is(shift(few, moved(few, 9)), 0), "a few say nothing, though they agree");
    }
    {
        const auto grid = [](std::vector<float> v) { std::vector<swarm::Pairs::Shown> shown; return swarm::Pairs::grid(v, shown); };
        std::vector<float> v(30, 0.03125f);
        for (int i = 0; i < 8; ++i) v.push_back(static_cast<float>(i) / 8);
        check(grid(v).count == 8 && std::fabs(grid(v).first) < 0.01f, "8 columns, though most are shown from a little inside the first");
        v.clear();
        for (int i = 0; i < 32; ++i) v.push_back(static_cast<float>(i) / 32);
        check(grid(v).count == 32, "32 columns");
        check(grid({0.4f, 0.4f, 0.4f}).count == 1, "one cell");
    }
    std::printf("swarm: %d failed\n", g_failed);
    return g_failed != 0;
}
