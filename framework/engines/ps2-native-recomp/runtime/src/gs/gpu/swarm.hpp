#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <vector>

// Which light is which in two pictures (gpu.cpp, mid): the pyreflies and their tails, sparks, puffs, all that is made of many small squares alike. They have no names (gs/mesh.hpp: the game makes them anew for each
// picture), the nearest one is as a rule another one (the tail of a pyrefly is a hundred squares that go as far as they are apart), and the game's list of them changes its order when some are gone. But each of
// them goes on as it went before, keeps about its size and colour, and goes on in the sheet by as many cells as the others that showed the same one. Only arithmetic: tests/swarm.cpp.
namespace ps2::gs::gpu::swarm {

struct Light {
    std::uint64_t kind = 0;             // the same for all that are drawn alike from one sheet
    float x = 0, y = 0, size = 0;       // the middle and the greater side, in pixels
    float across[2] = {}, down[2] = {}; // from its first corner to the second and to the third, in pixels: how long its sides are and how it is turned
    float s = 0, t = 0;                 // the first corner of its cell of the sheet, in parts of the sheet
    int colour[4] = {};
    float dx = 0, dy = 0;               // how far it will go from this picture to the next, as far as is known: as the last time, or as the camera moves what is there
    bool known = false;                 // whether that is its own way, as the last time
};

class Pairs {
public:
    static constexpr std::size_t kSwarm = 6;   // (of fewer only what is found is said: who is not may still be known by other signs)
    // with: for each of `now` the one of `last` that it is, -1: a new one. of_swarm: for each of the two pictures' lights whether it is one of a swarm: who of those is not in `with` is new, or gone
    void find(const std::vector<Light> &last, const std::vector<Light> &now, std::vector<std::int32_t> &with, std::vector<char> (&of_swarm)[2]) {
        with.assign(now.size(), -1), of_swarm[0].assign(last.size(), 0), of_swarm[1].assign(now.size(), 0);
        by_kind(last, a_), by_kind(now, b_);
        common(last, now);
        for (std::size_t i = 0, j = 0; i < a_.size() && j < b_.size();) {
            const std::uint64_t k = last[at(a_[i])].kind, m = now[at(b_[j])].kind;
            if (k != m) { k < m ? ++i : ++j; continue; }
            std::size_t i_end = i, j_end = j;
            while (i_end < a_.size() && last[at(a_[i_end])].kind == k) ++i_end;
            while (j_end < b_.size() && now[at(b_[j_end])].kind == k) ++j_end;
            if (kind(last, now, i, i_end, j, j_end, with) && i_end - i >= kSwarm && j_end - j >= kSwarm) {
                for (std::size_t n = i; n < i_end; ++n) of_swarm[0][at(a_[n])] = 1;
                for (std::size_t n = j; n < j_end; ++n) of_swarm[1][at(b_[n])] = 1;
            }
            i = i_end, j = j_end;
        }
    }
    // How far all of them were from where they were expected, the last time (common)
    std::pair<float, float> shift() const { return {shift_x_, shift_y_}; }

private:
    // How far all of them are from where they were expected: the camera goes faster or slower than before, and the lights go by it a picture before all else does, so nothing in the picture says it but they. Each looks
    // around for those that could be it, by size and colour alone, and the distance that most of them agree on is it. Where that is no better than none at all, it is none.
    void common(const std::vector<Light> &last, const std::vector<Light> &now) {
        constexpr int kFar = 32, kSide = kFar + 1;   // pixels each way, in squares of two
        shift_x_ = shift_y_ = 0;
        if (last.size() < 24 || now.size() < 24) return;
        square_.assign(static_cast<std::size_t>(kSide * kSide), 0), apart_.clear();
        const std::size_t every = 1 + now.size() / 160;
        float asked = 0;
        for (std::size_t j = 0, i0 = 0; j < b_.size(); j += every) {
            const Light &v = now[at(b_[j])];
            while (i0 < a_.size() && last[at(a_[i0])].kind < v.kind) ++i0;   // (both are in the order of their kinds)
            const std::size_t first = apart_.size();
            for (std::size_t i = i0; i < a_.size() && last[at(a_[i])].kind == v.kind; ++i) {
                const Light &u = last[at(a_[i])];
                const float dx = v.x - u.x - u.dx, dy = v.y - u.y - u.dy;
                if (std::fabs(dx) >= kFar || std::fabs(dy) >= kFar || std::fabs(u.size - v.size) > 1 + 0.06f * v.size) continue;
                int colour = 0;
                for (int c = 0; c < 4; ++c) colour = std::max(colour, std::abs(u.colour[c] - v.colour[c]));
                if (colour <= 24) apart_.push_back({dx, dy, 0});
            }
            if (apart_.size() == first) continue;
            asked += 1;
            for (std::size_t n = first; n < apart_.size(); ++n) {   // (who has many to choose from says less of each)
                apart_[n].says = 1 / static_cast<float>(apart_.size() - first);
                square_[square(apart_[n].x) * kSide + square(apart_[n].y)] += apart_[n].says;
            }
        }
        const auto around = [&](float x, float y, float *mx, float *my) {   // what says it is within two pixels and a half of there, and their middle
            float all = 0, sx = 0, sy = 0;
            for (const Apart &a : apart_) if (std::fabs(a.x - x) < 2.5f && std::fabs(a.y - y) < 2.5f) all += a.says, sx += a.says * a.x, sy += a.says * a.y;
            if (mx && all > 0) *mx = sx / all, *my = sy / all;
            return all;
        };
        const std::size_t best = static_cast<std::size_t>(std::max_element(square_.begin(), square_.end()) - square_.begin());
        float x = static_cast<float>(best / kSide) * 2 - kFar, y = static_cast<float>(best % kSide) * 2 - kFar;
        const float says = around(x, y, &x, &y);
        if (asked >= 12 && says > 0.2f * asked && says > 1.5f * around(0, 0, nullptr, nullptr)) shift_x_ = x, shift_y_ = y;
    }
    static std::size_t square(float d) { return static_cast<std::size_t>(std::lround((d + 32) / 2)); }
    struct Apart { float x, y, says; };
    float shift_x_ = 0, shift_y_ = 0;
    std::vector<float> square_;
    std::vector<Apart> apart_;
    static constexpr float kMost = 12;   // (more than so many pixels off, all in all, is another one)
    struct Near { float cost; std::int32_t order, i, j, step; };
    static std::size_t at(std::int32_t i) { return static_cast<std::size_t>(i); }
    static void by_kind(const std::vector<Light> &l, std::vector<std::int32_t> &to) {
        to.resize(l.size());
        for (std::size_t i = 0; i < l.size(); ++i) to[i] = static_cast<std::int32_t>(i);
        std::stable_sort(to.begin(), to.end(), [&](std::int32_t a, std::int32_t b) { return l[at(a)].kind < l[at(b)].kind; });
    }
public:
    // One way of the sheet: where its cells begin and how wide they are (0: all show the same one, or there are no cells). It is the coarsest grid that most of the places they are taken from lie on (however many are in one: those that went out rest in the last cell), and not the least distance
    // between two: some are shown from a little inside their cell (the forest of Macalania, 2026-12-31: a 32nd of the sheet, and 8 columns were taken for 11).
    struct Grid { float first = 0, wide = 0; int count = 1; };
    struct Shown { float at; int lights; };
    static Grid grid(std::vector<float> &v, std::vector<Shown> &shown) {
        std::sort(v.begin(), v.end());
        shown.clear();
        for (const float x : v) if (shown.empty() || x - shown.back().at > 0.004f) shown.push_back({x, 1}); else ++shown.back().lights;
        if (shown.size() < 2 || shown.size() > 96) return {v[0], 0, 1};
        std::size_t most[96];   // the three that are shown most: one of them is where the others are
        for (std::size_t i = 0; i < shown.size(); ++i) most[i] = i;
        const std::size_t *const end = most + std::min<std::size_t>(3, shown.size());
        std::partial_sort(most, most + (end - most), most + shown.size(), [&](std::size_t x, std::size_t y) { return shown[x].lights != shown[y].lights ? shown[x].lights > shown[y].lights : x < y; });
        for (int n = 2; n <= 64; ++n) for (const std::size_t *q = most; q != end; ++q) {
            const std::size_t m = *q;
            const float from = shown[m].at;
            int on = 0;
            for (std::size_t i = 0; i < shown.size(); ++i) if (const float c = (shown[i].at - from) * static_cast<float>(n); i != m && std::fabs(c - std::round(c)) < 0.1f) ++on;
            if (on * 3 >= static_cast<int>(shown.size() - 1) * 2) return {from - std::floor(from * static_cast<float>(n) + 0.1f) / static_cast<float>(n), 1 / static_cast<float>(n), n};
        }
        return {v[0], 0, 1};
    }

private:
    struct Sheet {
        Grid across, down;
        // By how many cells it went on (along the row, and into the next row where that ends); -1: it did not go on along the rows
        int step(const Light &a, const Light &b) const {
            const auto cell = [](float at, const Grid &g) { return g.wide > 0 ? static_cast<int>(std::lround((at - g.first) / g.wide)) : 0; };
            const int ca = cell(a.s, across), cb = cell(b.s, across), columns = across.count, k = ((cb - ca) % columns + columns) % columns;
            return (cell(a.t, down) == cell(b.t, down)) == (ca + k < columns) ? k : -1;
        }
    };
    bool kind(const std::vector<Light> &last, const std::vector<Light> &now, std::size_t i0, std::size_t i1, std::size_t j0, std::size_t j1, std::vector<std::int32_t> &with) {
        Sheet sheet;
        for (int way = 0; way < 2; ++way) {
            all_.clear();
            for (std::size_t n = i0; n < i1; ++n) all_.push_back(way ? last[at(a_[n])].s : last[at(a_[n])].t);
            for (std::size_t n = j0; n < j1; ++n) all_.push_back(way ? now[at(b_[n])].s : now[at(b_[n])].t);
            (way ? sheet.across : sheet.down) = grid(all_, shown_);
        }
        // the cells that were shown, by where exactly they were taken from
        const std::size_t columns = static_cast<std::size_t>(sheet.across.count);
        const auto place = [](const Light &l) { return static_cast<std::int32_t>(std::lround(l.t * 256)) * 4096 + static_cast<std::int32_t>(std::lround(l.s * 256)); };
        places_.clear();
        if (columns > 1) for (std::size_t n = i0; n < i1; ++n) places_.push_back(place(last[at(a_[n])]));
        std::sort(places_.begin(), places_.end()), places_.erase(std::unique(places_.begin(), places_.end()), places_.end());
        if (places_.size() > 400) places_.clear();
        const std::size_t cells = places_.size();   // (none: all of the kind together)
        const auto shows = [&](const Light &l) { return cells ? static_cast<std::size_t>(std::lower_bound(places_.begin(), places_.end(), place(l)) - places_.begin()) : 0; };
        lights_.assign(cells + 1, 0);
        for (std::size_t n = i0; n < i1; ++n) if (cells) ++lights_[shows(last[at(a_[n])])];   // (the last: of all without an answer of their own)
        // who is near to where one of before would be by now
        by_x_.clear(), near_.clear();
        for (std::size_t n = i0; n < i1; ++n) { const Light &l = last[at(a_[n])]; by_x_.emplace_back(l.x + l.dx + shift_x_, static_cast<std::int32_t>(n)); }
        std::sort(by_x_.begin(), by_x_.end());
        for (std::size_t n = j0; n < j1; ++n) {
            const Light &v = now[at(b_[n])];
            const float room = reach(v.size, false);
            for (auto it = std::lower_bound(by_x_.begin(), by_x_.end(), std::pair<float, std::int32_t>(v.x - room, -1)); it != by_x_.end() && it->first <= v.x + room; ++it) {
                const Light &u = last[at(a_[static_cast<std::size_t>(it->second)])];
                const float dx = v.x - it->first, dy = v.y - u.y - u.dy - shift_y_, far = std::sqrt(dx * dx + dy * dy), most = reach(std::min(u.size, v.size), u.known);
                if (far > most) continue;
                const int step = sheet.step(u, v);
                int colour = 0;
                for (int c = 0; c < 4; ++c) colour = std::max(colour, std::abs(u.colour[c] - v.colour[c]));
                // (how far it is from there counts less for a large one, as long as nobody knows its way; and when that is known, less for one that goes fast: it may go by a part more or less than the last time)
                const Unlike un = unlike(u, v);
                if (un.pulled) continue;
                // (two that lie on each other are told apart by their sides, by how they are turned, and by where in its cell each begins: the greater side of what is around them says nothing of that. The great lights of
                // room 222, 2027-01-01: a wide rectangle and a tall one that turn about one middle, and each was taken for the other when those sides were alike)
                const bool elsewhere = step == 0 && (std::fabs(u.s - v.s) > 0.002f || std::fabs(u.t - v.t) > 0.002f);
                const float large = std::max(u.size, v.size), pace = std::sqrt(u.dx * u.dx + u.dy * u.dy), cost = far * std::min(1.0f, u.known ? 8 / (pace + 0.01f) : 24 / large) + un.sides * std::min(1.0f, 12 / large) + 4 * un.turned + (elsewhere ? 3.0f : 0.0f) + 0.05f * static_cast<float>(colour);
                if (cost >= kMost) continue;
                const std::int32_t a = static_cast<std::int32_t>(static_cast<std::size_t>(it->second) - i0), b = static_cast<std::int32_t>(n - j0);
                near_.push_back({cost, std::abs(a - b), a_[static_cast<std::size_t>(it->second)], b_[n], step});
                if (near_.size() > 600000) return false;   // (a fog of them: the time is not worth it)
            }
        }
        // All that show the same cell go on by as many a picture, as a rule: by so many as most of them could have. Who would not has to be another one. (By cell, for in one kind there may be some that never change it,
        // and those that went out rest in the last one.) Where that is not clear, or they are few, it is the step of all of those together.
        usual_.assign(cells + 1, -1);
        const auto ask = [&](bool rest) {   // how well each step would do: for each cell; rest: for those together that have no answer of their own
            if (!rest) votes_.assign((cells + 1) * columns, 0);   // (the last ones are those of the rest)
            for (std::size_t n = 0, end = 0; n < near_.size(); n = end) {   // (all that one of now could be: the best of them for each step)
                best_.clear();
                float least = kMost;
                for (; end < near_.size() && near_[end].j == near_[n].j; ++end) least = std::min(least, near_[end].cost);
                // (it speaks only for those that are nearly as good as its best: the sparks that rest at the foot of a flame have each other, and yet they were what the flame above them seemed to go to)
                for (std::size_t m = n; m < end; ++m) if (const Near &e = near_[m]; e.step >= 0 && e.cost <= least + 2) {
                    const std::size_t c = shows(last[at(e.i)]), to = (rest ? cells : c) * columns + static_cast<std::size_t>(e.step);
                    if (rest && usual_[c] >= 0) continue;
                    const auto had = std::find_if(best_.begin(), best_.end(), [&](const auto &b) { return b.first == to; });
                    if (had == best_.end()) best_.emplace_back(to, 1 - e.cost / kMost);
                    else had->second = std::max(had->second, 1 - e.cost / kMost);
                }
                for (const auto &b : best_) votes_[b.first] += b.second;
            }
        };
        const auto clear = [&](std::size_t c) {
            const float *const v = votes_.data() + c * columns;
            const std::size_t k = static_cast<std::size_t>(std::max_element(v, v + columns) - v);
            float second = 0;
            for (std::size_t n = 0; n < columns; ++n) if (n != k) second = std::max(second, v[n]);
            return v[k] > 1.25f * second && v[k] > 0.4f * static_cast<float>(lights_[c]) ? static_cast<int>(k) : -1;
        };
        if (columns > 1) {
            ask(false);
            for (std::size_t c = 0; c < cells; ++c) if (lights_[c] >= 6) usual_[c] = clear(c);
            ask(true);
            for (std::size_t n = i0; n < i1; ++n) lights_[cells] += usual_[shows(last[at(a_[n])])] < 0;
            usual_[cells] = clear(cells);
        }
        std::sort(near_.begin(), near_.end(), [](const Near &a, const Near &b) { return std::tie(a.cost, a.order, a.i, a.j) < std::tie(b.cost, b.order, b.i, b.j); });
        taken_.resize(last.size());
        for (std::size_t n = i0; n < i1; ++n) taken_[at(a_[n])] = 0;
        // The usual step first. Then, for who is left, also what a good part of its cell does beside it: some that begin stay in the first cell for a picture, others for two. And in the end who is left in one picture
        // and who is left in the other, where the one is as good as sure to be the other by place, size and colour, whatever it shows: to go out here and to come in there would show it twice.
        for (const float share : {1.0f, 0.3f, 0.0f}) for (const Near &e : near_) {
            if (with[at(e.j)] >= 0 || taken_[at(e.i)]) continue;
            const std::size_t own = shows(last[at(e.i)]), c = usual_[own] >= 0 ? own : cells;
            if (share == 0 ? e.cost > std::min(5.0f, 0.3f * last[at(e.i)].size) : usual_[c] >= 0 && e.step != usual_[c] && (share == 1 || e.step < 0 || votes_[c * columns + static_cast<std::size_t>(e.step)] < share * votes_[c * columns + static_cast<std::size_t>(usual_[c])])) continue;
            with[at(e.j)] = e.i, taken_[at(e.i)] = 1;
        }
        return true;
    }
    // How another shape the one is than the other: by how much a side is longer, in pixels; how far it is turned (0 to 1); and whether it would have to be pulled out of shape for it, which gpu.cpp allows no light (where_were, pulled:
    // by more than 6 pixels and 0.6 of a side, but for one that grows alike on all sides). Such a pair would only be taken back there, and both would be left without.
    struct Unlike { float sides, turned; bool pulled; };
    static Unlike unlike(const Light &a, const Light &b) {
        const auto length = [](float x, float y) { return std::sqrt(x * x + y * y); };
        const float p[3] = {length(a.across[0], a.across[1]), length(a.down[0], a.down[1]), length(a.down[0] - a.across[0], a.down[1] - a.across[1])};
        const float q[3] = {length(b.across[0], b.across[1]), length(b.down[0], b.down[1]), length(b.down[0] - b.across[0], b.down[1] - b.across[1])};
        float worst = 0, least = 1e9f, most = 0;
        for (int i = 0; i < 3; ++i) worst = std::max(worst, std::fabs(p[i] - q[i]) - 6 - 0.6f * std::min(p[i], q[i])), least = std::min(least, (q[i] + 1) / (p[i] + 1)), most = std::max(most, (q[i] + 1) / (p[i] + 1));
        const float along = p[0] * q[0] > 0 ? (a.across[0] * b.across[0] + a.across[1] * b.across[1]) / (p[0] * q[0]) : 1.0f;
        return {std::max(std::fabs(p[0] - q[0]), std::fabs(p[1] - q[1])), (1 - along) / 2, worst > 0 && most >= least * 1.3f};
    }
    // How far from there it may be. Of one that is seen for the first time nobody knows how fast it goes: the sparks of a torch rise by more than they are wide, and with the narrow bound none of them was ever found
    static float reach(float size, bool known) { return std::max(std::clamp(size * 0.6f, known ? 6.0f : 11.0f, 40.0f), std::min(size * 0.15f, 120.0f)); }
    std::vector<std::int32_t> a_, b_;
    std::vector<float> all_, votes_;
    std::vector<std::pair<std::size_t, float>> best_;
    std::vector<Shown> shown_;
    std::vector<std::int32_t> places_;
    std::vector<int> lights_, usual_;
    std::vector<std::pair<float, std::int32_t>> by_x_;
    std::vector<Near> near_;
    std::vector<char> taken_;
};

}
