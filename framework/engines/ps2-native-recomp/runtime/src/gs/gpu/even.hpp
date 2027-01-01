#pragma once

#include <cmath>

// The even way of a body, for the pictures in between (gpu.cpp, mid). The game keeps its movements in whole numbers: a joint turns by steps of a 4096th of a turn, a body goes by hundredths of a length. Whoever moves
// slowly before a near camera does so by 3, 2, 3, 3, 2 such steps, half a pixel in one picture and a third in the next: at 25 pictures a second nobody sees it, but with an even way within each picture it is another
// speed 25 times a second (Tidus's face in the opening, 2026-12-31). So each corner is followed by a filter that knows its place and its speed: at an even speed it is where the game has it, without any delay, and
// it never leaves that place by more than those steps can be. Only arithmetic: tests/even.cpp.
namespace ps2::gs::gpu::even {

struct Track { float x = 0, y = 0, vx = 0, vy = 0; bool known = false; };   // how far from the game's place it is drawn; how far it goes in a picture

// The corner in the next picture: the game moved it by dx, dy. most: how far it may be from the game's place
inline Track next(const Track &was, float dx, float dy, float most) {
    if (!was.known) return {0, 0, dx, dy, true};
    constexpr float kPlace = 0.4f, kSpeed = 0.1f;
    const float px = was.x + was.vx - dx, py = was.y + was.vy - dy;   // (where it would be if it went on as before)
    Track t{px * (1 - kPlace), py * (1 - kPlace), was.vx - px * kSpeed, was.vy - py * kSpeed, true};
    if (const float far = std::sqrt(t.x * t.x + t.y * t.y); far > most) t.x *= most / far, t.y *= most / far, t.vx = dx, t.vy = dy;   // (it moves otherwise than before)
    return t;
}
// How far that may be, where one length of the game is so many pixels: half a hundredth of a length for the body, and a few joints that are half a 4096th of a turn off at the end of an arm or a neck
inline float most_of(double pixels) {
    const double most = 0.045 * pixels;
    return static_cast<float>(!(most > 0.25) ? 0.25 : most > 0.9 ? 0.9 : most);
}

}
