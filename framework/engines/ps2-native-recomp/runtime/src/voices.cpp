// The spoken lines of another edition of the game: Final Fantasy X with the Japanese voices of its first Japanese disc, and the texts and all the rest of the disc that plays.
//
// The game keeps every spoken line in a few large files, and an index with the place of each one: the file, its first sector there and how many it has. The editions give the same number to the
// same line. So when the game has looked a line up, it gets the place the other disc's index has for it (kMark in the file's number says that it is one of those); and when it asks where that file
// begins, it gets the sector on the other disc (disc.hpp, kBeside: those sectors are read from there). Nothing is written in the game's memory: a quick save is the same with these voices and
// without them, and they can be switched at any moment, from the next line on.
//
// A line that the other disc does not have is heard as on this one; or, where the rules say so (quiet), it is only read: the same sectors of this disc, without the sound in them, so the text
// stays up for as long as it does with the voice. The scenes added in this edition (bonus) can keep its voices (PS2_VOICES_BONUS=1, set_bonus). And where this edition says in two lines what the other one says in one (halves), the other's is cut in two, in a pause: its first part goes with
// the first line and the rest with the second (mend: each sector of a line has its number and how many are left in its header).
//
// Two kinds of speech are not read line by line. The shouts of a battle are one pack, which the game puts whole in the memory of its sound side when it starts: before one is said, the pack there
// is changed for the other disc's (or back). And a few banks of effects have a voice among their sounds (a recording played in a scene, a laugh): when the sound side reads one of those from the
// disc, it gets the same bank with only those sounds changed, made here from the two discs (instead).
//
// The films have their own sound, voices and music together, in the film's file, between its pictures. The game takes it out, and it goes to the sound chip in pieces of 256 samples: there each piece
// is known by its sum (films.sums, beside PS2_VOICES_FILE), and with it the film and the moment, and the piece of the same moment of the other disc's film is played instead (film_piece). The films
// last the same on every disc. The picture, the subtitles and the game's memory are not touched; a piece that is not known, or not read yet, is heard as on this disc.
//
// PS2_VOICES_FILE (the game's assets): where in the game's program this happens; PS2_VOICES_DISC: the image of the other disc, or the lines copied from it (the launcher's); PS2_VOICES=1: on from
// the start (the launcher's Voices; the quick menu changes it: set). PS2_VOICES_LOG=1 (tests): a line for each spoken line, and for the films. PS2_VOICES_WAIT=1 (tests, faster than the console): a
// piece of a film that is not read yet is waited for.
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ps2::voices {
namespace {

constexpr std::uint32_t kMark = 0x4000;   // added to the file's number of a line of the other disc (a disc has some 16 300 files)
constexpr std::uint32_t kHush = 0x6000;   // ... and of one of this disc that is only read

struct Place { std::uint32_t pc = 0; int reg[4] = {}; };
struct Lines { std::uint32_t group = 0, first = 0, last = 0, file = 0; };   // the lines of the areas first to last: file `file` + area of this group of files
struct Halves { std::uint32_t first = 0, second = 0, sectors = 0; };   // two lines here, one on the other disc: how many of its sectors go with the first
struct Shouts { std::uint32_t group = 0, file = 0; Place say; std::uint32_t kept = 0; };   // the pack; where one of it is said; where the game keeps the pack's place in the sound side's memory
struct Rules {
    std::vector<Place> line, found, file;   // (more than one address: the programs of the discs in other languages)
    std::vector<Shouts> shouts;
    std::uint32_t bank_group = 0, bank_index = 0, bank_file = 0;   // the banks of effects: one large file, and the first sector of each bank in it
    std::vector<std::uint32_t> banks;                              // the ones with voices among their sounds
    std::uint32_t list = 0, index_group = 0, index_file = 0;
    std::vector<Lines> lines;
    std::vector<Halves> halves;
    bool quiet = false;   // the lines the other disc does not have are only read
    std::vector<std::uint32_t> bonus;   // those of them that belong to scenes of this edition alone
    bool good() const { return !line.empty() && !found.empty() && !file.empty() && list && !lines.empty(); }
};

const Rules &rules() {
    static const Rules all = [] {
        static const char *const kRegs[32] = {"zero", "at", "v0", "v1", "a0", "a1", "a2", "a3", "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
                                              "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"};
        Rules r;
        const std::string path = os::env("PS2_VOICES_FILE");
        if (path.empty()) return r;
        std::ifstream in(os::path(path));
        for (std::string text; std::getline(in, text);) {
            std::istringstream fields(text.substr(0, text.find('#')));
            std::vector<std::string> w;
            for (std::string t; fields >> t;) w.push_back(t);
            const auto place = [&](std::size_t registers) {
                Place p;
                p.pc = static_cast<std::uint32_t>(std::strtoul(w[1].c_str(), nullptr, 16));
                for (std::size_t i = 0; i < registers; ++i)
                    for (int k = 0; k < 32; ++k)
                        if (w[2 + i] == kRegs[k]) p.reg[i] = k;
                return p;
            };
            const auto number = [&](std::size_t i) { return static_cast<std::uint32_t>(std::strtoul(w[i].c_str(), nullptr, 10)); };
            if (w.size() == 3 && w[0] == "line") r.line.push_back(place(1));
            else if (w.size() == 4 && w[0] == "found") r.found.push_back(place(2));
            else if (w.size() == 6 && w[0] == "file") r.file.push_back(place(4));
            else if (w.size() == 2 && w[0] == "list") r.list = number(1);
            else if (w.size() == 3 && w[0] == "index") r.index_group = number(1), r.index_file = number(2);
            else if (w.size() == 5 && w[0] == "lines") r.lines.push_back({number(1), number(2), number(3), number(4)});
            else if (w.size() == 4 && w[0] == "halves") r.halves.push_back({number(1), number(2), number(3)});
            else if (w.size() == 1 && w[0] == "quiet") r.quiet = true;
            else if (w.size() >= 2 && w[0] == "bonus")
                for (std::size_t i = 1; i < w.size(); ++i) r.bonus.push_back(number(i));
            else if (w.size() == 5 && w[0] == "shouts") {   // shouts <group> <file> <address> <where its place is kept>
                Shouts x{number(1), number(2), {}, static_cast<std::uint32_t>(std::strtoul(w[4].c_str(), nullptr, 16))};
                x.say.pc = static_cast<std::uint32_t>(std::strtoul(w[3].c_str(), nullptr, 16));
                r.shouts.push_back(x);
            } else if (w.size() >= 5 && w[0] == "banks") {   // banks <group> <file of the index> <file of the banks> <the ones with voices>...
                r.bank_group = number(1), r.bank_index = number(2), r.bank_file = number(3);
                for (std::size_t i = 4; i < w.size(); ++i) r.banks.push_back(number(i));
            }
        }
        if (!r.good()) std::fprintf(stderr, "[voices] %s: not complete, not used\n", path.c_str());
        return r;
    }();
    return all;
}

// A disc's own list of files: where each one begins (its first 22 bits are the sector), and the number of the first file of each group
struct Files {
    std::vector<std::uint32_t> list;
    std::vector<std::int16_t> groups;
    // the file `file` of a group; false when there is none
    bool find(std::uint32_t group, std::uint32_t file, std::uint32_t &sector, std::uint32_t &bytes) const {
        if (group >= groups.size() || groups[group] < 0) return false;
        const std::size_t k = static_cast<std::size_t>(groups[group]) + file;
        if (k + 1 >= list.size() || (list[k] & 0x800000u)) return false;   // (that bit: an empty place)
        const std::uint32_t from = list[k] & 0x3FFFFFu, to = list[k + 1] & 0x3FFFFFu, left = (list[k] >> 24) * 8;
        if (to <= from || (to - from) * disc::kSector < left) return false;
        sector = from, bytes = (to - from) * disc::kSector - left;
        return true;
    }
};
template <class Read> bool files_of(Read read, std::uint32_t at, Files &out) {
    std::uint32_t head[8] = {};   // {1, 2, its own sector, 48, the list's sector and bytes, the groups' sector and bytes}
    if (!read(std::uint64_t{at} * disc::kSector, head, sizeof head) || head[2] != at || head[3] != 48) return false;
    if (head[5] < 1024 || head[5] > (1u << 20) || head[7] < 64 || head[7] > 4096) return false;
    out.list.resize(head[5] / 4), out.groups.resize(head[7] / 2);
    return read(std::uint64_t{head[4]} * disc::kSector, out.list.data(), out.list.size() * 4) && read(std::uint64_t{head[6]} * disc::kSector, out.groups.data(), out.groups.size() * 2);
}

// The films whose sound is not the same on the other disc (films.sums; made from the discs, only sums and places). "PS2FILMS", how many; for each its number (group << 16 | file: its header; its
// pictures are the next file), how many pieces its sound has on this disc, and how many steps, and each of them: from this block of its sound on, that many pictures more than four a block (the
// other disc's film). Then, film after film, the sums of its first 32 pieces and of every eighth one from there on.
constexpr std::uint32_t kPiece = 1024, kPieces = 25, kSamples = kPieces * 512;   // bytes; pieces in a block of the other disc's film, 16-bit samples in it
struct Film {
    std::uint32_t id = 0, pieces = 0;
    std::vector<std::pair<std::uint32_t, std::int32_t>> steps;
    std::vector<std::uint32_t> sums;
    static bool summed(std::uint32_t piece) { return piece < 32 || piece % 8 == 0; }
    std::uint32_t sum(std::uint32_t piece) const { return sums[piece < 32 ? piece : 28 + piece / 8]; }
};
std::uint32_t sum_of(const std::uint8_t *piece) {
    std::uint64_t x = 0x9E3779B97F4A7C15ull;
    for (std::uint32_t i = 0; i < kPiece; i += 8) {
        std::uint64_t w;
        std::memcpy(&w, piece + i, 8);
        x = (x ^ w) * 0xD6E8FEB86659FD93ull, x ^= x >> 32;
    }
    return static_cast<std::uint32_t>(x);
}
const std::vector<Film> &films() {
    static const std::vector<Film> all = [] {
        std::vector<Film> v;
        const std::string rules = os::env("PS2_VOICES_FILE");
        const std::size_t folder = rules.find_last_of("/\\");
        const std::string path = (folder == std::string::npos ? std::string() : rules.substr(0, folder + 1)) + "films.sums";
        std::ifstream in(os::path(path), std::ios::binary);
        const std::vector<char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::size_t at = 8;
        bool good = b.size() > 12 && std::memcmp(b.data(), "PS2FILMS", 8) == 0;
        const auto u32 = [&] {
            std::uint32_t x = 0;
            if (at + 4 <= b.size()) std::memcpy(&x, &b[at], 4);
            else good = false;
            at += 4;
            return x;
        };
        for (std::uint32_t n = good ? u32() : 0; good && n && v.size() < 500; --n) {
            Film f;
            f.id = u32(), f.pieces = u32();
            for (std::uint32_t k = u32(); good && k; --k) {
                const std::uint32_t block = u32();
                f.steps.emplace_back(block, static_cast<std::int32_t>(u32()));
            }
            v.push_back(std::move(f));
        }
        for (Film &f : v)
            for (std::uint32_t p = 0; good && p < f.pieces; ++p)
                if (Film::summed(p)) f.sums.push_back(u32());
        if (!good || at != b.size()) v.clear();
        return v;
    }();
    return all;
}

struct Line { std::uint32_t area = 0, first = 0, sectors = 0; };
// The index: for each area, for each hundred, for each line its first sector (0xFFFF: no such line), and after them the end. All u16; the numbers of places count from the index's start.
std::optional<Line> look_up(const std::vector<std::uint8_t> &index, std::uint32_t number) {
    const auto u16 = [&](std::size_t at) -> std::uint32_t { return at + 2 <= index.size() ? index[at] | index[at + 1] << 8 : 0u; };
    const std::uint32_t area = number / 10000, hundred = number / 100 % 100, unit = number % 100;
    if (area >= u16(0)) return std::nullopt;
    const std::uint32_t a = u16(2 + area * 2);
    if (hundred >= u16(a)) return std::nullopt;
    const std::uint32_t h = u16(a + 2 + hundred * 2);
    if (unit >= u16(h)) return std::nullopt;
    const std::uint32_t first = u16(h + 2 + unit * 2);
    if (first == 0xFFFF) return std::nullopt;
    std::size_t after = h + 4 + unit * 2;
    while (after + 2 <= index.size() && u16(after) == 0xFFFF) after += 2;
    const std::uint32_t end = u16(after);
    return Line{area, first, end > first ? end - first : 0};
}

using Bytes = std::vector<std::uint8_t>;
struct Other {
    bool ready = false;
    Bytes index;
    std::map<std::uint32_t, std::uint32_t> files, bytes;   // group << 16 | file: its first sector on the other disc, and its bytes
    bool copy = false;                                     // (it is the launcher's copy)
    Files here;                                            // this disc's list
};
// The launcher's copy (launcher.cpp copy_voices): this, how many files, and for each its group, its number, its first sector in the copy and its bytes (u32); the index is one of them. A bank of
// effects is there as a file of its own: kBank | the group, the bank's number. So is the sound of a film, kFilm | the group, the number of its header: how many blocks, the place of each one in it
// and the end, and the blocks, each its kind (0 plain, 1 steps, 2 packed steps; unpack) and its bytes.
constexpr char kCopy[9] = "PS2VOICE";
constexpr std::uint32_t kBank = 0x8000, kFilm = 0x4000;
bool read_here(std::uint64_t offset, void *to, std::size_t size) {
    Bytes data((size + disc::kSector - 1) / disc::kSector * disc::kSector);
    if (!disc::read(static_cast<std::uint32_t>(offset / disc::kSector), static_cast<std::uint32_t>(data.size() / disc::kSector), data.data())) return false;
    std::memcpy(to, data.data(), size);
    return true;
}
bool read_there(std::uint64_t offset, void *to, std::size_t size) { return disc::read_beside(offset, to, size) == size; }
template <class Read> Bytes whole(Read read, std::uint32_t sector, std::uint32_t bytes) {
    Bytes b(bytes);
    if (!read(std::uint64_t{sector} * disc::kSector, b.data(), b.size())) b.clear();
    return b;
}
std::uint32_t word(const Bytes &b, std::size_t at) {
    std::uint32_t v = 0;
    if (at + 4 <= b.size()) std::memcpy(&v, &b[at], 4);
    return v;
}
// The banks of effects of a disc: where each one is in their file. An index of first sectors, 0xFFFFFFFF where there is no bank; one ends where the next one begins.
struct Banks {
    std::uint32_t file = 0, sectors = 0;
    std::vector<std::uint32_t> first;
    bool find(std::uint32_t bank, std::uint32_t &sector, std::uint32_t &count) const {
        if (bank >= first.size() || first[bank] == 0xFFFFFFFFu) return false;
        std::uint32_t end = sectors;
        for (const std::uint32_t f : first)
            if (f != 0xFFFFFFFFu && f > first[bank]) end = std::min(end, f);
        if (end <= first[bank] || end - first[bank] > 4096) return false;
        sector = file + first[bank], count = end - first[bank];
        return true;
    }
};
template <class Read> bool banks_of(Read read, const Files &files, Banks &out) {
    const Rules &r = rules();
    std::uint32_t s = 0, b = 0, n = 0;
    if (r.banks.empty() || !files.find(r.bank_group, r.bank_index, s, b) || !files.find(r.bank_group, r.bank_file, out.file, n) || b > (1u << 20)) return false;
    const Bytes index = whole(read, s, b);
    out.first.resize(index.size() / 4), out.sectors = n / disc::kSector;
    if (!out.first.empty()) std::memcpy(out.first.data(), index.data(), out.first.size() * 4);
    return !out.first.empty();
}

const Other &other() {
    static const Other o = [] {
        Other o;
        const Rules &r = rules();
        const std::string path = os::env("PS2_VOICES_DISC");
        if (path.empty() || !r.good()) return o;
        const auto say = [&](const char *why) { std::fprintf(stderr, "[voices] %s: %s; the lines stay those of this disc\n", path.c_str(), why); return Other{}; };
        if (!disc::open_beside(path)) return say("cannot be opened");
        const auto there = read_there;
        if (!files_of(read_here, r.list, o.here)) return say("this disc's list of files was not found");
        std::uint32_t sector = 0, bytes = 0, head[3] = {};
        if (!there(0, head, sizeof head)) return say("too short");
        if (std::memcmp(head, kCopy, 8) == 0) {
            if (head[2] > 500) return say("not a copy of the lines");
            o.copy = true;
            std::vector<std::uint32_t> list(head[2] * 4);
            if (!there(sizeof head, list.data(), list.size() * 4)) return say("not a copy of the lines");
            for (std::size_t i = 0; i + 4 <= list.size(); i += 4) {
                o.files[list[i] << 16 | list[i + 1]] = list[i + 2], o.bytes[list[i] << 16 | list[i + 1]] = list[i + 3];
                if (list[i] == r.index_group && list[i + 1] == r.index_file) sector = list[i + 2], bytes = list[i + 3];
            }
        } else {
            Files f;
            if (!files_of(there, r.list, f)) return say("not a disc of this game");
            f.find(r.index_group, r.index_file, sector, bytes);
            for (const Lines &l : r.lines)
                for (std::uint32_t a = l.first; a <= l.last; ++a) {
                    std::uint32_t s = 0, b = 0;
                    if (f.find(l.group, l.file + a, s, b)) o.files[l.group << 16 | (l.file + a)] = s;
                }
            std::uint32_t s = 0, b = 0;
            for (const Shouts &x : r.shouts)
                if (f.find(x.group, x.file, s, b)) o.files[x.group << 16 | x.file] = s, o.bytes[x.group << 16 | x.file] = b;
            for (const Film &m : films())
                for (std::uint32_t k = 0; k < 2; ++k)   // its header and its pictures
                    if (f.find(m.id >> 16, (m.id & 0xFFFFu) + k, s, b)) o.files[(kFilm << 16 | m.id) + k] = s, o.bytes[(kFilm << 16 | m.id) + k] = b;
            if (Banks all; banks_of(there, f, all))
                for (const std::uint32_t k : r.banks)
                    if (all.find(k, s, b)) o.files[(kBank | r.bank_group) << 16 | k] = s, o.bytes[(kBank | r.bank_group) << 16 | k] = b * disc::kSector;
        }
        if (bytes < 64 || bytes > 65536) return say("no index of the spoken lines");
        o.index.resize(bytes);
        if (!there(std::uint64_t{sector} * disc::kSector, o.index.data(), o.index.size())) return say("no index of the spoken lines");
        o.ready = true;
        std::fprintf(stderr, "[voices] the spoken lines of %s: %zu files, an index of %u bytes\n", path.c_str(), o.files.size(), bytes);
        return o;
    }();
    return o;
}
const Lines *lines_of(std::uint32_t area) {
    for (const Lines &l : rules().lines)
        if (area >= l.first && area <= l.last) return &l;
    return nullptr;
}

std::atomic<bool> &wanted() {
    static std::atomic<bool> v{os::env("PS2_VOICES") == "1"};
    return v;
}

std::atomic<bool> &bonus_wanted() {
    static std::atomic<bool> v{os::env("PS2_VOICES_BONUS") == "1"};
    return v;
}

// ---- the shouts
// A pack: the place of each shout in it, and then the shouts, in sectors. Each sector is a header of 48 bytes ("VS"; at 8 its number, at 12 how many are left, this one too) and blocks of 16 bytes
// of the sound chip's own format, 28 samples each. The piece of the sound side's memory the game keeps for its pack is as large as its own needs, and the Japanese one is a fifth larger: the silence most of its shouts end
// with is left out, sector by sector (what is 60 dB below the loudest moment of its shout, and only when that is not enough, a little more).
constexpr double kQuiet[] = {0.001, 0.002, 0.004, 0.008};   // -60, -54, -48, -42 dB
struct Pack {
    Bytes data;                             // as it is on the disc
    std::vector<std::uint32_t> place, sectors;
    std::vector<std::uint32_t> quiet[4];    // of each shout: how many of its last sectors are silence, for each of kQuiet
};
bool read_pack(Pack &p) {
    static constexpr int kFilter[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
    const std::uint32_t table = word(p.data, 0);
    if (table < 8 || table > 4096 || (table & 3) || p.data.size() < table) return false;
    for (std::uint32_t i = 0; i < table / 4; ++i) {
        const std::size_t from = word(p.data, i * 4), n = std::size_t{word(p.data, from + 12)};
        if (from + 48 > p.data.size() || p.data[from] != 'V' || p.data[from + 1] != 'S' || !n || from + n * disc::kSector > p.data.size()) return false;
        std::vector<double> loud(n);
        int h1 = 0, h2 = 0;
        double peak = 1;
        for (std::size_t s = 0; s < n; ++s) {
            double sum = 0;
            for (std::size_t b = 48; b < disc::kSector; b += 16) {
                const std::uint8_t *q = &p.data[from + s * disc::kSector + b];
                const int shift = std::min(q[0] & 15, 12), f = std::min(q[0] >> 4, 4);
                for (int k = 0; k < 28; ++k) {
                    const int d = ((q[2 + k / 2] >> ((k & 1) * 4)) & 15) << 12;
                    const int v = std::clamp((static_cast<std::int16_t>(d) >> shift) + ((h1 * kFilter[f][0] + h2 * kFilter[f][1] + 32) >> 6), -32768, 32767);
                    h2 = h1, h1 = v, sum += static_cast<double>(v) * v, peak = std::max(peak, std::abs(static_cast<double>(v)));
                }
            }
            loud[s] = std::sqrt(sum / ((disc::kSector - 48) / 16 * 28));
        }
        p.place.push_back(static_cast<std::uint32_t>(from)), p.sectors.push_back(static_cast<std::uint32_t>(n));
        for (int q = 0; q < 4; ++q) {
            std::uint32_t last = 0;
            while (last + 1 < n && loud[n - 1 - last] < peak * kQuiet[q]) ++last;
            p.quiet[q].push_back(last);
        }
    }
    return true;
}
Bytes to_fit(const Pack &p, std::size_t room) {   // the whole pack, or without the silence at the ends; empty: not even so
    if (p.data.size() <= room) return p.data;
    for (int q = 0; q < 4; ++q) {
        std::size_t size = p.place.size() * 4;
        for (std::size_t i = 0; i < p.place.size(); ++i) size += std::size_t{p.sectors[i] - p.quiet[q][i]} * disc::kSector;
        if (size > room) continue;
        Bytes out(p.place.size() * 4);
        for (std::size_t i = 0; i < p.place.size(); ++i) {
            const std::uint32_t at = static_cast<std::uint32_t>(out.size()), n = p.sectors[i] - p.quiet[q][i];
            std::memcpy(&out[i * 4], &at, 4);
            out.insert(out.end(), p.data.begin() + p.place[i], p.data.begin() + p.place[i] + static_cast<std::ptrdiff_t>(std::size_t{n} * disc::kSector));
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint32_t left = n - k;
                std::memcpy(&out[at + k * disc::kSector + 12], &left, 4);
            }
        }
        return out;
    }
    return {};
}
struct Packs { Pack here, there; bool good = false; };
const Packs &packs(const Shouts &x) {   // (every place that says one says one of the same pack)
    static const Packs p = [&] {
        Packs p;
        std::uint32_t s = 0, b = 0;
        const auto f = other().files.find(x.group << 16 | x.file);
        if (!other().ready || f == other().files.end() || !other().here.find(x.group, x.file, s, b)) return p;
        p.here.data = whole(read_here, s, b), p.there.data = whole(read_there, f->second, other().bytes.at(x.group << 16 | x.file));
        p.good = read_pack(p.here) && read_pack(p.there) && p.here.place.size() == p.there.place.size();
        return p;
    }();
    return p;
}
void shout(const Shouts &x, bool log) {   // the game is about to have one said: the pack in the sound side's memory has to be the wanted one
    const Packs &p = packs(x);
    if (!p.good) return;
    std::uint32_t at = 0;
    std::memcpy(&at, g_ram + (x.kept & (kRamSize - 1)), 4);
    if (!at || iop::phys(at) >= iop::kRamSize) return;
    static std::uint32_t room = 0;
    static Bytes other_pack;
    if (const std::uint32_t now = std::min(iop::kernel::room(at), iop::kRamSize - iop::phys(at)); now != room) {
        room = now, other_pack = to_fit(p.there, room);
        if (other_pack.empty()) std::fprintf(stderr, "[voices] no room for the shouts: %zu bytes, and there are %u\n", p.there.data.size(), room);
    }
    if (other_pack.empty() || p.here.data.size() > room) return;
    const bool there = wanted().load(std::memory_order_relaxed);
    const Bytes &want = there ? other_pack : p.here.data, &not_this = there ? p.here.data : other_pack;
    const std::size_t table = p.here.place.size() * 4;
    std::uint8_t *to = iop::ram_ptr(at);
    if (std::memcmp(to, want.data(), table) == 0 || std::memcmp(to, not_this.data(), table) != 0) return;   // (it is there, or the game has none there yet)
    std::memcpy(to, want.data(), want.size());
    if (log) std::fprintf(stderr, "[voices] the shouts of %s disc (%zu bytes, room for %u; frame %llu)\n", there ? "the other" : "this", want.size(), room, static_cast<unsigned long long>(frame_count()));
}

// ---- the banks of effects with voices among their sounds
// A bank ("WD"): the bytes of its samples at 4, how many sounds at 8, how many descriptions at 12; from 0x20 on the place of each sound's description (32 bytes: at 4 the first byte of its sample, at
// 8 where in the sample it goes back to when it repeats; when it does not, the first byte again), and then the samples, blocks of 16 bytes of the sound chip's own format, the last one marked (1, and
// 2 when it repeats). The same sound has the same number on both discs.
Bytes with_voices(const Bytes &a, const Bytes &b, int &changed) {   // a with the sounds that b has too, and that are not the same there, as b has them
    changed = 0;
    struct Sound { std::size_t entry = 0; std::uint32_t from = 0, again = 0; bool repeats = false; const std::uint8_t *data = nullptr; std::size_t size = 0; };
    const auto read = [](const Bytes &x, std::vector<Sound> &out) {
        const std::uint32_t sounds = word(x, 8), entries = word(x, 12);
        if (x.size() < 0x40 || x[0] != 'W' || x[1] != 'D' || !sounds || sounds > 256 || entries != sounds) return false;   // (with more descriptions than sounds: not one of these)
        std::size_t first = x.size();
        for (std::uint32_t i = 0; i < sounds; ++i)
            if (const std::uint32_t e = word(x, 0x20 + i * 4)) first = std::min<std::size_t>(first, e);
        const std::size_t samples = first + entries * 32u;
        if (first < 0x20 + sounds * 4u || samples >= x.size()) return false;
        for (std::uint32_t i = 0; i < sounds; ++i) {
            Sound s;
            s.entry = word(x, 0x20 + i * 4);
            if (s.entry) {
                if (s.entry + 32 > samples) return false;
                s.from = word(x, s.entry + 4), s.again = word(x, s.entry + 8);
                std::size_t at = samples + s.from;
                const std::size_t begin = at;
                while (at + 16 <= x.size() && !(x[at + 1] & 1)) at += 16;
                if (at + 16 > x.size()) return false;
                s.data = &x[begin], s.size = at + 16 - begin, s.repeats = (x[at + 1] & 2) != 0;
            }
            out.push_back(s);
        }
        return true;
    };
    std::vector<Sound> sa, sb;
    if (!read(a, sa) || !read(b, sb)) return {};
    std::size_t first = a.size();
    for (const Sound &s : sa)
        if (s.entry) first = std::min(first, s.entry);
    Bytes out(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(first + sa.size() * 32));
    std::map<const std::uint8_t *, std::uint32_t> put;   // (two sounds can have the same sample)
    std::uint32_t at = 0;
    Bytes samples;
    for (std::size_t i = 0; i < sa.size(); ++i) {
        if (!sa[i].entry) continue;
        const bool other = i < sb.size() && sb[i].entry && (sb[i].size != sa[i].size || std::memcmp(sb[i].data, sa[i].data, sa[i].size) != 0);
        const Sound &s = other ? sb[i] : sa[i];
        if (other) std::memcpy(&out[sa[i].entry], &b[s.entry], 32), ++changed;
        const auto p = put.find(s.data);
        std::uint32_t from = at;
        if (p != put.end()) from = p->second;
        else put[s.data] = at, samples.insert(samples.end(), s.data, s.data + s.size), at += static_cast<std::uint32_t>(s.size);
        const std::uint32_t again = s.repeats || s.again != s.from ? s.again : from;
        std::memcpy(&out[sa[i].entry + 4], &from, 4), std::memcpy(&out[sa[i].entry + 8], &again, 4);
    }
    samples.resize((samples.size() + 63) / 64 * 64);
    const std::uint32_t size = static_cast<std::uint32_t>(samples.size());
    std::memcpy(&out[4], &size, 4);
    out.insert(out.end(), samples.begin(), samples.end());
    return out;
}
// ---- the films
// The sound of a film comes in blocks between its pictures. A picture's bytes: 16 of its own (the first word: how many bytes of picture follow), the picture, and what is left: a block, or nothing (a
// first word of 0). A block: 16 bytes (its kind: 0x40 steps, 0x51 packed steps, anything above 0xFF plain samples; and how many bytes) and then its samples, 256 of the left, 256 of the right, and so
// on. The first Japanese disc has more behind them, the same sound for a receiver (AC-3): not used.
// Steps: each sample is the one before it (the left's last one before the right's first) and a step more: 7 bits in a byte with its top bit on, or 15 bits in two bytes. Packed: the game's own LZ.
bool unpack_lz(const std::uint8_t *p, std::size_t size, Bytes &out) {
    if (size < 5 || (p[0] != 1 && p[0] != 2)) return false;
    const bool two = p[0] == 2;
    std::uint32_t whole = 0;
    std::memcpy(&whole, p + 1, 4);
    out.clear();
    if (whole > (1u << 20)) return false;
    for (std::size_t i = 5;;) {
        if (i >= size) return false;
        const std::uint32_t c = p[i++];
        if (c & 0x80u) {
            if (i >= size) return false;
            const std::uint32_t low = p[i++], length = (two ? (c >> 4) & 7u : (c >> 3) & 15u) + 3;
            const std::size_t back = ((c & (two ? 15u : 7u)) << 8 | low) + 1;
            for (std::uint32_t k = 0; k < length; ++k) out.push_back(out.size() >= back ? out[out.size() - back] : std::uint8_t{0});
        } else if (!c) {
            break;
        } else if (c < 0x7E) {
            if (i + c > size) return false;
            out.insert(out.end(), p + i, p + i + c), i += c;
        } else {
            const std::size_t need = c == 0x7E ? 2 : 3;
            if (i + need > size) return false;
            out.insert(out.end(), c == 0x7E ? p[i] + 4u : p[i] | static_cast<std::uint32_t>(p[i + 1]) << 8, p[i + need - 1]), i += need;
        }
        if (out.size() > whole) return false;
    }
    return out.size() == whole;
}
using Block = std::vector<std::int16_t>;
bool unpack(std::uint32_t kind, const std::uint8_t *p, std::size_t size, Block &out) {   // 0 plain, 1 steps, 2 packed steps
    out.assign(kSamples, 0);
    if (kind == 0) {
        if (size < kSamples * 2) return false;
        std::memcpy(out.data(), p, kSamples * 2);
        return true;
    }
    Bytes steps;
    if (kind == 2) {
        if (!unpack_lz(p, size, steps)) return false;
        p = steps.data(), size = steps.size();
    }
    std::uint32_t n = 0;
    int now = 0;
    for (std::size_t i = 0; i < size && n < kSamples; ++n) {
        int step = p[i++];
        if (step & 0x80) {
            step = (step & 0x7F) - ((step & 0x40) << 1);
        } else {
            if (i >= size) return false;
            step = step << 8 | p[i++];
            if (step & 0x4000) step -= 0x8000;
        }
        now += step, out[n] = static_cast<std::int16_t>(now);
    }
    return n == kSamples;
}

// Reads and unpacks the sound of the film that plays, a few seconds ahead of it, on a thread of its own: the game never waits for it.
class Reel {
public:
    static constexpr std::uint32_t kAhead = 30;   // blocks: four seconds
    void want(int film, std::uint32_t block) {
        {
            const std::lock_guard<std::mutex> lock(lock_);
            if (film == film_ && block == block_) return;
            if (film != film_)
                for (Slot &s : slots_) s.block = kNone;
            film_ = film, block_ = block;
            if (!running_) running_ = true, std::thread([this] { loop(); }).detach();   // (never ends: the object is never destroyed)
        }
        asked_.notify_all();
    }
    bool take(int film, std::uint32_t piece, std::uint8_t *to, bool wait) {
        const std::uint32_t block = piece / kPieces;
        want(film, block);
        std::unique_lock<std::mutex> lock(lock_);
        const Slot &s = slots_[block % kSlots];
        if (wait) done_.wait_for(lock, std::chrono::seconds(20), [&] { return s.block == block; });
        if (s.block != block || !s.good) return false;
        std::memcpy(to, s.data.data() + piece % kPieces * 512, kPiece);
        return true;
    }
private:
    static constexpr std::uint32_t kSlots = 32, kNone = 0xFFFFFFFFu;
    struct Slot { std::uint32_t block = kNone; bool good = false; Block data; };
    std::mutex lock_;
    std::condition_variable asked_, done_;
    Slot slots_[kSlots];
    int film_ = -1;
    std::uint32_t block_ = 0;
    bool running_ = false;
    // (the thread's own) the film whose places are known: for each picture or block where it begins
    int placed_ = -1;
    std::uint64_t base_ = 0;
    std::vector<std::uint64_t> places_;

    bool place(int film) {
        placed_ = film, places_.clear();
        const std::uint32_t key = kFilm << 16 | films()[static_cast<std::size_t>(film)].id;
        const auto h = other().files.find(key);
        if (h == other().files.end()) return false;
        const std::uint64_t from = std::uint64_t{h->second} * disc::kSector;
        const std::uint32_t size = other().bytes.at(key);
        if (other().copy) {
            std::uint32_t n = 0;
            if (!read_there(from, &n, 4) || !n || n > 100000 || size / 4 < n + 2) return false;
            std::vector<std::uint32_t> at(n + 1);
            if (!read_there(from + 4, at.data(), at.size() * 4)) return false;
            base_ = from;
            for (const std::uint32_t a : at) {
                if (a > size || (!places_.empty() && a < places_.back())) return places_.clear(), false;
                places_.push_back(a);
            }
            return true;
        }
        const auto d = other().files.find(key + 1);
        if (d == other().files.end() || size > (1u << 20)) return false;
        Bytes head(size);
        if (!read_there(from, head.data(), head.size())) return false;
        base_ = std::uint64_t{d->second} * disc::kSector;
        std::uint64_t at = 0;
        places_.push_back(0);
        for (std::size_t i = 128; i + 4 <= head.size(); i += 4) {   // (after two tables of 64 bytes: the size of each picture, and a 0)
            const std::uint32_t n = word(head, i);
            if (!n) break;
            places_.push_back(at += n);
        }
        return places_.size() > 1;
    }
    bool read(int film, std::uint32_t block, Block &out) {
        if (placed_ != film && !place(film)) return false;
        if (places_.empty()) return false;
        std::size_t k = block;
        if (!other().copy) {   // the picture it is with
            std::int64_t picture = std::int64_t{block} * 4;
            std::int32_t more = 0;
            for (const auto &[from, m] : films()[static_cast<std::size_t>(film)].steps)
                if (block >= from) more = m;
            if ((picture += more) < 0) return false;
            k = static_cast<std::size_t>(picture);
        }
        if (k + 1 >= places_.size() || places_[k + 1] - places_[k] > (4u << 20)) return false;
        Bytes b(static_cast<std::size_t>(places_[k + 1] - places_[k]));
        if (b.size() < 4 || !read_there(base_ + places_[k], b.data(), b.size())) return false;
        if (other().copy) return unpack(word(b, 0), b.data() + 4, b.size() - 4, out);
        const std::size_t sound = std::size_t{word(b, 0)} + 16;
        if (sound + 16 >= b.size()) return false;
        const std::uint32_t kind = word(b, sound), size = word(b, sound + 4);
        const std::size_t rest = b.size() - sound - 16;
        if (kind > 0xFF) return unpack(0, &b[sound + 16], rest, out);
        return (kind & 0x40u) && unpack(kind & 0x11u ? 2 : 1, &b[sound + 16], kind & 0x11u ? rest : std::min<std::size_t>(rest, size), out);
    }
    void loop() {
        std::unique_lock<std::mutex> lock(lock_);
        for (;;) {
            std::uint32_t block = kNone;
            for (std::uint32_t b = block_; film_ >= 0 && b < block_ + kAhead && block == kNone; ++b)
                if (slots_[b % kSlots].block != b) block = b;
            if (block == kNone) { asked_.wait(lock); continue; }
            const int film = film_;
            lock.unlock();
            Block data;
            const bool good = read(film, block, data);
            lock.lock();
            if (film == film_ && block >= block_ && block < block_ + kAhead) {
                Slot &s = slots_[block % kSlots];
                s.block = block, s.good = good, s.data.swap(data);
            }
            done_.notify_all();
        }
    }
};
Reel &reel() {
    static Reel *const r = new Reel;   // (never destroyed: its thread may be reading as the program ends)
    return *r;
}
std::vector<std::pair<std::uint32_t, int>> g_film_heads;   // the first sector of each film's header on this disc, and the film
void find_films() {
    if (!other().ready) return;
    std::uint32_t s = 0, b = 0;
    for (std::size_t i = 0; i < films().size(); ++i)
        if (other().files.count(kFilm << 16 | films()[i].id) && other().here.find(films()[i].id >> 16, films()[i].id & 0xFFFFu, s, b)) g_film_heads.emplace_back(s, static_cast<int>(i));
    std::fprintf(stderr, "[voices] the films: %zu with the sound of the other disc\n", g_film_heads.size());
}

struct Bank { std::uint32_t sector = 0; Bytes data; };   // its first sector on this disc, and what is read there
std::vector<Bank> g_banks;
void make_banks() {
    const Rules &r = rules();
    Banks here;
    if (r.banks.empty() || !other().ready || !banks_of(read_here, other().here, here)) return;
    int sounds = 0;
    for (const std::uint32_t k : r.banks) {
        const std::uint32_t key = (kBank | r.bank_group) << 16 | k;
        const auto f = other().files.find(key);
        std::uint32_t s = 0, n = 0;
        if (f == other().files.end() || !here.find(k, s, n)) continue;
        int changed = 0;
        Bank b{s, with_voices(whole(read_here, s, n * disc::kSector), whole(read_there, f->second, other().bytes.at(key)), changed)};
        if (changed) sounds += changed, g_banks.push_back(std::move(b));
    }
    std::sort(g_banks.begin(), g_banks.end(), [](const Bank &x, const Bank &y) { return x.sector < y.sector; });
    std::fprintf(stderr, "[voices] %zu banks of effects with voices: %d sounds of the other disc\n", g_banks.size(), sounds);
}
// (disc.cpp asks for every read: true, it was one of those banks) The sound side reads a bank from its first sector on, piece after piece, as many as its own beginning says it has.
bool instead(std::uint32_t sector, std::uint32_t count, void *out) {
    for (const auto &[head, film] : g_film_heads)   // a film is about to start: its sound is read now
        if (head >= sector && head < sector + count && wanted().load(std::memory_order_relaxed)) reel().want(film, 0);
    thread_local const Bank *in = nullptr;
    thread_local std::uint32_t next = 0;
    if (!in || sector != next || std::size_t{sector - in->sector} * disc::kSector >= in->data.size()) {
        in = nullptr;
        if (!wanted().load(std::memory_order_relaxed)) return false;
        const auto b = std::lower_bound(g_banks.begin(), g_banks.end(), sector, [](const Bank &x, std::uint32_t s) { return x.sector < s; });
        if (b == g_banks.end() || b->sector != sector) return false;
        in = &*b;
    }
    next = sector + count;
    const std::size_t from = std::size_t{sector - in->sector} * disc::kSector, want = std::size_t{count} * disc::kSector, have = std::min(want, in->data.size() - from);
    std::memcpy(out, &in->data[from], have), std::memset(static_cast<std::uint8_t *>(out) + have, 0, want - have);
    return true;
}
void prepare() {   // once, at the first file the game asks for
    static const bool done = [] {
        if (!rules().good() || os::env("PS2_VOICES_DISC").empty()) return true;
        make_banks();
        find_films();
        if (!rules().shouts.empty()) packs(rules().shouts[0]);
        if (!g_banks.empty() || !g_film_heads.empty()) disc::g_instead = instead;
        return true;
    }();
    static_cast<void>(done);
}
// (a game that starts from a quick save made in the middle of one of these lines reads on in the other disc before it looks anything up: disc.cpp asks for it then)
// What the game gets of the lines that are not as they are on a disc. A sector: a header of 48 bytes ("VS"; at 8 its number in the line, at 12 how many are left, this one too; from 32 on the last
// block of the one before it) and blocks of 16 bytes, the second one its flags
void mend(std::uint32_t sector, std::uint32_t count, void *data) {
    std::uint8_t *b = static_cast<std::uint8_t *>(data);
    if (sector >= disc::kAgain) {   // no sound: blocks of nothing, with their flags
        for (std::uint32_t s = 0; s < count; ++s, b += disc::kSector) {
            if (b[0] != 'V' || b[1] != 'S') continue;
            std::memset(b + 32, 0, 16);
            for (std::uint32_t at = 48; at < disc::kSector; at += 16) b[at] = 0, std::memset(b + at + 2, 0, 14);
        }
        return;
    }
    struct Cut { std::uint32_t first, at, end; };   // on the other disc: the line's first sector, its second half's, and the one after its last
    static const std::vector<Cut> cuts = [] {
        std::vector<Cut> v;
        for (const Halves &h : rules().halves) {
            const auto l = look_up(other().index, h.first);
            const Lines *in = l ? lines_of(l->area) : nullptr;
            const auto f = in ? other().files.find(in->group << 16 | (in->file + l->area)) : other().files.end();
            if (f != other().files.end() && h.sectors < l->sectors) v.push_back({disc::kBeside + f->second + l->first, disc::kBeside + f->second + l->first + h.sectors, disc::kBeside + f->second + l->first + l->sectors});
        }
        return v;
    }();
    for (const Cut &c : cuts) {
        if (sector >= c.end || sector + count <= c.first) continue;
        for (std::uint32_t s = std::max(sector, c.first); s < std::min(sector + count, c.end); ++s) {
            std::uint8_t *q = b + std::size_t{s - sector} * disc::kSector;
            const std::uint32_t number = s < c.at ? s - c.first : s - c.at, left = s < c.at ? c.at - s : c.end - s;
            std::memcpy(q + 8, &number, 4), std::memcpy(q + 12, &left, 4);
            if (s == c.at) std::memset(q + 32, 0, 16);
            if (s + 1 == c.at) q[disc::kSector - 16] = 0, std::memset(q + disc::kSector - 14, 0, 14);   // (a line ends with a block of nothing)
        }
    }
}
const bool g_asked = (disc::g_open_beside = prepare, disc::g_mend = mend, true);

std::uint32_t get(const Cpu &c, int reg) { return c.r[reg].w[0]; }
void put(Cpu &c, int reg, std::uint32_t v) { c.r[reg].w[0] = v, c.r[reg].w[1] = static_cast<std::uint32_t>(static_cast<std::int32_t>(v) >> 31); }   // (sign extended, as the instructions leave it)

}

// (the window's thread asks this one, for its menu: no disc is read here)
bool offered() {
    static const bool v = rules().good() && !os::env("PS2_VOICES_DISC").empty();
    return v;
}
bool on() { return offered() && wanted().load(std::memory_order_relaxed); }
void set(bool on) {
    if (wanted().exchange(on) != on) std::fprintf(stderr, "[voices] the spoken lines are those of %s disc from now on\n", on ? "the other" : "this");
}

// (the sound chip asks, always on the same thread) Which film it is, and which piece of it, is known from the sums; from then on the pieces are counted, and looked at again at every eighth one.
const std::uint8_t *film_piece(const std::uint8_t *piece, std::uint8_t *room) {
    static const bool offered_here = offered() && !films().empty();
    if (!offered_here) return nullptr;
    prepare();   // (a game that starts from a quick save made in the middle of a film)
    if (g_film_heads.empty()) return nullptr;
    struct Moment { int film; std::uint32_t piece; };
    static const std::unordered_map<std::uint32_t, Moment> known = [] {
        std::unordered_map<std::uint32_t, Moment> m;
        for (const auto &[head, f] : g_film_heads) {
            const Film &film = films()[static_cast<std::size_t>(f)];
            for (std::uint32_t p = 0; p < film.pieces; ++p)
                if (Film::summed(p))
                    if (const auto [at, fresh] = m.try_emplace(film.sum(p), Moment{f, p}); !fresh) at->second.film = -1;   // (silence, or a sound two films share: it says nothing)
        }
        return m;
    }();
    static const bool log = !os::env("PS2_VOICES_LOG").empty(), wait = os::env("PS2_VOICES_WAIT") == "1";
    static int film = -1;
    static std::uint32_t at = 0;
    static bool there = false;   // the last piece was the other disc's
    static std::uint32_t swapped = 0, missed = 0;
    if (film >= 0 && (at >= films()[static_cast<std::size_t>(film)].pieces || (Film::summed(at) && sum_of(piece) != films()[static_cast<std::size_t>(film)].sum(at)))) {
        if (log) std::fprintf(stderr, "[voices] film %u/%u left at piece %u of %u: %u of the other disc, %u not there (frame %llu)\n", films()[static_cast<std::size_t>(film)].id >> 16, films()[static_cast<std::size_t>(film)].id & 0xFFFFu, at,
                              films()[static_cast<std::size_t>(film)].pieces, swapped, missed, static_cast<unsigned long long>(frame_count()));
        film = -1;
    }
    if (film < 0) {
        const auto k = known.find(sum_of(piece));
        if (k != known.end() && k->second.film >= 0) {
            film = k->second.film, at = k->second.piece, swapped = missed = 0;
            if (log) std::fprintf(stderr, "[voices] film %u/%u from piece %u on (frame %llu)\n", films()[static_cast<std::size_t>(film)].id >> 16, films()[static_cast<std::size_t>(film)].id & 0xFFFFu, at, static_cast<unsigned long long>(frame_count()));
        }
    }
    bool now = false;
    if (film >= 0) {
        if (wanted().load(std::memory_order_relaxed)) now = reel().take(film, at, room, wait), ++(now ? swapped : missed);
        ++at;
    }
    if (now == there) return now ? room : nullptr;
    // from one to the other through this piece, without a click
    std::int16_t a[512], b[512];
    std::memcpy(a, piece, kPiece);
    if (now || (film >= 0 && reel().take(film, at - 1, room, false))) std::memcpy(b, room, kPiece);
    else std::memset(b, 0, kPiece);
    for (int i = 0; i < 512; ++i) {
        const int in = i % 256;
        const int mixed = now ? (a[i] * (255 - in) + b[i] * in) / 255 : (b[i] * (255 - in) + a[i] * in) / 255;
        b[i] = static_cast<std::int16_t>(std::clamp(mixed, -32768, 32767));
    }
    std::memcpy(room, b, kPiece);
    there = now;
    return room;
}

bool bonus() { return bonus_wanted().load(std::memory_order_relaxed); }
void set_bonus(bool on) { bonus_wanted().store(on, std::memory_order_relaxed); }

bool at(Cpu &c, std::uint32_t pc) {
    const Rules &r = rules();
    static const bool log = !os::env("PS2_VOICES_LOG").empty();
    static std::uint32_t number = 0;   // of the line the game is looking for (it goes from one of these places to the next without a stop)
    prepare();
    for (const Shouts &x : r.shouts)
        if (x.say.pc == pc) {
            shout(x, log);
            return true;
        }
    for (const Place &p : r.line)
        if (p.pc == pc) {
            number = get(c, p.reg[0]);
            return true;
        }
    for (const Place &p : r.found)
        if (p.pc == pc) {
            if (log) std::fprintf(stderr, "[voices] line %u: file %u, sector %u, %u long", number, get(c, p.reg[0]) >> 16, get(c, p.reg[0]) & 0xFFFFu, get(c, p.reg[1]));
            if (on() && other().ready) {
                const auto h = std::find_if(r.halves.begin(), r.halves.end(), [&](const Halves &x) { return x.first == number || x.second == number; });
                const auto l = look_up(other().index, h == r.halves.end() ? number : h->first);
                const Lines *in = l ? lines_of(l->area) : nullptr;
                if (in && other().files.count(in->group << 16 | (in->file + l->area))) {
                    std::uint32_t first = l->first, sectors = l->sectors;
                    if (h != r.halves.end() && h->sectors < sectors) number == h->first ? (void)(sectors = h->sectors) : (void)(first += h->sectors, sectors -= h->sectors);
                    put(c, p.reg[0], (kMark + l->area) << 16 | first), put(c, p.reg[1], sectors);
                    if (log) std::fprintf(stderr, "; from the other disc: sector %u, %u long", first, sectors);
                } else if (!l && r.quiet && get(c, p.reg[0]) >> 16 < 100 && !(bonus() && std::find(r.bonus.begin(), r.bonus.end(), number) != r.bonus.end())) {
                    put(c, p.reg[0], get(c, p.reg[0]) + (kHush << 16));
                    if (log) std::fprintf(stderr, "; not on the other disc: only read");
                }
            }
            if (log) std::fprintf(stderr, " (frame %llu)\n", static_cast<unsigned long long>(frame_count()));
            return true;
        }
    for (const Place &p : r.file)
        if (p.pc == pc) {   // the sector of a file; the place of its entry in the list; the list; what the game adds to every sector
            std::uint32_t k = (get(c, p.reg[1]) - get(c, p.reg[2])) / 4;
            if (k < kMark || k >= kMark * 2 + kHush || !other().ready) return true;
            for (const Lines &l : r.lines) {   // one of this disc that is only read: where its file begins here, from kAgain on
                if (k < kHush || l.group >= other().here.groups.size()) break;
                const std::uint32_t file = k - kHush - static_cast<std::uint32_t>(other().here.groups[l.group]);
                std::uint32_t sector = 0, bytes = 0;
                if (file >= l.file + l.first && file <= l.file + l.last && other().here.find(l.group, file, sector, bytes)) {
                    put(c, p.reg[0], disc::kAgain + sector - get(c, p.reg[3]));
                    return true;
                }
            }
            k -= kMark;
            for (const Lines &l : r.lines) {
                if (l.group >= other().here.groups.size()) continue;
                const std::uint32_t file = k - static_cast<std::uint32_t>(other().here.groups[l.group]);
                const auto f = other().files.find(l.group << 16 | file);
                if (file < 100 && file >= l.file + l.first && f != other().files.end()) {
                    put(c, p.reg[0], disc::kBeside + f->second - get(c, p.reg[3]));
                    return true;
                }
            }
            return true;
        }
    return false;
}

}
