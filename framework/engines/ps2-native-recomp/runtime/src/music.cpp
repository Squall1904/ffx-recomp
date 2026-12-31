// The game's songs from the HD Remaster: which there are, and the bytes of the file they are in. PS2_MUSIC_BANK is the player's own copy: the Remaster's FFX_Data.vbf as Steam installs it (it is
// only read, nothing is unpacked), or the bank inside it, ffx_music_bank00.fsb, as a file of its own. PS2_MUSIC_FILE is the list of the songs, a line for each: its number in the game
// (hexadecimal), the name of the track, how loud (1: as recorded). set_music switches; music_player.hpp plays them.
#include "inflate.hpp"
#include "music_bank.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace ps2::music {
namespace {
// The bank, read in blocks of 64 KB, as the .vbf has them (most of them packed). The last few stay in memory: both sound sides read a song at almost the same place.
class Source {
public:
    bool open(const std::string &path) {
        file_ = os::open(path, "rb");
        char magic[4];
        if (!file_ || std::fread(magic, 1, 4, file_) != 4) return false;
        if (!std::memcmp(magic, "SRYK", 4)) return find("ffx_data/gamedata/ps3data/sound_pc/music/ffx_music_bank00.fsb");
        return !std::memcmp(magic, "FSB5", 4);
    }
    bool read(std::uint64_t at, void *to, std::size_t bytes) {
        for (auto *out = static_cast<std::uint8_t *>(to); bytes;) {
            const std::vector<std::uint8_t> *b = block(at / kBlock);
            const std::size_t from = static_cast<std::size_t>(at % kBlock);
            if (!b || from >= b->size()) return false;
            const std::size_t n = std::min(bytes, b->size() - from);
            std::memcpy(out, b->data() + from, n);
            out += n, at += n, bytes -= n;
        }
        return true;
    }

private:
    static constexpr std::uint32_t kBlock = 65536;
    struct Kept { std::uint64_t number = ~0ull, used = 0; std::vector<std::uint8_t> data; };

    std::size_t some(std::uint64_t at, void *to, std::size_t bytes) {
#ifdef _WIN32
        if (_fseeki64(file_, static_cast<long long>(at), SEEK_SET)) return 0;
#else
        if (fseeko(file_, static_cast<off_t>(at), SEEK_SET)) return 0;
#endif
        return std::fread(to, 1, bytes, file_);
    }
    bool raw(std::uint64_t at, void *to, std::size_t bytes) { return some(at, to, bytes) == bytes; }
    // The .vbf: its header's size and how many files, 16 bytes for each (a checksum of its name), 32 for each (first block, -, size, place, place of its name), the names, the packed sizes of all blocks
    bool find(const char *name) {
        std::uint32_t head = 0, names = 0;
        std::uint64_t files = 0;
        if (!raw(4, &head, 4) || !raw(8, &files, 8) || head > (64u << 20) || files > head / 48) return false;
        std::vector<std::uint8_t> h(head);
        const std::uint64_t entries = 16 + files * 16, text = entries + files * 32;
        if (text + 4 > head || !raw(0, h.data(), h.size())) return false;
        std::memcpy(&names, &h[text], 4);
        const std::uint64_t sizes = text + names, length = std::strlen(name) + 1;
        if (names < 4 || sizes > head) return false;
        for (std::uint64_t k = 0; k < files; ++k) {
            std::uint32_t first;
            std::uint64_t e[3];
            std::memcpy(&first, &h[entries + k * 32], 4), std::memcpy(e, &h[entries + k * 32 + 8], 24);
            if (e[2] >= names || text + 4 + e[2] + length > sizes || std::memcmp(&h[text + 4 + e[2]], name, length)) continue;
            size_ = e[0];
            const std::uint64_t blocks = (size_ + kBlock - 1) / kBlock;
            if (blocks > head || sizes + (first + blocks) * 2 > head) return false;
            std::uint64_t at = e[1];
            for (std::uint64_t n = 0; n < blocks; ++n) {
                std::uint16_t packed;
                std::memcpy(&packed, &h[sizes + (first + n) * 2], 2);
                places_.push_back(at);
                at += packed ? packed : length_of(n);
            }
            places_.push_back(at);
            return blocks > 0;
        }
        return false;
    }
    std::uint32_t length_of(std::uint64_t n) const { return static_cast<std::uint32_t>(std::min<std::uint64_t>(kBlock, size_ - n * kBlock)); }
    const std::vector<std::uint8_t> *block(std::uint64_t n) {
        Kept *oldest = &kept_[0];
        for (Kept &k : kept_) {
            if (k.number == n) return k.used = ++clock_, &k.data;
            if (k.used < oldest->used) oldest = &k;
        }
        oldest->number = ~0ull, oldest->data.clear();
        if (places_.empty()) {   // a bank of its own
            oldest->data.resize(kBlock);
            oldest->data.resize(some(n * kBlock, oldest->data.data(), kBlock));
        } else {
            if (n + 1 >= places_.size()) return nullptr;
            std::vector<std::uint8_t> packed(static_cast<std::size_t>(places_[n + 1] - places_[n]));
            if (!raw(places_[n], packed.data(), packed.size())) return nullptr;
            const std::uint32_t whole = length_of(n);
            if (packed.size() == whole) oldest->data = std::move(packed);
            else if (packed.size() < 7 || !inflate_rfc1951(packed.data() + 2, packed.size() - 6, oldest->data) || oldest->data.size() != whole) return nullptr;   // (zlib's two bytes before, four after)
        }
        oldest->number = n, oldest->used = ++clock_;
        return &oldest->data;
    }

    std::FILE *file_ = nullptr;
    std::uint64_t size_ = 0, clock_ = 0;
    std::vector<std::uint64_t> places_;   // where each packed block is, and the end of the last; empty: the file is the bank
    std::array<Kept, 4> kept_;
};

struct Song { std::string name; float gain = 1; };
std::array<Song, 256> g_songs;
std::array<std::uint32_t, 256> g_places{};
std::atomic<bool> g_want{false};
std::mutex g_reading;
Source g_source;

bool there() {
    static const bool v = [] {
        const std::string bank = os::env("PS2_MUSIC_BANK"), list = os::env("PS2_MUSIC_FILE");
        std::FILE *f = list.empty() || bank.empty() ? nullptr : os::open(list, "rb");
        if (!f) return false;
        char line[256], name[128];
        unsigned number = 0, songs = 0;
        float gain = 1;
        while (std::fgets(line, sizeof line, f))
            if (std::sscanf(line, "%x %127s %f", &number, name, &gain) == 3 && number < 256 && gain > 0 && gain < 8) g_songs[number] = {name, gain}, ++songs;
        std::fclose(f);
        Bank b;
        const bool good = songs && g_source.open(bank) && b.open();
        std::fprintf(stderr, good ? "[music] %u songs in the list, %zu tracks in %s\n" : "[music] %u songs in the list, %zu tracks: no music of the HD Remaster in %s\n", songs, b.tracks().size(), bank.c_str());
        return good;
    }();
    return v;
}
}
}

namespace ps2 {
void set_music(bool remaster) { music::there(), music::g_want = remaster; }   // (the file is looked at here, before the game runs)
bool music_available() { return music::there(); }
}

extern "C" {   // for both sound sides (music_player.hpp)
bool music_wanted() { return ps2::music::g_want.load(std::memory_order_relaxed) && ps2::music::there(); }
bool music_bank_read(std::uint64_t at, void *to, std::size_t bytes) {
    const std::lock_guard<std::mutex> hold(ps2::music::g_reading);
    return ps2::music::g_source.read(at, to, bytes);
}
bool music_song(std::uint32_t number, const char **name, float *gain) {
    using ps2::music::g_songs;
    if (number >= g_songs.size() || g_songs[number].name.empty()) return false;
    *name = g_songs[number].name.c_str(), *gain = g_songs[number].gain;
    return true;
}
std::uint32_t *music_place(std::uint32_t number) { return &ps2::music::g_places[number & 255u]; }
void music_says(std::uint32_t number, const char *name, std::uint32_t from, bool twin) {
    std::fprintf(stderr, "[music] frame %llu: song %02X is %s, from %.1f s%s\n", static_cast<unsigned long long>(ps2::frames_run()), number, name, from / 44100.0, twin ? " (the second sound side)" : "");
}
}
