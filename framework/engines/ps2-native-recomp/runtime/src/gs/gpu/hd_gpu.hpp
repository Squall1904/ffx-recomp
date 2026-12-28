// The network of hd_made.cpp on the graphics chip: a picture made four times as large in milliseconds (see hd_gpu.cpp).
#pragma once
#include <cstdint>
#include <vector>

#include <webgpu/webgpu.h>

#include "hd_made.hpp"

namespace hdgpu {

// Where the made picture goes: words of a storage buffer (r | g << 8 | b << 16 | a << 24), `pitch` words a row, from word `at` on. Of the network's
// picture (4 w x 4 h) the rectangle from (left, top) on, width x height, `step` x `step` of its pixels averaged into one (1, 2).
struct Place {
    WGPUBuffer buffer = nullptr;
    std::uint32_t at = 0, pitch = 0, left = 0, top = 0, width = 0, height = 0, step = 1;
    std::uint32_t alpha = 255;    // what every pixel's top byte is ...
    std::uint32_t mode = 0;       // 0 that; 1 only the top byte is written, from the network's picture (an alpha channel made as a grey one)
    std::uint32_t hi = 128;       // (mode 1) the largest alpha of the game's texture
};

// A picture laid over another one in a buffer, on the chip: w x h words of ours, their colours already multiplied by their top byte (how much they cover, 0 to 255), over the ones from word `to` on,
// `pitch` words a row. What is below keeps its own top byte.
class Over {
public:
    bool init(WGPUDevice device);
    void release();
    bool ready() const { return pipe_ != nullptr; }
    void run(WGPUCommandEncoder enc, const std::vector<std::uint32_t> &words, std::uint32_t w, std::uint32_t h, WGPUBuffer out, std::uint32_t to, std::uint32_t pitch);

private:
    WGPUDevice device_ = nullptr;
    WGPUBindGroupLayout layout_ = nullptr;
    WGPUComputePipeline pipe_ = nullptr;
};

// Texels of a picture made larger that become like another one of their row (or of their column, `down`), averaged along it: in the buffer the picture begins at word `to`, `pitch` words a row, 2^shift pixels a texel.
class Even {
public:
    struct Texel { std::uint32_t at, from; };   // at: x | y << 16; from: the other one's x (y), | 1 << 31: down
    bool init(WGPUDevice device);
    void release();
    bool ready() const { return pipe_ != nullptr; }
    void run(WGPUCommandEncoder enc, const std::vector<Texel> &texels, WGPUBuffer out, std::uint32_t to, std::uint32_t pitch, std::uint32_t shift);

private:
    WGPUDevice device_ = nullptr;
    WGPUBindGroupLayout layout_ = nullptr;
    WGPUComputePipeline pipe_ = nullptr;
};

struct Fill { std::uint32_t at, w, h, shift, to; };   // w x h words from word `at` on, each made 2^shift x 2^shift, to word `to`

class Net {
public:
    // half: 16-bit numbers in the shader (WGPUFeatureName_ShaderF16 of the device). false: this device cannot run it
    bool init(WGPUDevice device, WGPUQueue queue, const hdmade::Net &net, bool half);
    void release();
    bool ready() const { return layer_ != nullptr; }
    // The picture to be made: w x h words (even numbers) of `in` from word `at` on. Its work is cut into pieces: every layer into `split` of them.
    // (what was recorded for the picture before must have been submitted)
    bool begin(WGPUBuffer in, std::uint32_t at, std::uint32_t w, std::uint32_t h, const Place &out, std::uint32_t split = 1);
    // Records the next pieces of the work, at most `pieces`; true when the picture is done with them
    bool encode(WGPUCommandEncoder enc, std::uint32_t pieces = ~0u, const WGPUPassTimestampWrites *times = nullptr);
    // Records w x h words of `in` from word `at` on, each made 2^shift x 2^shift, into `out` from word `to` on (once between two hand-overs)
    void fill(WGPUCommandEncoder enc, WGPUBuffer in, std::uint32_t at, std::uint32_t w, std::uint32_t h, std::uint32_t shift, WGPUBuffer out, std::uint32_t to);
    // From now on what begin(), fill() and put() write goes into this recording, in its place there, and not to the queue ahead of it (null: to the queue again)
    void through(WGPUCommandEncoder enc) { through_ = enc; }
    void put(WGPUBuffer buffer, std::uint64_t at, const void *data, std::uint64_t bytes);
    std::uint32_t pieces() const { return layers_ * split_ + 2; }
    std::uint64_t count() const { return count_; }   // pictures begun: whoever leaves one unfinished sees by it that another has taken its place
    // A sheet, several pictures side by side: begin() without a place to go to, encode() up to the last piece (left() == 1), then each to its own place. At most 256 of each in one recording
    std::uint32_t left() const { return pieces() > next_ ? pieces() - next_ : 0; }
    void place(WGPUCommandEncoder enc, const std::vector<Place> &out);
    void fill_all(WGPUCommandEncoder enc, WGPUBuffer in, const std::vector<Fill> &all, WGPUBuffer out);
    void rest();   // gives the big buffers back (they are made again with the next picture)
    std::uint64_t bytes() const { return room_ * 2 + small_; }

private:
    WGPUDevice device_ = nullptr;
    WGPUQueue queue_ = nullptr;
    WGPUCommandEncoder through_ = nullptr;
    bool half_ = false;
    std::uint32_t layers_ = 0, groups_ = 0;   // 3x3 layers, and channels / 4
    WGPUBindGroupLayout layer_layout_ = nullptr, into_layout_ = nullptr, mean_layout_ = nullptr, outof_layout_ = nullptr;
    WGPUComputePipeline layer_ = nullptr, into_ = nullptr, mean_ = nullptr, outof_ = nullptr, fill_ = nullptr;
    WGPUBuffer weights_ = nullptr, bias_ = nullptr, a_ = nullptr, b_ = nullptr, i_ = nullptr, words_ = nullptr;
    WGPUBindGroup first_ = nullptr, ab_ = nullptr, ba_ = nullptr, in_ = nullptr, off_ = nullptr, out_ = nullptr;
    std::uint64_t room_ = 0, small_ = 0;
    struct Layer { std::uint32_t in, out, weights, bias; };
    std::vector<Layer> info_;
    std::uint32_t w_ = 0, h_ = 0, split_ = 0, next_ = 0, out_w_ = 0, out_h_ = 0, out_mode_ = 0;
    std::uint64_t count_ = 0;
    void drop_groups();
    WGPUBuffer buffer(std::uint64_t bytes, WGPUBufferUsage usage) const;
    WGPUBindGroup group(WGPUBindGroupLayout layout, WGPUBuffer b0, WGPUBuffer b1, WGPUBuffer b2, WGPUBuffer b3, std::uint64_t uniform, std::uint64_t size) const;
};

}
