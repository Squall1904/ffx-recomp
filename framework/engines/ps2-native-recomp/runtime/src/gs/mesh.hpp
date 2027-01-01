#pragma once

#include <cstdint>

// Which part of which model a shape is. The game sends VU1 the same corners of a model for every picture and new matrices with them; what VU1 makes of them is another place on the screen
// each time. So the corners themselves, as they are sent, are the name of what is drawn: with it a corner is found again in the next picture without looking at where it is or how it looks
// (gpu.cpp, mid). The thread that runs VU1 works the name out (vif.cpp) and sends it ahead of the packets that VU1 kicks; the drawing thread keeps it with the shapes.
namespace ps2::gs::mesh {

struct Name {
    std::uint64_t key = 0;      // the corners that were sent, and the program they were sent to; 0: none
    // VU1's memory from quadword 8 on as it was then: how the scene comes onto the screen (four rows: scale, middle and depth), and how the model comes in front of the camera (four rows, the last
    // one where it stands). A corner c of the model is on the screen at c * second * first, divided by the last of the four. For what stands still in a scene the second one is the camera's own.
    float matrix[32] = {};
    std::uint64_t place = 0;    // another number for other matrices
};

bool on();                      // pictures in between are made
void want(bool on);
// The thread that runs VU1: an UNPACK for VU1 was done; a program begins (what its kicks draw has the name of what was unpacked since the last one began)
void unpacked(std::uint32_t cmd, const std::uint32_t *data, std::uint32_t words);
void begin(std::uint32_t address);

// The drawing thread: the name of what comes now, and which of its corners the last one was
extern Name g_name;
extern std::uint32_t g_run;      // another one for each program that drew (0: what comes is no model)
void arrived(const Name &name);
void ended();

}
