// The launcher's campsite: what is in recompdata\cache\launcher\stage.bin, and how it is read and written. Nothing of it comes with the launcher: it is made on the player's PC, from what their own
// build of the game draws of their own disc (stage_make.hpp makes it, stage_run.inc runs the game for it, scene.inc draws it, sound.hpp plays its sounds). Plain C++: tests/campsite.cpp reads and
// writes one with no game.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace stage {
using u8 = std::uint8_t;
using i8 = std::int8_t;
using u16 = std::uint16_t;
using i16 = std::int16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u32 kVersion = 3;   // another number: the file is made again
constexpr u32 kFewest = 64;   // pictures: the last forty go over into the first ones (stage_play.hpp kJoin)
constexpr int kKinds = 6;     // the lights, in the order they are drawn: kLightOrder
constexpr int kLightOrder[kKinds] = {2, 4, 3, 5, 0, 1};   // 2 the sun's glow, 3 and 4 the large lights, 5 the wisps of the pyreflies, 0 and 1 their hearts

struct Corner {        // of what stands still: where it is in the console's picture (512 x 416), as it was sent there
    float x, y, z, q, s, t;
    u8 colour[4];      // 128 is all of it
    u8 fog;            // 255: none
    i8 normal[3];      // which way its surface looks, in the camera's space, for the light of the fire
};
static_assert(sizeof(Corner) == 32);
struct Part {          // shapes with one texture and one way of drawing, one after the other
    u32 texture = 0, first = 0, count = 0;
    u8 blended = 0, add = 0, strength = 0, nearer = 0;   // add: 0 over what is there, 1 added to it, 2 added with `strength` of 128; nearer: only where it is nearer, not where it is as near
    u8 no_depth = 0, repeat_x = 0, repeat_y = 0, land = 0;
    u8 kind = 0, flow = 0, pad[2] = {};                  // Kind; flow: its texture changes: Stage::flows, from 1 on (0: it does not)
};
enum Kind : u8 { kStill, kRing, kWater, kGlitter, kSlowA, kSlowB, kCloth };   // the clouds that go round; textures that change; that move on over their surface; the ribbon and its cord (drawn before the people)
struct Flow { u32 every = 0, from = 0; std::vector<u32> textures; };   // a texture that changes every so many pictures, the first time at `from`: these, round and round (the water of the sword in the middle)
struct Pulse { u32 from = 0, count = 0, period = 0, every = 0; std::vector<u8> colour; };   // corners whose colour changes: so many from `from` on; period: pictures until it comes again, 0: it lasts as long as the recording; every: a key each so many pictures: 4 bytes for each corner
struct Texture { u32 name = 0, w = 0, h = 0; std::vector<u8> rgba; };
struct Person {
    std::string who;
    u32 corners = 0, keys = 0, length = 0;   // length: of its round, in the game's pictures; keys: so many of them are kept
    float centre[3] = {}, size = 1;          // a place is centre + value / 32767 * size
    u8 seen = 1;                             // 0: only its shadow
    std::vector<i16> places;                 // keys x corners x 3
    std::vector<u16> corner_of;              // for each drawn corner
    std::vector<float> st;
    std::vector<u8> colour;                  // 4 each
    std::vector<i8> normal;                  // 3 each
    std::vector<u16> index;
    struct Group { u32 texture, first, count, eyes; };
    std::vector<Group> groups;
};
struct Flight { u32 from = 0, to = 0; std::vector<float> path; };   // a pyrefly as a source of sound: its place in the camera's space every fourth picture
struct Sample { u32 loop = 0; std::vector<u8> blocks; };            // the console's own format: 16 bytes for 28 values; loop: the block it goes back to
struct Curve { std::string sample; u8 gust = 0; std::vector<float> points; };   // seconds, pitch, left, right
struct Cloth { std::vector<float> st; std::vector<u8> colour; std::vector<u8> triangles; };   // a moving piece of the ribbon: its corners' places are in `ribbon`

struct Stage {
    std::string made_from;   // the disc's program and the launcher's release
    std::vector<Corner> corners;
    std::vector<u32> index;
    std::vector<Part> parts;
    // the clouds that go round: three panels of a ninth of the circle, three times. Of each its texture and the colours of its 3 x 5 corners; the rows' distance from the axis, height and place in the texture
    u32 ring_texture[3] = {};
    u8 ring_colour[3][15][4] = {};
    float ring_row[5][3] = {}, ring_from = 0;   // ring_from: where the first panel begins, in radians
    std::vector<u32> water, glitter;            // the pictures of the textures that change, two pictures of the game each
    std::vector<Flow> flows;
    std::vector<Pulse> pulses;                  // (their corners are the last ones)
    // the lights, picture by picture
    u32 pictures = 0;
    std::vector<u32> light_at;      // pictures + 1
    std::vector<i16> light_xy;      // 6 each: a corner, and the two edges from it, in sixteenths of a dot
    std::vector<u32> light_z;
    std::vector<u8> light_colour, light_st;   // 4 each; st: left, right, top, bottom in 240ths
    std::vector<i16> light_next;    // which of the next picture's it goes on as, -1: none
    std::vector<u8> light_kind;
    u32 light_texture[kKinds] = {};
    Cloth cloth[2];
    std::vector<float> ribbon;      // pictures x (corners of both) x 3
    u32 cloth_texture = 0;
    std::vector<Flight> flights;
    std::vector<Person> people;
    std::vector<Texture> textures;
    std::map<std::string, Sample> samples;
    std::vector<Curve> wind;
};

// ---- the file: a head, then everything one after the other, each list with its length before it; at the end a sum over all of it, so that one that was damaged on the disk is known by it and made again
struct Sum {
    u64 now = 0x9E3779B97F4A7C15ull;
    void add(const void *p, std::size_t n) {   // (whichever bit is another one, the sum is: every step can be undone)
        const u8 *at = static_cast<const u8 *>(p);
        const auto one = [&](u64 w) { now = (now ^ w) * 0xD6E8FEB86659FD93ull, now ^= now >> 32; };
        u64 w = 0;
        for (; n >= 8; n -= 8, at += 8) std::memcpy(&w, at, 8), one(w);
        w = 0;
        if (n) std::memcpy(&w, at, n), one(w | static_cast<u64>(n) << 56);
    }
};
class Writer {
public:
    explicit Writer(std::FILE *to) : f(to) {}
    bool ok() const { return good; }
    u64 sum() const { return all.now; }
    void raw(const void *p, std::size_t n) { all.add(p, n), good = good && (!n || std::fwrite(p, 1, n, f) == n); }
    template <class T> void one(const T &v) { static_assert(std::is_trivially_copyable_v<T>); raw(&v, sizeof v); }
    template <class T> void list(const std::vector<T> &v) { one(static_cast<u32>(v.size())), raw(v.data(), v.size() * sizeof(T)); }
    void text(const std::string &s) { one(static_cast<u32>(s.size())), raw(s.data(), s.size()); }
private:
    std::FILE *f;
    Sum all;
    bool good = true;
};
class Reader {
public:
    Reader(std::FILE *from, u64 bytes) : f(from), left(bytes) {}
    bool ok() const { return good; }
    u64 sum() const { return all.now; }
    void raw(void *p, std::size_t n) {
        if (n > left || (n && std::fread(p, 1, n, f) != n)) good = false;
        else left -= n;
        if (!good && n) std::memset(p, 0, n);
        all.add(p, n);
    }
    template <class T> void one(T &v) { static_assert(std::is_trivially_copyable_v<T>); raw(&v, sizeof v); }
    template <class T> void list(std::vector<T> &v) {
        const u32 n = length(sizeof(T));
        v.resize(n), raw(v.data(), n * sizeof(T));
    }
    void text(std::string &s) { s.resize(length(1)), raw(s.data(), s.size()); }
    u32 length(std::size_t each) {   // (never more than the file still has: a broken one asks for no memory)
        u32 n = 0;
        one(n);
        if (static_cast<u64>(n) * each > left) good = false, n = 0;
        return good ? n : 0;
    }
private:
    std::FILE *f;
    u64 left;
    Sum all;
    bool good = true;
};
template <class IO, class S> void every(IO &io, S &s) {   // the same order for reading and writing
    io.text(s.made_from);
    io.list(s.corners), io.list(s.index), io.list(s.parts);
    io.one(s.ring_texture), io.one(s.ring_colour), io.one(s.ring_row), io.one(s.ring_from);
    io.list(s.water), io.list(s.glitter);
    io.one(s.pictures);
    io.list(s.light_at), io.list(s.light_xy), io.list(s.light_z), io.list(s.light_colour), io.list(s.light_st), io.list(s.light_next), io.list(s.light_kind), io.one(s.light_texture);
    for (auto &c : s.cloth) io.list(c.st), io.list(c.colour), io.list(c.triangles);
    io.list(s.ribbon), io.one(s.cloth_texture);
}
constexpr char kMark[8] = {'F', 'F', 'X', 'S', 'T', 'A', 'G', 'E'};

inline bool write(std::FILE *f, const Stage &s) {
    Writer w(f);
    w.raw(kMark, 8), w.one(kVersion);
    every(w, s);
    w.one(static_cast<u32>(s.flows.size()));
    for (const Flow &e : s.flows) w.one(e.every), w.one(e.from), w.list(e.textures);
    w.one(static_cast<u32>(s.pulses.size()));
    for (const Pulse &e : s.pulses) w.one(e.from), w.one(e.count), w.one(e.period), w.one(e.every), w.list(e.colour);
    w.one(static_cast<u32>(s.flights.size()));
    for (const Flight &e : s.flights) w.one(e.from), w.one(e.to), w.list(e.path);
    w.one(static_cast<u32>(s.people.size()));
    for (const Person &p : s.people)
        w.text(p.who), w.one(p.corners), w.one(p.keys), w.one(p.length), w.one(p.centre), w.one(p.size), w.one(p.seen), w.list(p.places), w.list(p.corner_of), w.list(p.st), w.list(p.colour), w.list(p.normal),
            w.list(p.index), w.list(p.groups);
    w.one(static_cast<u32>(s.textures.size()));
    for (const Texture &t : s.textures) w.one(t.name), w.one(t.w), w.one(t.h), w.list(t.rgba);
    w.one(static_cast<u32>(s.samples.size()));
    for (const auto &[name, e] : s.samples) w.text(name), w.one(e.loop), w.list(e.blocks);
    w.one(static_cast<u32>(s.wind.size()));
    for (const Curve &c : s.wind) w.text(c.sample), w.one(c.gust), w.list(c.points);
    w.one(w.sum()), w.raw(kMark, 8);   // (the end: one cut short has none)
    return w.ok() && std::fflush(f) == 0;
}
// Everything that is used as a place in a list is one: a file damaged on the disk must not take the launcher down
inline bool sound(const Stage &s) {
    const auto texture = [&](u32 name) {
        if (!name) return true;
        for (const Texture &t : s.textures) if (t.name == name) return true;
        return false;
    };
    const auto numbers = [](const std::vector<float> &v) { for (const float x : v) if (!std::isfinite(x)) return false; return true; };   // (none that is no number: a place or a speed that is none is heard)
    for (const u32 i : s.index) if (i >= s.corners.size()) return false;
    for (const Part &p : s.parts) if ((p.kind == kWater && s.water.empty()) || (p.kind == kGlitter && s.glitter.empty())) return false;
    for (const Part &p : s.parts) if (static_cast<u64>(p.first) + p.count > s.index.size() || !texture(p.texture) || p.flow > s.flows.size()) return false;
    for (const Flow &f : s.flows) {
        if (!f.every || f.textures.empty()) return false;
        for (const u32 t : f.textures) if (!t || !texture(t)) return false;
    }
    for (const Pulse &p : s.pulses) {
        if (!p.count || !p.every || static_cast<u64>(p.from) + p.count > s.corners.size()) return false;
        const u64 keys = p.period ? p.period / p.every : (s.pictures - 1) / p.every + 1;
        if (keys < 2 || (p.period && p.period % p.every) || p.colour.size() != keys * p.count * 4) return false;
    }
    const std::size_t n = s.light_kind.size();
    if (s.pictures < kFewest || s.light_at.size() != s.pictures + 1u || s.light_at.front() || s.light_at.back() != n) return false;
    if (s.light_xy.size() != n * 6 || s.light_z.size() != n || s.light_colour.size() != n * 4 || s.light_st.size() != n * 4 || s.light_next.size() != n) return false;
    for (u32 i = 0; i < s.pictures; ++i) {
        if (s.light_at[i] > s.light_at[i + 1] || s.light_at[i + 1] > n) return false;
        const u32 after = i + 1 < s.pictures ? s.light_at[i + 2] - s.light_at[i + 1] : 0;
        for (u32 j = s.light_at[i]; j < s.light_at[i + 1]; ++j)
            if (s.light_kind[j] >= kKinds || s.light_next[j] >= static_cast<int>(after)) return false;
    }
    std::size_t cloth = 0;
    for (const Cloth &c : s.cloth) {
        const std::size_t k = c.st.size() / 2;
        if (c.colour.size() != k * 4 || c.triangles.size() % 3) return false;
        for (const u8 i : c.triangles) if (i >= k) return false;
        cloth += k;
    }
    if (s.ribbon.size() != s.pictures * cloth * 3 || !numbers(s.ribbon)) return false;
    for (const Flight &f : s.flights) if (f.to < f.from || f.to >= s.pictures || f.path.size() < 6 || f.path.size() % 3 || !numbers(f.path)) return false;
    for (const Person &p : s.people) {
        const std::size_t v = p.corner_of.size();
        if (p.keys < 2 || !p.length || p.places.size() != static_cast<std::size_t>(p.keys) * p.corners * 3 || p.st.size() != v * 2 || p.colour.size() != v * 4 || p.normal.size() != v * 3) return false;
        for (const u16 i : p.corner_of) if (i >= p.corners) return false;
        for (const u16 i : p.index) if (i >= v) return false;
        for (const auto &g : p.groups) if (static_cast<u64>(g.first) + g.count > p.index.size() || !texture(g.texture)) return false;
    }
    for (const Texture &t : s.textures) if (!t.w || !t.h || t.w > 1024 || t.h > 1024 || t.rgba.size() != static_cast<std::size_t>(t.w) * t.h * 4) return false;
    for (const auto &[name, e] : s.samples) if (e.blocks.empty() || e.blocks.size() % 16 || e.loop * 16u >= e.blocks.size()) return false;
    for (const Curve &c : s.wind) {
        if (!s.samples.count(c.sample) || c.points.size() < 8 || c.points.size() % 4 || !numbers(c.points)) return false;
        for (std::size_t i = 0; i < c.points.size(); i += 4) if (c.points[i + 1] < 0 || c.points[i + 1] > 16 || (i && c.points[i] < c.points[i - 4])) return false;   // (a speed that goes backwards has no place in the sample)
    }
    return true;
}
inline bool read(std::FILE *f, Stage &s) {
    if (std::fseek(f, 0, SEEK_END)) return false;
    const long long bytes = std::ftell(f);
    std::rewind(f);
    if (bytes < 28) return false;
    Reader r(f, static_cast<u64>(bytes));
    char mark[8];
    u32 version = 0;
    r.raw(mark, 8), r.one(version);
    if (!r.ok() || std::memcmp(mark, kMark, 8) || version != kVersion) return false;
    every(r, s);
    s.flows.resize(r.length(12));
    for (Flow &e : s.flows) r.one(e.every), r.one(e.from), r.list(e.textures);
    s.pulses.resize(r.length(20));
    for (Pulse &e : s.pulses) r.one(e.from), r.one(e.count), r.one(e.period), r.one(e.every), r.list(e.colour);
    s.flights.resize(r.length(12));
    for (Flight &e : s.flights) r.one(e.from), r.one(e.to), r.list(e.path);
    s.people.resize(r.length(40));
    for (Person &p : s.people)
        r.text(p.who), r.one(p.corners), r.one(p.keys), r.one(p.length), r.one(p.centre), r.one(p.size), r.one(p.seen), r.list(p.places), r.list(p.corner_of), r.list(p.st), r.list(p.colour), r.list(p.normal),
            r.list(p.index), r.list(p.groups);
    s.textures.resize(r.length(16));
    for (Texture &t : s.textures) r.one(t.name), r.one(t.w), r.one(t.h), r.list(t.rgba);
    for (u32 n = r.length(12); n && r.ok(); --n) {
        std::string name;
        Sample e;
        r.text(name), r.one(e.loop), r.list(e.blocks);
        s.samples[name] = std::move(e);
    }
    s.wind.resize(r.length(9));
    for (Curve &c : s.wind) r.text(c.sample), r.one(c.gust), r.list(c.points);
    const u64 sum = r.sum();
    u64 said = 0;
    r.one(said), r.raw(mark, 8);
    return r.ok() && said == sum && !std::memcmp(mark, kMark, 8) && sound(s);
}
}  // namespace stage
