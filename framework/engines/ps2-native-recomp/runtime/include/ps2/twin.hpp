#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

// The game at 2x and 4x with its music at the usual speed (runtime/src/twin.cpp says how).
namespace ps2::twin {

// The player chose a speed (1, 2, 4). Any thread; the emulation thread acts on it at the next picture.
void want(int speed);
// The music that is heard comes from the second sound side now (any thread).
bool heard();
// Above 1x: more (above 0) or less sound waits for the device than it should: the second side goes that part slower or faster (-0.01 to 0.01).
void steer(double part);
// Sound of the second side that was made before its time and waits for the device, in ms (it has to be done with what the game sent before it gets the next). The emulation thread.
double ahead_ms();
// The emulation thread: a safe place to start or to end it (once per vblank), the game sent something to the sound side, `cycles` of the main processor went by,
// another state was loaded.
void vblank();
void dma(std::uint32_t transfers, std::uint32_t count);
void run(std::uint64_t cycles);
void forget();
// The host's sound goes through here: from the console's own sound side, from the second one, or from both.
void set_sink(std::function<void(const std::int16_t *samples, std::size_t frames)> sink);

#ifdef __EMSCRIPTEN__
inline void want(int) {}
inline bool heard() { return false; }
inline void steer(double) {}
inline double ahead_ms() { return 0; }
inline void vblank() {}
inline void dma(std::uint32_t, std::uint32_t) {}
inline void run(std::uint64_t) {}
inline void forget() {}
#endif

}
