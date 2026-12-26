// The game at 2x and 4x with its music at the usual speed (PS2_TWIN=0: silent above 1x, as before; PS2_TWIN_LOG=1: a line for every list the game sends).
//
// The console's sound side (the IOP: a processor of its own with the game's sound program, and the sound chip) makes its music from the time that goes by for
// it. With the game at 2x it goes at 2x too, and its sound could only be heard hurried, or not at all. So when the player speeds the game up, the whole sound
// side is copied (its state, the way a save state keeps it) into a second one, built from the same sources (twin_b.cpp), that goes on at the pace of the
// clock on the wall. The console's own goes on at the speed of the game, unheard, and gives the game every answer it waits for: the game sees no difference.
// Everything the game sends to its sound program goes to both: a new music starts in both.
//
// What is heard (the user, 25/12): above 1x the music of the second side alone. Speech and effects belong to what is seen, which goes by faster: silent.
// Back at 1x the music stays that of the second side, for the console's own is further on in it and a jump would be heard, and all the rest is the console's own
// again. The two then go at the same pace, sample by sample. The second one ends when the music of both is silent for a moment, at a film, or when another
// state is loaded.
//
// Which voices of the chip are music only a look into the memory of the game's sound program says (spu2.cpp is_music): a game whose program is not known here
// (kPrograms) stays silent above 1x.
#include "ps2/twin.hpp"

#ifndef __EMSCRIPTEN__

#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "iop/spu2.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace ps2::iop::kernel { bool film_streaming(); }   // cdvdfsv.cpp

extern "C" {
// twin_b.cpp: the second sound side
bool twin_start(const std::uint8_t *data, std::size_t size, std::uint64_t at, std::uint64_t picture_cycles, std::uint64_t line_cycles, std::uint32_t version);
bool twin_run(std::uint64_t cycles, std::uint64_t picture_cycles, std::uint64_t line_cycles);
bool twin_dma(std::uint32_t transfers, std::uint32_t count);
bool twin_busy();
void twin_forget();
void twin_report();
void twin_only_music(std::uint32_t voices);   // where the sound program keeps its table of voices
std::uint8_t *twin_ram();
std::uint8_t *twin_spr();
}

namespace ps2::twin {

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::uint64_t kEeClock = 294912000;
constexpr std::uint32_t kCommands = 0x0001E000u, kLegacyArguments = 0xDEADBEF0u;   // (sif.cpp kCmdBuffer, kRpcRecvAddr)
constexpr std::uint32_t kList = 0x1000, kAskPacket = 0x1800, kAskList = 0x1C00;     // places in the second side's main memory for transfer lists (nothing of the game's is there)
constexpr std::uint32_t kStateVersion = 11;  // (system.cpp; patch_exec)
constexpr int kQuietLevel = 48;              // of 32768
constexpr double kQuietFor = 0.25;

// Sound programs that say how many of the game's orders with a wait in them (a music or a voice to load) are done: the first word of the answer to this call.
// The game goes on when the console's own side has counted up; the second one must have, too, before it gets what the game sends next.
// The orders come behind that call, 32 bytes each, their number first. The one that starts an effect does not go to the second side: nobody would hear it, and it
// takes a voice from the music when they run short (at 4x four times as many effects start in a second).
// Two orders are longer than the others (a speech from the disc has the name of its file behind it): what lies in their other places is no order, and is as the
// lists before left it. Read as orders, one of those old starts of an effect was taken out of a speech, the program ran once around all its old orders, and
// from there on its count was wrong (25/12: the music lost in a battle, at 2x and at 4x).
struct Program { std::uint32_t server, function, order_bytes, start_effect, longer[2][2]; };
constexpr Program kPrograms[] = {{0x00001000u, 0u, 32u, 0x29u, {{0x34u, 4u}, {0x0Eu, 2u}}}};   // Final Fantasy X (IOPSOUND.IRX)
std::uint32_t order_size(const Program &p, std::uint32_t number) {
    for (const auto &l : p.longer)
        if (number == l[0]) return l[1] * p.order_bytes;
    return p.order_bytes;
}

std::atomic<int> g_want{1};
std::atomic<bool> g_heard{false};
std::atomic<double> g_steer{0.0};
bool g_running = false;
int g_tries = 0, g_failed = 0, g_lost = 0;
std::uint32_t g_reads = 0;      // what the second side has read of the disc
Clock::time_point g_last;
double g_rest = 0;              // cycles not run yet (less than one)
std::uint64_t g_ahead = 0;      // cycles it was run before their time, to be done with what the game sent
std::function<void(const std::int16_t *, std::size_t)> g_sink;
Clock::time_point g_loud[2];    // when each side was last above the quiet level
unsigned long long g_lists = 0, g_left_out = 0, g_waits = 0, g_effects = 0;
std::uint64_t g_most_ahead = 0;
Clock::time_point g_since;
std::uint32_t g_answer = 0;     // where the counted call's answer goes in the main memory (0: not seen yet)
bool g_can_ask = false;         // kAskPacket holds the counted call without orders
std::uint32_t g_voices = 0;     // the sound program's table of voices in the memory of the IOP; 0: not looked for yet, 1: none
bool g_fast = false;            // the second side goes by the clock on the wall, and is heard alone
std::vector<std::int16_t> g_own, g_music;   // at 1x: what each side made and the other has not yet (left, right, ...)
std::int32_t g_tail[2] = {};    // the last of the console's own sound, let down to nothing where it stops
int g_peak = 0;                 // (PS2_TWIN_LOG) the loudest sample of the second side since the last line
int g_rise = 0;                 // frames of the console's own sound that still come in quieter
constexpr int kRise = 480;      // 10 ms

bool on() {
    static const bool v = os::env("PS2_TWIN") != "0";
    return v && g_failed < 3 && g_lost < 5;
}
bool log() {
    static const bool v = !os::env("PS2_TWIN_LOG").empty();
    return v;
}
double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

void level(int side, const std::int16_t *samples, std::size_t frames) {
    for (std::size_t i = 0; i < frames * 2; ++i)
        if (samples[i] > kQuietLevel || samples[i] < -kQuietLevel) { g_loud[side] = Clock::now(); return; }
}

void stop(const char *why) {
    if (!g_running) return;
    g_running = false, g_heard = false;
    iop::spu2::set_part(iop::spu2::Part::kAll, g_voices, true);
    g_own.clear(), g_music.clear();
    std::fprintf(stderr, "[twin] the console's own sound again after %.1f s (%s); %llu lists of the game taken, %llu transfers and %llu effects left out, run ahead %llu times (%.0f ms at most)\n",
                 seconds(Clock::now() - g_since), why, g_lists, g_left_out, g_effects, g_waits, static_cast<double>(g_most_ahead) * 1000.0 / kEeClock);
}
void failed() { ++g_failed, stop("it failed"); }

// The table of the 48 voices in the sound program's memory: 0x74 bytes each, with the number of the voice times two and its core at 0x58, its bit at 0x5C.
std::uint32_t find_voices() {
    const auto at = [](std::uint32_t a) { return iop::ram32(a); };
    const auto is = [&](std::uint32_t t) {
        for (std::uint32_t v = 0; v < 48; ++v)
            if (at(t + v * 0x74 + 0x5C) != 1u << v % 24 || at(t + v * 0x74 + 0x58) != v % 24 * 2 + v / 24) return false;
        return true;
    };
    if (g_voices > 1 && is(g_voices)) return g_voices;
    for (std::uint32_t t = 0; t + 48 * 0x74 + 24 * 0x13C <= iop::kRamSize; t += 4)
        if (at(t + 0x5C) == 1 && is(t)) return t;
    return 1;
}

std::uint64_t picture_cycles() { return kEeClock / static_cast<std::uint64_t>(refresh_rate()); }

void start() {
    const auto t0 = Clock::now();
    if ((g_voices = find_voices()) == 1) {
        ++g_failed;
        return;
    }
    state::Writer w;
    try {
        w.set_version(kStateVersion);
        iop::state(w);
        sif::state(w);
    } catch (const std::exception &e) {   // (the sound program is in the middle of something: at the next picture)
        if (++g_tries == 100) std::fprintf(stderr, "[twin] cannot copy the sound side: %s\n", e.what());
        return;
    }
    g_tries = 0;
    if (!twin_start(w.out.data(), w.out.size(), now(), picture_cycles(), hblank_cycles(), kStateVersion)) { ++g_failed; return; }
    twin_only_music(g_voices);
    iop::spu2::set_part(iop::spu2::Part::kRest, g_voices, true);
    g_running = true, g_heard = true, g_fast = true, g_tail[0] = g_tail[1] = 0;
    g_last = g_since = g_loud[0] = g_loud[1] = Clock::now();
    g_rest = 0, g_ahead = 0, g_most_ahead = 0, g_lists = g_left_out = g_waits = g_effects = 0, g_answer = 0, g_can_ask = false, g_steer = 0.0;
    std::fprintf(stderr, "[twin] the music goes on at its own pace from frame %llu (%zu KB copied in %.1f ms, voices at %05X)\n", static_cast<unsigned long long>(frames_run()), w.out.size() >> 10, seconds(Clock::now() - t0) * 1000.0, g_voices);
}

void go(std::uint64_t cycles) {
    const std::uint64_t had = std::min(g_ahead, cycles);
    g_ahead -= had, cycles -= had;
    if (cycles && !twin_run(cycles, picture_cycles(), hblank_cycles())) failed();
}

// as far as the clock on the wall is
void catch_up(double least) {
    if (!g_fast) return;   // (it goes with the console's own: run)
    const auto t = Clock::now();
    double s = seconds(t - g_last);
    if (s < least) return;
    g_last = t;
    s = std::min(s, 0.1);   // (the game was held: a menu, a window dragged)
    const double cycles = s * (1.0 - g_steer.load(std::memory_order_relaxed)) * static_cast<double>(kEeClock) + g_rest;
    const std::uint64_t n = static_cast<std::uint64_t>(cycles);
    g_rest = cycles - static_cast<double>(n);
    go(n);
}

// At 1x: as much as both sides have made
void mix() {
    const std::size_t n = std::min(g_own.size(), g_music.size());
    if (!n) return;
    for (std::size_t i = 0; i < n; ++i) {
        std::int32_t own = g_own[i];
        if (g_rise > 0) {
            own = own * (kRise - g_rise) / kRise;
            if (i & 1) --g_rise;
        }
        g_music[i] = static_cast<std::int16_t>(std::clamp(g_music[i] + own, -32768, 32767));
    }
    g_sink(g_music.data(), n / 2);
    const auto drop = [n](std::vector<std::int16_t> &v) { v.erase(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n)); };
    drop(g_own), drop(g_music);
}

void set_fast(bool fast) {
    if (fast == g_fast) return;
    g_fast = fast;
    if (fast) {   // the console's own sound stops here: from where it is down to nothing in a moment
        for (int s = 0; s < 2; ++s) g_tail[s] = g_own.size() >= 2 ? g_own[g_own.size() - 2 + s] : g_tail[s];
        if (!g_music.empty()) g_sink(g_music.data(), g_music.size() / 2);
        g_last = Clock::now(), g_rest = 0;
    } else {
        iop::spu2::set_part(iop::spu2::Part::kRest, g_voices, true);
        g_rise = kRise;
        g_loud[0] = g_loud[1] = Clock::now();
    }
    g_own.clear(), g_music.clear();
}

bool ahead(double ms) {   // before its time
    const std::uint64_t n = static_cast<std::uint64_t>(ms * static_cast<double>(kEeClock) / 1000.0);
    if (!twin_run(n, picture_cycles(), hblank_cycles())) return failed(), false;
    g_ahead += n, g_most_ahead = std::max(g_most_ahead, g_ahead);
    return true;
}

bool scratch(std::uint32_t a) { return (a >> 14) == (kScratchpadBase >> 14); }
std::uint8_t *here(std::uint32_t a) { return scratch(a) ? g_spr + (a & (kScratchpadSize - 1)) : g_ram + (a & (kRamSize - 1)); }
std::uint8_t *there(std::uint32_t a) { return scratch(a) ? twin_spr() + (a & (kScratchpadSize - 1)) : twin_ram() + (a & (kRamSize - 1)); }
std::uint32_t room(std::uint32_t a) { return scratch(a) ? kScratchpadSize - (a & (kScratchpadSize - 1)) : kRamSize - (a & (kRamSize - 1)); }
std::uint32_t word(const std::uint8_t *p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }

// The orders of the game that the console's own side has done and this one has not: it goes on, before its time, until it has. What it plays meanwhile waits
// for the device a little longer (a music that fades out does it to its end).
bool same_count() {
    const auto behind = [] { return static_cast<std::int32_t>(word(here(g_answer)) - word(there(g_answer))) > 0; };
    if (!g_answer || !g_can_ask || !behind()) return true;
    ++g_waits;
    std::uint32_t reads = g_reads;
    for (int ms = 0, still = 0; ms < 1500 && still < 300 && behind(); ms += 2, still += 2) {   // (a load reads the disc again and again; where nothing is read it waits for something that does not come)
        if (g_reads != reads) reads = g_reads, still = 0;
        if (!twin_dma(kAskList, 1)) return failed(), false;
        for (int i = 0; i < 8 && (i < 8 - 1 ? true : twin_busy()); ++i)
            if (!ahead(0.25)) return false;
    }
    if (log()) std::fprintf(stderr, "[twin] frame %llu: waited for order %u, %.1f ms ahead\n", static_cast<unsigned long long>(frames_run()), word(here(g_answer)), static_cast<double>(g_ahead) * 1000.0 / kEeClock);
    if (!behind()) return true;
    static bool told = false;
    if (!told) told = true, twin_report();
    g_lost = seconds(Clock::now() - g_since) > 5.0 ? 1 : g_lost + 1;   // (now and then it is a jump in the music and no more: with the effects left out this side keeps other sounds in the chip's memory, and may have to
    stop("it did not follow");                                          // sort them out while the music needs them. Over and over at once, it does not work here: on()). Above 1x the next picture makes a new copy
    return false;
}

// A packet of the game for the sound side: all but calls to what is no sound (the disc, the controllers, the memory cards: only the console's own does those)
bool wanted(const std::uint8_t *packet, bool &orders, const Program *&program) {
    std::uint32_t words[14];
    std::memcpy(words, packet, sizeof words);
    switch (words[2]) {
    case 0x8000000Au: {   // a call
        bool guest = false;
        const std::uint32_t server = sif::call_server(words[13], guest);
        if (!guest || !server || server >= 0x80000000u) return false;   // (Sony's own servers are numbered from there on)
        orders = words[9] != 0;
        for (const Program &p : kPrograms)
            if (server == p.server && words[8] == p.function && words[11] >= 4) {
                program = &p;
                g_answer = words[10];
                if (!orders) std::memcpy(twin_ram() + kAskPacket, packet, 128), g_can_ask = true;
            }
        return true;
    }
    case 0x80000009u: case 0x8000000Cu: case 0x80000003u: return false;   // a client that looks for its server, data asked back, a restart
    default: return true;
    }
}

// lines: the transfers of a call and its orders, already in the second side's memory
void without_effects(const std::uint32_t (*lines)[4], std::uint32_t kept, const Program &p) {
    if (kept != 2 || lines[0][1] == kCommands || lines[1][1] != kCommands) return;
    std::uint8_t *list = there(lines[0][0]), *packet = there(lines[1][0]);
    const std::uint32_t bytes = word(packet + 36);
    if (bytes > lines[0][2] || bytes > room(lines[0][0]) || bytes % p.order_bytes) return;
    std::uint32_t left = 0;
    for (std::uint32_t at = 0, n = 0; at < bytes; at += n) {
        n = std::min(order_size(p, word(list + at)), bytes - at);
        if (word(list + at) == p.start_effect) { ++g_effects; continue; }
        if (left != at) std::memmove(list + left, list + at, n);
        left += n;
    }
    std::memcpy(packet + 36, &left, 4);   // (the transfer itself may bring more than the call says)
}

}

void want(int speed) { g_want = speed; }
bool heard() { return g_heard; }
double ahead_ms() { return g_running && g_fast ? static_cast<double>(g_ahead) * 1000.0 / kEeClock : 0.0; }
void steer(double part) { g_steer = part; }
void forget() { stop("another state"); }

void vblank() {
    if (!g_running) {
        if (g_want > 1 && on() && !iop::kernel::film_streaming()) start();
        return;
    }
    if (iop::kernel::film_streaming()) return stop("a film");
    set_fast(g_want > 1 || (g_fast && g_ahead));   // (at 1x again: what was made before its time is heard first, half a second at most, or the voices would come that much late from there on)
    const auto t = Clock::now();
    const int own = iop::spu2::music_level();
    if (log()) {
        static Clock::time_point last;
        static int most = 0;
        most = std::max(most, own);
        if (seconds(t - last) >= 1.0) {
            std::fprintf(stderr, "[twin] frame %llu, %dx: the console's own music %d, the second side's %d, %.1f ms ahead\n", static_cast<unsigned long long>(frames_run()), g_want.load(), most, g_peak, static_cast<double>(g_ahead) * 1000.0 / kEeClock);
            last = t, most = g_peak = 0;
        }
    }
    if (g_fast) return;
    if (own > kQuietLevel) g_loud[0] = t;
    if (seconds(t - g_loud[0]) > kQuietFor && seconds(t - g_loud[1]) > kQuietFor) stop("both silent");
}

void run(std::uint64_t cycles) {
    if (!g_running) return;
    if (g_fast) catch_up(0.0002);
    else if (cycles) go(cycles);
}

void dma(std::uint32_t transfers, std::uint32_t count) {
    if (!g_running) return;
    catch_up(0);
    if (!g_running) return;
    count = std::clamp<std::uint32_t>(count, 1, 64);
    std::uint32_t lines[64][4], kept = 0;
    bool orders = false;
    const Program *program = nullptr;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t *line = lines[kept];
        std::memcpy(line, here(transfers + i * 16), 16);
        if (line[1] == 0) return stop("the game restarts the sound side");
        if (line[1] == kLegacyArguments || (line[1] == kCommands && !wanted(here(line[0]), orders, program))) { ++g_left_out; continue; }
        ++kept;
    }
    if (!kept) return;
    if ((orders || lines[0][1] != kCommands) && !same_count()) return;
    // a call of the game's before this one that is not answered yet: its data would lie under the new
    for (int i = 0; i < 200 && twin_busy(); ++i)
        if (!ahead(0.25)) return;
    if (twin_busy()) twin_forget();   // (it does not come: waited for once, not again at each list that follows, which put this side half a minute ahead and left silence)
    for (std::uint32_t i = 0; i < kept; ++i) {
        const std::uint32_t *line = lines[i];
        const std::uint32_t bytes = static_cast<std::uint32_t>((std::uint64_t{line[2] & 0x7FFFFFFFu} + 15u) & ~std::uint64_t{15});
        std::memcpy(there(line[0]), here(line[0]), std::min(line[1] == kCommands ? std::max(bytes, 128u) : bytes, room(line[0])));
    }
    if (program && orders) without_effects(lines, kept, *program);
    std::memcpy(twin_ram() + kList, lines, kept * 16);
    if (g_can_ask) { const std::uint32_t ask[4] = {kAskPacket, kCommands, 64, 0x44}; std::memcpy(twin_ram() + kAskList, ask, sizeof ask); }
    ++g_lists;
    if (log() && orders) {
        std::string numbers;
        char t[16];
        for (std::uint32_t at = 0; program && lines[0][1] != kCommands && at + program->order_bytes <= lines[0][2] && at < 1024; at += order_size(*program, word(here(lines[0][0] + at))))
            std::snprintf(t, sizeof t, " %02X", word(here(lines[0][0] + at))), numbers += t;
        std::fprintf(stderr, "[twin] frame %llu: %u transfers, %u bytes, orders%s\n", static_cast<unsigned long long>(frames_run()), kept, lines[0][2], numbers.c_str());
    }
    if (!twin_dma(kList, kept)) failed();
}

void set_sink(std::function<void(const std::int16_t *samples, std::size_t frames)> sink) {
    g_sink = std::move(sink);
    if (!g_sink) return iop::spu2::set_sink({});
    iop::spu2::set_sink([](const std::int16_t *samples, std::size_t frames) {
        if (!g_running) return g_sink(samples, frames);
        if (g_fast) return;
        g_own.insert(g_own.end(), samples, samples + frames * 2);
        mix();
    });
}

}  // namespace ps2::twin

extern "C" {   // for twin_b.cpp
bool twin_disc_open() { return ps2::disc::is_open(); }
bool twin_disc_read(std::uint32_t sector, std::uint32_t count, void *out) { ++ps2::twin::g_reads; return ps2::disc::read(sector, count, out); }
bool twin_disc_ready(std::uint32_t sector, std::uint32_t count) { return ps2::disc::ready(sector, count); }
bool twin_disc_find(const char *path, int layer, std::uint32_t *sector, std::uint32_t *size, bool *directory) {
    const auto e = layer < 0 ? ps2::disc::find(path) : ps2::disc::find(path, layer);
    if (!e) return false;
    *sector = e->sector, *size = e->size, *directory = e->directory;
    return true;
}
std::uint32_t twin_disc_layer1() { return ps2::disc::layer1_start(); }
std::uint64_t twin_rtc() { return ps2::rtc_seconds(); }
void twin_heard(const std::int16_t *samples, std::size_t frames) {
    using namespace ps2::twin;
    level(1, samples, frames);
    if (log())
        for (std::size_t i = 0; i < frames * 2; ++i) g_peak = std::max(g_peak, std::abs(static_cast<int>(samples[i])));
    if (!g_running || !g_sink) return;
    if (!g_fast) {
        g_music.insert(g_music.end(), samples, samples + frames * 2);
        return mix();
    }
    if (!g_tail[0] && !g_tail[1]) return g_sink(samples, frames);
    std::int16_t out[64];   // (the chip hands over 32 frames)
    for (std::size_t i = 0; i < std::min<std::size_t>(frames, 32) * 2; ++i) {
        std::int32_t &tail = g_tail[i & 1];
        out[i] = static_cast<std::int16_t>(std::clamp(samples[i] + tail, -32768, 32767));
        tail = tail * 63 / 64;   // (down to nothing in about 6 ms)
    }
    g_sink(out, std::min<std::size_t>(frames, 32));
}
void twin_failed(const char *why) { std::fprintf(stderr, "[twin] %s\n", why); }
}

#else

#include "iop/spu2.hpp"
namespace ps2::twin {
void set_sink(std::function<void(const std::int16_t *samples, std::size_t frames)> sink) { iop::spu2::set_sink(std::move(sink)); }
}

#endif
