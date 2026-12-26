// The second sound side (twin.cpp): the sources of the IOP (iop/*.cpp) are built once more with every name of the engine in `ps2b` instead of `ps2`
// (CMakeLists.txt, ps2twin: -Dps2=ps2b), so there are two of them that share nothing. This file, built the same way, is the rest of the console as that copy
// sees it: a main memory of its own that only holds what the game sends (twin_dma puts it there), no memory card, no controller, no interrupts to the main
// processor (its answers are thrown away: the console's own sound side gives the ones the game waits for), and the same disc.
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "iop/sif.hpp"
#include "iop/spu2.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <exception>
#include <stdexcept>

// from twin.cpp, plain names
extern "C" {
bool twin_disc_open();
bool twin_disc_read(std::uint32_t sector, std::uint32_t count, void *out);
bool twin_disc_ready(std::uint32_t sector, std::uint32_t count);
bool twin_disc_find(const char *path, int layer, std::uint32_t *sector, std::uint32_t *size, bool *directory);
std::uint32_t twin_disc_layer1();
std::uint64_t twin_rtc();
void twin_heard(const std::int16_t *samples, std::size_t frames);
void twin_failed(const char *why);
}

namespace ps2 {

alignas(4096) std::uint8_t g_ram[kRamSize];
alignas(4096) std::uint8_t g_spr[kScratchpadSize];
Options g_options;

namespace {
std::uint64_t g_now = 0;      // the console's clock here, in cycles of the main processor
std::uint64_t g_synced = 0;   // how far the IOP was run
std::uint64_t g_vblank = 0, g_vblank_end = 0;
bool g_raised = false;        // a packet lies in the main memory: taken as read at once
bool g_ready = false;
}

std::uint64_t now() { return g_now; }
std::uint64_t frames_run() { return 0; }
std::uint64_t rtc_seconds() { return twin_rtc(); }
void halt(const std::string &reason) { throw std::runtime_error(reason); }
void watch_span(std::uint32_t, std::uint32_t, const char *) {}

void sync_iop() {
    if (g_now <= g_synced) return;
    const std::uint64_t cycles = g_now - g_synced;
    g_synced = g_now;
    iop::run(cycles);
}

namespace hw {
void dmac_raise(unsigned) { g_raised = true; }
}

namespace os {
bool FileLock::take(const std::string &, bool &busy, std::string &why) { busy = false, why = "the second sound side has no files"; return false; }
void FileLock::release() {}
bool move_replacing(const std::string &, const std::string &, std::string *) { return false; }
}

namespace disc {
bool is_open() { return twin_disc_open(); }
bool read(std::uint32_t sector, std::uint32_t count, void *out) { return twin_disc_read(sector, count, out); }
bool ready(std::uint32_t sector, std::uint32_t count) { return twin_disc_ready(sector, count); }
std::uint32_t layer1_start() { return twin_disc_layer1(); }
std::optional<Entry> find(const std::string &path, int layer) {
    Entry e{};
    if (!twin_disc_find(path.c_str(), layer, &e.sector, &e.size, &e.directory)) return std::nullopt;
    return e;
}
std::optional<Entry> find(const std::string &path) { return find(path, -1); }
}

namespace {
void answers() {   // what this side would tell the main processor is read by nobody
    for (int i = 0; i < 64; ++i) {
        sif::pump();
        if (!g_raised) return;
        g_raised = false, sif::packet_processed();
    }
}
}

}  // namespace ps2

extern "C" {

// The state of the console's own sound side (iop::state and sif::state, written by twin.cpp) goes in here: from now on this one is where that one was.
bool twin_start(const std::uint8_t *data, std::size_t size, std::uint64_t at, std::uint64_t picture_cycles, std::uint64_t line_cycles, std::uint32_t version) {
    using namespace ps2;
    try {
        if (!g_ready) {
            g_options.pal = true;
            iop::set_trace(false, false);
            iop::reset();
            iop::spu2::set_sink([](const std::int16_t *samples, std::size_t frames) { twin_heard(samples, frames); });
            g_ready = true;
        }
        state::Reader r(data, size);
        r.set_version(version);
        iop::state(r);
        sif::state(r);
        sif::forget_calls();   // (of the copy before this one: their answers never come)
        g_now = g_synced = at;
        g_vblank = at + picture_cycles, g_vblank_end = at + line_cycles * 22u;   // (the copy is made at the start of a picture)
        g_raised = false;
        return true;
    } catch (const std::exception &e) {
        twin_failed(e.what());
        return false;
    }
}

bool twin_run(std::uint64_t cycles, std::uint64_t picture_cycles, std::uint64_t line_cycles) {
    using namespace ps2;
    try {
        const std::uint64_t end = g_now + cycles;
        while (g_now < end) {
            const std::uint64_t next = std::min<std::uint64_t>({end, g_vblank, g_vblank_end ? g_vblank_end : ~std::uint64_t{0}});
            g_now = std::max(g_now, next);
            sync_iop();
            if (g_vblank_end && g_now >= g_vblank_end) g_vblank_end = 0, iop::vblank(false);
            if (g_now >= g_vblank) g_vblank_end = g_vblank + line_cycles * 22u, g_vblank += picture_cycles, iop::vblank(true);
        }
        answers();
        return true;
    } catch (const std::exception &e) {
        twin_failed(e.what());
        return false;
    }
}

// One transfer list of the game, its lines and data already in this side's main memory
bool twin_dma(std::uint32_t transfers, std::uint32_t count) {
    using namespace ps2;
    try {
        sif::set_dma(transfers, count);
        answers();
        return true;
    } catch (const std::exception &e) {
        twin_failed(e.what());
        return false;
    }
}

// a call of the game that this side has not answered yet
bool twin_busy() { return ps2::sif::open_calls(); }
void twin_forget() { ps2::sif::forget_calls(); }

void twin_report() { ps2::iop::dump(), ps2::sif::dump(); }

void twin_only_music(std::uint32_t voices) { ps2::iop::spu2::set_part(ps2::iop::spu2::Part::kMusic, voices, false); }

std::uint8_t *twin_ram() { return ps2::g_ram; }
std::uint8_t *twin_spr() { return ps2::g_spr; }

}
