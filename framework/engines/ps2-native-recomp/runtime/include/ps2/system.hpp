#pragma once

#include "cpu.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <span>
#include <vector>

namespace ps2 {

inline constexpr std::uint64_t kEeClock = 294912000ull;
inline constexpr std::uint32_t kHandlerReturn = 0x00001000u;
inline constexpr std::uint32_t kIdle = 0x00001010u;

extern Cpu g_cpu;

struct Press {
    std::uint64_t frame;
    std::uint32_t frames;
    std::uint16_t buttons;
    std::uint8_t stick = 0;
};

struct Patch {
    std::uint8_t place;
    std::uint8_t bytes;
    std::uint32_t address;
    std::uint64_t value;
};

struct AxisPress {
    std::uint64_t frame;
    std::uint32_t frames;
    int axis;
    std::uint8_t value;
};

struct Options {
    bool trace_syscalls = false;
    bool trace_io = false;
    bool trace_threads = false;
    bool pal = true;
    bool widescreen = false;
    bool wide_10 = false;    // with widescreen: the wide picture is 16:10 (the Steam Deck's screen, and many laptops'), not 16:9
    bool wide_bars = false;  // with widescreen: films and 2D-only screens in 4:3 with bars (F3 "16:9 (bars on films and 2D)"); else as the HD Remaster
    bool stretch = false;  // the picture fills the whole window, whatever its shape (F3, keys.ini 'shape = stretch'); wins over widescreen
    unsigned language = 0;  // --language: the console's language the game reads (1 English ... 7 Portuguese); 0 leaves PS2_LANGUAGE in charge
    bool rate_forced = false;
    std::uint64_t max_frames = 0;
    std::string misses_path;
    std::string disc_path;
    bool trace_iop_modules = false;
    bool trace_iop_hle = false;
    std::string frames_dir;
    std::uint32_t frame_every = 60;
    std::vector<std::uint64_t> frame_capture_frames; // additional exact frames requested by --frame-at
    bool sync_pictures = false;  // render_pending reads each picture back at once instead of a picture or two later (headless runs with threads)
    std::vector<Press> presses;
    std::vector<AxisPress> axis_presses;
    std::vector<Patch> patches;
    std::function<void()> on_vblank;
    // Called about every 20 ms by the game's own thread while it waits for something long (a live translation, ee_live.cpp). Set by a window run
    // that has the game on the window thread (--frames-dir, PS2_ONE_THREAD): that thread must go on taking window messages, or Windows marks the
    // window "not responding" after 5 s and ends the program when the player closes it (no crash line: nothing crashed). Empty when the window has a thread of its own.
    std::function<void()> keep_alive;
    std::function<void(const std::string &name, const std::uint8_t *code, std::size_t size)> on_vu_program;
    std::string memcard_path;
    std::function<void()> on_memcard_saved;
    std::string save_state_path;
    std::uint64_t save_state_frame = 0;
    // for the keys of a window run (F5, F8, F9; docs/play-keys.md)
    bool disc_program = false;                            // boots from SYSTEM.CNF in --disc; also written to input recordings
    std::string program_path;                                  // the game's program, set by the host
    std::string game_dir;                                      // --game-dir or the game folder found by the host; caches and build inputs
    std::string command_line;                                  // what the runner was started with, for reports
    std::string quick_dir;                                     // --quick-dir; default: memory card folder, game folder, then program folder
    std::function<std::string(std::size_t lines)> recent_log;  // the host's copy of the log: its last lines ...
    std::function<std::string(std::size_t lines)> first_log;   // ... and its first lines
    std::function<void()> on_exit;                             // the window run is about to end the process
    // recording and replaying of the controller ports (docs/replay.md)
    bool auto_record = false;                                  // a window run records by itself (the host sets it; PS2_RECORD=0 or --no-record turns it off)
    std::string record_path;                                   // --record <file>: record from the start of this run into that file
    std::string replay_path;                                   // --replay <file>: play a recording headless and check it
    bool replay_continue = false;                              // --replay-continue: after a checkpoint that differs, play on to the end of the recording
    std::string load_state_path;                               // the state this run was started from (--load-state), for the recording's header
    // The console's clock as the game reads it (sceCdReadClock). 0: the host's clock. Otherwise: this many seconds (UTC) at emulated
    // time 0, and the clock then runs with the emulated time, so a recording and its replay show the game the same time
    std::uint64_t rtc_epoch = 0;                               // --rtc <seconds>; a recording writes it into its header and a replay takes it from there
};

extern Options g_options;

struct ThreadContext {
    Reg128 r[32];
    Reg128 hi, lo;
    std::uint32_t sa, pc;
    std::uint32_t f[32];
    std::uint32_t facc, fcr31;
};

void save_context(const Cpu &c, ThreadContext &t);
void load_context(Cpu &c, const ThreadContext &t);

std::uint64_t now();
bool frame_capture_requested(std::uint64_t frame);
std::uint64_t rtc_seconds();  // the clock the game reads, in seconds since 1970 (UTC), see Options::rtc_epoch
std::uint64_t hblank_cycles();
void set_budget(Cpu &c, std::int64_t cycles);
void schedule(int event, std::uint64_t at, std::function<void()> action);
std::uint64_t scheduled_at(int event);
bool preempt(Cpu &c);

bool has_code(std::uint32_t pc);
void raise_intc(unsigned cause);
void request_reschedule();
void request_iop_sync();
void sync_iop();

bool load_elf(const std::string &path, std::uint32_t &entry);
bool load_elf(std::span<const std::uint8_t> data, std::uint32_t &entry);
void boot(std::uint32_t entry, const std::vector<std::string> &args);
int run();
void halt(const std::string &reason);
bool save_state(const std::string &path);
bool load_state(const std::string &path);
bool load_state(const std::uint8_t *data, std::size_t size);
bool halted();
const std::string &halt_reason();
std::uint64_t frame_count();
// The refresh the game runs at now: 50 or 60 (Options::pal, and 50 during a film of a PAL game run at 60 Hz: system.cpp watch_film)
int refresh_rate();

bool display_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);

struct WindowTarget {
    enum Kind { X11, Wayland, Canvas, Win32, Metal } kind = X11;
    void *display = nullptr;
    std::uint64_t window = 0;
    void *surface = nullptr;
    const char *selector = nullptr;
    std::uint32_t width = 0, height = 0;
};

// Before init_graphics: how bright the brightest part of the picture may be against white (1: no HDR). The window's layer then holds 16-bit floats, and white is still 1.
void set_hdr(float peak);
bool hdr_on();   // the window took it
// With HDR on, at once, all against the screen's white: how far highlights go, how bright the game's white is, the most the screen can show (0: not known), and the test picture that finds it:
// the light of its shape (0: the game is shown) and of what is around it
void set_hdr_look(float peak, float white, float limit, float test, float top);
// Lets the WebGPU renderer present straight to a window or canvas instead of handing frames back.
bool attach_window(const WindowTarget &target);
void resize_window(std::uint32_t width, std::uint32_t height);
bool present_frame();
void init_graphics();
void start_render_thread();
void start_vu_thread();
// The emulation thread is about to read or write the memory of VU1 itself: wait until the vector unit thread has done what was posted
// to it (VIF1 packets, programs), as the console would have by then. Nothing happens without that thread or when it has nothing to do.
void drain_vu_thread();
void run_vu_thread();
double vu_thread_idle_ms();
std::uint64_t vu1_interpreted_calls();
void post_present();
std::uint32_t picture_frame();  // the emulation frame of the picture render_pending is presenting now
enum class Rendered { idle, presented, busy };
Rendered render_pending(bool surface, const std::function<void(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height)> &copy,
                        const std::function<void()> &before_present, double budget_ms);
void wait_render_work(int timeout_ms);
void wake_render_thread();
bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool parse_press(const std::string &spec, Press &press);
bool parse_axis(const std::string &spec, AxisPress &press);
bool load_patches(const std::string &path);
double gpu_busy_ms();
void browser_yield();
std::uint64_t frames_run();
std::uint64_t primitives_drawn();
// pad 0 is the first controller port, pad 1 the second, which starts unplugged
std::int64_t pads_read_at(bool taken);   // when the controller was last read, or (taken) when the buttons the game has now were (steady_clock; PS2_LAG_LOG)
void note_pads_read();
void set_pad_buttons(std::uint16_t pressed, int pad = 0);
void set_pad_axis(int axis, std::uint8_t value, int pad = 0);
void set_pad_pressure(int button, std::uint8_t value, int pad = 0);
void set_pad_connected(int pad, bool connected);
std::uint16_t pad_rumble(int pad = 0);
// The pad state set above goes on to the controller ports at a frame boundary; a test with no frames calls this to take it over now.
void latch_pads_now();
void set_audio_sink(std::function<void(const std::int16_t *samples, std::size_t frames)> sink);
// Writes the memory card file if the game changed the card since the last write; call it wherever the game can end. hurry: do not wait
// long for the card (Ctrl+C, a crash).
void flush_memory_card(bool hurry = false);
// A copy of the memory card as the game sees it now (the file may be up to 50 frames behind). false when no card is in use. With
// wait false the card is given up after a moment if a card command holds it.
bool memory_card_image(std::vector<std::uint8_t> &out, bool wait);
bool memory_card_shared();  // the game sees saves of its other discs on the card (save_names.hpp)
void memory_card_changed();  // the game's card driver reads the card anew (a state was loaded, and the card is not the one of then)
// For a crash handler (runtime/src/iop/sio2.cpp): the newest card goes to "<card>.crash.ps2" beside the card file, never over it.
// Returns 0 when the card had not changed since it was last written, 1 when the copy was written (`where`, if not null, names it),
// 2 when the card was busy, 3 when the copy could not be written. It prints nothing.
int save_memory_card_after_crash(const char **where);

// --- Keys of a window run (docs/play-keys.md): F5 quick save, F8 quick load, F9 problem report ---
enum class QuickKey { save, load, report, restart };  // restart: the game from its power-on picture (quick menu)
// Asks for it; any thread may call this. The emulation does the work at the next frame boundary.
void quick_request(QuickKey key);
// What the player should be told. kind: 0 working on it, 1 saved, 2 loaded, 3 report written, 4 trouble. Returns the newest message
// that was not taken yet.
struct QuickNotice {
    std::string text;
    int kind = 0;
};
bool quick_notice(QuickNotice &notice);
// The window thread calls this in its loop: a request the emulation does not answer (the game hangs inside the runner) is given up
// after a few seconds, and an F9 is then answered from the window thread, without a save state.
void quick_watchdog();
// The folder for "states", "reports" or "logs": next to the memory card file (else next to the program), or --quick-dir.
std::string quick_folder(const char *kind);
// The newest quick save, "" when there is none (--load-state newest).
std::string quick_newest_state();
// The quick saves, newest first (file names, as quick_<date>_<time>_f<frame>.state), and which one the next load takes: 0 the newest
// (F8), 1 the one before it, ... (the quick menu's Quick load). The choice goes back to the newest after each load.
std::vector<std::string> quick_state_names();
void quick_load_pick(int back);
// The small picture of that quick save (quick_state_names order: 0 = the newest), RGBA with red in the low byte; false when it has none.
bool quick_state_thumb(int back, std::vector<std::uint32_t> &rgba, int &width, int &height);

// --- Game options switched while the game runs (the quick menu's Game options page, framework.md 4.2) ---
// Mending the game's own data as it loads it (system.cpp, PS2_FIXES_FILE): called where toggles.txt has a "hook" line; false when no fix is for that place.
namespace fixes {
bool at(Cpu &c, std::uint32_t pc);
}
// The spoken lines of another edition's disc (voices.cpp, PS2_VOICES_FILE and PS2_VOICES_DISC). at(): called where toggles.txt has a "hook" line; offered(): there is another disc to take them
// from; set(): its lines or this disc's, from the next one on.
namespace voices {
bool at(Cpu &c, std::uint32_t pc);
bool offered();
bool on();
void set(bool on);
// The scenes that disc does not have at all (the rules' "bonus" lines): with the voices of this one, or without a voice as any other line that is missing there
bool bonus();
void set_bonus(bool on);
// The sound of the films. The sound chip takes it in pieces of 1024 bytes (256 samples of the left, 256 of the right; iop/spu2.cpp): the piece to play for this one, made in `room` (1024 bytes),
// or null: the piece as it came.
const std::uint8_t *film_piece(const std::uint8_t *piece, std::uint8_t *room);
}

// Host flag n (1..3): a game option switched in the translation (eerecomp --toggles); flag 1 starts from PS2_HOST_FLAG1.
void set_host_flag(int n, bool on);
bool host_flag(int n);
// A Cheat of PS2_CHEATS_FILE switched on or off (the list starts from PS2_CHEATS); taken in at the next check of the events. A cheat
// that is not "display" makes the run casual for Recomp Achievements, also when it is switched off again.
void set_cheat(const std::string &name, bool on);
bool cheat_on(const std::string &name);

// --- Tutorial windows (the film skip's button closes them too; the windows are described in the game's film file, PS2_FILM_FILE) ---
// tutorial_up: a tutorial window is up and waits for a press, where the skip may act (not in a battle, not before the story's start);
// tutorial_shown: one of its windows is in use (opening, up or closing); tutorial_serial: tutorials met so far.
bool tutorial_up();
bool tutorial_shown();
std::uint32_t tutorial_serial();
bool tutorial_session();   // a tutorial is going on: from its title through its later pages and the pauses between them
bool tutorial_busy();      // a tutorial is going on and one of its pages is in use or the game's menu is open

// --- Recording and replaying of the controller ports (docs/replay.md) ---
// Pads: the host (window, web, tests) tells the pad state through the set_pad_* functions above; the emulation takes it over at the
// next frame boundary, the same for every run. The recording notes what was taken over, so a replay can give the game the same.
// replay_begin reads the file named by --replay (false and a message when it cannot); replay_active is true during such a run.
bool replay_begin();
bool replay_active();
// 0 = same to the end, 3 = the game went another way, 4 = the game ended before the recording did, 5 = the file could not be used
int replay_status();
// A recording of this run from its start (after --load-state, else from power-on); main calls it once before run().
void record_begin_run();

}
