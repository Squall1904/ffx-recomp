// Makes the launcher's campsite (stage.hpp) from what the game draws. The game's program tells every picture shape by shape (the engine's PS2_MID_KEEP: the corners as they reach the graphics chip, and the
// registers they are drawn with); this keeps what the launcher needs. Two runs of the same moment, both with the camera standing still:
//   the held shot     what stands still, the clouds' ring, the ribbon and every light, for as many pictures as `pictures` says
//   the seated people the same place looked at from a little further round and wider, so that nobody is cut off by the edge of the picture: their meshes and how they move
// Which texture is what, where the camera is and which pictures to take say the rules (assets\launcher\stage.txt). Plain C++, no Windows (tests/campsite.cpp).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "stage.hpp"

namespace stage {
inline u32 crc_of(const u8 *p, std::size_t n) {
    static const std::array<u32, 256> table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    u32 c = ~0u;
    for (std::size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

struct V3 { double x = 0, y = 0, z = 0; };
inline V3 operator-(const V3 &a, const V3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline double dot(const V3 &a, const V3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(const V3 &a, const V3 &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

struct Rules {
    double fx = 0, fy = 0, turned[9] = {}, moved[3] = {};   // the camera of the held shot: how large, its axes, its place
    double around = 0, wide = 1;                            // the second one: turned to the right by so many degrees about its own place; how large, as part of the first
    double near_z = 254.894, far_z = 1.67703e7;             // depth on the chip = far_z / distance - near_z
    double axis[2] = {}, turn = 0;                          // the clouds' ring: about where, and how far it goes in a picture
    int pictures = 801, still = 60;                         // the held shot: how many, and which of them is taken for what stands still
    struct Who { std::string name; int from = 0, to = 0, step = 2, shortest = 100; bool seen = true; };
    std::vector<Who> people;
    std::unordered_map<u32, std::string> by_name;           // a texture's number (what is in it) -> what it is
    std::unordered_map<u64, std::string> by_place;          // where it is in the graphics memory, and its palette
    struct Part { std::string name; u32 tw = 0, th = 0, x = 0, y = 0, w = 0, h = 0; std::vector<u32> crc; };
    std::vector<Part> by_part;                              // a texture that moves in itself, by the part of it that never does
    int actors[4] = {};                                     // where the people's own textures and palettes are: first and last of each
    static u64 place(u32 texture, u32 palette) { return static_cast<u64>(texture) << 32 | palette; }
};
inline bool read_rules(const std::string &text, Rules &r) {
    std::istringstream all(text);
    std::string line;
    bool camera = false;
    while (std::getline(all, line)) {
        if (const std::size_t hash = line.find('#'); hash != std::string::npos) line.resize(hash);
        std::istringstream in(line);
        std::string what;
        if (!(in >> what)) continue;
        if (what == "camera") {
            in >> r.fx >> r.fy;
            for (double &v : r.turned) in >> v;
            for (double &v : r.moved) in >> v;
            camera = !in.fail();
        } else if (what == "second") in >> r.around >> r.wide;
        else if (what == "depth") in >> r.far_z >> r.near_z;
        else if (what == "ring") in >> r.axis[0] >> r.axis[1] >> r.turn;
        else if (what == "pictures") in >> r.pictures >> r.still;
        else if (what == "actors") for (int &v : r.actors) in >> v;
        else if (what == "person") {
            Rules::Who w;
            int seen = 1;
            in >> w.name >> w.from >> w.to >> w.step >> w.shortest >> seen;
            w.seen = seen != 0, r.people.push_back(w);
        } else if (what == "texture") {
            std::string name, number;
            in >> name;
            while (in >> number) r.by_name[static_cast<u32>(std::strtoul(number.c_str(), nullptr, 16))] = name;
            in.clear();
        } else if (what == "part") {
            Rules::Part p;
            std::string number;
            in >> p.name >> p.tw >> p.th >> p.x >> p.y >> p.w >> p.h;
            if (in.fail() || !p.w || !p.h || p.x + p.w > p.tw || p.y + p.h > p.th) return false;
            while (in >> number) p.crc.push_back(static_cast<u32>(std::strtoul(number.c_str(), nullptr, 16)));
            in.clear(), r.by_part.push_back(p);
        } else if (what == "place") {
            std::string name;
            u32 texture = 0, palette = 0;
            in >> name >> texture >> palette, r.by_place[Rules::place(texture, palette)] = name;
        } else continue;   // (the lines for stage_run.inc)
        if (in.fail()) return false;
    }
    return camera && r.pictures > 1 && r.still < r.pictures;
}

// ---- a picture as the engine tells it (gpu.cpp keep_picture)
struct Point { u32 x, y, z; u8 r, g, b, a; float q, s, t; u32 u, v; u8 fog, pad[3]; };
static_assert(sizeof(Point) == 40);
struct Setup { u64 tex0, clamp, offset, scissor, alpha, test, frame, zbuf; };
struct Shape { u32 at, setup, count, texture; u64 prim, mode; };
struct Picture {
    u64 when = 0;
    std::vector<Setup> setups;   // two for each state: the chip's two contexts
    std::vector<Point> points;
    std::vector<Shape> shapes;
    static u32 attributes(const Shape &s) { return static_cast<u32>((s.mode & 1) ? s.prim : (s.prim & 7) | ((s.mode >> 1) & ~7ull)); }
    const Setup &setup(const Shape &s) const { return setups[s.setup * 2 + ((attributes(s) >> 9) & 1)]; }
};
using Source = std::function<bool(void *, std::size_t)>;   // reads so many bytes, false: there are no more
inline bool next_picture(const Source &from, Picture &p) {
    u64 head[5];
    if (!from(head, sizeof head) || head[0] != 0x4B454550 || head[2] > 400000 || head[3] > 400000 || head[4] > 2000000) return false;
    p.when = head[1];
    p.setups.resize(head[3] * 2), p.points.resize(head[4]), p.shapes.resize(head[2]);
    if (!from(p.setups.data(), p.setups.size() * sizeof(Setup)) || !from(p.points.data(), p.points.size() * sizeof(Point))) return false;
    std::vector<std::array<u64, 4>> raw(p.shapes.size());
    if (!from(raw.data(), raw.size() * 32)) return false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        Shape &s = p.shapes[i];
        s = {static_cast<u32>(raw[i][0]), static_cast<u32>(raw[i][0] >> 32), static_cast<u32>(raw[i][1]), static_cast<u32>(raw[i][1] >> 32), raw[i][2], raw[i][3]};
        if (s.setup >= head[3] || static_cast<u64>(s.at) + s.count > p.points.size()) return false;
    }
    return true;
}

struct Region { u32 from = 0, size = 0; bool repeats = false; };   // the part of a texture that a shape reads in one direction
inline Region region_of(u32 mode, u32 low, u32 high, u32 whole) {
    Region r = mode == 3 ? Region{high, low + 1, true} : mode == 2 ? Region{low, high - low + 1, false} : Region{0, whole, mode == 0};
    if (!r.size || r.from + r.size > whole) r.from = 0, r.size = whole;
    return r;
}
struct Seen {   // what a shape is covered with
    u32 texture = 0, tw = 1, th = 1, tbp = 0, cbp = 0, psm = 0;
    Region x, y;
};
inline Seen seen_of(const Shape &s, const Setup &c) {
    Seen r;
    r.texture = s.texture, r.tbp = c.tex0 & 0x3FFF, r.cbp = (c.tex0 >> 37) & 0x3FFF, r.psm = (c.tex0 >> 20) & 63;
    r.tw = 1u << std::min<u32>((c.tex0 >> 26) & 15, 10), r.th = 1u << std::min<u32>((c.tex0 >> 30) & 15, 10);
    r.x = region_of(c.clamp & 3, (c.clamp >> 4) & 1023, (c.clamp >> 14) & 1023, r.tw);
    r.y = region_of((c.clamp >> 2) & 3, (c.clamp >> 24) & 1023, (c.clamp >> 34) & 1023, r.th);
    return r;
}

class Maker {
public:
    // texture: a texture by its number, as the engine wrote it (all of it); false: it is not there
    Maker(const Rules &rules, std::function<bool(u32, Texture &)> texture) : R(rules), load(std::move(texture)), who(rules.people.size()) {
        for (std::size_t i = 0; i < R.people.size(); ++i) who[i].rule = R.people[i];
    }
    int held() const { return static_cast<int>(lights.size()); }
    int seated() const { return seated_no; }
    std::string why;      // what went wrong, for the log
    std::string told;     // and what was found

    // ---- the held shot, one picture after the other
    void add_held(const Picture &p) {
        const int n = held();
        lights.emplace_back();
        std::vector<Sprite> &to = lights.back();
        std::vector<Triangle> half[kKinds], cloth;
        std::vector<Still> still;
        for (auto &[k, t] : tracks) t.now = 0;
        for (const Shape &s : p.shapes) {
            const u32 a = Picture::attributes(s);
            if (s.count != 3 || !(a & 16)) continue;
            const Setup &c = p.setup(s);
            const Seen e = seen_of(s, c);
            const std::string &role = role_of(e);
            const u64 key = key_of(e, a);
            const u32 ordinal = role == "none" || role.rfind("light", 0) == 0 || role.rfind("ring", 0) == 0 || actor(e, c) ? 0 : watch(tracks[key], p, s, n);
            if (role.rfind("light", 0) == 0) half[role[5] - '0'].push_back(triangle(p, s, c, e));
            else if (role == "cloth") {
                cloth.push_back(triangle(p, s, c, e));
                if (n == R.still) still.push_back({&s, &c, e, a, role, key, ordinal});
                cloth_name = e.texture;
            } else if (n == R.still && role != "none" && !actor(e, c)) still.push_back({&s, &c, e, a, role, key, ordinal});
            if (role == "water" && (water.empty() || water.back() != e.texture)) follow(water, e.texture);
            if (role == "glitter" && (glitter.empty() || glitter.back() != e.texture)) follow(glitter, e.texture);
            if (role.rfind("ring", 0) == 0 && (a & 64)) ring(role[4] - '0', p, s, c, e, n);
        }
        for (const int k : kLightOrder) {
            for (std::size_t i = 0; i + 1 < half[k].size(); i += 2) to.push_back(sprite(k, half[k][i], half[k][i + 1]));
            if (!half[k].empty()) light_name[k] = half[k][0].texture;
        }
        ribbon(cloth);
        for (auto &[k, t] : tracks) t.good = t.good && t.now == t.shapes;   // (as many shapes each time: they stand still)
        if (n == R.still) still_things(p, still);
    }

    // ---- the seated people, one picture after the other
    void add_seated(const Picture &p) {
        const int n = seated_no++;
        int now = -1;
        for (Body &b : who) b.used.clear(), b.order = 0;
        for (const Shape &s : p.shapes) {
            const u32 a = Picture::attributes(s);
            if (s.count != 3 || !(a & 16)) continue;
            const Setup &c = p.setup(s);
            const Seen e = seen_of(s, c);
            if (const auto known = R.by_name.find(e.texture); known != R.by_name.end()) {
                const std::string &name = known->second;
                int is = -2;
                for (std::size_t i = 0; i < who.size(); ++i) if (name == who[i].rule.name || (name.size() > who[i].rule.name.size() && name.compare(0, who[i].rule.name.size() + 1, who[i].rule.name + ":") == 0)) is = static_cast<int>(i);
                if (is >= 0) now = is;
                else if (name == "other") now = -1;
                else continue;
            } else if (!actor(e, c)) continue;
            // (a texture not named in the rules, among the people's: eyes that blink. It is still the one before's)
            if (now < 0) continue;
            Body &b = who[static_cast<std::size_t>(now)];
            if (n >= b.rule.from && n <= b.rule.to) body_triangle(b, n - b.rule.from, p, s, c, e, a);
        }
    }

    // ---- the end: false when something the launcher needs was not there (why)
    bool finish(Stage &out) {
        if (held() < R.pictures) return no("the held shot has " + std::to_string(held()) + " pictures of " + std::to_string(R.pictures));
        if (parts.empty() || corners.size() < 1000) return no("nothing that stands still was found");
        out.corners = std::move(corners), out.index = std::move(index), out.parts = std::move(parts);
        normals(out);
        origin.resize(out.index.size(), ~0ull);
        if (!ring_done(out)) return false;
        if (water.empty() || glitter.empty()) return no("no water");
        out.water = water, out.glitter = glitter;
        flows_done(out), pulses_done(out);
        tracks.clear();
        lights_done(out);
        if (!ribbon_done(out)) return false;
        flights_done(out);
        for (Body &b : who) {
            Person person;
            if (!body_done(b, person)) return false;
            out.people.push_back(std::move(person));
            b = Body{};   // (its memory goes)
        }
        for (const u32 t : out.water) wanted.insert({t, Cut{t}});
        for (const u32 t : out.glitter) wanted.insert({t, Cut{t}});
        for (const u32 t : out.light_texture) if (t) wanted.insert({t, Cut{t}});
        wanted.insert({out.cloth_texture, Cut{out.cloth_texture}});
        for (const u32 t : out.ring_texture) wanted.insert({t, Cut{t}});
        for (const auto &[name, cut] : wanted) {
            Texture whole, t;
            if (!load(cut.from, whole) || whole.rgba.size() != static_cast<std::size_t>(whole.w) * whole.h * 4) return no("texture " + hex(cut.from) + " is missing");
            t.name = name, t.w = cut.w ? std::min(cut.w, whole.w - cut.x) : whole.w, t.h = cut.h ? std::min(cut.h, whole.h - cut.y) : whole.h;
            t.rgba.resize(static_cast<std::size_t>(t.w) * t.h * 4);
            for (u32 y = 0; y < t.h; ++y) std::memcpy(&t.rgba[static_cast<std::size_t>(y) * t.w * 4], &whole.rgba[(static_cast<std::size_t>(y + cut.y) * whole.w + cut.x) * 4], static_cast<std::size_t>(t.w) * 4);
            out.textures.push_back(std::move(t));
        }
        say(std::to_string(out.corners.size()) + " corners, " + std::to_string(out.index.size() / 3) + " triangles, " + std::to_string(out.parts.size()) + " parts, " + std::to_string(out.textures.size()) + " textures, water " +
            std::to_string(out.water.size()) + ", glitter " + std::to_string(out.glitter.size()) + ", " + std::to_string(out.light_kind.size()) + " lights in " + std::to_string(out.pictures) + " pictures, " + std::to_string(out.flights.size()) + " flights");
        return true;
    }

private:
    struct Dot { double x, y; u32 z; double s, t; u8 c[4]; };
    struct Triangle { Dot p[3]; u32 texture; };
    struct Sprite { int kind; double x[3], y[3]; u32 z; double s[2], t[2]; u8 c[4]; int next; double mx() const { return (x[1] + x[2]) / 2; } double my() const { return (y[1] + y[2]) / 2; } };
    struct Still { const Shape *s; const Setup *c; Seen e; u32 a; std::string role; u64 key; u32 ordinal; };
    // What has one texture's place and is drawn in one way, from picture to picture: its texture (it may change), and the colours of those of its corners that do not keep theirs
    struct Track { u32 shapes = 0, now = 0; bool good = true; std::vector<u32> texture, first; std::map<u32, std::vector<u32>> colour; };
    std::map<u64, Track> tracks;
    std::vector<u64> origin;   // for each number of `index`: the track's number in `keys` and the corner in it
    std::vector<u64> keys;
    static u64 key_of(const Seen &e, u32 a) { return static_cast<u64>(e.tbp) << 50 | static_cast<u64>(e.cbp) << 36 | static_cast<u64>(e.x.from) << 26 | static_cast<u64>(e.y.from) << 16 | static_cast<u64>(e.x.size & 1023) << 6 | (e.y.size >> 5 & 31) << 1 | (a >> 6 & 1); }
    u32 watch(Track &t, const Picture &p, const Shape &s, int n) {   // returns which shape of it this is
        const u32 at = t.now++;
        if (n == 0) ++t.shapes;
        if (t.texture.size() <= static_cast<std::size_t>(n)) t.texture.resize(static_cast<std::size_t>(n)), t.texture.push_back(s.texture);
        if (!t.good) return at;
        for (u32 j = 0; j < 3; ++j) {
            const Point &q = p.points[s.at + j];
            const u32 c = q.r | static_cast<u32>(q.g) << 8 | static_cast<u32>(q.b) << 16 | static_cast<u32>(q.a) << 24, i = at * 3 + j;
            if (n == 0) { t.first.push_back(c); continue; }
            if (i >= t.first.size()) return t.good = false, at;
            const auto known = t.colour.find(i);
            if (known != t.colour.end()) known->second.push_back(c);
            else if (c != t.first[i]) { std::vector<u32> &v = t.colour[i]; v.assign(static_cast<std::size_t>(n), t.first[i]), v.push_back(c); }
        }
        return at;
    }
    static u32 again_after(const std::vector<u32> &v) {   // after how many pictures a list comes again, 0: it does not
        for (std::size_t q = 2; q * 2 <= v.size(); ++q) if (std::equal(v.begin() + static_cast<std::ptrdiff_t>(q), v.end(), v.begin())) return static_cast<u32>(q);
        return 0;
    }
    // Textures that change while the shape stands still: the blade of the sword in the middle is water. (The water and the glitter have a way of their own: they are known by their names)
    void flows_done(Stage &o) {
        std::map<u64, u8> made;
        for (std::size_t n = 0; n < o.parts.size(); ++n) {
            Part &part = o.parts[n];
            if ((part.kind != kStill && part.kind != kCloth) || part.first >= origin.size() || origin[part.first] == ~0ull) continue;
            const u64 key = keys[origin[part.first] >> 32];
            const Cut cut = wanted.count(part.texture) ? wanted[part.texture] : Cut{part.texture};
            const std::vector<u32> &seen = tracks[key].texture;
            if (std::all_of(seen.begin(), seen.end(), [&](u32 t) { return t == seen[0]; })) continue;
            if (const auto known = made.find(key); known != made.end()) { part.flow = known->second; continue; }
            made[key] = 0;
            // by what is in the part of it that is used: elsewhere on its page something else may move
            std::map<u32, u32> as;
            std::vector<u32> list;
            for (const u32 t : seen) {
                if (!as.count(t)) {
                    Texture whole;
                    if (!t || !load(t, whole)) { as[t] = 0; continue; }
                    const u32 w = cut.w ? cut.w : whole.w, h = cut.h ? cut.h : whole.h;
                    u32 crc = 0;
                    std::vector<u8> all;
                    for (u32 y = cut.y; y < std::min(cut.y + h, whole.h); ++y) all.insert(all.end(), &whole.rgba[(static_cast<std::size_t>(y) * whole.w + cut.x) * 4], &whole.rgba[(static_cast<std::size_t>(y) * whole.w + cut.x) * 4] + static_cast<std::size_t>(std::min(w, whole.w - cut.x)) * 4);
                    crc = crc_of(all.data(), all.size());
                    u32 same = t;
                    for (const auto &[other, c] : content) if (c == crc) same = as[other];
                    content[t] = crc, as[t] = same;
                }
                list.push_back(as[t]);
            }
            content.clear();
            // (sent to another place now and then: only up to there)
            while (!list.empty() && !list.back()) list.pop_back();
            u32 from = 1;
            while (from < list.size() && list[from] == list[from - 1]) ++from;
            if (from >= list.size()) continue;
            const u32 whole = again_after(std::vector<u32>(list.begin() + from, list.end()));
            if (!whole) { say("a texture changes and does not come again: it stands still"); continue; }
            // its pictures one after the other, and when each came. A single one may stay a little longer or shorter than the others in the recording: they are shown evenly
            std::vector<u32> steps;
            std::vector<double> came;
            for (u32 n = from; n < from + whole; ++n) if (list[n] != list[n - 1]) steps.push_back(list[n]), came.push_back(n);
            const u32 round = static_cast<u32>(steps.size());
            Flow f;
            f.every = std::max(1u, (whole + round / 2) / round);
            if (round < 2 || f.every * round != whole) { say("a texture changes unevenly: it stands still"); continue; }
            for (u32 n = 0; n < round; ++n) came[n] -= n * f.every;
            std::sort(came.begin(), came.end()), f.from = static_cast<u32>(std::max(0.0, came[round / 2]));
            for (u32 i = 0; i < round; ++i) {
                Cut c = cut;
                c.from = steps[i];
                const u32 name = cut.w ? (c.from ^ ((c.x << 22 | c.w << 11 | c.y) * 0x9E3779B1u) ^ (c.h * 0x85EBCA77u)) | 1u : c.from;
                wanted.insert({name, c}), f.textures.push_back(name);
            }
            o.flows.push_back(f), part.flow = made[key] = static_cast<u8>(o.flows.size());
            say("a texture of " + std::to_string(round) + " pictures, " + std::to_string(f.every) + " of the game's each");
        }
    }
    std::map<u32, u32> content;
    // Corners whose colour changes: the light on the ground near the fire, the shimmer on the water and in the air. They get places of their own, the last ones
    void pulses_done(Stage &o) {
        for (std::size_t k = 0; k < keys.size(); ++k) {
            const Track &t = tracks[keys[k]];
            if (!t.good || t.colour.empty()) continue;
            std::map<std::pair<u32, const std::vector<u32> *>, u32> mine;   // the corner as it is, and its colours
            std::map<std::vector<u32>, const std::vector<u32> *> alike;
            std::vector<const std::vector<u32> *> of;
            Pulse p;
            p.from = static_cast<u32>(o.corners.size());
            for (std::size_t i = 0; i < o.index.size(); ++i) {
                if (origin[i] == ~0ull || origin[i] >> 32 != k) continue;
                const auto c = t.colour.find(static_cast<u32>(origin[i]));
                if (c == t.colour.end()) continue;
                const std::vector<u32> *const v = alike.try_emplace(c->second, &c->second).first->second;
                const auto [at, fresh] = mine.try_emplace({o.index[i], v}, static_cast<u32>(o.corners.size()));
                if (fresh) o.corners.push_back(Corner(o.corners[o.index[i]])), of.push_back(v);
                o.index[i] = at->second;
            }
            if (of.empty()) continue;
            p.count = static_cast<u32>(of.size());
            std::vector<u32> all;   // the first few together: when they come again
            const std::size_t n = of[0]->size();
            for (std::size_t i = 0; i < n; ++i) { u32 h = 0; for (std::size_t c = 0; c < std::min<std::size_t>(of.size(), 40); ++c) h = h * 31 + (*of[c * of.size() / std::min<std::size_t>(of.size(), 40)])[i]; all.push_back(h); }
            p.period = again_after(all), p.every = p.period && p.period % 4 == 0 && p.period >= 40 ? 4 : p.period % 2 ? 1 : 2;
            for (std::size_t i = 0; i < (p.period ? p.period : n); i += p.every) for (const auto *v : of) for (int e = 0; e < 4; ++e) p.colour.push_back(static_cast<u8>((*v)[i] >> (8 * e)));
            say(std::to_string(p.count) + " corners change their colour, " + (p.period ? "again after " + std::to_string(p.period) + " pictures" : std::string("and never the same way again")));
            o.pulses.push_back(std::move(p));
        }
    }
    struct Cut { u32 from = 0, x = 0, y = 0, w = 0, h = 0; };

    const Rules R;
    std::function<bool(u32, Texture &)> load;
    std::vector<std::vector<Sprite>> lights;
    std::vector<u32> water, glitter;
    std::vector<Corner> corners;
    std::vector<u32> index;
    std::vector<Part> parts;
    std::map<u32, Cut> wanted;   // the textures that are used, and which part of the game's each of them is
    u32 light_name[kKinds] = {}, cloth_name = 0;
    std::map<u32, bool> part_seen;

    bool no(const std::string &text) { why = text; return false; }
    void say(const std::string &text) { told += text + "\n"; }
    static std::string hex(u32 v) { char t[16]; std::snprintf(t, sizeof t, "%08x", v); return t; }
    const std::string &role_of(const Seen &e) {
        static const std::string none;
        if (const auto a = R.by_name.find(e.texture); a != R.by_name.end()) return a->second;
        for (const Rules::Part &p : R.by_part) {
            if (e.tw != p.tw || e.th != p.th) continue;
            const auto [is, fresh] = part_seen.try_emplace(e.texture, false);
            Texture t;
            if (fresh && load(e.texture, t) && t.w == p.tw && t.h == p.th && t.rgba.size() == static_cast<std::size_t>(t.w) * t.h * 4) {
                std::vector<u8> cut;
                for (u32 y = p.y; y < p.y + p.h; ++y) cut.insert(cut.end(), &t.rgba[(static_cast<std::size_t>(y) * t.w + p.x) * 4], &t.rgba[(static_cast<std::size_t>(y) * t.w + p.x) * 4] + static_cast<std::size_t>(p.w) * 4);
                is->second = std::find(p.crc.begin(), p.crc.end(), crc_of(cut.data(), cut.size())) != p.crc.end();
            }
            if (is->second) return p.name;
        }
        const auto b = R.by_place.find(Rules::place(e.tbp, e.cbp));
        return b == R.by_place.end() ? none : b->second;
    }
    bool actor(const Seen &e, const Setup &c) const {   // one of the people's own textures
        return e.psm == 0x13 && e.th == 256 && static_cast<int>(e.tbp) >= R.actors[0] && static_cast<int>(e.tbp) <= R.actors[1] && static_cast<int>(e.cbp) >= R.actors[2] && static_cast<int>(e.cbp) <= R.actors[3] && !(c.clamp & 15);
    }
    static void follow(std::vector<u32> &list, u32 name) { if (std::find(list.begin(), list.end(), name) == list.end()) list.push_back(name); }
    static double dot_x(const Point &q, const Setup &c) { return (static_cast<double>(q.x) - static_cast<double>(c.offset & 0xFFFF)) / 16; }
    static double dot_y(const Point &q, const Setup &c) { return (static_cast<double>(q.y) - static_cast<double>((c.offset >> 32) & 0xFFFF)) / 16; }
    static Triangle triangle(const Picture &p, const Shape &s, const Setup &c, const Seen &e) {
        Triangle t{};
        t.texture = e.texture;
        for (u32 j = 0; j < 3; ++j) {
            const Point &q = p.points[s.at + j];
            const bool flat = Picture::attributes(s) & 256;
            t.p[j] = {dot_x(q, c), dot_y(q, c), q.z, flat ? q.u / 16.0 / e.tw : static_cast<double>(q.s) / q.q, flat ? q.v / 16.0 / e.th : static_cast<double>(q.t) / q.q, {q.r, q.g, q.b, q.a}};
        }
        return t;
    }
    // the console's picture -> the camera's space (right, down, away) and back into the world
    V3 eye(double x, double y, double z, double large = 1) const {
        const double w = R.far_z / (z + R.near_z);
        return {(x - 256) * w / (R.fx * large), (y - 208) * w / (R.fy * large), w};
    }
    V3 world(const V3 &e) const {
        const double p[3] = {e.x - R.moved[0], e.y - R.moved[1], e.z - R.moved[2]}, *m = R.turned;
        return {p[0] * m[0] + p[1] * m[1] + p[2] * m[2], p[0] * m[3] + p[1] * m[4] + p[2] * m[5], p[0] * m[6] + p[1] * m[7] + p[2] * m[8]};
    }
    V3 back(const V3 &e) const {   // from the second camera to the first: about the place both have
        const double *m = R.turned, a = R.around * 3.14159265358979 / 180, c = std::cos(a), s = std::sin(a);
        const double w[3] = {e.x * m[0] + e.y * m[1] + e.z * m[2], e.x * m[3] + e.y * m[4] + e.z * m[5], e.x * m[6] + e.y * m[7] + e.z * m[8]};
        const double v[3] = {w[0] * c + w[2] * s, w[1], w[2] * c - w[0] * s};
        return {v[0] * m[0] + v[1] * m[3] + v[2] * m[6], v[0] * m[1] + v[1] * m[4] + v[2] * m[7], v[0] * m[2] + v[1] * m[5] + v[2] * m[8]};
    }

    // ---- what stands still
    struct Together {   // corners that belong together, through shapes that share them
        std::vector<int> of;
        int add() { of.push_back(static_cast<int>(of.size())); return of.back(); }
        int find(int a) { while (of[static_cast<std::size_t>(a)] != a) a = of[static_cast<std::size_t>(a)] = of[static_cast<std::size_t>(of[static_cast<std::size_t>(a)])]; return a; }
        void join(int a, int b) { of[static_cast<std::size_t>(find(b))] = find(a); }
    };
    // The pieces of cloth in a picture: each one's triangles
    static std::vector<std::vector<int>> pieces(const std::vector<Triangle> &t) {
        Together all;
        std::map<std::array<long long, 3>, int> at;
        const auto id = [&](const Dot &d) {
            const auto [i, fresh] = at.try_emplace({std::llround(d.x * 100), std::llround(d.y * 100), d.z}, 0);
            if (fresh) i->second = all.add();
            return i->second;
        };
        std::vector<int> first;
        for (const Triangle &e : t) {
            const int a = id(e.p[0]);
            all.join(a, id(e.p[1])), all.join(a, id(e.p[2])), first.push_back(a);
        }
        std::map<int, std::vector<int>> by;
        for (std::size_t i = 0; i < t.size(); ++i) by[all.find(first[i])].push_back(static_cast<int>(i));
        std::vector<std::vector<int>> r;
        for (auto &[k, l] : by) r.push_back(std::move(l));
        return r;
    }
    // The ribbon and its cord move: a piece of 6 and one of 11 triangles in the upper half of the picture. The rest of that cloth (around the hilts) stands still
    static int moving(const std::vector<Triangle> &t, const std::vector<int> &piece) {
        double top = 1e9, end = -1e9;
        for (const int i : piece) for (const Dot &d : t[static_cast<std::size_t>(i)].p) top = std::min(top, d.y), end = std::max(end, d.y);
        return end < 182 && top < 95 ? piece.size() == 6 ? 0 : piece.size() == 11 ? 1 : -1 : -1;
    }
    u32 part_of_texture(const Seen &e) {   // the texture a shape reads: all of it, or a part, which becomes one of its own
        Cut c{e.texture};
        if (e.x.size != e.tw || e.y.size != e.th) c.x = e.x.from, c.y = e.y.from, c.w = e.x.size, c.h = e.y.size;
        const u32 name = c.w ? (e.texture ^ ((c.x << 22 | c.w << 11 | c.y) * 0x9E3779B1u) ^ (c.h * 0x85EBCA77u)) | 1u : e.texture;
        wanted.insert({name, c});
        return name;
    }
    void still_things(const Picture &p, const std::vector<Still> &all) {
        std::vector<Triangle> cloth;
        std::vector<std::size_t> cloth_at;
        for (std::size_t i = 0; i < all.size(); ++i) if (all[i].role == "cloth") cloth.push_back(triangle(p, *all[i].s, *all[i].c, all[i].e)), cloth_at.push_back(i);
        std::unordered_set<std::size_t> away;
        for (const auto &piece : pieces(cloth)) if (moving(cloth, piece) >= 0) for (const int i : piece) away.insert(cloth_at[static_cast<std::size_t>(i)]);
        std::unordered_map<std::string, u32> known;
        bool ring_there = false;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Still &s = all[i];
            if (away.count(i)) continue;
            Part k{};
            k.blended = (s.a & 64) != 0;
            const u32 how = s.c->alpha & 0xFF;
            k.add = how == 0x44 ? 0 : how == 0x68 ? 2 : 1, k.strength = static_cast<u8>(std::min<u64>(s.c->alpha >> 32 & 0xFF, 255));
            k.nearer = ((s.c->test >> 17) & 3) == 3, k.no_depth = (s.c->zbuf >> 32) & 1, k.repeat_x = s.e.x.repeats, k.repeat_y = s.e.y.repeats;
            k.land = s.role == "land";
            k.kind = s.role == "water" ? kWater : s.role == "glitter" ? kGlitter : s.role == "slow_a" ? kSlowA : s.role == "slow_b" ? kSlowB : s.role == "cloth" ? kCloth : kStill;
            if (s.role.rfind("ring", 0) == 0 && k.blended) {   // (made new, so that all of it goes round: ring_done)
                bool goes = true;
                for (u32 j = 0; j < 3 && goes; ++j) goes = ring_row_of(world(eye(dot_x(p.points[s.s->at + j], *s.c), dot_y(p.points[s.s->at + j], *s.c), p.points[s.s->at + j].z))) >= 0;
                if (goes) {
                    if (!ring_there) k.kind = kRing, k.texture = s.e.texture, k.first = static_cast<u32>(index.size()), parts.push_back(k);
                    ring_there = true;
                    continue;
                }
            }
            double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
            for (u32 j = 0; j < 3; ++j) {
                const Point &q = p.points[s.s->at + j];
                x0 = std::min(x0, dot_x(q, *s.c)), x1 = std::max(x1, dot_x(q, *s.c)), y0 = std::min(y0, dot_y(q, *s.c)), y1 = std::max(y1, dot_y(q, *s.c));
            }
            if (x1 < -6 || x0 > 518 || y1 < -6 || y0 > 422) continue;
            const auto known_key = std::find(keys.begin(), keys.end(), s.key);
            const std::size_t key_number = static_cast<std::size_t>(known_key - keys.begin());
            if (known_key == keys.end()) keys.push_back(s.key);
            k.texture = part_of_texture(s.e), k.first = static_cast<u32>(index.size());
            Part *last = parts.empty() ? nullptr : &parts.back();
            if (!last || last->kind == kRing || last->texture != k.texture || std::memcmp(&last->blended, &k.blended, sizeof(Part) - offsetof(Part, blended))) parts.push_back(k), last = &parts.back();
            for (u32 j = 0; j < 3; ++j) {
                const Point &q = p.points[s.s->at + j];
                const bool flat = s.a & 256;
                const double sx = flat ? q.u / 16.0 / s.e.tw * q.q : q.s, sy = flat ? q.v / 16.0 / s.e.th * q.q : q.t;
                Corner v{};
                v.x = static_cast<float>(dot_x(q, *s.c)), v.y = static_cast<float>(dot_y(q, *s.c)), v.z = static_cast<float>(q.z), v.q = q.q;
                v.s = static_cast<float>(sx * s.e.tw / s.e.x.size - (s.e.x.repeats ? 0.0 : static_cast<double>(s.e.x.from) / s.e.x.size * q.q));
                v.t = static_cast<float>(sy * s.e.th / s.e.y.size - (s.e.y.repeats ? 0.0 : static_cast<double>(s.e.y.from) / s.e.y.size * q.q));
                v.colour[0] = q.r, v.colour[1] = q.g, v.colour[2] = q.b, v.colour[3] = q.a, v.fog = s.a & 32 ? q.fog : 255;
                const auto [at, fresh] = known.try_emplace(std::string(reinterpret_cast<const char *>(&v), sizeof v), static_cast<u32>(corners.size()));
                if (fresh) corners.push_back(v);
                if (origin.size() < index.size()) origin.resize(index.size(), ~0ull);
                index.push_back(at->second), ++last->count, origin.push_back(static_cast<u64>(key_number) << 32 | (s.ordinal * 3 + j));
            }
        }
    }
    // Which way each surface looks: from its corners, shared by all that meet in one place
    void normals(Stage &o) const {
        std::map<std::array<long long, 3>, V3> sum;
        std::vector<std::pair<V3, bool>> at;
        const auto key = [](const V3 &e) { return std::array<long long, 3>{std::llround(e.x * 12), std::llround(e.y * 12), std::llround(e.z * 12)}; };
        for (const Corner &c : o.corners) {
            const double w = 1 / static_cast<double>(c.q);
            at.push_back({{(c.x - 256.0) * w / R.fx, (c.y - 208.0) * w / R.fy, w}, w > 0 && w < 400});
        }
        for (std::size_t i = 0; i + 2 < o.index.size(); i += 3) {
            const auto &a = at[o.index[i]], &b = at[o.index[i + 1]], &c = at[o.index[i + 2]];
            if (!a.second || !b.second || !c.second) continue;
            V3 m = cross(b.first - a.first, c.first - a.first);
            if (dot(m, a.first) > 0) m = V3{} - m;   // (towards the camera: it sees it)
            for (const auto *p : {&a, &b, &c}) { V3 &s = sum[key(p->first)]; s.x += m.x, s.y += m.y, s.z += m.z; }
        }
        for (std::size_t i = 0; i < at.size(); ++i) {
            const auto s = at[i].second ? sum.find(key(at[i].first)) : sum.end();
            if (s == sum.end()) continue;
            if (const double l = std::sqrt(dot(s->second, s->second)); l > 0) o.corners[i].normal[0] = static_cast<i8>(std::lround(s->second.x / l * 127)), o.corners[i].normal[1] = static_cast<i8>(std::lround(s->second.y / l * 127)), o.corners[i].normal[2] = static_cast<i8>(std::lround(s->second.z / l * 127));
        }
    }

    // ---- the clouds that go round: a ring of nine panels about the middle of the sky, three textures taking turns; each two columns of four fields. A corner is known by its place in the texture
    static constexpr double kRingRows[5][3] = {{0, 2296, 0}, {.25, 2694, 0}, {.625, 2958, 0}, {.961, 3020.5, 0}, {1, 3027, 0}};
    bool ring_known[3][15] = {};
    u8 ring_colours[3][15][4] = {};
    double ring_rows[5][3] = {}, ring_begins[3] = {-1, -1, -1};
    u32 ring_names[3] = {};
    double distance(const V3 &w) const { return std::hypot(w.x - R.axis[0], w.z - R.axis[1]); }
    int ring_row_of(const V3 &w) const {
        for (int r = 0; r < 5; ++r) if (std::fabs(distance(w) - kRingRows[r][1]) < 4) return r;
        return -1;
    }
    void ring(int panel, const Picture &p, const Shape &s, const Setup &c, const Seen &e, int n) {
        if (panel < 0 || panel > 2) return;
        const Triangle t = triangle(p, s, c, e);
        int row[3], column[3];
        V3 w[3];
        for (int j = 0; j < 3; ++j) {
            w[j] = world(eye(t.p[j].x, t.p[j].y, t.p[j].z)), row[j] = -1;
            for (int r = 0; r < 5; ++r) if (std::fabs(t.p[j].t - kRingRows[r][0]) < .01) row[j] = r;
            column[j] = static_cast<int>(std::lround(t.p[j].s * 2));
            if (row[j] < 0 || column[j] < 0 || column[j] > 2 || std::fabs(t.p[j].s * 2 - column[j]) > .02 || ring_row_of(w[j]) < 0) return;
        }
        ring_names[panel] = e.texture;
        for (int j = 0; j < 3; ++j) {
            const int k = row[j] * 3 + column[j];
            std::memcpy(ring_colours[panel][k], t.p[j].c, 4), ring_known[panel][k] = true;
            ring_rows[row[j]][0] = kRingRows[row[j]][0], ring_rows[row[j]][1] = distance(w[j]), ring_rows[row[j]][2] = w[j].y;
            if (column[j] == 0) ring_begins[panel] = around_axis(w[j]) - R.turn * n;   // (where it was in the first picture)
        }
    }
    double around_axis(const V3 &w) const { const double a = std::atan2(w.x - R.axis[0], w.z - R.axis[1]); return a < 0 ? a + 6.283185307179586 : a; }
    bool ring_done(Stage &o) {
        constexpr double kNinth = 6.283185307179586 / 9;
        for (int k = 0; k < 3; ++k) {
            if (!ring_names[k] || ring_begins[k] < -1e-9) return no("no panel " + std::to_string(k) + " of the clouds");
            int have = 0;
            for (const bool b : ring_known[k]) have += b;
            if (have < 15) return no("panel " + std::to_string(k) + " of the clouds has " + std::to_string(have) + " corners of 15");
        }
        // each is brought to exactly a ninth of the circle and shares its edge with the next: where they lay over one another, even by a dot, the cloud was there twice, a dark line on the bright sky
        const double from = ring_begins[0];
        int place[3];
        for (int k = 0; k < 3; ++k) place[k] = ((static_cast<int>(std::lround((ring_begins[k] - from) / kNinth)) % 3) + 3) % 3;
        if (place[1] == place[0] || place[2] == place[0] || place[1] == place[2]) return no("two panels of the clouds are in the same place");
        for (int k = 0; k < 3; ++k) o.ring_texture[place[k]] = ring_names[k], std::memcpy(o.ring_colour[place[k]], ring_colours[k], sizeof ring_colours[k]);
        for (int r = 0; r < 5; ++r) for (int c = 0; c < 3; ++c) o.ring_row[r][c] = static_cast<float>(ring_rows[r][c == 0 ? 1 : c == 1 ? 2 : 0]);   // (distance, height, place in the texture)
        o.ring_from = static_cast<float>(from);
        return true;
    }

    // ---- the lights. The game sends each picture's anew: to have them move from one picture to the next, each needs the one it goes on as
    static Sprite sprite(int kind, const Triangle &a, const Triangle &b) {
        Sprite s{};
        s.kind = kind, s.z = a.p[0].z, s.next = -1;
        for (int j = 0; j < 3; ++j) s.x[j] = a.p[j].x, s.y[j] = a.p[j].y;
        s.s[0] = a.p[0].s, s.s[1] = a.p[1].s, s.t[0] = a.p[0].t, s.t[1] = a.p[2].t;
        std::memcpy(s.c, a.p[0].c, 4);
        (void)b;   // (its fourth corner: they are all parallelograms)
        return s;
    }
    static double apart(const Sprite &a, const Sprite &b) { return std::hypot(a.mx() - b.mx(), a.my() - b.my()); }
    static int colours_apart(const Sprite &a, const Sprite &b, int n = 4) { int d = 0; for (int k = 0; k < n; ++k) d += std::abs(a.c[k] - b.c[k]); return d; }
    static double side(const Sprite &a) { return std::sqrt(std::fabs((a.x[1] - a.x[0]) * (a.y[2] - a.y[0]) - (a.y[1] - a.y[0]) * (a.x[2] - a.x[0]))); }
    void link_by_order() {   // the game keeps its lights in a list: the follower is at the same place in the next one, or not far
        static const double reach[kKinds] = {60, 60, 14, 12, 14, 9};
        const auto cell = [](const Sprite &s) { return static_cast<int>(s.s[0] * 8 + .5) + 8 * static_cast<int>(s.t[0] * 4 + .5); };
        for (std::size_t i = 0; i + 1 < lights.size(); ++i) {
            std::vector<Sprite> &A = lights[i], &B = lights[i + 1];
            std::vector<int> of[kKinds];
            for (std::size_t j = 0; j < B.size(); ++j) of[B[j].kind].push_back(static_cast<int>(j));
            std::vector<bool> used(B.size());
            int at[kKinds] = {};
            for (Sprite &q : A) {
                const int k = q.kind, r = at[k]++;
                int best = -1;
                double least = 1e9;
                for (int step = 0; step <= 28; ++step) {   // 0, -1, 1, -2, 2...
                    const int d = step & 1 ? -(step + 1) / 2 : step / 2, s = r + d;
                    if (s < 0 || s >= static_cast<int>(of[k].size()) || used[static_cast<std::size_t>(of[k][static_cast<std::size_t>(s)])]) continue;
                    const int t = of[k][static_cast<std::size_t>(s)];
                    const Sprite &b = B[static_cast<std::size_t>(t)];
                    if (k == 5 && cell(b) != (cell(q) + 1) % 32) continue;   // (a wisp goes through its 32 pictures)
                    const double e = apart(q, b), cost = e + colours_apart(q, b, 3) / 12.0 + std::abs(d) * .05;
                    if (e < reach[k] && cost < least) least = cost, best = t;
                }
                if (best >= 0 && least < reach[k] * 2) used[static_cast<std::size_t>(best)] = true, q.next = best;
            }
        }
    }
    // Now and then the game tidies that list (the lights that have gone out leave it), and all places in it shift: there the follower is the one that looks alike and is where the light was heading. The
    // pairs are taken from the best to the worst, each light once
    std::map<int, int> link_by_looks(std::size_t i, int kind, const std::vector<int> &before) const {
        const std::vector<Sprite> &A = lights[i], &B = lights[i + 1];
        struct Pair { double cost; int a, b; };
        std::vector<Pair> pairs;
        for (std::size_t a = 0; a < A.size(); ++a) {
            if (A[a].kind != kind || !A[a].c[3]) continue;
            double x = A[a].mx(), y = A[a].my();
            if (const int p = before[a]; p >= 0) if (const Sprite &was = lights[i - 1][static_cast<std::size_t>(p)]; apart(was, A[a]) < 6) x += x - was.mx(), y += y - was.my();
            for (std::size_t b = 0; b < B.size(); ++b) {
                if (B[b].kind != kind || !B[b].c[3]) continue;
                const double d = std::hypot(x - B[b].mx(), y - B[b].my());
                if (d > 7 || apart(A[a], B[b]) > 12) continue;
                const double za = side(A[a]), zb = side(B[b]), s = std::fabs(za - zb) / std::max(1.0, std::min(za, zb));
                double h = colours_apart(A[a], B[b]);
                if (s > .6 || h > 150) continue;
                if (kind == 3) {   // two crossed shapes in one place: which one it is shows in how it lies
                    double l = 0;
                    for (int j = 1; j < 3; ++j) l += std::pow(A[a].x[j] - A[a].x[0] - B[b].x[j] + B[b].x[0], 2) + std::pow(A[a].y[j] - A[a].y[0] - B[b].y[j] + B[b].y[0], 2);
                    h += 40 * std::sqrt(l) / std::max(1.0, za);
                }
                const bool other = std::fabs(A[a].s[0] - B[b].s[0]) > .002 || std::fabs(A[a].t[0] - B[b].t[0]) > .002;
                pairs.push_back({d + 6 * s + h / 25 + (other ? .5 : 0), static_cast<int>(a), static_cast<int>(b)});
            }
        }
        std::sort(pairs.begin(), pairs.end(), [](const Pair &p, const Pair &q) { return p.cost != q.cost ? p.cost < q.cost : p.a != q.a ? p.a < q.a : p.b < q.b; });
        std::map<int, int> r;
        std::unordered_set<int> used;
        for (const Pair &p : pairs) if (!r.count(p.a) && used.insert(p.b).second) r[p.a] = p.b;
        return r;
    }
    void relink() {
        std::vector<std::vector<int>> before(lights.size());   // whom each comes from, by the first links
        for (std::size_t i = 0; i < lights.size(); ++i) before[i].assign(lights[i].size(), -1);
        for (std::size_t i = 0; i + 1 < lights.size(); ++i) for (std::size_t a = 0; a < lights[i].size(); ++a) if (lights[i][a].next >= 0) before[i + 1][static_cast<std::size_t>(lights[i][a].next)] = static_cast<int>(a);
        int again = 0, cut = 0;
        for (const int k : {2, 3, 5})
            for (std::size_t i = 1; i + 1 < lights.size(); ++i) {
                int lit = 0, all = 0;
                for (const Sprite &s : lights[i]) if (s.kind == k && s.c[3]) ++all, lit += s.next < 0 && s.c[3] > 6;
                if (k != 3 && !(lit > 4 && lit > .06 * all)) continue;
                const std::map<int, int> r = link_by_looks(i, k, before[i]);
                int left = 0;
                for (std::size_t a = 0; a < lights[i].size(); ++a) left += lights[i][a].kind == k && lights[i][a].c[3] > 6 && !r.count(static_cast<int>(a));
                if (k != 3 && left >= lit) continue;
                for (Sprite &s : lights[i]) if (s.kind == k && s.c[3]) s.next = -1;
                for (const auto &[a, b] : r) lights[i][static_cast<std::size_t>(a)].next = b;
                again += k != 3;
            }
        for (std::size_t i = 0; i + 1 < lights.size(); ++i)   // one that went out and one that has just come up elsewhere are not the same light
            for (Sprite &s : lights[i]) {
                if (s.next < 0 || s.kind == 5) continue;
                const Sprite &b = lights[i + 1][static_cast<std::size_t>(s.next)];
                if (!s.c[3] && !b.c[3]) continue;
                if ((apart(s, b) > 6 && s.kind != 3) || colours_apart(s, b) > 90) s.next = -1, ++cut;
            }
        say("lights linked by their looks in " + std::to_string(again) + " pictures, " + std::to_string(cut) + " links taken away");
    }
    void lights_done(Stage &o) {
        link_by_order(), relink();
        o.pictures = static_cast<u32>(lights.size());
        const auto fine = [](double v) { return static_cast<i16>(std::clamp(std::nearbyint(v * 16), -32768.0, 32767.0)); };
        const auto part = [](double v) { return static_cast<u8>(std::clamp(std::nearbyint(v * 240), 0.0, 255.0)); };
        o.light_at.push_back(0);
        for (const auto &l : lights) {
            for (const Sprite &s : l) {
                o.light_xy.insert(o.light_xy.end(), {fine(s.x[0]), fine(s.y[0]), fine(s.x[1] - s.x[0]), fine(s.y[1] - s.y[0]), fine(s.x[2] - s.x[0]), fine(s.y[2] - s.y[0])});
                o.light_z.push_back(s.z), o.light_colour.insert(o.light_colour.end(), s.c, s.c + 4);
                o.light_st.insert(o.light_st.end(), {part(s.s[0]), part(s.s[1]), part(s.t[0]), part(s.t[1])});
                o.light_next.push_back(static_cast<i16>(s.next)), o.light_kind.push_back(static_cast<u8>(s.kind));
            }
            o.light_at.push_back(static_cast<u32>(o.light_kind.size()));
        }
        std::memcpy(o.light_texture, light_name, sizeof light_name);
        o.light_texture[2] = 0;   // (the sun's glow is drawn, scene.inc)
    }

    // ---- the ribbon and its cord: their corners in every picture
    struct Piece { std::vector<std::array<long long, 2>> keys; std::vector<std::array<int, 3>> triangles; std::vector<std::array<u8, 4>> colour; };
    Piece piece_of[2];
    std::vector<std::vector<Dot>> ribbon_at;
    int ribbon_odd = 0;
    void ribbon(const std::vector<Triangle> &t) {
        std::vector<Dot> row[2];
        for (const auto &piece : pieces(t)) {
            const int k = moving(t, piece);
            if (k < 0) continue;
            std::map<std::array<long long, 2>, Dot> by;
            const auto key = [](const Dot &d) { return std::array<long long, 2>{std::llround(d.s * 2560), std::llround(d.t * 640)}; };   // (a tenth of a dot in the texture)
            for (const int i : piece) for (const Dot &d : t[static_cast<std::size_t>(i)].p) by.try_emplace(key(d), d);
            std::vector<std::array<long long, 2>> keys;
            for (const auto &[a, d] : by) keys.push_back(a);
            Piece &P = piece_of[k];
            if (P.keys.empty()) {
                P.keys = keys;
                for (const auto &[a, d] : by) P.colour.push_back({d.c[0], d.c[1], d.c[2], d.c[3]});
                for (const int i : piece) {
                    std::array<int, 3> n{};
                    for (std::size_t j = 0; j < 3; ++j) n[j] = static_cast<int>(std::lower_bound(keys.begin(), keys.end(), key(t[static_cast<std::size_t>(i)].p[j])) - keys.begin());
                    P.triangles.push_back(n);
                }
            }
            if (keys == P.keys) {
                row[k].clear();
                for (const auto &e : by) row[k].push_back(e.second);
            }
        }
        std::vector<Dot> all;
        if (row[0].size() && row[1].size()) all = row[0], all.insert(all.end(), row[1].begin(), row[1].end());
        else if (++ribbon_odd; !ribbon_at.empty()) all = ribbon_at.back();
        ribbon_at.push_back(std::move(all));
    }
    bool ribbon_done(Stage &o) {
        std::size_t n = piece_of[0].keys.size() + piece_of[1].keys.size();
        if (piece_of[0].keys.size() != 8 || piece_of[1].keys.empty() || ribbon_odd > held() / 20) return no("the ribbon was not found (" + std::to_string(ribbon_odd) + " pictures without)");
        for (std::size_t i = ribbon_at.size(); i-- > 0;) if (ribbon_at[i].size() != n && i + 1 < ribbon_at.size()) ribbon_at[i] = ribbon_at[i + 1];   // (the first ones)
        for (const auto &row : ribbon_at) {
            if (row.size() != n) return no("the ribbon changes");
            for (const Dot &d : row) o.ribbon.insert(o.ribbon.end(), {static_cast<float>(d.x), static_cast<float>(d.y), static_cast<float>(d.z)});
        }
        for (int k = 0; k < 2; ++k) {
            for (const auto &a : piece_of[k].keys) o.cloth[k].st.insert(o.cloth[k].st.end(), {static_cast<float>(static_cast<double>(a[0]) / 2560), static_cast<float>(static_cast<double>(a[1]) / 640)});
            for (const auto &c : piece_of[k].colour) o.cloth[k].colour.insert(o.cloth[k].colour.end(), c.begin(), c.end());
            for (const auto &t : piece_of[k].triangles) for (const int i : t) o.cloth[k].triangles.push_back(static_cast<u8>(i));
        }
        o.cloth_texture = cloth_name;
        return true;
    }

    // ---- the pyreflies as sources of sound: the large lights, by their links, and the trails that have none, by where new wisps come up
    struct Step { int picture; double x, y, w; };
    void flights_done(Stage &o) const {
        const auto place = [&](const Sprite &s) { const V3 e = eye(s.mx(), s.my(), s.z); return e; };
        std::vector<std::vector<bool>> comes(lights.size());
        for (std::size_t i = 0; i < lights.size(); ++i) comes[i].assign(lights[i].size(), false);
        for (std::size_t i = 0; i + 1 < lights.size(); ++i) for (const Sprite &s : lights[i]) if (s.next >= 0) comes[i + 1][static_cast<std::size_t>(s.next)] = true;
        // the trails
        struct Track { double vx = 0, vy = 0; std::vector<Step> p; };
        std::vector<Track> tracks;
        for (std::size_t i = 1; i < lights.size(); ++i) {
            struct Group { double x, y, w; int n; };
            std::vector<Group> groups;
            for (std::size_t j = 0; j < lights[i].size(); ++j) {
                if (lights[i][j].kind != 5 || comes[i][j]) continue;
                const V3 e = place(lights[i][j]);
                bool in = false;
                for (Group &g : groups) {
                    if (std::sqrt(std::pow(g.x - e.x, 2) + std::pow(g.y - e.y, 2) + std::pow((g.w - e.z) * .5, 2)) >= e.z * .02) continue;
                    ++g.n, g.x += (e.x - g.x) / g.n, g.y += (e.y - g.y) / g.n, g.w += (e.z - g.w) / g.n, in = true;
                    break;
                }
                if (!in) groups.push_back({e.x, e.y, e.z, 1});
            }
            for (const Group &g : groups) {
                Track *best = nullptr;
                double least = 1e9;
                for (Track &t : tracks) {
                    const Step &l = t.p.back();
                    const int since = static_cast<int>(i) - l.picture;
                    if (since > 12 || since < 1) continue;
                    const double d = std::sqrt(std::pow(l.x + t.vx * since - g.x, 2) + std::pow(l.y + t.vy * since - g.y, 2) + std::pow((l.w - g.w) * .5, 2)) / g.w;
                    if (d < .03 + .004 * since && d < least) least = d, best = &t;
                }
                if (!best) { tracks.push_back({0, 0, {{static_cast<int>(i), g.x, g.y, g.w}}}); continue; }
                const Step l = best->p.back();
                const int since = static_cast<int>(i) - l.picture;
                best->vx = .7 * best->vx + .3 * (g.x - l.x) / since, best->vy = .7 * best->vy + .3 * (g.y - l.y) / since;
                best->p.push_back({static_cast<int>(i), g.x, g.y, g.w});
            }
        }
        // the large lights: two shapes each, one is kept
        std::vector<std::vector<Step>> chains, own;
        std::vector<std::vector<bool>> seen(lights.size());
        for (std::size_t i = 0; i < lights.size(); ++i) seen[i].assign(lights[i].size(), false);
        for (std::size_t i = 0; i < lights.size(); ++i)
            for (std::size_t j = 0; j < lights[i].size(); ++j) {
                if (lights[i][j].kind != 1 || seen[i][j]) continue;
                std::vector<Step> l;
                for (std::size_t p = i, k = j;;) {
                    seen[p][k] = true;
                    const V3 e = place(lights[p][k]);
                    l.push_back({static_cast<int>(p), e.x, e.y, e.z});
                    if (p + 1 >= lights.size() || lights[p][k].next < 0) break;
                    k = static_cast<std::size_t>(lights[p][k].next), ++p;
                }
                chains.push_back(std::move(l));
            }
        std::stable_sort(chains.begin(), chains.end(), [](const auto &a, const auto &b) { return a.size() > b.size(); });
        const auto like = [](const std::vector<Step> &a, const std::vector<Step> &b, double down, double away, double part, double most) {   // whether b goes along with a
            std::unordered_map<int, const Step *> at;
            for (const Step &s : a) at[s.picture] = &s;
            int n = 0;
            double sum = 0;
            for (const Step &s : b) if (const auto f = at.find(s.picture); f != at.end()) ++n, sum += std::sqrt(std::pow(f->second->x - s.x, 2) + std::pow((f->second->y - s.y) * down, 2) + std::pow((f->second->w - s.w) * away, 2));
            return n > static_cast<double>(b.size()) * part && sum / n < most;
        };
        for (const auto &l : chains) if (l.size() >= 8 && std::none_of(own.begin(), own.end(), [&](const auto &u) { return like(u, l, .5, 1, .5, 8); })) own.push_back(l);
        const std::size_t large = own.size();
        std::vector<const Track *> longer;
        for (const Track &t : tracks) if (t.p.back().picture - t.p.front().picture > 25) longer.push_back(&t);
        std::stable_sort(longer.begin(), longer.end(), [](const Track *a, const Track *b) { return a->p.front().picture < b->p.front().picture; });
        for (const Track *t : longer) if (std::none_of(own.begin(), own.begin() + static_cast<std::ptrdiff_t>(large), [&](const auto &u) { return like(u, t->p, 1, .5, .4, 10); })) own.push_back(t->p);
        for (const auto &l : own) {
            Flight f;
            f.from = static_cast<u32>(l.front().picture), f.to = static_cast<u32>(l.back().picture);
            std::size_t i = 0;
            for (int p = l.front().picture;; p += 4) {
                p = std::min(p, l.back().picture);
                while (i + 2 < l.size() && l[i + 1].picture <= p) ++i;
                const Step &a = l[i], &b = l[std::min(i + 1, l.size() - 1)];
                const double k = b.picture > a.picture ? std::clamp(static_cast<double>(p - a.picture) / (b.picture - a.picture), 0.0, 1.0) : 0;
                f.path.insert(f.path.end(), {static_cast<float>(a.x + (b.x - a.x) * k), static_cast<float>(a.y + (b.y - a.y) * k), static_cast<float>(a.w + (b.w - a.w) * k)});
                if (p >= l.back().picture) break;
            }
            if (f.path.size() >= 6) o.flights.push_back(std::move(f));
        }
        std::stable_sort(o.flights.begin(), o.flights.end(), [](const Flight &a, const Flight &b) { return a.from < b.from; });
    }

    // ---- the people: which triangle of one picture is which in the next, then which corners are one, then the best round
    struct Spot { i16 x, y; int z; };   // z -1: it was not drawn
    struct Face {
        u32 group = 0, kind = 0;        // kind: of `kinds`
        Point first[3]{};
        int seen = 0, at = 0, order = 0, coloured = 0;
        double colour[12] = {};
        Spot last[3]{};
    };
    struct FaceKind { u32 group; u64 how[3]; u32 tw, th, a; bool operator==(const FaceKind &o) const { return group == o.group && how[0] == o.how[0] && how[1] == o.how[1] && how[2] == o.how[2] && a == o.a; } };
    struct Body {
        Rules::Who rule;
        std::vector<FaceKind> kinds;
        std::vector<Face> faces;
        std::vector<std::vector<Spot>> spots;   // three for each picture
        std::unordered_map<std::string, std::vector<int>> by;
        std::unordered_set<int> used;
        std::map<u32, std::map<u32, int>> textures;   // of a group: which textures it had, and how often
        int order = 0;
    };
    std::vector<Body> who;
    int seated_no = 0;
    void body_triangle(Body &b, int n, const Picture &p, const Shape &s, const Setup &c, const Seen &e, u32 a) {
        const u32 group = e.tw * 100000 + e.cbp;   // (a face that blinks has another texture for some pictures: it is the one in the same place)
        const FaceKind kind{group, {c.alpha & 0xFF000000FFull, c.test, c.zbuf & 0x100000000ull}, e.tw, e.th, a & 0x3FF};
        std::size_t k = 0;
        while (k < b.kinds.size() && !(b.kinds[k] == kind)) ++k;
        if (k == b.kinds.size()) b.kinds.push_back(kind);
        const Point *q = &p.points[s.at];
        Spot at[3];
        long long key[7] = {static_cast<long long>(k)};
        for (int j = 0; j < 3; ++j) {
            at[j] = {static_cast<i16>(std::clamp(static_cast<int>(q[j].x) - static_cast<int>(c.offset & 0xFFFF), -32768, 32767)), static_cast<i16>(std::clamp(static_cast<int>(q[j].y) - static_cast<int>((c.offset >> 32) & 0xFFFF), -32768, 32767)), static_cast<int>(q[j].z)};
            if (a & 256) key[1 + j * 2] = (q[j].u + 2) / 4, key[2 + j * 2] = (q[j].v + 2) / 4;   // (a quarter of a dot)
            else key[1 + j * 2] = std::llround(static_cast<double>(q[j].s) / q[j].q * 1024), key[2 + j * 2] = std::llround(static_cast<double>(q[j].t) / q[j].q * 1024);
        }
        ++b.textures[group][e.texture];
        std::vector<int> &list = b.by[std::string(reinterpret_cast<const char *>(key), sizeof key)];
        int best = -1, least = 1 << 30;
        for (const int i : list) {
            if (b.used.count(i)) continue;
            const Face &f = b.faces[static_cast<std::size_t>(i)];
            int gap = 0;
            for (int j = 0; j < 3; ++j) gap = std::max({gap, std::abs(at[j].x - f.last[j].x), std::abs(at[j].y - f.last[j].y)});
            if (gap < least && gap < std::min(320, 40 + 8 * (n - f.at))) least = gap, best = i;   // (a corner moves little from picture to picture; one that was away may have moved more)
        }
        if (best < 0) {
            best = static_cast<int>(b.faces.size());
            Face f;
            f.group = group, f.kind = static_cast<u32>(k), f.order = b.order, std::memcpy(f.first, q, sizeof f.first);
            b.faces.push_back(f), b.spots.emplace_back(static_cast<std::size_t>(b.rule.to - b.rule.from + 1) * 3, Spot{0, 0, -1}), list.push_back(best);
        }
        ++b.order, b.used.insert(best);
        Face &f = b.faces[static_cast<std::size_t>(best)];
        std::memcpy(f.last, at, sizeof at), f.at = n, ++f.seen;
        std::copy(at, at + 3, b.spots[static_cast<std::size_t>(best)].begin() + n * 3);
        if (n % 40 == 0) {
            ++f.coloured;
            for (int j = 0; j < 3; ++j) f.colour[j * 4] += q[j].r, f.colour[j * 4 + 1] += q[j].g, f.colour[j * 4 + 2] += q[j].b, f.colour[j * 4 + 3] += q[j].a;
        }
    }
    bool body_done(Body &b, Person &o) {
        const int NP = b.rule.to - b.rule.from + 1, ST = b.rule.step, least = b.rule.shortest;
        if (seated_no <= b.rule.to) return no(b.rule.name + ": " + std::to_string(seated_no) + " pictures of " + std::to_string(b.rule.to + 1));
        std::vector<int> keep;
        for (std::size_t i = 0; i < b.faces.size(); ++i) if (b.faces[i].seen >= std::max(6.0, NP * .03)) keep.push_back(static_cast<int>(i));
        std::stable_sort(keep.begin(), keep.end(), [&](int x, int y) { return b.faces[static_cast<std::size_t>(x)].order < b.faces[static_cast<std::size_t>(y)].order; });
        if (keep.size() < 200) return no(b.rule.name + " was not found (" + std::to_string(keep.size()) + " triangles)");
        const auto spot = [&](int corner, int n) -> const Spot & { return b.spots[static_cast<std::size_t>(keep[static_cast<std::size_t>(corner / 3)])][static_cast<std::size_t>(n * 3 + corner % 3)]; };
        // corners that are always in the same place are one
        Together one;
        const int C = static_cast<int>(keep.size()) * 3;
        for (int i = 0; i < C; ++i) one.add();
        std::unordered_set<u64> same;
        std::vector<u64> pairs;
        for (int n = 0; n < NP; n += std::max(1, NP / 25)) {
            std::unordered_map<u64, int> at;
            for (int i = 0; i < C; ++i) {
                const Spot &s = spot(i, n);
                if (s.z < 0) continue;
                const u64 key = static_cast<u64>(static_cast<u16>(s.x)) << 48 | static_cast<u64>(static_cast<u16>(s.y)) << 32 | static_cast<u32>(s.z);
                if (const auto [f, fresh] = at.try_emplace(key, i); !fresh)
                    if (const u64 pair = static_cast<u64>(f->second) << 32 | static_cast<u32>(i); same.insert(pair).second) pairs.push_back(pair);
            }
        }
        for (const u64 pair : pairs) {
            const int x = static_cast<int>(pair >> 32), y = static_cast<int>(pair & 0xFFFFFFFFu);
            int bad = 0, both = 0;
            for (int n = 0; n < NP; n += std::max(1, NP / 40)) {
                const Spot &s = spot(x, n), &t = spot(y, n);
                if (s.z < 0 || t.z < 0) continue;
                ++both, bad += std::abs(s.x - t.x) > 1 || std::abs(s.y - t.y) > 1;
            }
            if (both && bad <= both * .05) one.join(x, y);
        }
        std::vector<int> number(static_cast<std::size_t>(C), -1);
        std::vector<std::vector<int>> members;
        for (int i = 0; i < C; ++i) {
            const int r = one.find(i);
            if (number[static_cast<std::size_t>(r)] < 0) number[static_cast<std::size_t>(r)] = static_cast<int>(members.size()), members.emplace_back();
            members[static_cast<std::size_t>(number[static_cast<std::size_t>(r)])].push_back(i);
        }
        const std::size_t N = members.size();
        if (N > 65535) return no(b.rule.name + " has too many corners");
        // each corner's place in every picture: gaps bridged, the console's rounding smoothed away
        double weight[7], sum = 0;
        for (int k = 0; k < 7; ++k) sum += weight[k] = std::exp(-.5 * std::pow((k - 3) / 1.1, 2));
        std::vector<float> track(N * static_cast<std::size_t>(NP) * 3);
        const auto at = [&](std::size_t v, int n) { return &track[(v * static_cast<std::size_t>(NP) + static_cast<std::size_t>(n)) * 3]; };
        std::vector<std::array<float, 3>> raw(static_cast<std::size_t>(NP));
        std::vector<bool> have(static_cast<std::size_t>(NP));
        for (std::size_t v = 0; v < N; ++v) {
            std::fill(have.begin(), have.end(), false);
            for (const int c : members[v])
                for (int n = 0; n < NP; ++n) {
                    const Spot &s = spot(c, n);
                    if (have[static_cast<std::size_t>(n)] || s.z < 0) continue;
                    const V3 e = back(eye(s.x / 16.0, s.y / 16.0, s.z, R.wide));
                    raw[static_cast<std::size_t>(n)] = {static_cast<float>(e.x), static_cast<float>(e.y), static_cast<float>(e.z)}, have[static_cast<std::size_t>(n)] = true;
                }
            int last = -1;
            for (int n = 0; n < NP; ++n) {
                if (!have[static_cast<std::size_t>(n)]) continue;
                for (int i = last + 1; i < n; ++i)
                    for (std::size_t x = 0; x < 3; ++x) raw[static_cast<std::size_t>(i)][x] = last < 0 ? raw[static_cast<std::size_t>(n)][x] : raw[static_cast<std::size_t>(last)][x] + (raw[static_cast<std::size_t>(n)][x] - raw[static_cast<std::size_t>(last)][x]) * static_cast<float>(i - last) / static_cast<float>(n - last);
                last = n;
            }
            for (int n = last + 1; n < NP; ++n) raw[static_cast<std::size_t>(n)] = raw[static_cast<std::size_t>(last)];
            for (int n = 0; n < NP; ++n)
                for (std::size_t x = 0; x < 3; ++x) {
                    double s = 0;
                    for (int k = 0; k < 7; ++k) s += weight[k] / sum * raw[static_cast<std::size_t>(std::clamp(n + k - 3, 0, NP - 1))][x];
                    at(v, n)[x] = static_cast<float>(s);
                }
        }
        // the best round: two moments with the same pose and the same movement
        std::vector<std::size_t> some;
        for (std::size_t v = 0; v < N; v += std::max<std::size_t>(1, N / 120)) some.push_back(v);
        double best = 1e30;
        int i0 = -1, i1 = -1;
        for (int i = 4; i < NP - least - 4; i += 4)
            for (int j = i + least; j < NP - 4; j += 4) {
                double e = 0, m = 0;
                for (const std::size_t v : some) for (int x = 0; x < 3; ++x) e += std::pow(at(v, i)[x] - at(v, j)[x], 2);
                if ((e /= static_cast<double>(some.size())) >= best) continue;
                for (const std::size_t v : some) for (int x = 0; x < 3; ++x) m += std::pow(at(v, i + 3)[x] - at(v, i - 3)[x] - at(v, j + 3)[x] + at(v, j - 3)[x], 2);
                if ((e += 4 * m / static_cast<double>(some.size())) < best) best = e, i0 = i, i1 = j;
            }
        if (i0 < 0) return no(b.rule.name + " has no round");
        const int L = i1 - i0, J = std::min(40, i0), K = static_cast<int>(std::nearbyint(static_cast<double>(L) / ST));
        double centre[3] = {}, size = 0;
        for (std::size_t v = 0; v < N; ++v) for (int x = 0; x < 3; ++x) centre[x] += at(v, i0)[x] / static_cast<double>(N);
        for (std::size_t v = 0; v < N; ++v) for (int n = i0; n < i1; n += 8) for (int x = 0; x < 3; ++x) size = std::max(size, std::fabs(at(v, n)[x] - centre[x]));
        size *= 1.02;
        o.who = b.rule.name, o.corners = static_cast<u32>(N), o.keys = static_cast<u32>(K), o.length = static_cast<u32>(L), o.size = static_cast<float>(size), o.seen = b.rule.seen;
        for (int x = 0; x < 3; ++x) o.centre[x] = static_cast<float>(centre[x]);
        for (int k = 0; k < K; ++k) {   // the last J pictures go over into those before the round's beginning
            const int i = static_cast<int>(std::nearbyint(static_cast<double>(k) * L / K));
            double w = i <= L - J ? 0 : static_cast<double>(i - L + J) / J;
            w = w * w * (3 - 2 * w);
            for (std::size_t v = 0; v < N; ++v)
                for (int x = 0; x < 3; ++x) {
                    const double a = at(v, i0 + i)[x], z = w > 0 ? at(v, i0 + i - L)[x] : a;
                    o.places.push_back(static_cast<i16>(std::clamp(std::nearbyint((a + (z - a) * w - centre[x]) / size * 32767), -32767.0, 32767.0)));
                }
        }
        // the drawn corners, and the triangles by their texture
        std::map<std::array<long long, 7>, u16> known;
        struct Group { u32 id; std::vector<u16> index; };
        std::vector<Group> groups;
        for (std::size_t t = 0; t < keep.size(); ++t) {
            const Face &f = b.faces[static_cast<std::size_t>(keep[t])];
            const FaceKind &k = b.kinds[f.kind];
            u16 x[3];
            for (int j = 0; j < 3; ++j) {
                const Point &q = f.first[j];
                const double s = k.a & 256 ? q.u / 16.0 / k.tw : static_cast<double>(q.s) / q.q, v = k.a & 256 ? q.v / 16.0 / k.th : static_cast<double>(q.t) / q.q;
                const u8 own[4] = {q.r, q.g, q.b, q.a};
                long long c[4];
                for (int e = 0; e < 4; ++e) c[e] = f.coloured ? std::min(255LL, std::llround(f.colour[j * 4 + e] / f.coloured)) : own[e];
                const int r = number[static_cast<std::size_t>(one.find(static_cast<int>(t) * 3 + j))];
                const auto [i, fresh] = known.try_emplace({r, std::llround(s * k.tw * 4), std::llround(v * k.th * 4), c[0] / 10, c[1] / 10, c[2] / 10, c[3] / 10}, static_cast<u16>(o.corner_of.size()));
                if (fresh) {
                    if (o.corner_of.size() >= 65535) return no(b.rule.name + " has too many corners");
                    o.corner_of.push_back(static_cast<u16>(r)), o.st.insert(o.st.end(), {static_cast<float>(s), static_cast<float>(v)});
                    for (const long long e : c) o.colour.push_back(static_cast<u8>(e));
                }
                x[j] = i->second;
            }
            int turns[2] = {};   // which way round it was drawn: what looks away is left out
            for (int n = 0; n < NP; n += 3) {
                const Spot *s = &b.spots[static_cast<std::size_t>(keep[t])][static_cast<std::size_t>(n * 3)];
                if (s[0].z < 0) continue;
                const long long area = static_cast<long long>(s[1].x - s[0].x) * (s[2].y - s[0].y) - static_cast<long long>(s[1].y - s[0].y) * (s[2].x - s[0].x);
                if (area) ++turns[area > 0];
            }
            const double all = std::max(1, turns[0] + turns[1]);
            auto g = std::find_if(groups.begin(), groups.end(), [&](const Group &e) { return e.id == f.group; });
            if (g == groups.end()) groups.push_back({f.group, {}}), g = groups.end() - 1;
            if (turns[0] >= all * .08 || !(turns[0] + turns[1])) g->index.insert(g->index.end(), {x[0], x[1], x[2]});
            if (turns[1] >= all * .08) g->index.insert(g->index.end(), {x[0], x[2], x[1]});
        }
        struct Named { bool hair; u32 id, texture; bool eyes; const Group *g; };
        std::vector<Named> named;
        for (const Group &g : groups) {
            u32 texture = 0;
            int most = 0;
            bool hair = false, eyes = false;
            for (const auto &[t, n] : b.textures[g.id]) {
                if (n > most) most = n, texture = t;
                if (const auto r = R.by_name.find(t); r != R.by_name.end()) hair = hair || r->second == o.who + ":hair", eyes = eyes || r->second == o.who + ":eyes";
            }
            named.push_back({hair, g.id, texture, eyes, &g});
            if (o.seen) wanted.insert({texture, Cut{texture}});
        }
        std::sort(named.begin(), named.end(), [](const Named &x, const Named &y) { return x.hair != y.hair ? y.hair : x.id < y.id; });   // (hair and lashes are partly see-through: after everything they lie on)
        for (const Named &g : named) {
            o.groups.push_back({o.seen ? g.texture : 0, static_cast<u32>(o.index.size()), static_cast<u32>(g.g->index.size()), g.eyes});
            o.index.insert(o.index.end(), g.g->index.begin(), g.g->index.end());
        }
        // which way each corner looks: from the first picture
        std::vector<V3> look(N);
        const auto first = [&](u16 i) { const std::size_t v = o.corner_of[i] * std::size_t{3}; return V3{o.places[v] / 32767.0 * size + centre[0], o.places[v + 1] / 32767.0 * size + centre[1], o.places[v + 2] / 32767.0 * size + centre[2]}; };
        for (std::size_t i = 0; i + 2 < o.index.size(); i += 3) {
            const V3 p = first(o.index[i]);
            V3 m = cross(first(o.index[i + 1]) - p, first(o.index[i + 2]) - p);
            if (dot(m, p) > 0) m = V3{} - m;
            for (std::size_t j = 0; j < 3; ++j) { V3 &s = look[o.corner_of[o.index[i + j]]]; s.x += m.x, s.y += m.y, s.z += m.z; }
        }
        for (const u16 i : o.corner_of) {
            const double l = std::max(1e-9, std::sqrt(dot(look[i], look[i])));
            for (const double v : {look[i].x, look[i].y, look[i].z}) o.normal.push_back(static_cast<i8>(v / l * 127));
        }
        say(o.who + ": " + std::to_string(C) + " corners -> " + std::to_string(N) + ", " + std::to_string(o.index.size() / 3) + " triangles, a round of " + std::to_string(L) + " pictures from " + std::to_string(b.rule.from + i0) + ", its ends differ by " + std::to_string(std::sqrt(best)));
        return true;
    }
};
}  // namespace stage
