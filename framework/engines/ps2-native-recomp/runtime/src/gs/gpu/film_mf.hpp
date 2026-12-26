#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// The films in HD as files on the player's disk: H.264 in an .mp4, written and read by Windows' own Media Foundation (its encoder on the graphics card where there is one). Loaded when it is
// needed, so a Windows without it (the "N" editions, without their media pack) runs the game all the same. On other systems ready() is false.
namespace ps2::gs::gpu::filmfile {

bool ready();        // (any thread; the first call loads it)
void stay_awake();   // the PC does not go to sleep while this program runs

// Pictures are NV12: width x height of brightness, then half as many lines of colour, both of `width` bytes; width and height a multiple of 16.
class Writer {
public:
    virtual ~Writer() = default;
    virtual bool add(const std::uint8_t *nv12) = 0;
    virtual bool close() = 0;             // false: the file is not whole
    virtual std::string encoder() const = 0;
};
// kbits: thousands of bits a second, on average. hardware: the graphics card's encoder (false: Windows' own). null: `why` says what is missing
std::unique_ptr<Writer> write(const std::string &path, std::uint32_t width, std::uint32_t height, std::uint32_t kbits, bool hardware, std::string &why);

class Reader {
public:
    virtual ~Reader() = default;
    virtual bool seek(std::uint32_t picture) = 0;
    // the next picture and its number; false: the end
    virtual bool next(std::vector<std::uint8_t> &nv12, std::uint32_t &picture) = 0;
};
std::unique_ptr<Reader> read(const std::string &path, std::uint32_t width, std::uint32_t height);

}  // namespace ps2::gs::gpu::filmfile
