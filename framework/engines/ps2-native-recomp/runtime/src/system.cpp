#include "dmac.hpp"
#include "gs/gif.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "gs/gs.hpp"
#include "gs/queue.hpp"
#include "hw.hpp"
#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "iop/sio2.hpp"
#include "iop/spu2.hpp"
#include "ipu/ipu.hpp"
#include "ps2/crash.hpp"
#include "ps2/disc.hpp"
#include "ps2/ee_live.hpp"
#include "kernel.hpp"
#include "load_stats.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/pace.hpp"
#include "ps2/state.hpp"
#include "ps2/twin.hpp"
#include "ps2/state_request.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"
#ifndef __EMSCRIPTEN__
#include "rl_achievements.h"  // Recomp Achievements (third_party/recompachievements): does nothing unless RecompLauncher started the game
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <dlfcn.h>
#include <pthread.h>
#endif
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <stdexcept>
#ifndef __EMSCRIPTEN__
#include <condition_variable>
#include <ctime>
#include <deque>
#include <initializer_list>
#include <map>
#include <mutex>
#include <algorithm>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#endif

namespace ps2 {
namespace iop::kernel {
void film_tick();   // iop/cdvdfsv.cpp: PS2_FILM_SKIP_AT (tests of the film skip)
}

Cpu g_cpu;
Options g_options;

bool frame_capture_requested(std::uint64_t frame) {
    if (g_options.frame_every && frame % g_options.frame_every == 0) return true;
    return std::binary_search(g_options.frame_capture_frames.begin(), g_options.frame_capture_frames.end(), frame);
}

// What the game's controller port gets: the pad state of one port as the host tells it. The host (window thread) writes g_pad_in at any
// time; the emulation takes it over once per frame (latch_pads), so a run is the same however the host's timing falls. The recording
// (quick_keys.inc) notes what was taken over.
struct PadSample {
    std::uint16_t buttons = 0;
    std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};  // right x, right y, left x, left y (as set_pad_axis numbers them)
    std::uint8_t l2 = 0xFF, r2 = 0xFF;                // pressure of L2 and R2
    bool connected = false;
    bool operator==(const PadSample &o) const {
        return buttons == o.buttons && std::memcmp(axes, o.axes, 4) == 0 && l2 == o.l2 && r2 == o.r2 && connected == o.connected;
    }
};

// the quick keys F5, F8 and F9 (quick_keys.inc, further down in this file)
namespace quick {
// Called by vblank with the pad state the host asked for; a recording notes it, a replay replaces it by the recorded one. `apply` is the
// set of ports (bit 0 = port 1) that must be given to the game: the ones the host changed, and all of them at the first frame.
void pads_hook(PadSample (&pads)[2], unsigned &apply);
// every frame: the checkpoints of a recording or a replay
void frame_check();
bool vblank_tick();
void service();
void finish();
void on_present(const gs::DisplayRegs &regs);
std::string card_note(const std::filesystem::path &state_file);
}

namespace {

constexpr std::int64_t kMaxSlice = 20000;

struct Event {
    int id;
    std::uint64_t at;
    std::function<void()> action;
};

std::uint64_t g_base = 0;
std::int64_t g_given = 0;
std::vector<Event> g_events;
std::atomic<bool> g_halted{false};  // set by the window thread when it is closed, read by the emulation thread (and the vector unit loops)
std::string g_halt_reason;
std::uint64_t g_frames = 0;
std::uint64_t g_iop_synced = 0;
bool g_state_request = false;
bool g_file_state_request = false;  // the request is for --save-state, not (only) for a key
bool g_resumed = false;
std::atomic<int> g_state_operation{0};
std::mutex g_state_mutex;
std::string g_state_path;
void (*g_state_complete)(bool, bool) = nullptr;

std::atomic<std::uint32_t> g_video_options{0};
std::atomic<std::uint32_t> g_video_scale{1};

std::uint64_t next_event_time() {
    std::uint64_t t = UINT64_MAX;
    for (const Event &e : g_events) t = std::min(t, e.at);
    return t;
}

void run_due_events() {
    sync_iop();
    for (;;) {
        const std::uint64_t t = now();
        auto it = std::min_element(g_events.begin(), g_events.end(), [](const Event &a, const Event &b) { return a.at < b.at; });
        if (it == g_events.end() || it->at > t) return;
        auto action = std::move(it->action);
        g_events.erase(it);
        action();
    }
}

void refill(Cpu &c) {
    const std::uint64_t t = now(), next = next_event_time();
    std::int64_t slice = kMaxSlice;
    if (next != UINT64_MAX) slice = std::clamp<std::int64_t>(static_cast<std::int64_t>(next - std::min(next, t)), 1, kMaxSlice);
    set_budget(c, slice);
}

// A 50 Hz (PAL) game run at 60 Hz (--ntsc) still times its films by the refresh: Final Fantasy X's European films (25 pictures a
// second, one every two refreshes) ran 20 % fast against their sound. While the video decoder is given work in such a game, the
// refresh is 50 Hz again (the window paces at refresh_rate), and 60 Hz once it has had none for 20 refreshes.
std::atomic<bool> g_film_50{false};
std::uint64_t g_film_decoded = 0, g_film_last = 0;

std::uint64_t frame_cycles() { return kEeClock / static_cast<std::uint64_t>(refresh_rate()); }

void watch_film() {
    static const bool off = std::getenv("PS2_FILM_50") && std::string(std::getenv("PS2_FILM_50")) == "0";
    if (off || !g_options.rate_forced || g_options.pal || hw::crt_mode() != 3u) {
        if (g_film_50.load(std::memory_order_relaxed)) g_film_50.store(false, std::memory_order_relaxed);
        return;
    }
    const std::uint64_t decoded = ipu::decode_commands();
    if (decoded != g_film_decoded) {
        g_film_decoded = decoded;
        g_film_last = g_frames;
        if (!g_film_50.load(std::memory_order_relaxed)) {
            g_film_50.store(true, std::memory_order_relaxed);
            std::fprintf(stderr, "[video] f%llu a film plays: 50 Hz while it does (the PAL game times it by the refresh; PS2_FILM_50=0 keeps 60)\n",
                         static_cast<unsigned long long>(g_frames));
        }
    } else if (g_film_50.load(std::memory_order_relaxed) && g_frames - g_film_last > 20) {
        g_film_50.store(false, std::memory_order_relaxed);
        std::fprintf(stderr, "[video] f%llu the film ended: 60 Hz again\n", static_cast<unsigned long long>(g_frames));
    }
}

void dump_frame() {
    std::vector<std::uint32_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!gs::display(rgba, w, h)) return;
    char name[32];
    std::snprintf(name, sizeof name, "/frame_%05llu.ppm", static_cast<unsigned long long>(g_frames));
    std::FILE *f = os::open(g_options.frames_dir + name, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (std::uint32_t p : rgba) {
        const std::uint8_t px[3] = {static_cast<std::uint8_t>(p), static_cast<std::uint8_t>(p >> 8), static_cast<std::uint8_t>(p >> 16)};
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
}

// (tests) PS2_TEST_TOUR=<file>: the game itself taken from place to place: at each line's frame, its room, entrance and moment of the story, as the game's own
// scripts ask for them (PAL: the save data at 0x3194D0, the request at 0x580E44). walk: the stick in circles and the confirm button now and then (0: the button alone; 2: nothing)
void test_tour() {
    struct Stop { std::uint64_t frame; unsigned room, entrance; int story, walk; };
    static const std::vector<Stop> stops = [] {
        std::vector<Stop> v;
        if (const std::string path = os::env("PS2_TEST_TOUR"); !path.empty())
            if (std::ifstream in(os::path(path)); in) {
                std::string line;
                while (std::getline(in, line)) {
                    Stop s{};
                    unsigned long long f = 0;
                    if (std::sscanf(line.c_str(), "%llu %u %u %d %d", &f, &s.room, &s.entrance, &s.story, &s.walk) == 5) s.frame = f, v.push_back(s);
                }
            }
        return v;
    }();
    if (stops.empty()) return;
    static std::size_t at = 0;
    const auto u16 = [](std::uint32_t a) { return static_cast<unsigned>(g_ram[a] | (g_ram[a + 1] << 8)); };
    while (at < stops.size() && stops[at].frame <= g_frames) {
        const Stop &s = stops[at++];
        std::fprintf(stderr, "[tour] %llu: leaving room %u (story %u, battle %u) for %u/%u, story %d\n", static_cast<unsigned long long>(g_frames), u16(0x3194D0), u16(0x31A0BC), g_ram[0x3151B0], s.room, s.entrance, s.story);
        g_ram[0x3194DD] = g_ram[0x3194DC], g_ram[0x3194D2] = g_ram[0x3194D0], g_ram[0x3194D3] = g_ram[0x3194D1];
        g_ram[0x3194D0] = static_cast<std::uint8_t>(s.room), g_ram[0x3194D1] = static_cast<std::uint8_t>(s.room >> 8), g_ram[0x3194DC] = static_cast<std::uint8_t>(s.entrance);
        if (s.story >= 0) g_ram[0x31A0BC] = static_cast<std::uint8_t>(s.story), g_ram[0x31A0BD] = static_cast<std::uint8_t>(s.story >> 8);
        g_ram[0x580E44] = 1, g_ram[0x580E45] = g_ram[0x580E46] = g_ram[0x580E47] = 0;
    }
    if (!at) return;
    const Stop &s = stops[at - 1];
    const std::uint64_t t = g_frames - s.frame;
    const int side = static_cast<int>(t / 60 % 4);
    const bool go = s.walk == 1 && t > 150;
    set_pad_axis(2, go && side == 1 ? 0xFF : go && side == 3 ? 0x00 : 0x80, 0), set_pad_axis(3, go && side == 0 ? 0x00 : go && side == 2 ? 0xFF : 0x80, 0);
    set_pad_buttons(s.walk != 2 && t > 100 && t % 100 < 4 ? 0x4000 : 0, 0);
}

void apply_presses() {
    test_tour();
    // Once the last press is over the pad is left alone, so the web page's live input works after a scripted start.
    std::uint64_t last = 0;
    for (const Press &p : g_options.presses) last = std::max<std::uint64_t>(last, p.frame + p.frames);
    if (!g_options.presses.empty() && g_frames <= last) {
        std::uint16_t mask = 0;
        std::uint8_t stick = 0;
        for (const Press &p : g_options.presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) {
                mask |= p.buttons;
                stick |= p.stick;
            }
        set_pad_buttons(mask, 0);
        set_pad_axis(2, (stick & 4u) ? 0x00 : (stick & 8u) ? 0xFF : 0x80, 0);
        set_pad_axis(3, (stick & 1u) ? 0x00 : (stick & 2u) ? 0xFF : 0x80, 0);
    }
    if (!g_options.axis_presses.empty()) {
        // Outside a hold the stick rests; within one it takes the given tilt.
        std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};
        for (const AxisPress &p : g_options.axis_presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) axes[p.axis] = p.value;
        for (int a = 0; a < 4; ++a) set_pad_axis(a, axes[a], 0);
    }
}

std::mutex g_pad_lock;
PadSample g_pad_in[2];
unsigned g_pad_dirty = 0;  // ports whose state the host changed since the last frame

void pad_init() {
    static const bool once = [] {
        g_pad_in[0].connected = true;  // port 1 is plugged in from the start (g_plugged in sio2.cpp), port 2 is not
        return true;
    }();
    (void)once;
}

void latch_pads() {
    PadSample pads[2];
    unsigned apply;
    {
        std::lock_guard<std::mutex> hold(g_pad_lock);
        pad_init();
        pads[0] = g_pad_in[0];
        pads[1] = g_pad_in[1];
        apply = g_pad_dirty;
        g_pad_dirty = 0;
    }
    quick::pads_hook(pads, apply);
    for (int p = 0; p < 2; ++p) {
        if (!(apply & (1u << p))) continue;
        iop::sio2::set_buttons(p, pads[p].buttons);
        for (int a = 0; a < 4; ++a) iop::sio2::set_axis(p, a, pads[p].axes[a]);
        iop::sio2::set_pressure(p, 8, pads[p].l2);
        iop::sio2::set_pressure(p, 9, pads[p].r2);
        iop::sio2::set_connected(p, pads[p].connected);
    }
}

void time_frames() {
    static const char *spec = std::getenv("PS2_TIME");
    if (!spec) return;
    static const std::uint64_t from = std::strtoull(spec, nullptr, 10);
    static const std::uint64_t count = std::strchr(spec, ',') ? std::strtoull(std::strchr(spec, ',') + 1, nullptr, 10) : 500;
    static std::chrono::steady_clock::time_point start;
    if (g_frames == from) {
        gs::flush_and_wait();
        start = std::chrono::steady_clock::now();
    } else if (g_frames == from + count) {
        gs::flush_and_wait();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[time] frames %llu-%llu: %.2f ms per frame\n", static_cast<unsigned long long>(from), static_cast<unsigned long long>(from + count), ms / static_cast<double>(count));
    }
}

// Host flags the translation can test (eerecomp --toggles, a COND_ADDRESS of kHostFlags + 2*n): halfwords in the kernel's part of
// memory, between its syscall table (0x1800) and the bottom of its stack (0x80000 down), which the game cannot use. Written at boot
// and every frame, so an option changed in the menu takes effect on the next picture. Flag 0: the picture is 16:9 or stretched (a
// game's widescreen patch, switched by the picture shape).
constexpr std::uint32_t kHostFlags = 0x00010000u;
std::atomic<bool> g_host_flags[4] = {false, [] { const char *v = std::getenv("PS2_HOST_FLAG1"); return v && *v && *v != '0'; }(), [] { const char *v = std::getenv("PS2_HOST_FLAG2"); return v && *v && *v != '0'; }(), false};
std::atomic<bool> g_host_flag_used[4] = {false, true, false, false};  // flags 2 and 3 are written only once something switched them (2, PS2_HOST_FLAG2: Skip films, for the window only)
void write_host_flags() {
    st16(kHostFlags, g_options.widescreen && !g_options.stretch ? 1u : 0u);   // stretch: the console's own picture, stretched
    // flag 1, PS2_HOST_FLAG1=1: a game option switched in the translation (Final Fantasy X: Al Bhed subtitles translated, the launcher's
    // option; patches/widescreen.toggles)
    // flags 1..3 can be switched while the game runs (ps2::set_host_flag: the quick menu's Game options)
    for (int n = 1; n < 4; ++n)
        if (g_host_flag_used[n].load(std::memory_order_relaxed)) st16(kHostFlags + 2u * static_cast<std::uint32_t>(n), g_host_flags[n].load(std::memory_order_relaxed) ? 1u : 0u);
}

void apply_patches(bool boot) {
    write_host_flags();
    for (const Patch &p : g_options.patches) {
        if (boot ? p.place == 1 : p.place == 0) continue;
        switch (p.bytes) {
        case 1: st8(p.address, static_cast<std::uint8_t>(p.value)); break;
        case 2: st16(p.address, static_cast<std::uint16_t>(p.value)); break;
        case 4: st32(p.address, static_cast<std::uint32_t>(p.value)); break;
        default: st64(p.address, p.value); break;
        }
    }
}

// PS2_TRACK=address,length (hex, bytes of main memory): at every frame print the words of that range that changed since the
// last frame ("[track] frame N addr value"), the first frame prints them all. For finding what a game keeps in a state variable.
void track_words() {
    static const char *spec = std::getenv("PS2_TRACK");
    static const bool small_only = std::getenv("PS2_TRACK_SMALL") != nullptr;  // only changes between two values below 256 (state numbers, flags)
    static std::uint32_t base = 0, len = 0;
    static std::vector<std::uint32_t> last;
    static bool first = true;
    if (!spec) return;
    if (first) {
        first = false;
        if (std::sscanf(spec, "%x,%x", &base, &len) != 2) len = 0;
        len &= ~3u;
        last.assign(len / 4, 0);
    }
    for (std::uint32_t i = 0; i < len / 4; ++i) {
        const std::uint32_t v = ld32(base + i * 4);
        if (v != last[i] || g_frames == 0) {
            if (small_only && (v >= 256 || last[i] >= 256)) { last[i] = v; continue; }
            std::fprintf(stderr, "[track] frame %llu %08X %08X\n", static_cast<unsigned long long>(g_frames), base + i * 4, v);
            last[i] = v;
        }
    }
}

// PS2_IOP_LOAD=1: every 100 frames, the real time per frame the emulation thread spent on the IOP side (see load_stats.hpp)
void report_load() {
    if (!cost::g_on || g_frames % 100 != 0) return;
    static std::uint64_t last_ns[cost::kParts] = {}, last_count[cost::kParts] = {}, last_cycles = 0, last_bytes = 0, last_frame = 0;
    const double frames = static_cast<double>(g_frames - last_frame);
    if (frames <= 0) return;
    auto ms = [&](int p) { return static_cast<double>(cost::g_ns[p] - last_ns[p]) / 1e6 / frames; };
    auto calls = [&](int p) { return static_cast<double>(cost::g_count[p] - last_count[p]) / frames; };
    std::fprintf(stderr,
                 "[load] frames %llu-%llu, ms per frame: sync_iop %.2f (%.0f calls) = iop run %.2f [interpreter %.2f for %.0f k cycles, jobs %.2f of which sound chip %.2f (%.0f ticks)] + sif pump %.2f; disc %.3f (%.2f reads, %.1f KB)\n",
                 static_cast<unsigned long long>(last_frame), static_cast<unsigned long long>(g_frames), ms(cost::kSync), calls(cost::kSync), ms(cost::kIopRun), ms(cost::kIopExec),
                 static_cast<double>(cost::g_exec_cycles - last_cycles) / 1000.0 / frames, ms(cost::kIopJobs), ms(cost::kSpuTick), calls(cost::kSpuTick), ms(cost::kSifPump), ms(cost::kDisc),
                 calls(cost::kDisc), static_cast<double>(cost::g_disc_bytes - last_bytes) / 1024.0 / frames);
    for (int p = 0; p < cost::kParts; ++p) {
        last_ns[p] = cost::g_ns[p];
        last_count[p] = cost::g_count[p];
    }
    last_cycles = cost::g_exec_cycles;
    last_bytes = cost::g_disc_bytes;
    last_frame = g_frames;
}

void path1_vblank_fence();
void path1_vblank_hand_on();

#ifndef __EMSCRIPTEN__
// Recomp Achievements: the launcher's rules read the EE's RAM at the console's own addresses (0x00000000 to 0x01FFFFFF), once a frame.
// Started outside RecompLauncher every call returns at once (no RL_SESSION). PS2_ACH_ID / PS2_ACH_VERSION: the recomp's id and version.
namespace achievements {
std::uint32_t read_ram(std::uint32_t address, std::uint8_t *buffer, std::uint32_t bytes, void *) {
    if (address >= kRamSize || bytes > kRamSize - address) return 0;
    std::memcpy(buffer, g_ram + address, bytes);
    return bytes;
}
void start() {
    static bool started = false;
    if (started) return;
    started = true;
    const std::string id = os::env("PS2_ACH_ID"), version = os::env("PS2_ACH_VERSION");
    if (!id.empty()) rl_ach_set_info(id.c_str(), version.c_str());
    if (rl_ach_init("ps2", read_ram, nullptr)) std::fprintf(stderr, "[achievements] connected to RecompLauncher\n");
}

// Code events from rules on the RAM (framework.md 8.4): PS2_ACH_EVENTS names a text file, one rule per line ('#' starts a comment):
//   event <name> <cond> [and <cond>]...   fires <name> once, the first time all its conditions hold
//   gate <cond>                           rules are only checked while this holds (a new game's leftovers from the last save are ignored)
//   jump <u8|u16|u32> <address> <n>       this value moving by more than n between two checks means a save was loaded:
//                                         what fires then (and right after a save state) is sent as "earlier", the player already had it
//   <cond> = <u8|u16|u32> <address>[..<end>] [&<mask>] <==|!=|>=|<=|>|<> <value>   (numbers in decimal or 0x hex; with ..<end>
//            the condition holds when it holds at any address from <address> up to <end>, in steps of the size)
//            or <u8|u16|u32> <address> [&<mask>] rises: holds when the value went up since the last check while playing (a count of
//            wins, say: fires live at each new one, as the HD Remaster gives its trophy at every win); a value that changes with a
//            loaded save or state is only taken in, never fired (another rule for the same event gives what the save already had)
// Checked twice a second. With events the launcher gives the player what a loaded save already has, which memory rules can't.
namespace events {
struct Cond {
    std::uint32_t size = 0, address = 0, end = 0, mask = 0xFFFFFFFFu, value = 0;
    int op = 0;  // 0 ==, 1 !=, 2 >=, 3 <=, 4 >, 5 <, 6 rises
    std::uint32_t last = 0;   // rises: the value at the last check
    bool seen = false;        //        and whether there was one
};
struct Rule {
    std::string name;
    std::vector<Cond> conds;
    bool fired = false;
};
std::vector<Rule> g_rules;
Cond g_gate, g_jump;
bool g_has_gate = false, g_has_jump = false, g_have_last = false, g_earlier_next = false;
std::uint32_t g_jump_by = 0, g_last = 0;

std::uint32_t read(const Cond &c, std::uint32_t address) {
    if (address >= kRamSize || c.size > kRamSize - address) return 0;
    std::uint32_t v = 0;
    std::memcpy(&v, g_ram + address, c.size);  // little-endian like the EE
    return v & c.mask;
}
std::uint32_t read(const Cond &c) { return read(c, c.address); }
bool holds_at(const Cond &c, std::uint32_t address) {
    const std::uint32_t v = read(c, address);
    switch (c.op) {
    case 0: return v == c.value;
    case 1: return v != c.value;
    case 2: return v >= c.value;
    case 3: return v <= c.value;
    case 4: return v > c.value;
    case 5: return v < c.value;
    default: return false;   // rises: see check()
    }
}
bool holds(const Cond &c) {
    if (c.end <= c.address) return holds_at(c, c.address);
    for (std::uint32_t a = c.address; a < c.end; a += c.size)
        if (holds_at(c, a)) return true;
    return false;
}
bool number(const std::string &t, std::uint32_t &out) {
    try {
        std::size_t used = 0;
        out = static_cast<std::uint32_t>(std::stoul(t, &used, 0));
        return used == t.size();
    } catch (...) {
        return false;
    }
}
bool size_of(const std::string &t, std::uint32_t &out) {
    out = t == "u8" ? 1 : t == "u16" ? 2 : t == "u32" ? 4 : 0;
    return out != 0;
}
// reads <size> <address> [&<mask>] <op> <value> from the words at i
bool cond(const std::vector<std::string> &w, std::size_t &i, Cond &c) {
    static const char *ops[] = {"==", "!=", ">=", "<=", ">", "<"};
    if (i + 1 >= w.size() || !size_of(w[i], c.size)) return false;
    const std::size_t dots = w[i + 1].find("..");
    if (dots == std::string::npos ? !number(w[i + 1], c.address)
                                  : !number(w[i + 1].substr(0, dots), c.address) || !number(w[i + 1].substr(dots + 2), c.end))
        return false;
    i += 2;
    if (i < w.size() && w[i].size() > 1 && w[i][0] == '&') {
        if (!number(w[i].substr(1), c.mask)) return false;
        ++i;
    }
    if (i < w.size() && w[i] == "rises") {
        if (c.end > c.address) return false;
        c.op = 6;
        ++i;
        return true;
    }
    if (i + 1 >= w.size()) return false;
    c.op = -1;
    for (int k = 0; k < 6; ++k)
        if (w[i] == ops[k]) c.op = k;
    if (c.op < 0 || !number(w[i + 1], c.value)) return false;
    i += 2;
    return true;
}
void load() {
    const std::string path = os::env("PS2_ACH_EVENTS");
    if (path.empty()) return;
    std::ifstream in(os::path(path));
    if (!in) {
        std::fprintf(stderr, "[achievements] cannot open the event rules %s\n", path.c_str());
        return;
    }
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (const auto hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        std::istringstream words(line);
        std::vector<std::string> w{std::istream_iterator<std::string>(words), {}};
        if (w.empty()) continue;
        bool ok = false;
        std::size_t i = 1;
        if (w[0] == "gate") {
            ok = cond(w, i, g_gate) && i == w.size();
            g_has_gate = ok;
        } else if (w[0] == "jump" && w.size() == 4) {
            ok = size_of(w[1], g_jump.size) && number(w[2], g_jump.address) && number(w[3], g_jump_by);
            g_has_jump = ok;
        } else if (w[0] == "event" && w.size() > 2) {
            Rule r;
            r.name = w[1];
            i = 2;
            for (;;) {
                Cond c;
                if (!cond(w, i, c)) break;
                r.conds.push_back(c);
                if (i == w.size()) {
                    ok = true;
                    break;
                }
                if (w[i] != "and") break;
                ++i;
            }
            if (ok) g_rules.push_back(r);
        }
        if (!ok) std::fprintf(stderr, "[achievements] event rules line %d not understood: %s\n", n, line.c_str());
    }
    std::fprintf(stderr, "[achievements] %zu event rules from %s\n", g_rules.size(), path.c_str());
}
void state_loaded() { g_earlier_next = true; }
// the game restarted from its power-on picture (quick menu): the events look again as at power-on; what has fired stays fired
void restarted() {
    g_have_last = false;
    g_earlier_next = false;
    for (Rule &r : g_rules)
        for (Cond &c : r.conds) c.seen = false;
}
// Research for new rules: PS2_RAM_FIND=<n>[,<n>...] logs, every 10 frames, each RAM address where one of these 32-bit values shows up
// that did not hold it at the last look (for example a damage of 99999 during a replay, to find where the game keeps it).
void ram_find() {
    static std::vector<std::uint32_t> values;
    static std::vector<std::vector<std::uint32_t>> seen;
    static bool init = false;
    static int logged = 0;
    if (!init) {
        init = true;
        std::string list = os::env("PS2_RAM_FIND");
        std::size_t at = 0;
        while (at < list.size()) {
            const std::size_t comma = list.find(',', at);
            std::uint32_t v = 0;
            if (number(list.substr(at, comma == std::string::npos ? std::string::npos : comma - at), v)) values.push_back(v);
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
        seen.resize(values.size());
    }
    if (values.empty() || g_frames % 10 != 0 || logged > 4000) return;
    for (std::size_t k = 0; k < values.size(); ++k) {
        std::vector<std::uint32_t> now;
        for (std::uint32_t a = 0; a + 4 <= kRamSize; a += 2) {
            std::uint32_t v;
            std::memcpy(&v, g_ram + a, 4);
            if (v == values[k]) now.push_back(a);
        }
        for (const std::uint32_t a : now)
            if (!std::binary_search(seen[k].begin(), seen[k].end(), a) && logged++ < 4000)
                std::fprintf(stderr, "[ramfind] frame %llu value %u at 0x%08X\n", static_cast<unsigned long long>(g_frames), values[k], a);
        seen[k] = std::move(now);
    }
}
// Cheats (the launcher's Cheats section): rules on the RAM in a file of the game's (PS2_CHEATS_FILE), the ones switched on named in
// PS2_CHEATS (comma separated). Checked with the events, twice a second, and never in the check right after a save or a save state was
// loaded (the values that change then are the save's, not the game's). Any cheat on makes the run casual for Recomp Achievements.
//   gain  <name> <size> <addr> [stride <n> count <c>] [pair <offset>] times <k> [max <v>]
//         a rise of the value (in each of the c places) is made k times as big; the word at +offset rises by the same extra
//   share <name> <size> <addr> stride <n> count <c> [pair <offset>] [if <size> <offset> &<mask>]
//         when some of the c places rise, the others (those whose word at +offset has a bit of the mask) rise by the biggest rise too
//   set   <name> <size> <addr> [stride <n> count <c>] |= <mask>     or     ... = <value>     (kept so)
//   copy  <name> <size> <addr> from <addr> stride <n> count <c>     (the places kept the same as those of the second list)
//         gain: [paid <size> <addr>]: what that other place gathered (a rule above already multiplied it) is not multiplied again when it arrives here; what is still
//         on its way when that place starts again from less is forgotten
//         set and copy: [who <size> <addr> <stride> &<mask>]: only the places whose number has a bit of the mask in that third list
namespace cheats {
struct Cheat {
    int kind = 0;  // 0 gain, 1 share, 2 set, 3 copy
    std::uint32_t from = 0, who_size = 0, who_addr = 0, who_stride = 0, who_mask = 0;
    std::uint32_t paid_size = 0, paid_addr = 0, paid_last = 0;
    std::uint64_t owed = 0;   // of what "paid" gathered: not here yet
    std::uint32_t size = 4, addr = 0, stride = 0, count = 1, pair = 0, times = 1, max = 0xFFFFFFFFu, value = 0;
    bool has_pair = false, or_mask = false, has_if = false;
    bool display = false;  // "display": changes only what is shown (a game option, not a cheat): the run's achievements stay normal
    std::uint32_t if_size = 1, if_off = 0, if_mask = 0;
    std::vector<std::uint32_t> last;
    bool seen = false;
    std::string name;
};
std::vector<Cheat> g_cheats;
// the names switched on, comma separated: PS2_CHEATS at the start, then what the quick menu switches (set_cheat); g_reload asks the
// next check to read the rules again
std::mutex g_list_mutex;
std::string g_list = os::env("PS2_CHEATS");
std::atomic<bool> g_reload{false};
bool g_casual_told = false;
std::uint32_t get(std::uint32_t size, std::uint32_t a) {
    if (a >= kRamSize || size > kRamSize - a) return 0;
    std::uint32_t v = 0;
    std::memcpy(&v, g_ram + a, size);
    return v;
}
void put(std::uint32_t size, std::uint32_t a, std::uint32_t v) {
    if (a >= kRamSize || size > kRamSize - a) return;
    std::memcpy(g_ram + a, &v, size);
}
void load() {
    std::string list;
    {
        std::lock_guard<std::mutex> lock(g_list_mutex);
        list = "," + g_list + ",";
    }
    const std::string path = os::env("PS2_CHEATS_FILE");
    if (path.empty() || list.size() <= 2) return;
    std::ifstream in(os::path(path));
    if (!in) {
        std::fprintf(stderr, "[cheats] cannot open %s\n", path.c_str());
        return;
    }
    std::string line, names;
    int n = 0;
    bool casual = false;
    while (std::getline(in, line)) {
        ++n;
        if (const auto hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        std::istringstream words(line);
        std::vector<std::string> w{std::istream_iterator<std::string>(words), {}};
        if (w.size() < 4) continue;
        if (list.find("," + w[1] + ",") == std::string::npos) continue;
        Cheat c;
        c.name = w[1];
        bool ok = (w[0] == "gain" || w[0] == "share" || w[0] == "set" || w[0] == "copy") && size_of(w[2], c.size) && number(w[3], c.addr);
        c.kind = w[0] == "gain" ? 0 : w[0] == "share" ? 1 : w[0] == "copy" ? 3 : 2;
        for (std::size_t i = 4; ok && i < w.size(); ++i) {
            const std::string &k = w[i];
            const bool more = i + 1 < w.size();
            if (k == "stride" && more) ok = number(w[++i], c.stride);
            else if (k == "count" && more) ok = number(w[++i], c.count);
            else if (k == "pair" && more) ok = number(w[++i], c.pair), c.has_pair = true;
            else if (k == "times" && more) ok = number(w[++i], c.times);
            else if (k == "max" && more) ok = number(w[++i], c.max);
            else if (k == "if" && i + 3 < w.size() && w[i + 3].size() > 1 && w[i + 3][0] == '&')
                ok = size_of(w[i + 1], c.if_size) && number(w[i + 2], c.if_off) && number(w[i + 3].substr(1), c.if_mask), c.has_if = true, i += 3;
            else if (k == "from" && more) ok = number(w[++i], c.from);
            else if (k == "paid" && i + 2 < w.size()) ok = size_of(w[i + 1], c.paid_size) && number(w[i + 2], c.paid_addr), i += 2;
            else if (k == "who" && i + 4 < w.size() && w[i + 4].size() > 1 && w[i + 4][0] == '&')
                ok = size_of(w[i + 1], c.who_size) && number(w[i + 2], c.who_addr) && number(w[i + 3], c.who_stride) && number(w[i + 4].substr(1), c.who_mask), i += 4;
            else if (k == "|=" && more) ok = number(w[++i], c.value), c.or_mask = true;
            else if (k == "=" && more) ok = number(w[++i], c.value);
            else if (k == "display") c.display = true;
            else ok = false;
        }
        if (!ok || c.count == 0 || c.count > 64) {
            std::fprintf(stderr, "[cheats] line %d not understood: %s\n", n, line.c_str());
            continue;
        }
        if (!c.display) casual = true;
        g_cheats.push_back(c);
        if (names.find(w[1]) == std::string::npos) names += (names.empty() ? "" : ", ") + w[1];
    }
    if (!g_cheats.empty()) {
        std::fprintf(stderr, "[cheats] on: %s%s\n", names.c_str(), casual ? " (achievements of this run count as casual)" : "");
        if (casual && !g_casual_told) g_casual_told = true, rl_ach_casual("cheats");
    }
}
// the gate of the events failed (a new game, the title screen): the next check only takes the values in
const bool g_cheat_log = [] { const char *v = std::getenv("PS2_CHEATS_LOG"); return v && *v && *v != '0'; }();
bool g_open = false;
void forget() {
    for (Cheat &c : g_cheats) c.seen = false;
    g_open = false;
}
// what has to stay as it is, or to follow another list: in every frame, because the game may use it right after it changes
void hold() {
    if (!g_open) return;
    for (Cheat &c : g_cheats) {
        if (c.kind < 2) continue;
        for (std::uint32_t i = 0; i < c.count; ++i) {
            if (c.who_size && !(get(c.who_size, c.who_addr + i * c.who_stride) & c.who_mask)) continue;
            const std::uint32_t a = c.addr + i * c.stride, v = get(c.size, a), want = c.kind == 3 ? get(c.size, c.from + i * c.stride) : c.or_mask ? (v | c.value) : c.value;
            if (v != want) put(c.size, a, want);
        }
    }
}
void tick(bool loaded) {
    static bool ready = false;
    if (!ready) ready = true, load();
    if (g_reload.exchange(false)) {
        g_cheats.clear();
        load();
        if (g_cheats.empty()) std::fprintf(stderr, "[cheats] none on\n");
    }
    g_open = true;
    for (Cheat &c : g_cheats) {
        if (c.kind >= 2) continue;
        c.last.resize(c.count);
        std::vector<std::uint32_t> now(c.count);
        for (std::uint32_t i = 0; i < c.count; ++i) now[i] = get(c.size, c.addr + i * c.stride);
        const std::uint32_t paid = c.paid_size ? get(c.paid_size, c.paid_addr) : 0;
        if (!c.seen || loaded) c.owed = paid;
        else if (paid > c.paid_last) c.owed += paid - c.paid_last;
        if (c.seen && !loaded) {
            if (c.kind == 0) {
                for (std::uint32_t i = 0; i < c.count; ++i) {
                    if (now[i] <= c.last[i] || c.times <= 1) continue;
                    std::uint64_t rise = now[i] - c.last[i];
                    const std::uint64_t arrived = std::min(rise, c.owed);
                    c.owed -= arrived, rise -= arrived;
                    if (!rise) continue;
                    const std::uint64_t extra = std::min<std::uint64_t>(rise * (c.times - 1), c.max - std::min(c.max, now[i]));
                    const std::uint32_t a = c.addr + i * c.stride;
                    put(c.size, a, now[i] + static_cast<std::uint32_t>(extra));
                    if (c.has_pair) put(c.size, a + c.pair, get(c.size, a + c.pair) + static_cast<std::uint32_t>(extra));
                    now[i] += static_cast<std::uint32_t>(extra);
                    if (g_cheat_log) std::fprintf(stderr, "[cheats] %s: %u -> %u at 0x%06X (frame %llu)\n", c.name.c_str(), c.last[i], now[i], a, static_cast<unsigned long long>(g_frames));
                }
            } else {
                std::uint32_t best = 0;
                for (std::uint32_t i = 0; i < c.count; ++i)
                    if (now[i] > c.last[i]) best = std::max(best, now[i] - c.last[i]);
                if (best > 0)
                    for (std::uint32_t i = 0; i < c.count; ++i) {
                        const std::uint32_t a = c.addr + i * c.stride;
                        if (now[i] > c.last[i]) continue;
                        if (c.has_if && (get(c.if_size, a + c.if_off) & c.if_mask) == 0) continue;
                        put(c.size, a, now[i] + best);
                        if (c.has_pair) put(c.size, a + c.pair, get(c.size, a + c.pair) + best);
                        now[i] += best;
                        if (g_cheat_log) std::fprintf(stderr, "[cheats] %s: +%u at 0x%06X (frame %llu)\n", c.name.c_str(), best, a, static_cast<unsigned long long>(g_frames));
                    }
            }
        }
        if (c.seen && paid < c.paid_last) c.owed = paid;   // (only now: its last part may have arrived since the check before)
        c.paid_last = paid;
        c.seen = true;
    }
    // the values after every cheat of this check (one cheat's extra is not another's rise at the next check)
    for (Cheat &c : g_cheats) {
        if (c.kind >= 2) continue;
        c.last.resize(c.count);
        for (std::uint32_t i = 0; i < c.count; ++i) c.last[i] = get(c.size, c.addr + i * c.stride);
    }
}
}  // namespace cheats
void set_cheat_on(const std::string &name, bool on) {
    std::lock_guard<std::mutex> lock(cheats::g_list_mutex);
    std::string list = "," + cheats::g_list + ",";
    const std::string key = "," + name + ",";
    const bool has = list.find(key) != std::string::npos;
    if (on == has) return;
    if (on) list += name + ",";
    else list.erase(list.find(key), key.size() - 1);
    while (list.find(",,") != std::string::npos) list.erase(list.find(",,"), 1);
    if (!list.empty() && list.front() == ',') list.erase(0, 1);
    if (!list.empty() && list.back() == ',') list.pop_back();
    cheats::g_list = list;
    cheats::g_reload = true;
    std::fprintf(stderr, "[options] cheat %s %s (now on: %s)\n", name.c_str(), on ? "on" : "off", list.empty() ? "none" : list.c_str());
}
bool cheat_is_on(const std::string &name) {
    std::lock_guard<std::mutex> lock(cheats::g_list_mutex);
    return ("," + cheats::g_list + ",").find("," + name + ",") != std::string::npos;
}

void check() {
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        load();
    }
    ram_find();
    if (g_frames % 30 != 0) {
        cheats::hold();
        return;
    }
    bool earlier = g_earlier_next;
    if (g_has_jump) {
        const std::uint32_t now = read(g_jump);
        if (g_have_last && (now > g_last ? now - g_last : g_last - now) > g_jump_by) {
            earlier = true;
            rl_ach_save_loaded();
        }
        g_last = now;
        g_have_last = true;
    }
    if (g_has_gate && !holds(g_gate)) {
        cheats::forget();
        return;
    }
    cheats::tick(earlier);
    cheats::hold();
    if (g_rules.empty()) {
        g_earlier_next = false;
        return;
    }
    g_earlier_next = false;
    for (Rule &r : g_rules) {
        // rises: compare with the last check (every check, fired or not); after a load only the new value is taken in
        bool rose = true, has_rise = false;
        for (Cond &c : r.conds) {
            if (c.op != 6) continue;
            has_rise = true;
            const std::uint32_t now = read(c);
            rose = rose && c.seen && !earlier && now > c.last;
            c.last = now;
            c.seen = true;
        }
        if (r.fired) continue;
        bool all = !has_rise || rose;
        for (const Cond &c : r.conds) all = all && (c.op == 6 || holds(c));
        if (!all) continue;
        r.fired = true;
        if (earlier) rl_ach_event_earlier(r.name.c_str());
        else rl_ach_event(r.name.c_str());
        std::fprintf(stderr, "[achievements] event %s%s (frame %llu)\n", r.name.c_str(), earlier ? " (earlier)" : "",
                     static_cast<unsigned long long>(g_frames));
    }
}
}  // namespace events
}  // namespace achievements
#endif

// --- The game's message windows: tutorial windows for the film skip's button, and a research log ---
// The game's file of the film skip (PS2_FILM_FILE) can describe the game's message windows, so the skip also closes tutorial windows:
//   window_array <address> <slots>   an array of window slots (more than one line for more arrays)
//   window_size <bytes>              bytes per slot; a slot is in use while its first byte is 1
//   window_state <offset>            the slot's state: 2 while the window is up and waits for a press (other values: opening, closing)
//   window_text <offset>             the address of the window's text
//   tutorial_title <bytes...>        a tutorial: one window up whose text starts with these bytes (its title) and another one up beside it
//   tutorial_not u8 <address>        no tutorial skip while this byte is not 0 (Final Fantasy X: in a battle)
//   tutorial_story u16 <address> <n> no tutorial skip while this value (the story's progress) is below n
// PS2_WINDOW_LOG=1 (research): each change of a window in use (slot, state, text) is written to the log with the start of its text.
namespace windows {
struct Rules {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> arrays;  // address, slots
    std::uint32_t size = 0, state = 0, text = 0;
    std::vector<std::uint8_t> title, body;      // the starts of a tutorial's title and of its text window
    std::vector<std::uint8_t> title_no, body_no;  // bytes the title / the text window may not hold (a second line, a choice)
    std::vector<std::vector<std::uint8_t>> title_not;   // titles holding one of these texts are not tutorials (FFX: the Sphere Grid choice at a new game)
    std::vector<std::uint8_t> page, page_no;      // a tutorial's later pages (FFX: the Sphere Grid's 40 pages after its title), and what they may not hold
    std::uint32_t session = 0;                    // vblanks a tutorial goes on after its last page while the game's menu is open (the pause between two pages)
    std::uint32_t session_field = 0;              // the same with the menu closed (0: as session)
    std::uint32_t menu_addr = 0;                  // u8 not 0 while the game's menu is open
    bool has_menu = false;
    std::uint32_t not_addr = 0, story_addr = 0, story_min = 0;
    bool has_not = false, has_story = false;
};
std::uint32_t num(const std::string &t) { return static_cast<std::uint32_t>(std::strtoul(t.c_str(), nullptr, 0)); }
const Rules &rules() {
    static const Rules r = [] {
        Rules out;
        const std::string path = os::env("PS2_FILM_FILE");
        if (path.empty()) return out;
        std::FILE *f = os::open(path, "r");
        if (!f) return out;
        char line[512];
        while (std::fgets(line, sizeof line, f)) {
            std::vector<std::string> w;
            for (char *t = std::strtok(line, " \t\r\n"); t && *t != '#'; t = std::strtok(nullptr, " \t\r\n")) w.push_back(t);
            if (w.empty()) continue;
            if (w[0] == "window_array" && w.size() >= 3) out.arrays.push_back({num(w[1]), num(w[2])});
            else if (w[0] == "window_size" && w.size() >= 2) out.size = num(w[1]);
            else if (w[0] == "window_state" && w.size() >= 2) out.state = num(w[1]);
            else if (w[0] == "window_text" && w.size() >= 2) out.text = num(w[1]);
            else if (w[0] == "tutorial_title") for (std::size_t i = 1; i < w.size(); ++i) out.title.push_back(static_cast<std::uint8_t>(num(w[i])));
            else if (w[0] == "tutorial_text") for (std::size_t i = 1; i < w.size(); ++i) out.body.push_back(static_cast<std::uint8_t>(num(w[i])));
            else if (w[0] == "tutorial_title_without") for (std::size_t i = 1; i < w.size(); ++i) out.title_no.push_back(static_cast<std::uint8_t>(num(w[i])));
            else if (w[0] == "tutorial_text_without") for (std::size_t i = 1; i < w.size(); ++i) out.body_no.push_back(static_cast<std::uint8_t>(num(w[i])));
            else if (w[0] == "tutorial_title_not" && w.size() >= 2) {
                out.title_not.emplace_back();
                for (std::size_t i = 1; i < w.size(); ++i) out.title_not.back().push_back(static_cast<std::uint8_t>(num(w[i])));
            }
            else if (w[0] == "tutorial_page") for (std::size_t i = 1; i < w.size(); ++i) out.page.push_back(static_cast<std::uint8_t>(num(w[i])));
            else if (w[0] == "tutorial_page_without") for (std::size_t i = 1; i < w.size(); ++i) out.page_no.push_back(static_cast<std::uint8_t>(num(w[i])));
            else if (w[0] == "tutorial_session" && w.size() >= 2) out.session = num(w[1]);
            else if (w[0] == "tutorial_session_field" && w.size() >= 2) out.session_field = num(w[1]);
            else if (w[0] == "tutorial_menu" && w.size() >= 3) { out.menu_addr = num(w[2]); out.has_menu = true; }
            else if (w[0] == "tutorial_not" && w.size() >= 3) { out.not_addr = num(w[2]); out.has_not = true; }
            else if (w[0] == "tutorial_story" && w.size() >= 4) { out.story_addr = num(w[2]); out.story_min = num(w[3]); out.has_story = true; }
        }
        std::fclose(f);
        if (!out.arrays.empty()) std::fprintf(stderr, "[tutorial] %zu window arrays from %s; tutorial title %zu bytes\n", out.arrays.size(), path.c_str(), out.title.size());
        return out;
    }();
    return r;
}
std::uint8_t rd8(std::uint32_t a) { return a < kRamSize ? g_ram[a] : 0; }
std::uint32_t rd32(std::uint32_t a) {
    std::uint32_t v = 0;
    if (a + 4 <= kRamSize) std::memcpy(&v, g_ram + a, 4);
    return v;
}
bool starts(std::uint32_t text, const std::vector<std::uint8_t> &with) {
    if (with.empty() || text + with.size() > kRamSize) return false;
    for (std::size_t j = 0; j < with.size(); ++j)
        if (g_ram[text + j] != with[j]) return false;
    return true;
}
// true when the text (up to its end, at most 512 bytes) holds none of the bytes
// true when the text (up to its 0) holds one of these runs of bytes
bool holds_run(std::uint32_t text, const std::vector<std::vector<std::uint8_t>> &runs) {
    for (std::uint32_t j = 0; j < 512 && text + j < kRamSize && g_ram[text + j]; ++j)
        for (const auto &run : runs) {
            std::size_t n = 0;
            while (n < run.size() && text + j + n < kRamSize && g_ram[text + j + n] == run[n]) ++n;
            if (!run.empty() && n == run.size()) return true;
        }
    return false;
}

bool holds_none(std::uint32_t text, const std::vector<std::uint8_t> &bytes) {
    for (std::uint32_t j = 0; j < 512 && text + j < kRamSize; ++j) {
        const std::uint8_t c = g_ram[text + j];
        if (!c) return true;
        for (const std::uint8_t b : bytes)
            if (c == b) return false;
    }
    return true;
}
// what the emulation thread saw at the last vblank (read by the window thread)
std::atomic<bool> g_tutorial_up{false};      // a tutorial window is up and waits for a press, where the skip may act
std::atomic<bool> g_tutorial_shown{false};   // one of a tutorial's windows is in use (opening, up or closing)
std::atomic<std::uint32_t> g_tutorial_serial{0};  // tutorials seen so far (a new title)
std::atomic<bool> g_tutorial_session{false};  // a tutorial is going on: from its title to the pause after its last page
std::atomic<bool> g_tutorial_busy{false};     // ... and a page of it is in use or the game's menu is open (the skip goes fast then)
std::atomic<unsigned> g_restarts{0};   // the game restarted from the power-on picture (quick menu): what this file remembers starts again

void frame() {
    const Rules &r = rules();
    if (r.arrays.empty() || !r.size) return;
    static const bool log = os::env("PS2_WINDOW_LOG") == "1";
    struct Slot { std::uint32_t text = 0; std::uint8_t state = 0; bool used = false; };
    static std::vector<Slot> seen;
    bool title_up = false, title_used = false, body_up = false, body_used = false, page_up = false, page_used = false, other_used = false;
    int up = 0, used = 0;
    std::uint32_t title_text = 0;
    std::size_t k = 0;
    for (const auto &[base, slots] : r.arrays)
        for (std::uint32_t i = 0; i < slots; ++i, ++k) {
            const std::uint32_t a = base + i * r.size;
            const bool in_use = rd8(a) == 1;
            const std::uint8_t state = in_use ? rd8(a + r.state) : 0;
            const std::uint32_t text = in_use ? (rd32(a + r.text) & 0x01FFFFFFu) : 0;
            if (in_use) {
                ++used;
                if (state == 2) ++up;
                if (starts(text, r.page) && holds_none(text, r.page_no)) {   // one of a tutorial's pages (its title and text too)
                    page_used = true;
                    page_up |= state == 2;
                } else {
                    other_used = true;   // a talk, a choice: not a tutorial's
                }
                if (starts(text, r.title) && holds_none(text, r.title_no) && !holds_run(text, r.title_not)) {
                    title_used = true;
                    title_up |= state == 2;
                    title_text = text;
                } else if (starts(text, r.body) && holds_none(text, r.body_no)) {
                    body_used = true;
                    body_up |= state == 2;
                }
            }
            if (log) {
                if (seen.size() <= k) seen.resize(k + 1);
                Slot &s = seen[k];
                if (s.used != in_use || s.state != state || s.text != text) {
                    s = {text, state, in_use};
                    std::string t;
                    for (std::uint32_t j = 0; in_use && j < 72 && text + j < kRamSize; ++j) {
                        const std::uint8_t c = g_ram[text + j];
                        if (!c) break;
                        char b[8];
                        if (c >= 0x50 && c < 0x6A) t += static_cast<char>('A' + c - 0x50);
                        else if (c >= 0x70 && c < 0x8A) t += static_cast<char>('a' + c - 0x70);
                        else if (c >= 0x30 && c < 0x3A) t += static_cast<char>('0' + c - 0x30);
                        else if (c == 0x3A) t += ' ';
                        else { std::snprintf(b, sizeof b, "{%02X}", c); t += b; }
                    }
                    std::fprintf(stderr, "[window] frame %llu %08X %s state %u text %08X %s\n", static_cast<unsigned long long>(g_frames), a,
                                 in_use ? "in use" : "free", state, text, t.c_str());
                }
            }
        }
    static const bool anywhere = os::env("PS2_TUTORIAL_ANYWHERE") == "1";   // tests: also in battles and before the story's start
    bool allowed = true;
    if (!anywhere && r.has_not && rd8(r.not_addr) != 0) allowed = false;
    // The story counter reads 0 while the game is in a menu (FFX: 0x31A0BC as the Sphere Grid tutorial goes into the menu): the last value
    // that was not 0 counts then (2026-12-20)
    static std::uint32_t story_seen = 0;
    static unsigned restarts_seen = 0;
    const unsigned restarts = g_restarts.load(std::memory_order_relaxed);
    const bool restarted = restarts != restarts_seen;
    restarts_seen = restarts;
    if (restarted) story_seen = 0;   // the last story value of the game before the restart does not count for the new one
    if (r.has_story) {
        if (const std::uint32_t v = static_cast<std::uint32_t>(rd8(r.story_addr)) | static_cast<std::uint32_t>(rd8(r.story_addr + 1)) << 8; v) story_seen = v;
        if (!anywhere && story_seen < r.story_min) allowed = false;
    }
    static std::uint32_t last_title = 0;
    if (restarted) last_title = 0;
    const bool shown = title_used && body_used;
    if (shown && title_text != last_title) {
        last_title = title_text;
        if (allowed) g_tutorial_serial.fetch_add(1, std::memory_order_relaxed);
        std::fprintf(stderr, "[tutorial] frame %llu a tutorial window (%d windows in use)%s\n", static_cast<unsigned long long>(g_frames), used,
                     allowed ? "" : ": not skipped here (battle or before the story's start)");
    }
    if (!shown) last_title = 0;
    // The tutorial goes on after its title: while its pages keep coming (FFX's Sphere Grid: the title, then 75 pages in the menu, each
    // its own window with a pause between), until a pause longer than tutorial_session, a battle, or a window that is not a page (the
    // talk after the tutorial, a choice: the skip and its fast speed stop there)
    // The pause allowed after the last page: long while the game's menu is open (FFX's Sphere Grid shows things itself between pages, up to
    // 372 vblanks), short with it closed (the game goes on: the story after the tutorial is not hurried, 2026-12-20)
    static std::uint64_t until = 0, pages = 0, last_seen = 0;
    static std::uint32_t last_page = 0;
    const bool menu = r.has_menu && rd8(r.menu_addr) != 0;
    static bool menu_was = false;
    if (log && menu != menu_was) std::fprintf(stderr, "[window] frame %llu the game's menu %s\n", static_cast<unsigned long long>(g_frames), menu ? "opens" : "closes");
    menu_was = menu;
    if (allowed && shown) {
        if (!until) pages = 0;
        last_seen = g_frames;
        until = 1;
    } else if (allowed && until && page_used) {
        last_seen = g_frames;
    }
    if (until) until = last_seen + (menu || !r.session_field ? r.session : r.session_field);
    if (until && page_used) {
        std::uint32_t first = 0;   // count the pages: a new text in use
        for (const auto &[base, slots] : r.arrays)
            for (std::uint32_t i = 0; i < slots && !first; ++i) {
                const std::uint32_t a = base + i * r.size;
                const std::uint32_t text = rd8(a) == 1 ? (rd32(a + r.text) & 0x01FFFFFFu) : 0;
                if (text && starts(text, r.page) && holds_none(text, r.page_no)) first = text;
            }
        if (first && first != last_page) { last_page = first; ++pages; }
    }
    static std::uint32_t not_allowed = 0;   // frames in a row with the battle flag up or the story before its start (a flag can blink as a menu opens)
    not_allowed = allowed ? 0 : not_allowed + 1;
    if (until && (restarted || not_allowed > 25 || g_frames > until || (other_used && !shown))) {
        std::fprintf(stderr, "[tutorial] frame %llu the tutorial is over (%llu pages; %s; flag %u, story %u)\n", static_cast<unsigned long long>(g_frames),
                     static_cast<unsigned long long>(pages), not_allowed > 25 ? "a battle, or before the story" : g_frames > until ? "no page for a while" : "a window that is not a page",
                     r.has_not ? rd8(r.not_addr) : 0u, story_seen);
        until = 0;
        last_page = 0;
    }
    const bool session = allowed && until != 0;
    g_tutorial_session.store(session, std::memory_order_relaxed);
    g_tutorial_busy.store(session && (page_used || menu), std::memory_order_relaxed);
    g_tutorial_up.store(session && (title_up || body_up || page_up), std::memory_order_relaxed);
    g_tutorial_shown.store(session && (shown || page_used), std::memory_order_relaxed);
}
}  // namespace windows

void vblank() {
    ++g_frames;
    iop::kernel::film_tick();
    windows::frame();
#ifndef __EMSCRIPTEN__
    rl_ach_frame();
    achievements::events::check();
#endif
    crash::test_poll(crash::Thread::Game);
    // Offline EE cache preparation: capture only explicitly requested frames.
    // Disabled for normal runs; the filenames retain the frame and address so
    // a headless preparer can associate each image with the scripted input.
    static const auto aot_capture = [] {
        struct Config {
            std::string dir;
            std::vector<std::uint64_t> frames;
            std::vector<std::uint32_t> bases;
        } config;
        config.dir = os::env("PS2_CAPTURE_AOT_DIR");
        const std::string list = os::env("PS2_CAPTURE_AOT_FRAMES");
        const std::string base_list = os::env("PS2_CAPTURE_AOT_BASES");
        if (config.dir.empty() || list.empty() || base_list.empty()) return config;
        const auto parse_list = [](const std::string &text, bool addresses, auto &output) {
            std::size_t at = 0;
            while (at < text.size()) {
                const std::size_t next = text.find(',', at);
                const std::string token = text.substr(at, next == std::string::npos ? next : next - at);
                const char *digits = token.c_str();
                int radix = 10;
                if (addresses && token.size() > 2 && token[0] == '0' &&
                    (token[1] == 'x' || token[1] == 'X')) {
                    digits += 2;
                    radix = 16;
                }
                char *end = nullptr;
                const auto value = std::strtoull(digits, &end, radix);
                if (end == digits || *end) { output.clear(); return false; }
                output.push_back(value);
                if (next == std::string::npos) break;
                at = next + 1;
            }
            return !output.empty();
        };
        if (!parse_list(list, false, config.frames)) {
            std::fprintf(stderr, "[aot-capture] invalid PS2_CAPTURE_AOT_FRAMES list\n");
            return config;
        }
        std::vector<std::uint64_t> parsed_bases;
        if (!parse_list(base_list, true, parsed_bases)) {
            std::fprintf(stderr, "[aot-capture] invalid PS2_CAPTURE_AOT_BASES list\n");
            config.frames.clear();
            return config;
        }
        for (const auto base : parsed_bases) {
            constexpr std::uint32_t unit = 0x4000u;
            if (base == 0 || base > kRamSize - unit || base % unit != 0) {
                std::fprintf(stderr, "[aot-capture] invalid EE RAM base: %llX\n",
                             static_cast<unsigned long long>(base));
                config.frames.clear();
                config.bases.clear();
                return config;
            }
            config.bases.push_back(static_cast<std::uint32_t>(base));
        }
        std::sort(config.frames.begin(), config.frames.end());
        config.frames.erase(std::unique(config.frames.begin(), config.frames.end()), config.frames.end());
        std::sort(config.bases.begin(), config.bases.end());
        config.bases.erase(std::unique(config.bases.begin(), config.bases.end()), config.bases.end());
        return config;
    }();
    if (!aot_capture.frames.empty() &&
        std::binary_search(aot_capture.frames.begin(), aot_capture.frames.end(), g_frames)) {
        std::error_code error;
        std::filesystem::create_directories(aot_capture.dir, error);
        if (error) std::fprintf(stderr, "[aot-capture] cannot create directory: %s\n", error.message().c_str());
        else for (const std::uint32_t base : aot_capture.bases) {
            constexpr std::uint32_t unit = 0x4000u, cap = 0x400000u;
            std::uint32_t size = 0;
            while (size < cap && base + size + unit <= kRamSize &&
                   std::any_of(g_ram + base + size, g_ram + base + size + unit,
                               [](std::uint8_t byte) { return byte != 0; })) size += unit;
            if (!size) continue;
            char filename[80];
            std::snprintf(filename, sizeof filename, "frame_%010llu_%08X.bin",
                          static_cast<unsigned long long>(g_frames), base);
            const auto path = (std::filesystem::path(aot_capture.dir) / filename).string();
            if (std::FILE *file = os::open(path, "wb")) {
                const auto written = std::fwrite(g_ram + base, 1, size, file);
                std::fclose(file);
                std::fprintf(stderr, "[aot-capture] frame %llu base %08X bytes %u written %zu\n",
                             static_cast<unsigned long long>(g_frames), base, size, written);
            } else std::fprintf(stderr, "[aot-capture] cannot write %s\n", path.c_str());
        }
    }
    report_load();
    time_frames();
    apply_presses();
    latch_pads();
    quick::frame_check();
    apply_patches(false);
    track_words();
    ee::live::frame_tick();   // code windows that settled are translated in the background, finished libraries come in here (docs/gvz.md)
    path1_vblank_fence();
    if (g_options.on_vblank) g_options.on_vblank();
    path1_vblank_hand_on();
    iop::sio2::flush_cards();
    if (g_options.trace_iop_modules && g_frames % 25 == 0) std::fprintf(stderr, "[frame] %llu prims %llu\n", static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(gs::primitives_drawn()));
    if (!g_options.frames_dir.empty() && frame_capture_requested(g_frames)) dump_frame();
    hw::vblank_start();
    iop::vblank(true);
    schedule(hw::kEventVblankEnd + 100, now() + hblank_cycles() * 22u, [] { iop::vblank(false); });
    kernel::on_vblank_start();
    if (g_options.max_frames && g_frames >= g_options.max_frames) halt("frame limit reached");
    if (g_options.save_state_frame && g_frames == g_options.save_state_frame) g_state_request = g_file_state_request = true;
    if (quick::vblank_tick()) g_state_request = true;  // F5, F8 or F9 was pressed: served at the same safe point
    watch_film();
    twin::vblank();
    schedule(hw::kEventVblank, now() + frame_cycles(), vblank);
}

void idle(Cpu &c) {
    // A game that waits for a SIGNAL or FINISH interrupt from PATH1 gets it here (gif.hpp): then its handler runs before the clock moves on
    if (gif::path1_live() && gs::path1_may_interrupt() && gif::deliver_path1_live()) return;
    std::uint64_t next = next_event_time();
    if (next == UINT64_MAX && iop::idle()) {
        halt("deadlock: every thread waits and no event is pending");
        return;
    }
    next = std::min(next, now() + kEeClock / 2000);
    g_base = std::max(now(), next);
    g_given = 0;
    c.budget = 0;
    run_due_events();
}

}

void save_context(const Cpu &c, ThreadContext &t) {
    std::memcpy(t.r, c.r, sizeof t.r);
    t.hi = c.hi;
    t.lo = c.lo;
    t.sa = c.sa;
    t.pc = c.pc & ~kUnwind;
    std::memcpy(t.f, c.f, sizeof t.f);
    t.facc = c.facc;
    t.fcr31 = c.fcr31;
}

void load_context(Cpu &c, const ThreadContext &t) {
    std::memcpy(c.r, t.r, sizeof t.r);
    c.hi = t.hi;
    c.lo = t.lo;
    c.sa = t.sa;
    c.pc = t.pc;
    std::memcpy(c.f, t.f, sizeof t.f);
    c.facc = t.facc;
    c.fcr31 = t.fcr31;
}

std::uint64_t now() { return g_base + static_cast<std::uint64_t>(g_given - g_cpu.budget); }

std::uint64_t rtc_seconds() {
    if (g_options.rtc_epoch) return g_options.rtc_epoch + now() / kEeClock;
    return static_cast<std::uint64_t>(std::time(nullptr));
}

std::uint64_t hblank_cycles() { return frame_cycles() * 2u / (refresh_rate() == 50 ? 625u : 525u); }

void set_budget(Cpu &c, std::int64_t cycles) {
    g_base = now();
    g_given = cycles;
    c.budget = static_cast<std::int32_t>(cycles);
}

void schedule(int event, std::uint64_t at, std::function<void()> action) {
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [&](const Event &e) { return e.id == event; }), g_events.end());
    g_events.push_back({event, at, std::move(action)});
}

std::uint64_t scheduled_at(int event) {
    for (const Event &e : g_events)
        if (e.id == event) return e.at;
    return UINT64_MAX;
}

bool preempt(Cpu &c) {
    run_due_events();
    refill(c);
    return g_halted || g_state_request || g_state_operation.load(std::memory_order_relaxed) || kernel::must_unwind();
}

void halt(const std::string &reason) {
    if (!g_halted) std::fprintf(stderr, "[ee] halted: %s\n", reason.c_str());
    g_halted = true;
    g_halt_reason = reason;
}

bool halted() { return g_halted; }
const std::string &halt_reason() { return g_halt_reason; }

bool request_state_operation(bool loading, const char *path, void (*complete)(bool, bool)) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    if (g_state_operation.load(std::memory_order_acquire)) return false;
    g_state_path = path;
    g_state_complete = complete;
    g_state_operation.store(loading ? 2 : 1, std::memory_order_release);
    return true;
}

void set_video_options(std::uint32_t options) { g_video_options.store(options, std::memory_order_relaxed); }
std::uint32_t video_options() { return g_video_options.load(std::memory_order_relaxed); }
std::atomic<std::uint32_t> g_button_icons{0};
void set_button_icons(std::uint32_t layout) { g_button_icons.store(layout, std::memory_order_relaxed); }
std::uint32_t button_icons() { return g_button_icons.load(std::memory_order_relaxed); }
void set_video_scale(std::uint32_t scale) { g_video_scale.store(scale, std::memory_order_relaxed); }
std::uint32_t video_scale() { return g_video_scale.load(std::memory_order_relaxed); }

namespace {

constexpr char kStateMagic[8] = {'P', 'S', '2', 'S', 'T', 'A', 'T', 'E'};
constexpr std::uint32_t kStateVersion = 11;

std::function<void()> event_action(int id, std::uint64_t at) {
    if (id == hw::kEventVblank) return vblank;
    if (id == hw::kEventVblankEnd + 100) return [] { iop::vblank(false); };
    if (id >= hw::kEventCount) return kernel::alarm_action(id - hw::kEventCount);
    return hw::event_action(id, at);
}

std::atomic<std::uint32_t> g_vu_fence{0};  // fences the vector thread has passed (counted here in its place without it)
std::uint32_t g_fences_posted = 0;         // the emulation thread's: fences it has posted (or counted)

void wait_vu_fence(std::uint32_t fence) {
    for (std::uint32_t passed = g_vu_fence.load(); static_cast<std::int32_t>(passed - fence) < 0; passed = g_vu_fence.load())
        gs::queue::wait(g_vu_fence, passed);
}

// A fence behind everything sent to the vector thread so far; returns its number. Without the thread VU1 runs here and has passed it
// at once. The thread that runs VU1 counts it for PATH1 too (gif::path1_fence).
std::uint32_t post_fence() {
    const std::uint32_t fence = ++g_fences_posted;
    if (gs::queue::vu_active()) {
        gs::queue::vu().post(gs::queue::kVuFence, 0, 0, nullptr, 0);
    } else {
        gif::path1_fence();
        g_vu_fence.store(fence);
    }
    return fence;
}

void sync_vu_thread() {
    if (!gs::queue::vu_active()) return;
    wait_vu_fence(post_fence());  // its own fence: the vblank's (below) may still be on the way
}

// PATH1's SIGNAL, FINISH and LABEL at a vblank (gif.hpp): a fence closes what was sent before it, and what the fence of two vblanks ago
// closed is handed on. post_present (on_vblank) returns only once the drawing thread has shown all but the last two pictures, so the
// vector thread, which hands the drawing thread its pictures, has passed the fence posted just before the picture of two vblanks ago: the
// wait below only matters without a drawing thread to pace it (tests), where it costs nothing to speak of. The fence of the vblank before
// is not that far yet: handing on what it closed waited for the vector thread at one vblank in six in Silent Hill 2.
// [0] two vblanks ago, [1] the last vblank, [2] this one.
std::uint32_t g_path1_fences[3] = {0, 0, 0};

void path1_vblank_fence() {
    g_path1_fences[0] = g_path1_fences[1];
    g_path1_fences[1] = g_path1_fences[2];
    g_path1_fences[2] = post_fence();
}

void path1_vblank_hand_on() {
    if (!g_path1_fences[0]) return;
    wait_vu_fence(g_path1_fences[0]);
    gif::deliver_path1_before(g_path1_fences[0]);
}

void machine_state(state::Stream &s) {
    char magic[8];
    std::memcpy(magic, kStateMagic, sizeof magic);
    s.bytes(magic, sizeof magic);
    std::uint32_t version = kStateVersion;
    s.pod(version);
    if (std::memcmp(magic, kStateMagic, sizeof magic) != 0) throw std::runtime_error("not a state file");
    // A state has no room for PATH1 SIGNAL, FINISH and LABEL writes not yet handed on (gif.hpp): a save hands them on first, before anything
    // is written, and a load forgets those of the run it leaves (after the vector thread below has finished its old work).
    if (!s.loading()) gif::save_path1();
    // Our version 4 differs from upstream's 4 (Cpu and thread layouts); 5 adds upstream's waiting HLE RPC replies; 6 adds the disc stream
    // of the IOP (sceCdSt*, where it is and whether it runs), so a state saved while a film or a music stream plays goes on streaming;
    // 7 adds the SIF RPC endpoints kept per server (guest servers, their order) and the IOP-to-EE request packet ring (SIF RPC rework, PR #27);
    // 8 adds the IOP's low-level hardware timers (AllocHardTimer, SetTimerCompare, SetTimerMode) that raise an interrupt;
    // 9 adds the count of GS FINISH events that wait until the game has cleared CSR.FINISH;
    // 10 adds the picture pace's last picture and a hold that is due (kernel.cpp, ps2/pace.hpp).
    if (version != kStateVersion && !(s.loading() && (version >= 4 && version <= 10))) throw std::runtime_error("state file from another version");
    s.set_version(version);
    s.tag("ee");
    s.pod(g_cpu);
    s.bytes(g_ram, kRamSize);
    s.bytes(g_spr, kScratchpadSize);
    s.pod(g_base);
    s.pod(g_given);
    s.pod(g_frames);
    s.pod(g_iop_synced);
    const bool forced_rate = g_options.rate_forced, forced_pal = g_options.pal;
    s.pod(g_options.pal);
    if (forced_rate) g_options.pal = forced_pal;  // --pal / --ntsc win over the state (a 50 Hz disc can be run at 60 Hz to see what a 60 Hz one asks)
    s.vec(g_events, [&s](Event &e) {
        s.pod(e.id);
        s.pod(e.at);
        if (s.loading()) e.action = event_action(e.id, e.at);
    });
    kernel::state(s);
    hw::state(s);
    dmac::state(s);
    sync_vu_thread();
    if (s.loading()) {
        gif::forget_path1();
        g_path1_fences[0] = g_path1_fences[1] = g_path1_fences[2] = 0;
    }
    vif::state(s);
    vu::state(s);
    ipu::state(s);
    gs::state(s);
    gif::state(s);
    iop::state(s);
    sif::state(s);
    s.tag("end");
}

}

bool save_state(const std::string &path) {
    try {
        state::Writer w;
        machine_state(w);
        // temp file + rename: a crash, a kill or a full disk during the write keeps the state that was there before
        std::string why;
        if (!os::replace_file(path, w.out.data(), w.out.size(), &why)) throw std::runtime_error(why);
        std::fprintf(stderr, "[state] saved frame %llu to %s (%zu KB)\n", static_cast<unsigned long long>(g_frames), path.c_str(), w.out.size() >> 10);
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot save: %s\n", e.what());
        return false;
    }
}

bool load_state(const std::uint8_t *data, std::size_t size) {
    try {
        state::Reader r(data, size);
        machine_state(r);
        twin::forget();
        g_resumed = true;
#ifndef __EMSCRIPTEN__
        rl_ach_save_loaded();          // unlocks right after this are not Ranked
        rl_ach_casual("save_state");   // a save state is not a save the game made
        achievements::events::state_loaded();  // what the event rules find next, the state already had
#endif
        std::fprintf(stderr, "[state] loaded frame %llu\n", static_cast<unsigned long long>(g_frames));
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot load: %s\n", e.what());
        return false;
    }
}

bool load_state(const std::string &path) {
    std::ifstream in(os::path(path), std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "[state] cannot open %s\n", path.c_str());
        return false;
    }
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(in), {}};
    if (!load_state(data.data(), data.size())) return false;
    quick::card_note(os::path(path));  // a state made by a quick key has a copy of its memory card beside it; says so if the card differs
    return true;
}

#ifndef __EMSCRIPTEN__
#include "quick_keys.inc"
#else
namespace quick {
void pads_hook(PadSample (&)[2], unsigned &) {}
void frame_check() {}
bool vblank_tick() { return false; }
void service() {}
void finish() {}
void on_present(const gs::DisplayRegs &) {}
std::string card_note(const std::filesystem::path &) { return {}; }
}
bool replay_begin() { return false; }
bool replay_active() { return false; }
int replay_status() { return 0; }
void record_begin_run() {}
void quick_request(QuickKey) {}
bool quick_notice(QuickNotice &) { return false; }
void quick_watchdog() {}
std::string quick_folder(const char *) { return {}; }
std::string quick_newest_state() { return {}; }
std::vector<std::string> quick_state_names() { return {}; }
void quick_load_pick(int) {}
bool quick_state_thumb(int, std::vector<std::uint32_t> &, int &, int &) { return false; }
#endif

std::uint64_t frame_count() { return g_frames; }
int refresh_rate() { return g_options.pal || g_film_50.load(std::memory_order_relaxed) ? 50 : 60; }

bool load_elf(const std::string &path, std::uint32_t &entry) {
    std::ifstream file(os::path(path), std::ios::binary);
    if (!file) return false;
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(file), {}};
    return load_elf(data, entry);
}

bool load_elf(std::span<const std::uint8_t> data, std::uint32_t &entry) {
    if (data.size() < 52 || std::memcmp(data.data(), "\x7f" "ELF", 4) != 0) return false;
    const auto u32 = [&](std::size_t o) { std::uint32_t v; std::memcpy(&v, data.data() + o, 4); return v; };
    const auto u16 = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, data.data() + o, 2); return v; };
    entry = u32(24);
    const std::uint32_t phoff = u32(28);
    // The zero fill of every segment comes first and the file contents after it, so a later segment's zero fill (Tekken 5's
    // overlay area is a 24 MiB segment with no file contents that lies over its own loader code) never wipes the contents of an
    // earlier one. Memory is zero at power-on, so this is what a loader that only copies the file contents gives.
    for (const bool copy : {false, true}) {
        for (std::uint32_t i = 0; i < u16(44); ++i) {
            const std::uint64_t ph = phoff + std::uint64_t{i} * u16(42);
            // The ELF comes from the disc: a program header past the end of the file, or a segment whose sums wrap round 4 GiB,
            // would read past the file or write past the 32 MiB of memory. ELF spec: p_offset + p_filesz lies inside the file and
            // the segment (p_vaddr up to p_memsz, and the p_filesz bytes copied) inside memory.
            if (ph > data.size() || data.size() - ph < 24) {
                std::fprintf(stderr, "[elf] damaged ELF: program header %u lies past the end of the file\n", i);
                return false;
            }
            if (u32(ph) != 1) continue;
            // A segment placed in the scratchpad (0x70000000..0x70003FFF) loads there instead of into main memory
            // (follows upstream 8ebb09b); the same checks apply, against the 16 KiB.
            if (const std::uint32_t at = u32(ph + 8); (at >> 14) == (kScratchpadBase >> 14)) {
                const std::uint32_t offset = u32(ph + 4), filesz = u32(ph + 16), memsz = u32(ph + 20);
                const std::uint32_t start = at & (kScratchpadSize - 1);
                if (std::uint64_t{start} + std::max(memsz, filesz) > kScratchpadSize || std::uint64_t{offset} + filesz > data.size()) {
                    std::fprintf(stderr, "[elf] damaged ELF: segment %u does not fit in the file or in the scratchpad\n", i);
                    return false;
                }
                if (copy) std::memcpy(g_spr + start, data.data() + offset, filesz);
                else if (memsz > filesz) std::memset(g_spr + start + filesz, 0, memsz - filesz);
                continue;
            }
            const std::uint32_t offset = u32(ph + 4), vaddr = physical(u32(ph + 8)), filesz = u32(ph + 16), memsz = u32(ph + 20);
            // A segment with no file contents that starts wholly outside main memory has nothing to load and nothing to clear
            // (Pro Evolution Soccer's boot ELFs end with an empty 0x800 byte entry at 0x03000000 or 0x04000000): it is left out,
            // before any write. One that has contents, or one that starts inside memory and runs past its end, stays refused.
            if (filesz == 0 && vaddr >= kRamSize) {
                if (!copy) std::fprintf(stderr, "[elf] segment %u (empty, %u bytes at 0x%08X) lies outside main memory: ignored\n", i, memsz, vaddr);
                continue;
            }
            if (std::uint64_t{vaddr} + std::max(memsz, filesz) > kRamSize || std::uint64_t{offset} + filesz > data.size()) {
                std::fprintf(stderr, "[elf] damaged ELF: segment %u does not fit in the file or in memory\n", i);
                return false;
            }
            if (copy) {
                std::memcpy(g_ram + vaddr, data.data() + offset, filesz);
                watch_span(vaddr, filesz, "boot:load_exec");
            } else if (memsz > filesz) {
                std::memset(g_ram + vaddr + filesz, 0, memsz - filesz);
            }
        }
    }
    return true;
}

void sync_iop() {
    const cost::Timer whole(cost::kSync);
    const std::uint64_t t = now(), before = std::min(t, g_iop_synced);
    if (t > g_iop_synced) {
        iop::run(t - g_iop_synced);
        g_iop_synced = t;
    }
    const cost::Timer pump_time(cost::kSifPump);
    sif::pump();
    twin::run(t - before);   // (twin)
}

void request_iop_sync() {
    if (g_cpu.budget > 64) set_budget(g_cpu, 64);
}

// The picture pace (ps2/pace.hpp): PS2_PACE (a window run sets it from the game's keys.ini, PS2_PACE_FROM names the
// file) wins over the built-in list of serials. A replay takes it from the recording instead (quick_keys.inc).
static void setup_pace() {
    const std::string serial = pace::serial_of(g_options.program_path);
    if (const std::string setting = os::env("PS2_PACE"); !setting.empty()) {
        if (const int every = pace::parse(setting)) {
            const std::string from = os::env("PS2_PACE_FROM");
            kernel::pace_setup(every, (from.empty() ? "PS2_PACE=" + setting : from + ": pace = " + setting).c_str());
            return;
        }
        std::fprintf(stderr, "[pace] PS2_PACE=%s is not 30, 20, 15, 60 or off: ignored\n", setting.c_str());
    }
    if (const pace::Listed *l = pace::listed(serial)) {
        kernel::pace_setup(l->every, ("built-in list for " + serial + ", " + l->why).c_str());
        return;
    }
    kernel::pace_setup(1, "");
}

void boot(std::uint32_t entry, const std::vector<std::string> &args) {
    init_watch();
    hw::reset();
    kernel::reset();
    if (!g_options.disc_path.empty() && (!g_options.disc_program || !disc::is_open()) && !disc::open(g_options.disc_path))
        std::fprintf(stderr, "[ee] cannot open disc image %s\n", g_options.disc_path.c_str());
    iop::set_trace(g_options.trace_iop_modules, g_options.trace_iop_hle);
    iop::reset();
    std::vector<std::string> guest_args = args;
    std::size_t device = guest_args.empty() ? 0 : guest_args[0].find(':');
#ifdef _WIN32
    if (device == 1) device = std::string::npos;
#endif
    if (!guest_args.empty() && device == std::string::npos) {
        std::string name = guest_args[0].substr(guest_args[0].find_last_of("/\\") + 1);
        for (char &ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        guest_args[0] = "cdrom0:\\" + name + ";1";
    }
    std::uint32_t argv = 0x00000800u, payload = argv + 4u * static_cast<std::uint32_t>(guest_args.size() + 1);
    for (std::size_t i = 0; i < guest_args.size(); ++i) {
        store<std::uint32_t>(g_ram + argv + 4 * i, payload);
        std::memcpy(g_ram + payload, guest_args[i].c_str(), guest_args[i].size() + 1);
        payload += static_cast<std::uint32_t>(guest_args[i].size() + 1);
    }
    store<std::uint32_t>(g_ram + argv + 4 * guest_args.size(), 0);
    kernel::start_main_thread(entry, 0, static_cast<std::uint32_t>(guest_args.size()), argv);
    setup_pace();
    apply_patches(true);
#ifndef __EMSCRIPTEN__
    achievements::start();
#endif
    schedule(hw::kEventVblank, frame_cycles(), vblank);
}

// ---------------------------------------------------------------------------------------------------------------------
// Where the three threads run (Windows). The laptop has 2 fast cores (4 logical processors, 0 to 3) and 8 small ones; the
// switches below are for trying placements without a new build, and PS2_CORES=1 shows where each thread really ran.
//   PS2_QOS=1          the runner opts out of Windows' power throttling (EcoQoS) for the process and for each of its three threads
//   PS2_IDEAL=a,b,c    ideal logical processor of the emulation, vector-unit and window threads ('-' leaves one alone)
//   PS2_AFFINITY=a,b,c hex masks of the logical processors each of the same three threads may use ('-' leaves one alone)
//   PS2_PRIO=a,b,c     thread priority (-2 to 2) of the same three
//   PS2_CORES=1        every 3 s: on which logical processors each thread was, from samples taken once per frame or work item
#ifdef _WIN32
extern "C" {
void *__stdcall GetCurrentThread(void);
void *__stdcall GetCurrentProcess(void);
unsigned long __stdcall SetThreadIdealProcessor(void *, unsigned long);
unsigned long long __stdcall SetThreadAffinityMask(void *, unsigned long long);
int __stdcall SetThreadPriority(void *, int);
int __stdcall SetThreadInformation(void *, int, void *, unsigned long);
int __stdcall SetProcessInformation(void *, int, void *, unsigned long);
unsigned long __stdcall GetCurrentProcessorNumber(void);
}
#endif

namespace {

enum class Who { Emulation = 0, Vu = 1, Render = 2 };

struct CoreLog {
    std::atomic<std::uint32_t> seen[3][64];
    std::uint64_t last_print = 0;
};
CoreLog g_core_log;

#ifdef _WIN32
std::string tune_item(const char *name, int index) {
    std::string text = os::env(name);
    for (int i = 0; i < index && !text.empty(); ++i) {
        const auto comma = text.find(',');
        text = comma == std::string::npos ? std::string() : text.substr(comma + 1);
    }
    const auto comma = text.find(',');
    return comma == std::string::npos ? text : text.substr(0, comma);
}
#endif

void thread_tune(Who who) {
#ifdef _WIN32
    static const bool cores = !os::env("PS2_CORES").empty();
    (void)cores;
    struct Throttling {
        unsigned long version, control, state;
    };
    if (!os::env("PS2_QOS").empty()) {
        Throttling t{1, 5, 0};  // control EXECUTION_SPEED and IGNORE_TIMER_RESOLUTION, state 0: never throttle, and short waits stay short in a window that nobody sees
        static const bool process = SetProcessInformation(GetCurrentProcess(), 4, &t, sizeof t) != 0;  // ProcessPowerThrottling
        (void)process;
        SetThreadInformation(GetCurrentThread(), 4, &t, sizeof t);  // ThreadPowerThrottling
    }
    const std::string ideal = tune_item("PS2_IDEAL", static_cast<int>(who));
    if (!ideal.empty() && ideal != "-") SetThreadIdealProcessor(GetCurrentThread(), static_cast<unsigned long>(std::atoi(ideal.c_str())));
    const std::string mask = tune_item("PS2_AFFINITY", static_cast<int>(who));
    if (!mask.empty() && mask != "-") SetThreadAffinityMask(GetCurrentThread(), std::strtoull(mask.c_str(), nullptr, 16));
    const std::string prio = tune_item("PS2_PRIO", static_cast<int>(who));
    if (!prio.empty() && prio != "-") SetThreadPriority(GetCurrentThread(), std::atoi(prio.c_str()));
#else
    (void)who;
#endif
}

// Called once per frame (emulation thread), per work item (vector-unit thread) or per loop (window thread); cheap.
void core_sample(Who who) {
#ifdef _WIN32
    static const bool on = !os::env("PS2_CORES").empty();
    if (!on) return;
    const unsigned long cpu = GetCurrentProcessorNumber();
    g_core_log.seen[static_cast<int>(who)][cpu & 63u].fetch_add(1, std::memory_order_relaxed);
    if (who != Who::Emulation) return;
    const std::uint64_t t = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if (t - g_core_log.last_print < 3000) return;
    if (g_core_log.last_print) {
        static const char *const kNames[3] = {"emulation", "vector units", "window"};
        for (int w = 0; w < 3; ++w) {
            std::uint32_t total = 0, n[64];
            for (int i = 0; i < 64; ++i) total += n[i] = g_core_log.seen[w][i].exchange(0);
            if (!total) continue;
            std::string line;
            for (int i = 0; i < 64; ++i)
                if (n[i] * 50 >= total) line += " #" + std::to_string(i) + ":" + std::to_string(n[i] * 100 / total) + "%";
            std::fprintf(stderr, "[cores] %-12s%s\n", kNames[w], line.c_str());
        }
    }
    g_core_log.last_print = t;
#else
    (void)who;
#endif
}

}

int run() {
    crash::enter_thread(crash::Thread::Game);
    thread_tune(Who::Emulation);
    Cpu &c = g_cpu;
    const std::uint64_t started_at = now();  // for the share of waiting loops skipped (hw.cpp)
    if (!g_resumed) set_budget(c, kMaxSlice);
    while (!g_halted) {
        core_sample(Who::Emulation);
        if (const int operation = g_state_operation.load(std::memory_order_acquire)) {
            // Request fields stay immutable until completion; never serialize
            // from the browser thread while the emulated CPUs are running.
            const bool loading = operation == 2;
            const bool success = loading ? load_state(g_state_path) : save_state(g_state_path);
            const auto complete = g_state_complete;
            g_state_operation.store(0, std::memory_order_release);
            if (complete) complete(loading, success);
            // A malformed state may have partially replaced machine memory.
            if (loading && !success) halt("Quick load failed. Reload the player to continue safely.");
            if (g_halted) break;
        }
        if (g_state_request) {
            g_state_request = false;
            if (g_file_state_request) {
                g_file_state_request = false;
                save_state(g_options.save_state_path);
            }
            quick::service();
        }
        c.pc &= ~kUnwind;
        run_due_events();
        kernel::service(c);
        if (g_halted) break;
        if (c.pc == kIdle) {
            idle(c);
            continue;
        }
        if (c.budget <= 0) refill(c);
        dispatch(c, 0, 0);
    }
    quick::finish();  // a quick save or a report that is still being written to the disk
    kernel::dump();
    iop::dump();
    sif::dump();
    if (const char *peek = std::getenv("PS2_PEEK")) {
        std::uint32_t at = 0, len = 0;
        if (std::sscanf(peek, "%x,%x", &at, &len) == 2)
            for (std::uint32_t i = 0; i < len; i += 16) {
                std::fprintf(stderr, "[peek] %08X:", at + i);
                for (std::uint32_t j = 0; j < 16 && i + j < len; j += 4) std::fprintf(stderr, " %08X", ld32(at + i + j));
                std::fprintf(stderr, "\n");
            }
    }
    if (const std::string path = os::env("PS2_DUMP"); !path.empty()) {
        if (std::FILE *f = os::open(path, "wb")) {
            std::fwrite(g_ram, 1, kRamSize, f);
            std::fwrite(iop::ram_ptr(0), 1, iop::kRamSize, f);
            std::fwrite(iop::spu2::ram(), 2, 1u << 20, f);
            std::fclose(f);
        }
    }
    gs::stats();
    kernel::pace_report();
    ipu::stats();
    if (const std::string path = os::env("PS2_DUMP_AUDIO"); !path.empty()) iop::spu2::dump_audio(path.c_str());
    if (std::getenv("PS2_TRACE_SPU2")) iop::spu2::dump_voices();
    dmac::stats();
    gif::stats();
    vif::stats();
    if (const std::uint64_t skipped = hw::spin_skipped_cycles())
        std::fprintf(stderr, "[spin] %llu cycles of waiting loops skipped (%.1f %% of the time since this run started)\n", static_cast<unsigned long long>(skipped),
                     100.0 * static_cast<double>(skipped) / static_cast<double>(std::max<std::uint64_t>(now() - started_at, 1)));
    std::fprintf(stderr, "[ee] stopped after %llu frames, %llu cycles: %s\n",
                 static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(now()), g_halt_reason.c_str());
    return 0;
}

bool display_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return gs::display(rgba, width, height); }
bool attach_window(const WindowTarget &t) { return gs::attach_window(static_cast<int>(t.kind), t.display, t.window, t.surface, t.selector, t.width, t.height); }
void resize_window(std::uint32_t width, std::uint32_t height) { gs::resize_window(width, height); }
bool present_frame() { return gs::present(); }
void init_graphics() { gs::init(); }
void start_render_thread() { gs::start_thread(); }
void start_vu_thread() { gs::queue::vu().start(32u << 20); }

void drain_vu_thread() {
    if (gs::queue::role() != gs::queue::Role::Emulation || !gs::queue::vu_active() || gs::queue::vu().empty()) return;
    sync_vu_thread();
}

std::atomic<double> g_vu_idle_ms{0.0};

double vu_thread_idle_ms() { return g_vu_idle_ms.load(); }
std::uint64_t vu1_interpreted_calls() { return vu::interpreted_calls(); }

void run_vu_thread() {
    gs::queue::role() = gs::queue::Role::Vu;
    gs::queue::Ring &in = gs::queue::vu();
    crash::enter_thread(crash::Thread::VectorUnit);
    thread_tune(Who::Vu);
    // PS2_VU_SPIN=<microseconds>: look for new work this long before going to sleep (a sleep and a wake-up cost a system call each)
    static const long spin_us = std::atol(os::env("PS2_VU_SPIN").c_str());
    // What this thread hands to the drawing thread goes in batches: the packets of the vector programs and of
    // PATH2/3 are published together when the batch reaches Ring::kBatchBytes or this thread runs out of work, every other message
    // (present, download, state, reset, ...) at once with what came before it. The order of the messages stays as it was.
    gs::queue::Ring &out = gs::queue::render();
    static const int batch = [] { const std::string v = os::env("PS2_HANDOVER_BATCH"); return v.empty() ? 2 : std::atoi(v.c_str()); }();
    // PATH3 textures and VIF1 DIRECT data go on to the drawing thread as a pointer into this thread's own queue instead of a copy;
    // PS2_HANDOVER_LEND=0 copies them as before.
    if (os::env("PS2_HANDOVER_LEND") != "0") in.lend_into(out);
    for (;;) {
        gs::queue::Header h;
        const std::uint8_t *payload = nullptr;
        core_sample(Who::Vu);
        crash::test_poll(crash::Thread::VectorUnit);
        if (batch) out.hold();
        while (in.peek(h, payload)) {
            switch (h.type) {
            case gs::queue::kVif1: vif::transfer_words(1, reinterpret_cast<const std::uint32_t *>(payload), h.arg0); break;
            case gs::queue::kVif1Write: vif::write(1, h.arg0, h.arg1); break;
            case gs::queue::kGif: gif::transfer(static_cast<int>(h.arg0), payload, h.arg1); break;
            case gs::queue::kPath3Idle: gif::vif1_idle(); break;
            case gs::queue::kGifReset:
                gif::drop_held();
                gif::reset_path1_scan();
                gs::queue::render().post(gs::queue::kGifReset, h.arg0, h.arg1, payload, h.bytes);
                break;
            case gs::queue::kVuReset:
                vif::reset_vu_side();
                vu::reset();
                break;
            case gs::queue::kVuFence:
                gif::path1_fence();
                g_vu_fence.fetch_add(1);
                gs::queue::notify(g_vu_fence);
                break;
            default: gs::queue::render().post(static_cast<gs::queue::Type>(h.type), h.arg0, h.arg1, payload, h.bytes); break;
            }
            in.pop(h);
            if (batch == 1 || (h.type != gs::queue::kVif1 && h.type != gs::queue::kVif1Write && h.type != gs::queue::kGif && h.type != gs::queue::kPath3Idle)) {
                out.flush();
                if (batch) out.hold();
            }
        }
        out.flush();
        const auto start = std::chrono::steady_clock::now();
        bool found = false;
        if (spin_us > 0) {
            const auto until = start + std::chrono::microseconds(spin_us);
            while (!(found = in.peek(h, payload)) && std::chrono::steady_clock::now() < until) {
#if defined(__x86_64__) || defined(_M_X64)
                __builtin_ia32_pause();
#endif
            }
        }
        if (!found) in.wait_for_work(50);
        g_vu_idle_ms.store(g_vu_idle_ms.load() + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
}
void post_present() { gs::post_present(); }
std::uint32_t picture_frame() { return gs::present_frame(); }

Rendered render_pending(bool surface, const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> &copy,
                        const std::function<void()> &before_present, double budget_ms) {
    static std::vector<std::uint32_t> frame;
    static thread_local bool tuned = false;
    if (!tuned) {
        tuned = true;
        crash::enter_thread(crash::Thread::Gpu);
        thread_tune(Who::Render);
    }
    core_sample(Who::Render);
    crash::test_poll(crash::Thread::Gpu);
    return gs::render_pending([&](const gs::DisplayRegs &regs) {
        quick::on_present(regs);  // the picture for an F9 report is taken here, on the thread that may read the GPU
        if (before_present) before_present();
        if (surface) {
            gs::present(regs);
            if (!copy) return;
        }
        std::uint32_t width = 0, height = 0;
        if (copy && (g_options.sync_pictures ? gs::display(regs, frame, width, height) : gs::copy_frame(regs, frame, width, height))) copy(frame.data(), width, height);
    }, budget_ms);
}

}
namespace ps2::gs { int mid_wait(int timeout_ms); }
namespace ps2 {
void wait_render_work(int timeout_ms) {
    if (const int ms = gs::mid_wait(timeout_ms); ms > 0) gs::queue::render().wait_for_work(ms);
}
void wake_render_thread() { gs::queue::render().wake(); }
bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return gs::copy_frame(rgba, width, height); }

bool parse_press(const std::string &spec, Press &press) {
    static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                           "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
    const auto colon = spec.find(':');
    if (colon == std::string::npos) return false;
    press.frame = std::strtoull(spec.c_str(), nullptr, 10);
    std::string rest = spec.substr(colon + 1);
    press.frames = 6;
    const auto second = rest.find(':');
    if (second != std::string::npos) {
        press.frames = static_cast<std::uint32_t>(std::strtoul(rest.c_str() + second + 1, nullptr, 10));
        rest = rest.substr(0, second);
    }
    press.buttons = 0;
    press.stick = 0;
    static const char *const kStick[4] = {"lup", "ldown", "lleft", "lright"};
    std::size_t start = 0;
    while (start <= rest.size()) {
        const auto plus = rest.find('+', start);
        const std::string name = rest.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        int bit = -1;
        for (int i = 0; i < 16; ++i)
            if (name == kNames[i]) bit = i;
        int axis = -1;
        for (int i = 0; i < 4; ++i)
            if (name == kStick[i]) axis = i;
        if (bit < 0 && axis < 0) return false;
        if (bit >= 0) press.buttons |= static_cast<std::uint16_t>(1u << bit);
        else press.stick |= static_cast<std::uint8_t>(1u << axis);
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    return true;
}

bool load_patches(const std::string &path) {
    std::FILE *f = os::open(path, "r");
    if (!f) return false;
    unsigned place = 0, bytes = 0;
    unsigned long address = 0;
    unsigned long long value = 0;
    while (std::fscanf(f, "%u %lx %u %llx", &place, &address, &bytes, &value) == 4)
        g_options.patches.push_back({static_cast<std::uint8_t>(place), static_cast<std::uint8_t>(bytes), static_cast<std::uint32_t>(address), value});
    std::fclose(f);
    return true;
}

bool parse_axis(const std::string &spec, AxisPress &press) {
    static const char *const kNames[4] = {"rx", "ry", "lx", "ly"};
    std::size_t at = 0;
    const auto field = [&](std::string &out) {
        const auto colon = spec.find(':', at);
        if (colon == std::string::npos) return false;
        out = spec.substr(at, colon - at);
        at = colon + 1;
        return true;
    };
    std::string frame, axis, value;
    if (!field(frame) || !field(axis)) return false;
    const auto tail = spec.find(':', at);
    value = spec.substr(at, tail == std::string::npos ? std::string::npos : tail - at);
    press.frame = std::strtoull(frame.c_str(), nullptr, 10);
    press.axis = -1;
    for (int i = 0; i < 4; ++i)
        if (axis == kNames[i]) press.axis = i;
    if (press.axis < 0) return false;
    press.value = static_cast<std::uint8_t>(std::strtoul(value.c_str(), nullptr, 0));
    press.frames = 6;
    if (tail != std::string::npos) press.frames = static_cast<std::uint32_t>(std::strtoul(spec.c_str() + tail + 1, nullptr, 10));
    return press.frame || press.frames;
}

double gpu_busy_ms() { return gs::gpu_busy_ms(); }

#ifdef __EMSCRIPTEN__
EM_ASYNC_JS(void, ps2_browser_yield, (), {
    if (!Module.yieldPort) {
        const channel = new MessageChannel();
        Module.yieldWaiters = [];
        channel.port1.onmessage = () => Module.yieldWaiters.shift()();
        Module.yieldPort = channel.port2;
    }
    await new Promise((resolve) => { Module.yieldWaiters.push(resolve); Module.yieldPort.postMessage(0); });
});
void browser_yield() { ps2_browser_yield(); }
#else
void browser_yield() {}
#endif

std::uint64_t frames_run() { return g_frames; }
void set_host_flag(int n, bool on) {
    if (n < 1 || n >= 4) return;
    g_host_flags[n].store(on, std::memory_order_relaxed);
    g_host_flag_used[n].store(true, std::memory_order_relaxed);
    std::fprintf(stderr, "[options] host flag %d %s\n", n, on ? "on" : "off");
}
bool host_flag(int n) { return n >= 1 && n < 4 && g_host_flags[n].load(std::memory_order_relaxed); }
bool tutorial_up() { return windows::g_tutorial_up.load(std::memory_order_relaxed); }
bool tutorial_shown() { return windows::g_tutorial_shown.load(std::memory_order_relaxed); }
std::uint32_t tutorial_serial() { return windows::g_tutorial_serial.load(std::memory_order_relaxed); }
bool tutorial_session() { return windows::g_tutorial_session.load(std::memory_order_relaxed); }
bool tutorial_busy() { return windows::g_tutorial_busy.load(std::memory_order_relaxed); }
#ifndef __EMSCRIPTEN__
void set_cheat(const std::string &name, bool on) { achievements::events::set_cheat_on(name, on); }
bool cheat_on(const std::string &name) { return achievements::events::cheat_is_on(name); }
#else
void set_cheat(const std::string &, bool) {}
bool cheat_on(const std::string &) { return false; }
#endif
std::uint64_t primitives_drawn() { return gs::primitives_drawn(); }
// The host's pad state waits in g_pad_in until the next frame (latch_pads); only the values that change mark a port as changed.
void set_pad_buttons(std::uint16_t pressed, int pad) {
    if (pad < 0 || pad > 1) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].buttons != pressed) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].buttons = pressed;
}
void set_pad_axis(int axis, std::uint8_t value, int pad) {
    if (pad < 0 || pad > 1 || axis < 0 || axis > 3) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].axes[axis] != value) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].axes[axis] = value;
}
void set_pad_pressure(int button, std::uint8_t value, int pad) {
    if (pad < 0 || pad > 1 || (button != 8 && button != 9)) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    std::uint8_t &slot = button == 8 ? g_pad_in[pad].l2 : g_pad_in[pad].r2;
    if (slot != value) g_pad_dirty |= 1u << pad;
    slot = value;
}
void set_pad_connected(int pad, bool connected) {
    if (pad < 0 || pad > 1) return;
    std::lock_guard<std::mutex> hold(g_pad_lock);
    pad_init();
    if (g_pad_in[pad].connected != connected) g_pad_dirty |= 1u << pad;
    g_pad_in[pad].connected = connected;
}
// For tests without a running emulation (host/pad_test.cpp): take over the host's pad state now, as the next frame boundary would.
void latch_pads_now() { latch_pads(); }
std::uint16_t pad_rumble(int pad) { return iop::sio2::rumble(pad); }
void set_audio_sink(std::function<void(const std::int16_t *, std::size_t)> sink) { twin::set_sink(std::move(sink)); }


// ---------------------------------------------------------------------------------------------------------------- crash information

#ifdef _WIN32
extern "C" {
void *__stdcall GetModuleHandleW(const wchar_t *);
void *__stdcall GetProcAddress(void *, const char *);
void *__stdcall GetCurrentThread();
int __cdecl _close(int);
unsigned long __stdcall GetCurrentThreadId(void);
int __stdcall DuplicateHandle(void *, void *, void *, void **, unsigned long, int, unsigned long);
int __stdcall GetThreadTimes(void *, unsigned long long *, unsigned long long *, unsigned long long *, unsigned long long *);
}
#endif
namespace crash {

namespace {

// the name for the crash report and the shorter one the system shows (Linux keeps 15 characters)
struct ThreadInfo {
    const char *report;
    const char *system;
    const char *test;  // the name PS2_CRASH_TEST uses
};
constexpr ThreadInfo kThreads[] = {
    {"main (window)", "ps2 main", "main"},
    {"emulation (EE)", "ps2 emulation", "game"},
    {"vector unit (VU1)", "ps2 vu1", "vu"},
    {"window and drawing (GPU)", "ps2 gpu", "gpu"},
    {"sound", "ps2 sound", "sound"},
    {"live compiler (EE code)", "ps2 live-ee", "live-ee"},
    {"live compiler (VU programs)", "ps2 live-vu", "live-vu"},
    {"log copy", "ps2 log", "tee"},
    {"watchdog", "ps2 watchdog", "watchdog"},
    {"drawing helper (tiles)", "ps2 tiles", "tiles"},
};
static_assert(sizeof kThreads / sizeof kThreads[0] == static_cast<std::size_t>(Thread::Count));

thread_local const char *t_name = nullptr;
void (*g_hook)() = nullptr;

enum class Kind { access, read, stack, divide, illegal, abort, thrown, param, live };
std::uint64_t g_test_frame = 0;
Kind g_test_kind = Kind::access;
std::string g_test_here;  // main, emu or tee: PS2_CRASH_TEST's thread when it is one of the fixed places

constexpr int kMaxLive = 1024;
LiveLibrary g_live[kMaxLive];
std::atomic<int> g_live_count{0};
std::mutex g_live_mutex;  // only between two loaders; the report reads without it

[[gnu::noinline]] int recurse(int depth) {
    // A frame this big is probed from the top down, so the overflow is found while most of a page is still left (under Wine the
    // handler has no room at all when the last bytes are used up one small frame after the other).
    volatile char pad[1000000];  // not a power of two: the last level then ends well above the limit
    pad[0] = static_cast<char>(depth);
    return recurse(depth + 1) + pad[0];
}

[[noreturn]] void fail(Kind kind) {
    switch (kind) {
    case Kind::access: *reinterpret_cast<volatile int *>(static_cast<std::uintptr_t>(g_test_frame & 0)) = 1; break;
    case Kind::read: {
        volatile int value = *reinterpret_cast<volatile int *>(static_cast<std::uintptr_t>(g_test_frame & 0));
        (void)value;
        break;
    }
    case Kind::stack: std::exit(recurse(0)); break;
    case Kind::divide: {
        volatile int zero = 0, some = 7;  // both unknown: 1 / x alone is turned into a comparison by the compiler, without a division
        std::exit(some / zero);
        break;
    }
    case Kind::illegal: __builtin_trap();
    case Kind::abort: std::abort();
    case Kind::thrown: throw std::runtime_error("PS2_CRASH_TEST");
    case Kind::live: {
        // a fault inside live-compiled code: the newest live library's init function (ps2_ee_live_init / ps2_vu_live_init) is called
        // with null pointers, which it writes through (test_fire waits until a library is loaded)
        int count = 0;
        const LiveLibrary *libraries = live_libraries(count);
        if (count > 0) {
            using InitFn = const void *(*)(const void *, std::uint32_t *);
            std::fprintf(stderr, "%p\n", reinterpret_cast<InitFn>(const_cast<void *>(libraries[count - 1].inside))(nullptr, nullptr));
        }
        break;
    }
    case Kind::param:
#ifdef _WIN32
        _close(12345);  // the C runtime calls its invalid-parameter handler for a file number that is not open
#endif
        break;
    }
    std::abort();  // a kind that did not end the program here (param outside Windows)
}

}  // namespace

int g_test_thread = -1;
std::atomic<std::uint64_t> g_last_syscall{0};

void set_thread_hook(void (*hook)()) { g_hook = hook; }

const char *thread_name() { return t_name; }

#ifdef _WIN32
// The threads enter_thread named, for thread_cpu_seconds: a handle of each (kept after it ends, so its time still counts) and its kind.
struct NamedThread {
    unsigned long id;
    void *handle;
    Thread kind;
};
std::mutex g_named_mutex;
std::vector<NamedThread> g_named;
#endif

void thread_cpu_seconds(double *seconds) {
    for (std::size_t k = 0; k < static_cast<std::size_t>(Thread::Count); ++k) seconds[k] = 0;
#ifdef _WIN32
    std::lock_guard lock(g_named_mutex);
    for (const NamedThread &t : g_named) {
        unsigned long long created = 0, exited = 0, kernel = 0, user = 0;  // FILETIME: 100 ns units, same layout as a 64-bit number
        if (!GetThreadTimes(t.handle, &created, &exited, &kernel, &user)) continue;
        seconds[static_cast<std::size_t>(t.kind)] += static_cast<double>(kernel + user) / 1e7;
    }
#endif
}

void enter_thread(Thread thread) {
    const ThreadInfo &info = kThreads[static_cast<std::size_t>(thread)];
    t_name = info.report;
#ifdef _WIN32
    {  // for thread_cpu_seconds (a thread named again, the main one that becomes the window's, counts under its last name)
        std::lock_guard lock(g_named_mutex);
        const unsigned long id = GetCurrentThreadId();
        bool known = false;
        for (NamedThread &t : g_named)
            if (t.id == id) t.kind = thread, known = true;
        void *h = nullptr;
        if (!known && g_named.size() < 256 &&
            DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h, 0x0800 /* THREAD_QUERY_LIMITED_INFORMATION */, 0, 0))
            g_named.push_back({id, h, thread});
    }
    // SetThreadDescription (Windows 10 1607 on) names the thread for debuggers and profilers; looked up so older systems still start
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) {
            wchar_t wide[32];
            std::size_t i = 0;
            for (; info.system[i] && i < 31; ++i) wide[i] = static_cast<unsigned char>(info.system[i]);
            wide[i] = 0;
            set(GetCurrentThread(), wide);
        }
#elif !defined(__EMSCRIPTEN__) && defined(__linux__)
    pthread_setname_np(pthread_self(), info.system);
#elif defined(__APPLE__)
    pthread_setname_np(info.system);  // macOS names only the calling thread
#endif
    if (g_hook) g_hook();
}

Where where() {
    const std::uint64_t call = g_last_syscall.load(std::memory_order_relaxed);
    return Where{g_frames, g_cpu.pc, g_cpu.r[31].w[0], g_cpu.r[29].w[0], kernel::current_thread(), static_cast<std::uint32_t>(call >> 32),
                 static_cast<std::uint32_t>(call), call != 0};
}

void note_live_library(Thread kind, const void *inside) {
    std::lock_guard lock(g_live_mutex);
    const int n = g_live_count.load(std::memory_order_relaxed);
    if (n >= kMaxLive) return;
    std::uint64_t base = 0;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    Dl_info info{};
    if (dladdr(inside, &info) && info.dli_fbase) base = reinterpret_cast<std::uint64_t>(info.dli_fbase);
#endif
    g_live[n] = LiveLibrary{base, inside, kind};
    g_live_count.store(n + 1, std::memory_order_release);
}

const LiveLibrary *live_libraries(int &count) {
    count = g_live_count.load(std::memory_order_acquire);
    return g_live;
}

void test_parse(const char *spec) {
    if (!spec || !*spec) return;
    const char *colon = std::strchr(spec, ':');
    const std::string key = colon ? std::string(spec, colon) : std::string(spec);
    const char *second = colon ? std::strchr(colon + 1, ':') : nullptr;
    const std::string what = colon ? (second ? std::string(colon + 1, second) : std::string(colon + 1)) : std::string();
    g_test_frame = second ? std::strtoull(second + 1, nullptr, 10) : 0;
    static const std::pair<const char *, Kind> kinds[] = {{"access", Kind::access}, {"write", Kind::access}, {"read", Kind::read},
                                                          {"stack", Kind::stack},   {"divide", Kind::divide}, {"illegal", Kind::illegal},
                                                          {"abort", Kind::abort},   {"throw", Kind::thrown},  {"param", Kind::param},
                                                          {"live", Kind::live}};
    bool known_kind = what.empty();
    for (const auto &[name, kind] : kinds)
        if (what == name) {
            g_test_kind = kind;
            known_kind = true;
        }
    int which = -1;
    if (key == "main" || key == "emu" || key == "tee") g_test_here = key;
    else if (key == "window") which = static_cast<int>(Thread::Gpu);
    else
        for (std::size_t i = 0; i < sizeof kThreads / sizeof kThreads[0]; ++i)
            if (key == kThreads[i].test) which = static_cast<int>(i);
    if ((which < 0 && g_test_here.empty()) || !known_kind) {
        g_test_here.clear();
        std::fprintf(stderr, "[crash-test] PS2_CRASH_TEST=%s not understood: <thread>:<kind>[:<frame>], thread main, emu, game, vu, gpu, sound, live-ee, "
                             "live-vu, tee; kind access, read, stack, divide, illegal, abort, throw, param, live\n", spec);
        return;
    }
    g_test_thread = which;
    if (which >= 0)
        std::fprintf(stderr, "[crash-test] the %s thread will fail on purpose at frame %llu or later (PS2_CRASH_TEST=%s)\n", kThreads[which].report,
                     static_cast<unsigned long long>(g_test_frame), spec);
}

void test_fire(Thread thread) {
    if (g_frames < g_test_frame) return;
    if (g_test_kind == Kind::live && g_live_count.load(std::memory_order_acquire) == 0) return;  // no live library yet
    g_test_thread = -1;  // once
    std::fprintf(stderr, "[crash-test] the %s thread fails on purpose now, frame %llu\n", kThreads[static_cast<std::size_t>(thread)].report,
                 static_cast<unsigned long long>(g_frames));
    std::fflush(stderr);
    fail(g_test_kind);
}

void test_here(const char *where) {
    if (g_test_here.empty() || g_test_here != where) return;
    g_test_here.clear();
    std::fprintf(stderr, "[crash-test] fails on purpose now at %s\n", where);
    std::fflush(stderr);
    fail(g_test_kind);
}

}


}
