#include "../ipu/film_reader.hpp"
#include "kernel.hpp"
#include "sif.hpp"

#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

#include "ps2/scene.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

namespace ps2::iop {
// libs.cpp: a guest size that reaches past the end of memory is said there (rate-limited).
void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *outcome);
}

namespace ps2::iop::kernel {

namespace {

// A read the EE asks for is cut to the sectors that reach the end of the memory it goes to (the last one may be partial, as before),
// so a bad count does not ask the host for a buffer of up to 8 TB: up to the end of EE memory, or 2 MiB for the IOP (mirrored).
std::uint32_t ee_sectors(std::uint32_t dst, std::uint32_t count) {
    const std::uint32_t most = (ps2::kRamSize - (dst & (ps2::kRamSize - 1)) + disc::kSector - 1) / disc::kSector;
    if (count <= most) return count;
    bad_span("cdvdfsv read to EE", dst, std::uint64_t{count} * disc::kSector, "cut at the end of EE memory");
    return most;
}

std::uint32_t iop_sectors(std::uint32_t dst, std::uint32_t count) {
    constexpr std::uint32_t kMost = kRamSize / disc::kSector;
    if (count <= kMost) return count;
    bad_span("cdvdfsv read to IOP", dst, std::uint64_t{count} * disc::kSector, "cut to 2 MiB");
    return kMost;
}

// A name in EE memory, read byte by byte round the 32 MiB and at most `limit` long, so one without its 0 cannot run past g_ram.
std::string ee_text(std::uint32_t a, std::size_t limit) {
    std::string s;
    for (std::size_t i = 0; i < limit; ++i) {
        const char ch = static_cast<char>(ps2::g_ram[(a + i) & (ps2::kRamSize - 1)]);
        if (!ch) break;
        s += ch;
    }
    return s;
}

std::uint32_t ee32(std::uint32_t a) { return load<std::uint32_t>(ps2::g_ram + (a & (ps2::kRamSize - 1))); }
void set_ee32(std::uint32_t a, std::uint32_t v) { store<std::uint32_t>(ps2::g_ram + (a & (ps2::kRamSize - 1)), v); }

std::uint8_t bcd(int v) { return static_cast<std::uint8_t>(((v / 10) << 4) | (v % 10)); }

bool g_streaming = false;
std::uint32_t g_stream_pos = 0;
// The stream buffer the game set up with sceCdStInit (ps2sdk cdvdstm.c, command 5: the buffer's size in sectors and its number of banks);
// not part of a save state (0 after loading one: sceCdStStat then answers kStreamBufferDefault until the game sets the stream up again).
std::uint32_t g_stream_buffer = 0;
std::uint32_t g_stream_banks = 0;
// Films (Final Fantasy X): a film is one header sector, then its frames, read on with plain sceCdRead (~450 sectors at a time) into EE
// memory. The header starts with the MPEG default intra quantiser matrix (08 10 13 16 1A 1B 1D 22 ...) and the non-intra one (64 bytes
// each), then from byte 0x80 the size of each frame in bytes (u32, 0 after the last). The game's player stops at the first 0.
// The film skip (skip_film, the window's Triangle twice) writes 0 into the header's sizes after the frame being shown, so the player
// ends the film as at its real end. PS2_FILM_FILE (the game's assets/film/film.txt) says where the game keeps the frame it shows
// ("index u32 0x30D40C") and the number of frames it counts to ("total u32 0x307DC4", set to the last frame kept); without the index
// the sizes are cut after the frames already read from the disc.
std::atomic<bool> g_skip_film{false};
// After a skip the scene does not go on at once: Final Fantasy X's script waits for the time the film would have lasted (the 3D scene
// behind it shows meanwhile, still or slow: ~4 s for the airship film skipped half way). The vblank at which the film would have
// ended (its frames left, two vblanks each), for the window to run the game fast until then (film_skip_until).
std::atomic<std::uint64_t> g_film_skip_until{0};
std::atomic<std::uint64_t> g_film_frame{0};   // the frame of the last read of a film (0: none yet)
std::uint32_t g_film_next = 0;                // the sector after the last read of the film
std::uint32_t g_film_header = 0;              // where the game read the film's header (EE address)
std::atomic<std::uint32_t> g_film_serial{0}; // films started (header reads) so far
std::atomic<std::uint64_t> g_film_name{0};    // of the film that plays: made from the sizes of its pictures, which its header says (ipu/film_reader.hpp)
std::uint64_t g_film_started = 0;              // the frame of the last header read
bool g_film_find = false;                      // a state was loaded: look for a film's header in memory at the next large read
std::uint32_t g_film_index_then = 0;           // the game's film frame counter at that read (a count left from before)
std::uint64_t g_film_read = 0;                // bytes of the film's frames read so far
constexpr std::uint64_t kFilmGap = 200;       // frames without a read of the film after which no film is playing
constexpr std::uint32_t kFilmSizes = 0x80;
std::uint32_t g_film_max_frames = 0;           // room for frame sizes in the header the game read (one sector or more: long films have up to ~41)
constexpr std::uint32_t kFilmHeaderMost = 64;  // sectors
// (tests: a frame, or several with commas; a film skipped in play is not in the pad recording)
std::uint64_t skip_at(std::size_t which) {
    static const std::vector<std::uint64_t> at = [] {
        std::vector<std::uint64_t> list;
        const char *v = std::getenv("PS2_FILM_SKIP_AT");
        while (v && *v) {
            char *end = nullptr;
            const std::uint64_t one = std::strtoull(v, &end, 10);
            if (end == v) break;
            if (one) list.push_back(one);
            v = *end == ',' ? end + 1 : end;
        }
        return list;
    }();
    return which < at.size() ? at[which] : 0;
}
// PS2_FILM_FILE: "index u32 <address>" (the frame of the film shown) and "total u32 <address>" (the film's number of frames, which
// the game's player counts to); 0 when not given
// The film's player, to end the film at once on a skip (2026-12-19: Final Fantasy X's scene otherwise waited the rest of the film's
// time, minutes for Zanarkand's film skipped early): "player u32 <address>" holds the address of the player's block, and the other
// lines are offsets into it. "clock": the player's count of the film's frames (it goes on with the time, two vblanks a frame, also
// after a skip); "seen": that count at the last vblank; "stall": vblanks the count has stood still; "limit": the stall at which the
// player gives the film up and ends it, as at its end (FFX 0x157B34: 600 vblanks); "count": the film's frames (checked against the
// header); "flags" and "ended": the player's flags and the bit it sets when it ends a film. The skip makes the count stand still for the
// player's own check (seen = clock, stall = limit) until the ended bit shows.
struct FilmPlaces {
    std::uint32_t index = 0, total = 0;
    std::uint32_t player = 0, clock = 0, seen = 0, stall = 0, limit = 0, count = 0, flags = 0, ended = 0;
};
const FilmPlaces &film_places() {
    static const FilmPlaces at = [] {
        FilmPlaces out;
        const char *path = std::getenv("PS2_FILM_FILE");
        if (!path || !*path) return out;
        std::FILE *f = std::fopen(path, "r");
        if (!f) return out;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            char word[32] = {}, size[8] = {};
            unsigned long address = 0;
            if (std::sscanf(line, "%31s %7s %lx", word, size, &address) != 3) continue;
            if (std::strcmp(word, "index") == 0) out.index = static_cast<std::uint32_t>(address);
            if (std::strcmp(word, "total") == 0) out.total = static_cast<std::uint32_t>(address);
            const auto v = static_cast<std::uint32_t>(address);
            if (std::strcmp(word, "player") == 0) out.player = v;
            if (std::strcmp(word, "clock") == 0) out.clock = v;
            if (std::strcmp(word, "seen") == 0) out.seen = v;
            if (std::strcmp(word, "stall") == 0) out.stall = v;
            if (std::strcmp(word, "limit") == 0) out.limit = v;
            if (std::strcmp(word, "count") == 0) out.count = v;
            if (std::strcmp(word, "flags") == 0) out.flags = v;
            if (std::strcmp(word, "ended") == 0) out.ended = v;
        }
        std::fclose(f);
        std::fprintf(stderr, "[film] frame shown at 0x%06X, frames of the film at 0x%06X (%s)\n", out.index, out.total, path);
        return out;
    }();
    return at;
}
bool film_header(const std::uint8_t *d);
// After a state load: the header of the film being played, if one is in memory (a film read the header into EE memory before the
// state was saved). The sizes must look like a film's: 1..480 frames, each 64 bytes to 1 MB.
std::uint32_t film_find() {
    static const std::uint8_t kIntra[8] = {0x08, 0x10, 0x13, 0x16, 0x1A, 0x1B, 0x1D, 0x22};
    for (std::uint32_t at = 0; at + disc::kSector <= ps2::kRamSize; at += 16) {
        if (std::memcmp(ps2::g_ram + at, kIntra, 8) != 0) continue;
        std::uint32_t n = 0, frames = 0;
        bool ok = true;
        const std::uint32_t room = std::min<std::uint32_t>((kFilmHeaderMost * disc::kSector - kFilmSizes) / 4, (ps2::kRamSize - at - kFilmSizes) / 4);
        for (; frames < room; ++frames) {
            std::memcpy(&n, ps2::g_ram + at + kFilmSizes + frames * 4, 4);
            if (!n) break;
            if (n < 64 || n > (1u << 20)) { ok = false; break; }
        }
        if (ok && frames > 0) {
            g_film_max_frames = frames + 1;
            return at;
        }
    }
    return 0;
}
bool film_header(const std::uint8_t *d) {
    static const std::uint8_t kIntra[8] = {0x08, 0x10, 0x13, 0x16, 0x1A, 0x1B, 0x1D, 0x22};
    if (std::memcmp(d, kIntra, 8) != 0) return false;
    std::uint32_t first = 0;
    std::memcpy(&first, d + kFilmSizes, 4);
    return first != 0;
}
constexpr std::uint32_t kStreamBufferDefault = 16;

// sceCdStStat of a full buffer. cdvdstm.c fills one bank after the other and never the bank the reader is in, so a full buffer holds all
// banks but one: (banks - 1) times the sectors of a bank.
std::uint32_t stream_full() {
    if (!g_stream_buffer) return kStreamBufferDefault;
    if (g_stream_banks < 2) return g_stream_buffer;
    return (g_stream_banks - 1) * (g_stream_buffer / g_stream_banks);
}

std::uint64_t delay(std::uint32_t sectors) {
#ifndef PS2_TWIN_SIDE
    if (scene::skipping()) return usec_to_cycles(kSkipReadUsec);
#endif
    return usec_to_cycles(400) + static_cast<std::uint64_t>(sectors) * usec_to_cycles(200);
}

void read_to_ee(std::uint32_t sector, std::uint32_t count, std::uint32_t dst) {
    const std::uint32_t at = dst & (ps2::kRamSize - 1);
    const std::size_t size = static_cast<std::size_t>(count) * disc::kSector, fits = std::min<std::size_t>(size, ps2::kRamSize - at);
    if (fits < size || !disc::read_ahead(sector, count, ps2::g_ram + at)) {
        std::vector<std::uint8_t> data(size);
        disc::read(sector, count, data.data());
        std::memcpy(ps2::g_ram + at, data.data(), fits);
    }
    ps2::watch_span(at, static_cast<std::uint32_t>(fits), "cdvd:read");
}

}

std::uint32_t film_serial() { return g_film_serial.load(); }   // changes when a film starts
std::uint64_t film_name() { return g_film_name.load(); }       // 0: none so far
namespace {
void name_film(std::uint32_t header) {   // (EE address)
    std::vector<std::uint32_t> sizes;
    for (std::uint32_t i = 0, n = 0; i < g_film_max_frames && header + kFilmSizes + i * 4 + 4 <= ps2::kRamSize; ++i) {
        std::memcpy(&n, ps2::g_ram + header + kFilmSizes + i * 4, 4);
        if (!n) { g_film_name = ps2::ipu::film_name(sizes.data(), sizes.size()); return; }
        sizes.push_back(n);
    }
    g_film_name = 0;
}
}
std::uint64_t film_skip_until() { return g_film_skip_until.exchange(0); }   // (see g_film_skip_until) taken once, 0: none
bool film_streaming();
// the film's pictures are on the screen: its frame counter (PS2_FILM_FILE index) has started, or ~1.5 s after its header without one
bool film_on_screen() {
    if (!film_streaming()) return false;
    if (const std::uint32_t index = film_places().index; index && index + 4 <= ps2::kRamSize) {
        std::uint32_t shown = 0;
        std::memcpy(&shown, ps2::g_ram + index, 4);
        return shown != g_film_index_then && shown >= 1 && shown <= 25;   // counting this film's pictures (not a count left from before)
    }
    return ps2::frames_run() - g_film_started > 75;
}
bool film_streaming() {
    const std::uint64_t at = g_film_frame.load();
    return at && !g_skip_film.load() && ps2::frames_run() - at < kFilmGap;
}
std::uint64_t g_film_rest = 0;          // vblanks the skipped film still had (for the fast run, if the player does not end it)
std::uint32_t g_film_end_tries = 0;
std::uint32_t g_film_frames = 0;     // the skipped film's frames   // vblanks left to hold the player's count still after a skip (0: not doing it)
// the player's block (PS2_FILM_FILE "player"), 0 when not given or not in memory
std::uint32_t player_block() {
    const FilmPlaces &places = film_places();
    if (!places.player || !places.clock || !places.seen || !places.stall || !places.limit || !places.count || places.player + 4 > ps2::kRamSize) return 0;
    std::uint32_t block = 0;
    std::memcpy(&block, ps2::g_ram + places.player, 4);
    const std::uint32_t most = std::max({places.clock, places.seen, places.stall, places.count, places.flags}) + 4;
    if (!block || block >= ps2::kRamSize || most > ps2::kRamSize - block) return 0;
    return block;
}
// the player's count as it saw it at the last vblank, and its stall at the limit: at its next check it ends the film. The player may
// count on (two vblanks a frame) before that check, so every other try takes the count one ahead (FFX: a single try with the count as
// it was ended the film at one skip and not at the other).
void film_hold_still(bool ahead) {
    const FilmPlaces &places = film_places();
    const std::uint32_t block = player_block();
    if (!block) return;
    std::uint32_t clock = 0;
    std::memcpy(&clock, ps2::g_ram + block + places.clock, 4);
    clock += ahead ? 1u : 0u;
    std::memcpy(ps2::g_ram + block + places.seen, &clock, 4);
    std::memcpy(ps2::g_ram + block + places.stall, &places.limit, 4);
}
std::atomic<bool> g_skip_wanted{false};   // a skip that waits for the game's player to have the film open (film_tick)
constexpr std::uint64_t kSkipWaits = 150;  // vblanks after the film's header
void skip_film() {
    if (!film_streaming() || !g_film_header) return;
    // Pressed in the film's first second, before its first picture: the player does not end a film it has not begun to show, and the fast run meant for the rest of the film then took the scene
    // behind it, hurried and without sound. The skip is done as soon as the first pictures are up.
    if (const std::uint32_t index = film_places().index; index && player_block() && ps2::frames_run() - g_film_started < kSkipWaits) {
        std::uint32_t shown = 0;
        std::memcpy(&shown, ps2::g_ram + index, 4);
        if (shown == g_film_index_then || shown < 2) {
            if (!g_skip_wanted.exchange(true)) std::fprintf(stderr, "[film] skip at frame %llu: waits for the film's first picture\n", static_cast<unsigned long long>(ps2::frames_run()));
            return;
        }
    }
    g_skip_wanted = false;
    std::uint8_t *sizes = ps2::g_ram + g_film_header + kFilmSizes;
    const auto size = [sizes](std::uint32_t k) {
        std::uint32_t n = 0;
        std::memcpy(&n, sizes + k * 4, 4);
        return n;
    };
    std::uint32_t frames = 0;
    while (frames < g_film_max_frames && size(frames)) ++frames;
    std::uint32_t from = 0;
    const FilmPlaces &places = film_places();
    if (const std::uint32_t index = places.index; index && index + 4 <= ps2::kRamSize) {
        std::memcpy(&from, ps2::g_ram + index, 4);
        from += 2;   // the frame shown and the one being made stay
    } else {          // the frames already read from the disc stay
        for (std::uint64_t sum = 0; from < frames && sum + size(from) <= g_film_read; ++from) sum += size(from);
    }
    if (from >= frames) return;
    std::memset(sizes + from * 4, 0, (frames - from) * 4);
    if (const char *t = std::getenv("PS2_FILM_INDEX_TEST"); t && places.index && places.index + 4 <= ps2::kRamSize) {   // tests: the shown frame moved on
        const std::uint32_t to = std::strtoul(t, nullptr, 10) == 1 ? frames - 1 : from;
        std::memcpy(ps2::g_ram + places.index, &to, 4);
    }
    if (places.total && places.total + 4 <= ps2::kRamSize) {   // the player counts to the film's frames: it now ends at `from`
        std::uint32_t total = 0;
        std::memcpy(&total, ps2::g_ram + places.total, 4);
        if (total == frames) {
            std::uint32_t to = from;
            if (const char *t = std::getenv("PS2_FILM_TOTAL_TEST")) to = static_cast<std::uint32_t>(std::strtoul(t, nullptr, 10));   // tests
            std::memcpy(ps2::g_ram + places.total, &to, 4);
        }
        else std::fprintf(stderr, "[film] the frames of the film at 0x%06X are %u, not %u: left alone\n", places.total, total, frames);
    }
    g_skip_film = true;
    bool ended = false;
    if (const std::uint32_t block = player_block(); block) {
        std::uint32_t count = 0;
        std::memcpy(&count, ps2::g_ram + block + places.count, 4);
        if (count == frames) {
            g_film_end_tries = 12;
            g_film_frames = frames;   // film_tick holds the player's count still until it ends the film
            ended = true;
            film_hold_still(true);
        } else {
            std::fprintf(stderr, "[film] the player's film has %u frames, not this film's %u: the film is not ended at once\n", count, frames);
        }
    }
    if (const char *poke = std::getenv("PS2_FILM_POKE")) {   // tests: "<address>=<value>,..." (hex) written at the skip
        for (const char *p = poke; *p;) {
            char *end = nullptr;
            const unsigned long at = std::strtoul(p, &end, 16);
            if (!end || *end != '=') break;
            const unsigned long v = std::strtoul(end + 1, &end, 16);
            if (at + 4 <= ps2::kRamSize) {
                const std::uint32_t w = static_cast<std::uint32_t>(v);
                std::memcpy(ps2::g_ram + at, &w, 4);
                std::fprintf(stderr, "[film] test: 0x%08lX = 0x%08lX\n", at, v);
            }
            p = end;
            if (*p == ',') ++p;
        }
        if (std::getenv("PS2_FILM_POKE_ENDED")) ended = true;
    }
    g_film_rest = 2ull * (frames - from);
    g_film_skip_until = ended ? 0 : ps2::frames_run() + g_film_rest;   // (no fast forward when the film ends at once)
    std::fprintf(stderr, "[film] skip at frame %llu: the film ends after its frame %u of %u\n", static_cast<unsigned long long>(ps2::frames_run()), from, frames);
}
// PS2_FILM_SKIP_AT=<frame> (tests): the film skip at that frame, as the window's Triangle twice
void film_tick() {
    if (g_film_end_tries) {   // after a skip: until the player has ended the film (its ended bit), or give up and let the time run fast
        const FilmPlaces &places = film_places();
        const std::uint32_t block = player_block();
        std::uint32_t flags = 0;
        if (block && places.flags) std::memcpy(&flags, ps2::g_ram + block + places.flags, 4);
        std::uint32_t shown = 0;   // (the player's end also sets the frame shown past the film's last)
        if (places.index && places.index + 4 <= ps2::kRamSize) std::memcpy(&shown, ps2::g_ram + places.index, 4);
        if (block && ((places.ended && (flags & places.ended)) || shown > g_film_frames)) {
            std::fprintf(stderr, "[film] the player ended the film at frame %llu\n", static_cast<unsigned long long>(ps2::frames_run()));
            g_film_end_tries = 0;
        } else if (--g_film_end_tries == 0 || !block) {
            g_film_end_tries = 0;
            std::fprintf(stderr, "[film] the player did not end the film: the rest of its time runs fast\n");
            g_film_skip_until = ps2::frames_run() + g_film_rest;
        } else {
            film_hold_still((g_film_end_tries & 1u) != 0);
        }
    }
    if (g_skip_wanted.load()) {
        if (film_streaming()) skip_film();
        else g_skip_wanted = false;
    }
    static std::size_t done = 0;
    if (!skip_at(done) || ps2::frames_run() < skip_at(done) || !film_streaming()) return;
    ++done;
    skip_film();
}

void install_cdvdfsv() {
    g_streaming = false;
    g_stream_pos = 0;
    g_stream_buffer = 0;
    g_stream_banks = 0;
    g_skip_film = false;
    g_film_frame = 0;
    g_film_header = 0;
    register_job(kJobFsvRead, [](const Job &j) {
        if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] stream write lsn %u count %u to 0x%08X\n", j.a, j.b, j.c);
        if (!disc::ready(j.a, j.b)) {
            schedule(now() + usec_to_cycles(1000), j);
            return;
        }
        read_to_ee(j.a, j.b, j.c);
        const std::uint32_t at = j.c & (ps2::kRamSize - 1);
        if (j.b >= 1 && j.b <= kFilmHeaderMost && at + j.b * disc::kSector <= ps2::kRamSize && film_header(ps2::g_ram + at)) {   // a film starts
            g_film_header = at;
            g_film_max_frames = (j.b * disc::kSector - kFilmSizes) / 4;
            name_film(at);
            g_film_serial.fetch_add(1);
            g_film_started = ps2::frames_run();
            if (const std::uint32_t index = film_places().index; index && index + 4 <= ps2::kRamSize) std::memcpy(&g_film_index_then, ps2::g_ram + index, 4);
            std::fprintf(stderr, "[film] a film starts at frame %llu (header at 0x%08X, film %016llx)\n", static_cast<unsigned long long>(g_film_started), at, static_cast<unsigned long long>(g_film_name.load()));
            g_film_next = j.a + j.b;
            g_film_read = 0;
            g_film_frame = std::max<std::uint64_t>(1, ps2::frames_run());
            g_skip_film = false;
        } else if (g_film_find && j.b >= 256) {   // the first large read after a state load: a film's, if its header is in memory
            g_film_find = false;
            std::uint32_t found = film_find();
            if (found) {   // only while the game's film counter is inside that film (not a header left from an earlier film)
                std::uint32_t frames = 0, shown = 0, n = 0;
                while (frames < g_film_max_frames && (std::memcpy(&n, ps2::g_ram + found + kFilmSizes + frames * 4, 4), n)) ++frames;
                const std::uint32_t index = film_places().index;
                if (index && index + 4 <= ps2::kRamSize) std::memcpy(&shown, ps2::g_ram + index, 4);
                if (!index || shown < 1 || shown >= frames) found = 0;
            }
            if (found) {
                g_film_header = found;
                name_film(found);
                g_film_next = j.a + j.b;
                g_film_read = 0;
                g_film_started = ps2::frames_run();
                g_film_index_then = 0xFFFFFFFFu;   // (the start hint shows if the film is still in its first second)
                g_film_frame = std::max<std::uint64_t>(1, ps2::frames_run());
                std::fprintf(stderr, "[film] a film under way (header found at 0x%08X after the state load)\n", found);
            }
        } else if (g_film_frame.load() && j.a == g_film_next) {   // the film read on
            g_film_next = j.a + j.b;
            g_film_read += std::uint64_t{j.b} * disc::kSector;
            g_film_frame = std::max<std::uint64_t>(1, ps2::frames_run());
        }
        sif::complete_call(0x80000595u);
    });
    register_job(kJobFsvComplete, [](const Job &) { sif::complete_call(0x80000595u); });
    register_job(kJobFsvIopRead, [](const Job &j) {
        if (!disc::ready(j.a, j.b)) {
            schedule(now() + usec_to_cycles(1000), j);
            return;
        }
        std::vector<std::uint8_t> data(static_cast<std::size_t>(j.b) * disc::kSector);
        disc::read(j.a, j.b, data.data());
        for (std::size_t i = 0; i < data.size(); ++i) write8(j.c + static_cast<std::uint32_t>(i), data[i]);
        sif::complete_call(0x80000595u);
    });
    sif::register_hle_server(0x80000592u, [](std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        if (ret_size >= 16) set_ee32(ret + 12, 0xFF);
        return true;
    });
    sif::register_hle_server(0x80000593u, [](std::uint32_t method, std::uint32_t args, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        switch (method) {
        case 0x01: {
            // in Japan time (UTC+9) as the console's clock chip keeps it, the whole date shifted (cdvd.cpp write_clock)
            const std::time_t t = static_cast<std::time_t>(rtc_seconds() + 9 * 3600);
            const std::tm *tm = std::gmtime(&t);
            set_ee32(ret, 1);
            std::uint8_t *clock = ps2::g_ram + ret + 4;
            clock[0] = 0;
            clock[1] = bcd(tm->tm_sec);
            clock[2] = bcd(tm->tm_min);
            clock[3] = bcd(tm->tm_hour);
            clock[4] = 0;
            clock[5] = bcd(tm->tm_mday);
            clock[6] = bcd(tm->tm_mon + 1);
            clock[7] = bcd(tm->tm_year % 100);
            break;
        }
        case 0x03: set_ee32(ret, 0x14); break;
        case 0x04: set_ee32(ret, 0); break;
        case 0x05: set_ee32(ret, 1); set_ee32(ret + 4, 0); break;
        case 0x0C: set_ee32(ret, g_streaming ? 0x12u : 0x0Au); break;
        case 0x16: set_ee32(ret, 1); break;
        case 0x22: set_ee32(ret, 1); break;
        case 0x27:
            set_ee32(ret, 1);
            set_ee32(ret + 4, disc::layer1_start() ? 1u : 0u);
            if (ret_size >= 12) set_ee32(ret + 8, disc::layer1_start());
            break;
        default:
            std::fprintf(stderr, "[cdvdfsv] S command 0x%X\n", method);
            set_ee32(ret, 1);
            break;
        }
        (void)args;
        return true;
    });
    sif::register_hle_server(0x80000595u, [](std::uint32_t method, std::uint32_t args, std::uint32_t, std::uint32_t ret, std::uint32_t ret_size) {
        const std::uint32_t sector = ee32(args), dst = ee32(args + 8);
        std::uint32_t count = ee32(args + 4);
        if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] N 0x%X sector %u count %u to 0x%08X\n", method, sector, count, dst);
        switch (method) {
        case 0x01:
            if (ret_size >= 4) set_ee32(ret, 0);
            count = ee_sectors(dst, count);
            disc::ready(sector, count);
            schedule(now() + delay(count), Job{kJobFsvRead, sector, count, dst});
            return false;
        case 0x04: set_ee32(ret, 1); return true;
        case 0x05: return true;
        case 0x08:
            schedule(now() + delay(0), Job{kJobFsvComplete});
            return false;
        case 0x09: {
            const std::uint32_t cmd = ee32(args + 12);
            if (g_trace_hle) std::fprintf(stderr, "[cdvdfsv] stream cmd %u (pos %u)\n", cmd, g_stream_pos);
            switch (cmd) {
            case 1: g_stream_pos = sector; g_streaming = true; set_ee32(ret, 1); return true;
            case 2: {
                count = ee_sectors(dst, count);
                const std::uint32_t pos = g_stream_pos;
                g_stream_pos += count;
                set_ee32(ret, count);
                disc::ready(pos, count);
                schedule(now() + delay(count), Job{kJobFsvRead, pos, count, dst});
                return false;
            }
            case 3: g_streaming = false; set_ee32(ret, 1); return true;
            case 4: case 9: g_stream_pos = sector; set_ee32(ret, 1); return true;
            case 5: g_stream_buffer = sector; g_stream_banks = count; set_ee32(ret, 1); return true;
            // sceCdStStat: how many sectors the stream buffer holds now (ps2sdk cdvdstm.c, command 6: the filled banks times the sectors
            // per bank). The disc is always ahead here, so a started stream has its buffer full, a stopped one nothing.
            // This used to answer the lbn field of the call, which is 0, so a game waiting for data in the buffer waited for ever.
            case 6: set_ee32(ret, g_streaming ? stream_full() : 0u); return true;
            default: set_ee32(ret, 1); return true;
            }
        }
        case 0x0D:
            if (ret_size >= 4) set_ee32(ret, 0);
            count = iop_sectors(dst, count);
            disc::ready(sector, count);
            schedule(now() + delay(count), Job{kJobFsvIopRead, sector, count, dst});
            return false;
        case 0x0E: set_ee32(ret, 2); return true;
        default:
            std::fprintf(stderr, "[cdvdfsv] N command 0x%X\n", method);
            set_ee32(ret, 1);
            return true;
        }
    });
    sif::register_hle_server(0x80000596u, [](std::uint32_t method, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        return method != 0x01;
    });
    sif::register_hle_server(0x80000597u, [](std::uint32_t, std::uint32_t args, std::uint32_t size, std::uint32_t ret, std::uint32_t) {
        const std::uint32_t offset = size == 0x124 ? 0x20u : 0x24u;
        const std::string path = ee_text((args & (ps2::kRamSize - 1)) + offset, 1024);
        // The 0x12C packet (ps2sdk libcdvd-rpc.h cdvdfsv_rpc4_sz12c_inpacket_t: file, attributes, path, EE address, layer) is
        // sceCdLayerSearchFile; the newer EE library's sceCdSearchFile sends it too, with layer 0. The smaller packets have no layer.
        const int layer = size == 0x12C ? static_cast<int>(ee32(args + 0x128)) : 0;
        const auto entry = disc::find(path, layer);
        if (entry) {
            set_ee32(args, entry->sector);
            set_ee32(args + 4, entry->size);
        }
        std::fprintf(stderr, "[cdvdfsv] search %s%s -> %s\n", path.c_str(), layer ? " (layer 1)" : "", entry ? "found" : "missing");
        set_ee32(ret, entry ? 1u : 0u);
        return true;
    });
    const auto ready = [](std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t ret, std::uint32_t) {
        set_ee32(ret, 2);
        return true;
    };
    sif::register_hle_server(0x8000059Au, ready);
    sif::register_hle_server(0x8000059Cu, ready);
}

}

namespace ps2::iop::kernel {

void cdvdfsv_state(ps2::state::Stream &s) {
    s.tag("cdvdfsv");
    s.pod(g_streaming);
    s.pod(g_stream_pos);
    if (s.loading()) {   // a state loaded in the middle of a film: its header is found in memory at the next read of the film (film_find)
        g_film_frame = 0;
        g_film_header = 0;
        g_skip_film = false;
        g_film_find = true;
    }
}

}
