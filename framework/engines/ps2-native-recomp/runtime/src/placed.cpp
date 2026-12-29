#include "placed.hpp"

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace ps2::placed {
namespace {
constexpr std::uint32_t kField = 0x00136198, kBattle = 0x00294508, kPlay = 0x002D7658, kPan = 0x002D7708;
constexpr float kPi = 3.14159265f;
bool g_want = false;
std::unordered_map<std::uint32_t, Place> g_places;   // all on the emulation thread, as is the sound chip
struct { bool there = false; Place place; std::uint32_t stack = 0; float pan = 0; bool battle = false; } g_seen;   // the angle just worked out, and the stack where its sound is played or moved

float number_at(std::uint32_t a) {
    a &= 0x1FFFFFFFu;
    std::uint32_t v = 0;
    if (a + 4 <= kRamSize) std::memcpy(&v, g_ram + a, 4);
    const float f = std::bit_cast<float>(v);
    return std::isfinite(f) ? f : 0.0f;
}
float reg(std::uint32_t v) { const float f = std::bit_cast<float>(v); return std::isfinite(f) ? f : 0.0f; }

// The field: the sound's settings (s2) have how wide it goes (4), and between which distances (16, 20) its direction comes in.
float field_much(const Cpu &c) {
    const std::uint32_t s = c.r[18].w[0];
    const float distance = reg(c.f[20]), near = number_at(s + 16), far = number_at(s + 20);
    if (distance <= near) return 0;
    return (far <= distance || far == near ? 1.0f : std::clamp((distance - near) / (far - near), 0.0f, 1.0f)) * number_at(s + 4);
}
float folded(float a) { return a > kPi / 2 ? kPi - a : a < -kPi / 2 ? -kPi - a : a; }   // (what the game does with what is behind)

// Some sounds the game throws much further to a side than they stand (settings of 20 times the angle): with their pan all the way over they come from a front
// speaker at least (30 degrees), or from as far to the side behind.
float wide(float a, float pan) {
    const float least = std::abs(pan) * (kPi / 6), from = std::abs(folded(a));
    if (from >= least) return a;
    return std::copysign(std::abs(a) > kPi / 2 ? kPi - least : least, pan);
}

bool trace() {
    static const bool v = !os::env("PS2_TRACE_PLACED").empty();
    return v;
}
}

void want(bool on) { g_want = on; }
void forget() { g_places.clear(), g_seen.there = false; }
bool any() { return g_want && !g_places.empty(); }

bool at(Cpu &c, std::uint32_t pc) {
    if (pc != kField && pc != kBattle && pc != kPlay && pc != kPan) return false;
    if (!g_want) return true;
    if (pc == kField || pc == kBattle) {   // (the battle's is worked out in a function of its own, 144 bytes further down the stack; it counts 4096 a turn)
        const bool field = pc == kField;
        const float angle = std::remainder(field ? reg(c.f[0]) : reg(c.f[0]) * (kPi / 2048.0f), 2 * kPi);
        // (battle: settings at s1: 44 what each of the 4096 adds to a pan of 64, 28 and 24 the least and the most it can be; a quarter turn is 32 of the pan in the field.
        // Ahead is 0 there too: the angle is that of the place seen from the camera, whose picture has what is in front at a positive depth)
        const float much = field ? field_much(c) : 1024.0f * number_at(c.r[17].w[0] + 44) / 32.0f;
        const float pan = std::clamp(field ? (folded(angle) * much + kPi) * 127.0f / (2 * kPi) : std::clamp(64 + folded(angle) * much * 64 / kPi, number_at(c.r[17].w[0] + 28), std::max(number_at(c.r[17].w[0] + 28), number_at(c.r[17].w[0] + 24))), 0.0f, 127.0f);
        g_seen = {true, {wide(angle, (pan - 63.5f) / 63.5f), std::clamp(much, 0.0f, 1.0f)}, c.r[29].w[0] + (field ? 0u : 144u), pan, !field};
        return true;
    }
    const std::uint32_t number = c.r[4].w[0] & 0x7FFFFFFFu;   // (as the game does before it sends it)
    const bool placed = g_seen.there && g_seen.stack == c.r[29].w[0];
    if (placed) g_places[number] = g_seen.place;
    else if (pc == kPlay) g_places.erase(number);   // the same sound without a place (one that is only moved keeps its place)
    if (trace()) std::fprintf(stderr, "[placed] f%llu %s %08X pan %u %s %.1f much %.2f, by our sum pan %.1f%s\n", static_cast<unsigned long long>(frames_run()), pc == kPlay ? "play" : "pan", number, c.r[5].w[0], placed ? "angle" : "no place", placed ? g_seen.place.angle * 180 / kPi : 0.0f, g_seen.place.much, g_seen.pan, g_seen.battle ? " (battle)" : "");
    g_seen.there = false;
    return true;
}

bool find(std::uint32_t number, Place &place) {
    const auto it = g_places.find(number);
    if (it == g_places.end()) return false;
    place = it->second;
    return true;
}
}
