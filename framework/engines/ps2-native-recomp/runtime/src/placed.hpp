// Where the sounds of the game stand around the player, for more than two speakers (PS2_SURROUND_PLACED, host/surround.hpp).
// Final Fantasy X works out the angle from the camera to every sound that has a place, then folds what is behind onto the front and keeps one pan value out of
// it, for its two speakers. toggles.txt marks where the angle still is whole and where the game gives the sound its pan; both by the sound's number, which the
// sound program keeps with the voices it plays on.
#pragma once

#include <cstdint>

namespace ps2 {
struct Cpu;
namespace placed {
void want(bool on);
bool at(Cpu &c, std::uint32_t pc);                   // a "hook" of toggles.txt; false when it is none of ours
// The angle in radians: 0 ahead, more to the right, up to a half turn either way. `much`: how much of a direction the game gives the sound, 0 to 1; what is close to the
// listener, such as the wind of a place, has little or none and is heard from ahead. false: the sound has no place.
struct Place { float angle = 0, much = 0; };
bool find(std::uint32_t number, Place &place);
void forget();                                       // (a state was loaded)
bool any();
}
}
