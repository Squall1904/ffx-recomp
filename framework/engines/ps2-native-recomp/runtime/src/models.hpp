// The main characters drawn with the detailed models the disc keeps for close-ups.
#pragma once
#include <cstdint>
namespace ps2 {
struct Cpu;
namespace models {
bool at(Cpu &c, std::uint32_t pc);   // a "hook" of toggles.txt; false when it is none of ours
}
}
