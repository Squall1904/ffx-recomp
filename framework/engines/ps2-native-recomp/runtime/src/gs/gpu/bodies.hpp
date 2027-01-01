#pragma once

#include "camera.hpp"

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <vector>

// Who is who in two pictures (gpu.cpp, mid). A body is what goes by matrices of its own: a person, a monster, a sword, a thing that stands about. Its parts have names (gs/mesh.hpp), but two soldiers are made
// of the same parts, and so are the two boots of one of them. So first the bodies find each other, by what they are made of and by how far they would have gone; then their parts, by the order they come in,
// which is the same in each picture. Only arithmetic: tests/bodies.cpp.
namespace ps2::gs::gpu::bodies {

using camera::Place;
// What a run of the one picture is in the other: its number there; -1: not known; less: it is there, but at once at another place or in another pose, and goes no way in between (put, and once more: the number)
constexpr std::int32_t put(std::int32_t i) { return -2 - i; }
constexpr bool is_put(std::int32_t i) { return i < -1; }
inline void turn_round(const std::vector<std::int32_t> &with, std::size_t runs, std::vector<std::int32_t> &back) {   // the same, seen from the other picture (it has so many runs)
    back.assign(runs, -1);
    for (std::size_t j = 0; j < with.size(); ++j) if (with[j] != -1) back[static_cast<std::size_t>(is_put(with[j]) ? put(with[j]) : with[j])] = is_put(with[j]) ? put(static_cast<std::int32_t>(j)) : static_cast<std::int32_t>(j);
}

// A picture as this wants it. Run: key (its name, 0: none), count (its corners), place (which of the matrices)
template <class Run> struct Scene {
    const std::vector<Run> &runs;
    const std::vector<Place> &places;
    std::int32_t camera;   // which of the matrices are the camera's (-1: none, a painted room): what goes by them is no body
    const Place *view() const { return camera >= 0 ? &places[static_cast<std::size_t>(camera)] : nullptr; }
};

class Pairs {
public:
    // with: for each run of `now` the one of `last` that it is (-1: not known). few(l, m): the runs `l` of last and `m` of now have one name, but are not as many: it says which are the same (`with`)
    template <class Run, class Few> void find(const Scene<Run> &last, const Scene<Run> &now, std::vector<std::int32_t> &with, Few few) {
        both_ = last.camera >= 0 && now.camera >= 0, from_ = both_ ? last.view() : nullptr, to_ = both_ ? now.view() : nullptr;
        list(last, 0), list(now, 1);
        const std::size_t n = bodies_[0].size();
        shared_.assign(n * bodies_[1].size(), 0);
        each_name([&](std::size_t a, std::size_t a_end, std::size_t b, std::size_t b_end) {
            if ((a_end - a) * (b_end - b) > 1 << 16) return;
            for (std::size_t j = b; j < b_end; ++j) for (std::size_t i = a; i < a_end; ++i) if (i == a || parts_[0][i].body != parts_[0][i - 1].body) ++shared_[parts_[1][j].body * n + parts_[0][i].body];
        });
        ways_.clear();
        for (std::uint32_t e = 0; e < bodies_[1].size(); ++e) for (std::uint32_t o = 0; o < n; ++o) {
            const Body &l = bodies_[0][o], &m = bodies_[1][e];
            if (!shared_[e * n + o] || !l.spot.is || !m.spot.is) continue;
            const double alike = std::min(1.0, static_cast<double>(shared_[e * n + o]) / std::max(l.runs, m.runs));
            if (alike >= 0.25) ways_.emplace_back(camera::went(l.spot, from_, m.spot, to_) + 8 * (1 - alike), o > e ? o - e : e - o, o, e);
        }
        std::sort(ways_.begin(), ways_.end());
        was_.assign(bodies_[1].size(), -1), taken_.assign(n, 0);
        for (const auto &[far, order, o, e] : ways_) if (was_[e] < 0 && !taken_[o]) was_[e] = static_cast<std::int32_t>(o), taken_[o] = 1;
        each_name([&](std::size_t a, std::size_t a_end, std::size_t b, std::size_t b_end) {
            for (std::size_t j = b, end; j < b_end; j = end) {   // (the parts of one body)
                for (end = j; end < b_end && parts_[1][end].body == parts_[1][j].body;) ++end;
                const std::int32_t o = was_[parts_[1][j].body];
                if (o < 0) continue;
                std::size_t i = a;
                while (i < a_end && parts_[0][i].body != static_cast<std::uint32_t>(o)) ++i;
                std::size_t i_end = i;
                while (i_end < a_end && parts_[0][i_end].body == static_cast<std::uint32_t>(o)) ++i_end;
                if (i == i_end) continue;
                bool same = i_end - i == end - j;
                for (std::size_t k = 0; same && k < end - j; ++k) same = last.runs[parts_[0][i + k].run].count == now.runs[parts_[1][j + k].run].count;
                if (same) { for (std::size_t k = 0; k < end - j; ++k) with[parts_[1][j + k].run] = static_cast<std::int32_t>(parts_[0][i + k].run); continue; }
                l_.clear(), m_.clear();
                for (std::size_t k = i; k < i_end; ++k) l_.push_back(static_cast<std::int32_t>(parts_[0][k].run));
                for (std::size_t k = j; k < end; ++k) m_.push_back(static_cast<std::int32_t>(parts_[1][k].run));
                few(l_, m_);
            }
        });
    }
    // Somebody whom the game puts somewhere else at once (a guard who waits out of sight until the scene needs him) does not go there: between the two pictures he is at neither place, and a refresh in between
    // would show him flying through the room. In 55 scenes and 32 walks with fights (2026-12-30) nobody and no
    // sword went further than 5 lengths in a picture; that guard went 75. What is greater than a man may be faster than one: it has to go further than its own size as well. size(place of now): how many pixels it is high or wide.
    template <class Run, class Size> void placed(const Scene<Run> &last, const Scene<Run> &now, std::vector<std::int32_t> &with, Size size) {
        for (std::size_t j = 0; j < now.runs.size(); ++j) {
            if (with[j] < 0) continue;
            const std::uint32_t o = of_[0][last.runs[static_cast<std::size_t>(with[j])].place], e = of_[1][now.runs[j].place];
            if (o == kNone || e == kNone) continue;
            const camera::Spot &l = bodies_[0][o].spot, &m = bodies_[1][e].spot;
            if (!l.is || !m.is) continue;
            if (const double far = camera::went(l, from_, m, to_); far > 24 && (!(m.pixels > 0) || far * m.pixels > size(now.runs[j].place))) with[j] = put(with[j]);
        }
    }
    // Somebody who stands still and is in quite another pose in the next picture (turned round, another movement begun): the game cuts there, and halfway between the two poses he would melt from the one into
    // the other. In those 87 runs a body bent by a length in a picture at most, and more only when it had begun to before; who is put into a pose bends by 1.5 to 5 out of nothing, a tenth of his size (a crane
    // that begins to turn does so by more lengths, and less of its size). bends: for each place of now
    // by how many pixels its corners went another way than the whole body (camera taken off). from, to: the numbers of the two pictures. A sword or a bag stays with who is nearest to it.
    template <class Run, class Size> void posed(const Scene<Run> &now, std::vector<std::int32_t> &with, const std::vector<double> &bends, std::uint64_t from, std::uint64_t to, Size size) {
        const Bent *before = nullptr;
        for (const Bent &b : bent_) if (b.to == from && b.to) before = &b;
        std::vector<std::pair<std::uint64_t, double>> own;
        cut_.assign(bodies_[1].size(), 0);
        bool any = false;
        for (std::size_t i = 0; i < now.places.size(); ++i) {
            const std::uint32_t e = of_[1][i];
            if (e == kNone || was_[e] < 0 || !(bodies_[1][e].spot.pixels > 0) || !(bends[i] >= 0)) continue;
            const double bend = bends[i] / bodies_[1][e].spot.pixels;
            own.emplace_back(bodies_[1][e].id, bend);
            double was = 0;
            if (before) for (const auto &[id, b] : before->bodies) if (id == bodies_[0][static_cast<std::size_t>(was_[e])].id) was = b;
            if (bodies_[1][e].runs >= kWhole && bend > 1.5 && bend > was * 10 && bends[i] > size(static_cast<std::uint32_t>(i)) * 0.08) cut_[e] = 1, any = true;
        }
        Bent *keep = nullptr;
        for (Bent &b : bent_) if (b.from == from && b.to == to) keep = &b;
        if (!keep) keep = &bent_[next_++ % 8];
        *keep = {from, to, std::move(own)};
        if (!any) return;
        // (some people are two bodies in the same place, 56 parts and 68: they go together. What is smaller goes with the nearest.)
        const std::vector<char> first = cut_;
        for (std::size_t e = 0; e < bodies_[1].size(); ++e) {
            if (bodies_[1][e].runs < kWhole || !bodies_[1][e].spot.is) continue;
            for (std::size_t k = 0; k < bodies_[1].size() && !cut_[e]; ++k) cut_[e] = first[k] && camera::went(bodies_[1][k].spot, nullptr, bodies_[1][e].spot, nullptr) < 2;
        }
        for (std::size_t e = 0; e < bodies_[1].size(); ++e) {
            if (bodies_[1][e].runs >= kWhole || !bodies_[1][e].spot.is) continue;
            double least = 12;
            for (std::size_t k = 0; k < bodies_[1].size(); ++k)
                if (bodies_[1][k].runs >= kWhole && bodies_[1][k].spot.is) if (const double d = camera::went(bodies_[1][k].spot, nullptr, bodies_[1][e].spot, nullptr); d < least) least = d, cut_[e] = cut_[k];
        }
        for (std::size_t j = 0; j < now.runs.size(); ++j) if (const std::uint32_t e = of_[1][now.runs[j].place]; e != kNone && cut_[e] && with[j] >= 0) with[j] = put(with[j]);
    }

private:
    static constexpr std::uint32_t kNone = ~0u, kWhole = 24;   // (a person has 40 parts and more, what he carries 16 and less)
    struct Bent { std::uint64_t from = 0, to = 0; std::vector<std::pair<std::uint64_t, double>> bodies; };   // by the matrices in `to`: how much each bent
    struct Body { std::uint64_t id = 0; camera::Spot spot; std::uint32_t runs = 0; };
    struct Part { std::uint64_t key; std::uint32_t body, run; };
    template <class Run> void list(const Scene<Run> &p, int k) {
        bodies_[k].clear(), parts_[k].clear(), of_[k].assign(p.places.size(), kNone);
        for (std::size_t i = 0; i < p.places.size(); ++i) {   // (the end of a picture that came late has the same matrices again)
            if (p.camera >= 0 && p.places[i].id == p.view()->id) continue;
            for (std::size_t e = 0; e < bodies_[k].size() && of_[k][i] == kNone; ++e) if (bodies_[k][e].id == p.places[i].id) of_[k][i] = static_cast<std::uint32_t>(e);
            if (of_[k][i] == kNone) of_[k][i] = static_cast<std::uint32_t>(bodies_[k].size()), bodies_[k].push_back({p.places[i].id, camera::spot(p.places[i]), 0});
        }
        for (std::size_t j = 0; j < p.runs.size(); ++j)
            if (const std::uint32_t e = of_[k][p.runs[j].place]; e != kNone && p.runs[j].key) ++bodies_[k][e].runs, parts_[k].push_back({p.runs[j].key, e, static_cast<std::uint32_t>(j)});
        std::sort(parts_[k].begin(), parts_[k].end(), [](const Part &a, const Part &b) { return std::tie(a.key, a.body, a.run) < std::tie(b.key, b.body, b.run); });
    }
    template <class F> void each_name(F f) const {   // the parts of one name in last and in now
        const std::vector<Part> &a = parts_[0], &b = parts_[1];
        for (std::size_t i = 0, j = 0; i < a.size() && j < b.size();) {
            if (a[i].key != b[j].key) { a[i].key < b[j].key ? ++i : ++j; continue; }
            std::size_t i_end = i, j_end = j;
            while (i_end < a.size() && a[i_end].key == a[i].key) ++i_end;
            while (j_end < b.size() && b[j_end].key == b[j].key) ++j_end;
            f(i, i_end, j, j_end), i = i_end, j = j_end;
        }
    }
    bool both_ = false;
    const Place *from_ = nullptr, *to_ = nullptr;
    std::vector<Body> bodies_[2];         // 0: last, 1: now
    std::vector<Part> parts_[2];
    std::vector<std::uint32_t> of_[2];    // for each of the picture's places its body
    std::vector<std::uint32_t> shared_;   // for each body of now and each of last: how many of its parts the other has too
    std::vector<std::tuple<double, std::uint32_t, std::uint32_t, std::uint32_t>> ways_;   // how unlikely it is, by the order, the one in last, the one in now
    std::vector<std::int32_t> was_, l_, m_;
    std::vector<char> taken_, cut_;
    Bent bent_[8];   // (kept for each pair of pictures: one whose end came late is paired once more)
    unsigned next_ = 0;
};

}
