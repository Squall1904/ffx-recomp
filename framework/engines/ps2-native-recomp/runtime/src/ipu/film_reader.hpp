#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Final Fantasy X's films, read from the disc without the game (all of them made HD at once: gs/gpu/film_all.inc). A film is a header of one sector or more (the two MPEG quantiser
// matrices, then from byte 0x80 the size of each picture in bytes, 0 after the last) and its pictures. A picture is a header of 16 bytes and macroblocks of MPEG-2: a whole one, or one
// made of pieces of the last whole one, moved, and what is different (0x15DED0 and 0x15E1D0 in SCES_504.90). What comes out are the pixels the game sends to the screen, bit for bit.
namespace ps2::ipu {

struct FilmAt {
    std::uint32_t sector = 0;             // of the header
    std::uint32_t data = 0;               // of the first picture
    std::vector<std::uint32_t> sizes;     // of each picture, in bytes
};

// A film's name: a number made from the sizes of its pictures (0: it has none)
inline std::uint64_t film_name(const std::uint32_t *sizes, std::size_t count) {
    std::uint64_t v = 0xCBF29CE484222325ull;
    for (std::size_t i = 0; i < count; ++i)
        for (int k = 0; k < 32; k += 8) v = (v ^ ((sizes[i] >> k) & 0xFFu)) * 0x100000001B3ull;
    return count ? v | 1u : 0;
}

using ReadSectors = std::function<bool(std::uint32_t sector, std::uint32_t count, void *out)>;

// Every film on the disc, in order. `sectors`: how long the disc is. `at` is told how far it is, 0 to 1; false from it ends the search.
std::vector<FilmAt> find_films(const ReadSectors &read, std::uint32_t sectors, const std::function<bool(double)> &at);
// The header of a film at `p` (`size` bytes of it): its pictures' sizes; empty: not a film
std::vector<std::uint32_t> film_sizes(const std::uint8_t *p, std::size_t size);

class FilmReader {
public:
    FilmReader(ReadSectors read, const FilmAt &film);
    std::size_t pictures() const { return film_.sizes.size(); }
    // The next picture, as the console's own size of it: width x height pixels, red in the low byte, alpha 0x80. false: the end, or a picture that cannot be read
    bool next(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
    // goes to a picture (from the last whole one before it)
    bool seek(std::size_t picture);
    bool whole(std::size_t picture);      // whether this one stands alone

private:
    bool load(std::size_t picture, std::vector<std::uint8_t> &bytes);
    bool decode(const std::vector<std::uint8_t> &bytes, bool show);
    ReadSectors read_;
    FilmAt film_;
    std::vector<std::uint64_t> starts_;
    std::uint8_t intra_[64], other_[64];
    std::size_t at_ = 0;
    std::uint32_t mbs_x_ = 0, mbs_y_ = 0;
    std::vector<std::int16_t> last_;      // the last whole picture, by macroblock: 256 of brightness and twice 64 of colour
    std::vector<std::uint8_t> now_;       // this one, the same way
    std::vector<std::uint8_t> bytes_;
};

}  // namespace ps2::ipu
