// A picture made four times as large by a small neural network, on the processor (see hd_made.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace hdmade {

struct Net {
    std::uint32_t feat = 0, layers = 0;   // channels, and how many 3x3 layers in all
    std::vector<std::vector<float>> weight, bias, slope;   // per layer: [input][output] weights by place, biases, PReLU slopes
    bool load(const std::string &path);
};

// Whether an alpha channel goes from clear to solid little by little, as a glow's or a mist's does: many half clear texels among others like them (the edge of a cut-out is only one or two wide).
// `texels`: rows of `pitch` words, `hi` the largest alpha of them
bool soft_alpha(const std::uint32_t *texels, std::uint32_t w, std::uint32_t h, std::uint32_t pitch, std::uint32_t hi);

// A texture of the game (r | g << 8 | b << 16 | a << 24, alpha 0x80 opaque) made 4 times (shift 2) or twice (shift 1) as large
bool make_picture(const Net &net, const std::vector<std::uint32_t> &texels, std::uint32_t w, std::uint32_t h, std::uint32_t shift,
                  std::vector<std::uint32_t> &out, unsigned threads, const volatile bool *stop = nullptr);

// ... written as a .dds file (BC1, or BC3 when it has alpha), a quarter or an eighth of its size
bool write_dds(const std::string &path, const std::vector<std::uint32_t> &words, std::uint32_t w, std::uint32_t h, unsigned threads);

// called by every worker thread when it starts (the engine lowers its priority there)
extern void (*thread_start)();

// rgb: w * h * 3 bytes; out: (4 w) * (4 h) * 3. threads: how many workers share the rows. stop: checked between layers (nullptr: never).
bool upscale4(const Net &net, const std::uint8_t *rgb, std::uint32_t w, std::uint32_t h, std::vector<std::uint8_t> &out, unsigned threads,
              const volatile bool *stop = nullptr);

}
