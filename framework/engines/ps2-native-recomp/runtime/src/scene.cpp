// The scene skip: a scripted scene (the game's own figures, camera and lines, not a film) run to its end behind a black screen (host/window.cpp), as fast as the machine goes. Nothing of the
// scene is jumped over: the game's scripts run as they are. The world only runs many times for each picture, nothing is drawn that nobody sees, the disc answers at once, and where the game waits for the player to have read a window
// it is told so. No script sees a button that nobody pressed: some count them (Final Fantasy X: how patient Yojimbo is). The game's file (PS2_SCENE_FILE)
// says where the places in the program and the game's own words are; the decisions are in ps2/scene_rules.hpp.
#include "ps2/hitch.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/scene.hpp"
#include "ps2/scene_rules.hpp"
#include "scene_log.hpp"
#include "ps2/system.hpp"
#include "gs/gs.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace ps2::iop::kernel {   // cdvdfsv.cpp
bool film_streaming();
void skip_film();
}

namespace ps2::scene {
namespace {

Rules &rules() {
    static Rules r = [] {
        const std::string path = os::env("PS2_SCENE_FILE");
        if (path.empty()) return Rules{};
        std::ifstream in(os::path(path));
        Rules out = read_rules(in);
        if (!out.no_register.empty()) std::fprintf(stderr, "[scene] %s: %s is no register\n", path.c_str(), out.no_register.c_str());
        if (!out.complete()) std::fprintf(stderr, "[scene] %s is missing or not whole: no scene can be skipped\n", path.c_str());
        return out.complete() ? out : Rules{};
    }();
    return r;
}

// The rules are looked up against the program in memory once, before anything is changed: with another one (another edition, a changed program) no scene can be skipped.
enum class Program { not_seen, known, other };
std::atomic<Program> g_program{Program::not_seen};
bool known_program() {
    if (g_program.load(std::memory_order_relaxed) == Program::not_seen) {
        const Code *c = rules().stranger([](std::uint32_t at, std::uint32_t words) {
            return at % 4 || at >= kRamSize || words > (kRamSize - at) / 4 ? nullptr : reinterpret_cast<const std::uint32_t *>(g_ram + at);
        });
        if (c) std::fprintf(stderr, "[scene] the function at %08X is not the one the rules know: this is another program, and no scene can be skipped\n", c->at[0]);
        else std::fprintf(stderr, "[scene] the program is the one the rules know (%zu functions)\n", rules().code.size());
        g_program.store(c ? Program::other : Program::known, std::memory_order_relaxed);
    }
    return g_program.load(std::memory_order_relaxed) == Program::known;
}

bool set(const Test &t) { return (get(t.address, t.size) & t.bits) != 0; }

Look look(const Rules &r) {
    Look l;
    l.event = set(r.event);
    l.control = set(r.control) && set(r.player);
    for (const Test &n : r.nots) l.barred |= set(n);
    for (const Test &n : r.rests) l.asked |= get(n.address, n.size) != n.bits;
    for (std::uint32_t i = 0; i < r.window_count; ++i) {
        const std::uint32_t w = r.windows + i * r.window_size, state = get(w + r.state_at, 2);
        if (state < r.state_low || state > r.state_high) continue;
        l.line = true;
        l.choice |= (get(w + r.choice_at, 1) & r.choice_bits) != 0;
    }
    return l;
}

// the emulation thread's
Skip g_skip;
Count g_count;
Hold g_hold;
Veil g_veil, g_glance;   // (g_glance: the pictures of a glance into the skip, picture())
std::uint64_t g_from = 0;        // the frame the skip began at
bool g_with_films = false;       // the films of this skip go with it
std::uint64_t g_looped = 0;      // the times the world ran in it
std::uint64_t g_made_up = 0;     // refreshes (make_up)
std::chrono::steady_clock::time_point g_from_time;
double g_from_cpu = 0.0;         // (of this thread: how long the skip takes on a PC that does nothing else)
// between the threads
std::atomic<bool> g_ask{false}, g_ask_stop{false}, g_can{false}, g_on{false}, g_films{false}, g_hidden{false}, g_black{false}, g_whole{false};
std::atomic<bool> g_wanted{os::env("PS2_SCENE_SKIP") == "1"};

constexpr std::uint32_t kListMost = 0x200;   // of the list for the sound side: the game sends it when it is nearly full (0x400 bytes)
std::uint32_t times() {   // how often the world runs for a picture in a skip
    static const std::uint32_t n = [] {
        const std::uint32_t v = static_cast<std::uint32_t>(std::atoi(os::env("PS2_SCENE_TIMES").c_str()));
        return v >= 1 && v <= 99 ? v : 32u;
    }();
    return n;
}

std::uint64_t shown() {   // where the picture on the screen is in the chip's memory
    const gs::DisplayRegs d = gs::display_regs();
    return d.dispfb[0] * 31 + d.dispfb[1];
}

void make_up() {   // the sound side gets the time that the skip has run ahead of it (Skip::owed)
    const std::uint32_t owed = g_skip.owed();
    if (!owed || iop::kernel::film_streaming()) return;   // (a film's sound comes in as it plays)
    g_made_up += owed;
    sound_time(owed);
}

void tell() {
    if (g_on.load(std::memory_order_relaxed) == g_skip.on()) return;
    g_on.store(g_skip.on(), std::memory_order_relaxed);
    if (g_skip.on()) {
        g_veil.refresh(true, shown());   // (a skip can be over again before the next refresh)
        g_from = frame_count(), g_looped = 0, g_made_up = 0, g_from_time = std::chrono::steady_clock::now(), g_from_cpu = hitch::thread_cpu_ms();
        std::fprintf(stderr, "[scene] skip from frame %llu\n", static_cast<unsigned long long>(g_from));
    } else {
        make_up();
        if (const Test &fade = rules().fade; g_skip.finished() && fade.address && get(fade.address, 2) > 1) g_ram[fade.address] = 1, g_ram[fade.address + 1] = 0;   // (the next picture is its last)
        std::fprintf(stderr, "[scene] the skip ends at frame %llu (%s): %llu refreshes and %.1f s (%.1f s of the processor) for %llu of the game's steps, the sound made up for %llu refreshes\n", static_cast<unsigned long long>(frame_count()), g_skip.ended(),
                     static_cast<unsigned long long>(frame_count() - g_from), std::chrono::duration<double>(std::chrono::steady_clock::now() - g_from_time).count(), (hitch::thread_cpu_ms() - g_from_cpu) / 1000.0, static_cast<unsigned long long>(g_looped), static_cast<unsigned long long>(g_made_up));
    }
}

}

bool at(Cpu &c, std::uint32_t pc) {
    const Rules &r = rules();
    if (!r.tick_pc) return false;
    const auto is_here = [pc](const auto &u) { return u.first == pc; };
    const auto unseen = std::find_if(r.unseen.begin(), r.unseen.end(), is_here), seldom = std::find_if(r.seldom.begin(), r.seldom.end(), is_here);
    const auto is_mine = [&](const Rules::Call &x) { return x.pc[r.program] == pc; };
    const auto call = std::find_if(r.calls.begin(), r.calls.end(), is_mine), leave = std::find_if(r.leaves.begin(), r.leaves.end(), is_mine), brief = std::find_if(r.briefs.begin(), r.briefs.end(), is_mine);
    const bool listed = unseen != r.unseen.end() || seldom != r.seldom.end() || call != r.calls.end() || leave != r.leaves.end() || brief != r.briefs.end();
    const std::uint32_t places[] = {r.tick_pc, r.line_pc, r.native_pc, r.poll_pc, r.turn_pc, r.result_pc, r.page_pc[0], r.page_pc[1]};
    if (!listed && std::find(std::begin(places), std::end(places), pc) == std::end(places)) return false;
    if (!known_program()) return true;
    if (pc == r.poll_pc) {
        const std::uint32_t number = c.r[r.poll_reg].w[0];
        if (!g_skip.on()) return true;
        if (r.waits_for_time(number)) g_skip.time();
        else if (r.waits_for_effect(number)) g_skip.effect();
        return true;
    }
    if (unseen != r.unseen.end()) {
        if (g_skip.blind()) c.r[unseen->second].d[0] = 0;
        return true;
    }
    if (seldom != r.seldom.end()) {
        static std::uint32_t last[8] = {};   // the step at which each was done last
        std::uint32_t &at = last[std::min<std::ptrdiff_t>(seldom - r.seldom.begin(), 7)];
        if (const std::uint32_t now = g_skip.steps(); g_skip.blind() && now >= at && now < at + Skip::kSparse && now) c.r[seldom->second].d[0] = 0;
        else at = now;
        return true;
    }
    if (pc == r.turn_pc) {
        g_skip.turn();
        return true;
    }
    if (leave != r.leaves.end()) {
        if (g_skip.sparse()) c.r[leave->reg].d[0] = leave->nothing;
        return true;
    }
    if (brief != r.briefs.end()) {
        std::uint64_t &time = c.r[brief->reg].d[0];
        if (static_cast<std::int32_t>(time) > 1 && g_skip.brief(static_cast<std::uint32_t>(time))) time = 1;
        return true;
    }
    if (call != r.calls.end()) {
        if (g_skip.sparse() && r.is_sparse(c.r[call->reg].w[0])) c.r[call->reg].d[0] = call->nothing;
        return true;
    }
    if (pc == r.native_pc) {
        const std::uint32_t number = c.r[r.native_reg].w[0];
        tests::call(number, c.r[r.stack_reg].w[0] & 0x1FFFFFFFu, r.stack_values, g_skip.steps());
        const auto shortcut = [&] {
            const std::uint32_t stack = c.r[r.stack_reg].w[0] & 0x1FFFFFFFu, count = r.stack_reg ? get(stack, 4) : 0;
            return count && count < 64 && r.shortcut(number, get(stack + r.stack_values + 4 * (count - 1), 4));
        };
        if (g_skip.on() && r.song_number && number == r.song_number) {
            make_up();
            const std::uint32_t stack = c.r[r.stack_reg].w[0] & 0x1FFFFFFFu, next_song = get(stack + r.stack_values + 4 * (get(stack, 4) - 1), 4);
            const std::uint32_t song = get(r.song_now, 4), end = get(r.list_end, 4), begin = get(r.list_begin, 4), command[8] = {r.song_stops, song};
            if (static_cast<std::int32_t>(song) >= 0 && song != next_song && end >= begin && end < begin + kListMost && end <= kRamSize - sizeof command) {
                std::memcpy(g_ram + end, command, sizeof command);
                const std::uint32_t next = end + sizeof command;
                std::memcpy(g_ram + r.list_end, &next, 4);
                if (r.list_waits < kRamSize) g_ram[r.list_waits] |= 1;
                g_skip.time();
            }
        }
        if (r.stops_at(number) && !shortcut()) {
            if (g_skip.on())   // (only then: a room can call one of them at every step, for as long as the player is in it)
                std::fprintf(stderr, "[scene] frame %llu: function %04X of a script waits for the player\n", static_cast<unsigned long long>(frame_count()), number);
            tests::record(look(r), g_skip.on(), number);
            g_skip.input();
            tell();
        }
        return true;
    }
    if (pc == r.result_pc) {
        const std::uint32_t number = c.r[r.result_number].w[0];
        if (number && (number == r.voice_ready || number == r.voice_start) && g_skip.silent(number == r.voice_ready)) c.r[r.result_part].d[0] = 0;
        else if (number && number == r.voice_plays && g_skip.hush()) c.r[r.result_part].d[0] = r.voice_stop;
        return true;
    }
    if (pc == r.line_pc || pc == r.page_pc[0] || pc == r.page_pc[1]) {
        if (g_skip.confirms(look(r))) c.r[pc == r.line_pc ? r.line_reg : r.page_reg].d[0] = 1;
        return true;
    }
    const std::uint32_t done = c.r[r.tick_reg].w[0];
    if (done && g_skip.on()) ++g_looped;
    const Look now = look(r);
    if (!done && g_hold.wished() && g_skip.can() && !now.asked) g_hold.forget(), g_skip.start();   // (not into a menu that opens after this picture)
    if (done) tests::record(now, g_skip.on());
    const bool was = g_skip.on();
    const std::uint32_t n = g_skip.tick(done, now, times());
    if (const int write = g_count.write(was || g_skip.on(), done, n, g_ram[r.count]); write >= 0) g_ram[r.count] = static_cast<std::uint8_t>(write);
    tell();
    g_can.store(g_skip.can(), std::memory_order_relaxed);
    return true;
}

void frame() {   // each vblank
    if (!rules().tick_pc) return;
    if (tests::asks(g_can.load(std::memory_order_relaxed) && !g_skip.on())) g_films.store(true, std::memory_order_relaxed), g_ask.store(true, std::memory_order_relaxed);
    // What was asked for is taken here, at the vblank, as the pads are: a recording notes it and a replay gives it again at the same one
    int asked = g_ask_stop.exchange(false, std::memory_order_relaxed) ? kStop : g_ask.exchange(false, std::memory_order_relaxed) ? g_films.load(std::memory_order_relaxed) ? kSkipFilms : kSkip : kNothing;
    recorded(asked);
    if (asked == kStop) g_hold.forget(), g_skip.stop("stopped");   // (here and not in the main loop: the game may be in another one)
    else if (asked != kNothing) g_hold.wish(), g_with_films = asked == kSkipFilms;
    if (g_skip.on() && iop::kernel::film_streaming()) {   // a film in the scene goes with it when films can be skipped; else it is shown, and the skip is over
        if (g_with_films) iop::kernel::skip_film();
        else g_skip.stop("a film");
    }
    static std::uint64_t last = 0;
    const std::uint64_t now = shown();
    g_skip.refresh(now != last);
    last = now;
    if (!g_skip.can()) g_can.store(false, std::memory_order_relaxed);
    tell();
    g_veil.refresh(g_skip.on(), now);
    g_hidden.store(g_veil.down(), std::memory_order_relaxed);
    g_hold.refresh(g_skip.over(), g_skip.on() || g_veil.down(), g_black.load(std::memory_order_relaxed));
}

bool offered() { return rules().tick_pc != 0 && g_program.load(std::memory_order_relaxed) != Program::other; }
bool wanted() { return g_wanted.load(std::memory_order_relaxed); }
void want(bool on) {
    g_wanted.store(on, std::memory_order_relaxed);
    if (!on) stop();
}
void state_loaded() {
    if (g_on.exchange(false, std::memory_order_relaxed)) std::fprintf(stderr, "[scene] the skip is over: another moment of the game was loaded\n");
    g_skip = Skip{}, g_count.loaded(), g_veil.again();   // (the screen that was black stays so until this moment's own pictures are there)
    g_skip.brief(240);   // (a song may be fading out in it)
    g_ask = false, g_ask_stop = false, g_can = false, g_hold.forget();
}
bool can_skip() { return g_can.load(std::memory_order_relaxed); }
bool skipping() { return g_on.load(std::memory_order_relaxed); }
bool hidden() { return g_hidden.load(std::memory_order_relaxed); }
bool picture(bool wanted) {
    if (!wanted) return g_skip.draw(false), g_glance.again(), false;
    g_skip.draw(true);
    return g_glance.glance(shown());
}
void black(bool on, bool whole) { g_black.store(on, std::memory_order_relaxed), g_whole.store(on && whole, std::memory_order_relaxed); }
bool black_falls() { return g_black.load(std::memory_order_relaxed) && !g_whole.load(std::memory_order_relaxed); }
bool hands_off() { return g_hold.on() || g_ask.load(std::memory_order_relaxed); }   // (what was asked for is taken at the next vblank)
void skip() { g_ask.store(true, std::memory_order_relaxed); }
void stop() { g_ask_stop.store(true, std::memory_order_relaxed); }
void with_films(bool on) { g_films.store(on, std::memory_order_relaxed); }

}
