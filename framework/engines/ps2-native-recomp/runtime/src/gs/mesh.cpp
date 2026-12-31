#include "mesh.hpp"

#include "queue.hpp"

#include <atomic>
#include <cstring>

namespace ps2::gs::mesh {

Name g_name;
std::uint32_t g_run = 0;

namespace {

std::atomic<bool> g_want{false};
std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    return h ^ (h >> 29);
}

// the thread that runs VU1
std::uint64_t g_corners = 0, g_kept = 0, g_place = 0;
float g_matrix[32] = {};
bool g_moved = false, g_sent = false;
// The figures (everybody who moves: the party, people, monsters, aeons). The game bends them itself and sends VU1 the corners as they are in this picture, in pieces of up to 60: a quadword for the
// piece, then three for each corner: where it is on the texture; which way it faces; where it is, and 1. The last two are others in each picture. Where a corner is on the texture stays, whatever the figure
// does, and is the name of the piece: the first two words only, the game leaves whatever was in its memory in the other two. 0: something else.
std::uint64_t figure(const std::uint32_t *data, std::uint32_t quads) {
    if (quads < 10 || (quads - 1) % 3) return 0;
    for (std::uint32_t q = 3; q < quads; q += 3) if (data[q * 4 + 3] != 0x3F800000u) return 0;
    std::uint64_t h = mix(0xF16, quads);
    for (std::uint32_t q = 1; q < quads; q += 3) { std::uint64_t v; std::memcpy(&v, data + q * 4, 8), h = mix(h, v); }
    return h;
}
Name g_next;

}

bool on() { return g_want.load(std::memory_order_relaxed); }
void want(bool v) { g_want.store(v, std::memory_order_relaxed); }

void unpacked(std::uint32_t cmd, const std::uint32_t *data, std::uint32_t words) {
    const std::uint32_t format = (cmd >> 24) & 15u, num = (cmd >> 16) & 0xFFu;
    std::uint64_t h = mix(0x3E5, static_cast<std::uint64_t>(format) << 32 | num);
    std::uint32_t i = 0;
    for (; i + 2 <= words; i += 2) { std::uint64_t v; std::memcpy(&v, data + i, 8), h = mix(h, v); }
    if (i < words) h = mix(h, data[i]);
    if (format == 12) {   // four floats: the matrices and the lights, another set for each picture (corners come as three)
        if (cmd & 0x8000u) {   // into the double buffer: not matrices but what is drawn
            g_sent = true;
            if (const std::uint64_t h = figure(data, words / 4)) g_corners = mix(g_corners, mix(h, cmd & 0x3FFu));
            return;
        }
        const std::uint32_t at = cmd & 0x3FFu;
        if (!(cmd & 0x10000000u))   // (not masked)
            for (std::uint32_t q = 0; q * 4 + 4 <= words; ++q) if (at + q >= 8 && at + q < 16) std::memcpy(&g_matrix[(at + q - 8) * 4], data + q * 4, 16), g_moved = true;
        return;
    }
    if (cmd & 0x8000u) g_sent = true;
    if (num != 1) g_corners = mix(g_corners, mix(h, cmd & 0x3FFu));
}

void begin(std::uint32_t address) {
    if (g_corners) g_next.key = mix(g_corners, address) | 1u;
    // (a program that begins without anything new goes on with the corners of the one before it: the same model once more. What was sent and is not known has no name: one name for all of it would make
    // every part of a body the same as every other)
    else g_next.key = g_kept && !g_sent ? mix(g_kept, address) | 1u : 0;
    if (g_corners || g_sent) g_kept = g_corners;
    if (g_moved) {
        g_moved = false, g_place = 0x91ACE;
        for (int i = 0; i < 32; i += 2) { std::uint64_t v; std::memcpy(&v, g_matrix + i, 8), g_place = mix(g_place, v); }
    }
    std::memcpy(g_next.matrix, g_matrix, sizeof g_matrix), g_next.place = g_place;
    if (queue::active()) queue::post(queue::kMesh, 0, 0, &g_next, sizeof g_next);
    else arrived(g_next);
    g_next = {}, g_corners = 0, g_sent = false;
}

void arrived(const Name &name) { g_name = name, ++g_run; }
void ended() { g_name = {}; }

}
