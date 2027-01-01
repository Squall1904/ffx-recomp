#pragma once
// For tests of the scene skip only: what a scene leaves behind, written to a file, and a skip that a test asks for (runtime/src/scene_log.cpp). Without its switches nothing here does anything.
#include "ps2/memory.hpp"
#include "ps2/scene_rules.hpp"

#include <cstdint>
#include <cstring>

namespace ps2::scene {

inline std::uint32_t get(std::uint32_t a, std::uint32_t size) {
    std::uint32_t v = 0;
    if (a <= kRamSize - size) std::memcpy(&v, g_ram + a, size);
    return v;
}

namespace tests {
void record(const Look &now, bool skipping, std::uint32_t asks = 0);   // each step of the world, and where a script asks for the player (asks: the function's number)
void call(std::uint32_t number, std::uint32_t stack, std::uint32_t values, std::uint32_t step);   // a script calls a function
bool asks(bool possible);   // each vblank: is a skip to begin now
}

}
