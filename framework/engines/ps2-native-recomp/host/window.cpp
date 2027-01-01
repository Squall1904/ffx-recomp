#include "window.hpp"
#include "big_stack_thread.hpp"
#include "stick_map.hpp"

#include "ps2/scene.hpp"
#include "ps2/system.hpp"
#include "ps2/twin.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <dxgi1_4.h>
#include <pdh.h>
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <string>
#include <mutex>
#include <thread>
#include <vector>

#include "keymap.hpp"
#include "quickmenu.hpp"
#include "ps2/crash.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"
#include "stretch.hpp"
#ifdef PS2_GPU
#include "../runtime/src/gs/gpu/overlay.hpp"  // the quick menu's panel in the WebGPU present pass
#include <atomic>
namespace ps2::gs::gpu::mid { extern std::atomic<bool> g_gave_up; std::uint64_t left_out(); }
namespace ps2::gs::gpu { bool card_is_slow(); bool programs_building(); int scale_ahead(); void programs_left(int &left, int &all); void set_hurry(bool on); bool has_picture(); }
namespace ps2::gs::gpu { void mid_rate(int hz); extern std::atomic<bool> g_world_refused; }

namespace ps2::gs::gpu {
void set_detail(bool on);   // gs/gpu/gpu.cpp: the detail look (tests, F7)
void set_letters(int pick); // ... the letters drawn again: 0 not shown, 1 shown, 2 in their other design
bool letters_loaded();      // ... whether they are there to be shown
void set_mods(bool shown);  // the pictures of the mods the game was started with (PS2_MODS), shown or not
std::uint32_t mods_loaded(); // ... how many mods have pictures
void adapter_ids(std::uint32_t &vendor, std::uint32_t &device);   // the chosen card's PCI ids (0 when unknown)
std::string adapter_name();                                        // and its name
void note_buttons(std::uint64_t frame, std::int64_t read_at);      // ... and goes on with the buttons read then
void set_while_waiting(void (*read)());                            // called while the drawing thread waits for the screen
void note_emulation_wait(double ms);                               // each vblank: how long the game waited for the drawing thread
void waits_ms(double (&out)[6]);                                   // who waited for whom since the start (the log's speed lines)
std::uint64_t let_go();                                            // the pictures shown again that did not wait for their turn: this PC draws slowly
}
namespace ps2::iop::kernel {   // iop/cdvdfsv.cpp: the film being streamed from the disc, and its skip
bool film_streaming();
void skip_film();
std::uint64_t film_skip_until();
std::uint32_t film_serial();
bool film_on_screen();
}
#endif

// host/fps_meter.cpp: paints the FPS box (premultiplied RGBA), the same code as the PS1 engine's
void host_frametime_set_target_ms(float ms);   // the game's own frame time: the colours and guides of the box
const unsigned char *fps_meter_paint(int win_h, int show_fps, int show_graph, float fps, float avg, float worst, const float *ms, int n, int *w, int *h);

namespace {

enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

struct PadBinding {
    SDL_GameControllerButton button;
    std::uint16_t mask;
};

constexpr PadBinding kPadButtons[] = {
    {SDL_CONTROLLER_BUTTON_A, kCross},          {SDL_CONTROLLER_BUTTON_B, kCircle},
    {SDL_CONTROLLER_BUTTON_X, kSquare},         {SDL_CONTROLLER_BUTTON_Y, kTriangle},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, kL1},  {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kR1},
    {SDL_CONTROLLER_BUTTON_LEFTSTICK, kL3},     {SDL_CONTROLLER_BUTTON_RIGHTSTICK, kR3},
    {SDL_CONTROLLER_BUTTON_BACK, kSelect},      {SDL_CONTROLLER_BUTTON_START, kStart},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, kUp},       {SDL_CONTROLLER_BUTTON_DPAD_DOWN, kDown},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, kLeft},   {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, kRight},
};

SDL_Window *g_window = nullptr;
#ifdef __APPLE__
SDL_MetalView g_metal_view = nullptr;
#endif
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
SDL_AudioDeviceID g_audio = 0;
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
// PS2_PAD_LOG=1 prints every change of what the two controller ports send to the game, and every rumble request
bool g_pad_log = false;
std::uint32_t g_tex_w = 0, g_tex_h = 0;
std::uint64_t g_last = 0;
std::vector<std::uint32_t> g_pixels;
bool g_gpu_present = false;

// Where the window thread is in its own loop ("asking the system for events", "drawing") and since when. Always on: two stores per
// step. The Linux watchdog prints it when no frame comes, so a window thread that is stuck in one call names the call (docs/linux.md,
// "The window freeze").
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
void window_stage(const char *name) {
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}

// --- keyboard and mouse (host/keymap.cpp, docs/keys.md) ---
//
// Which key works which button comes from keys.ini (written with the defaults on the first start, read again when the window
// gets the focus back after the file changed). The arrow keys are the D-pad only: they used to push the left stick as well, and
// a menu that reads both moved two entries for one press.
keymap::Config g_keys = keymap::defaults();
bool key_is_bound(int scancode) {
    for (int a = 0; a < keymap::ActionCount; ++a)
        for (const int input : g_keys.inputs[a])
            if (input == scancode) return true;
    return false;
}
std::string g_keys_path;
std::filesystem::file_time_type g_keys_time{};
int g_mouse_sum_x = 0, g_mouse_sum_y = 0;  // mouse counts since the last sample (only while the mouse pushes a stick)
Uint32 g_mouse_sample = 0;
double g_mouse_vx = 0.0, g_mouse_vy = 0.0;  // counts per millisecond, smoothed
Uint32 g_wheel_up_until = 0, g_wheel_down_until = 0;
int g_last_dx = 0, g_last_dy = -1;  // the last direction the walk keys gave, for a roll without one

// The picture look (F2): how the picture is enlarged and smoothed for the window (display only, the game and the saved pictures do not
// change). The choice sits in keys.ini ('look = ...'); PS2_LOOK=0..5 or a look word overrides it for a run and is not written.
int g_look = keymap::kDefaultLook;
bool g_look_forced = false;
// Temporal anti-aliasing (the quick menu's Anti-aliasing; 'taa = on/off' in keys.ini): each picture mixed with the previous one where
// it stays within the colours around (blit.wgsl, option bit 8). On unless keys.ini says off.
bool g_taa = false;  // the default: Anti-aliasing "SMAA" (without the temporal pass)
bool g_smaa = true;  // SMAA (video option bit 4, gpu.cpp): the edges of the picture at its own resolution, instead of the look's FXAA;
                     // on by default (keys.ini without a smaa line)
std::uint32_t video_options_now() { return (keymap::look_options(g_look) & (g_smaa ? ~1u : ~0u)) | (g_taa ? 8u : 0u) | (g_smaa ? 16u : 0u); }
const char *aa_name() {
    if (g_smaa) return g_taa ? keymap::tr("SMAA + temporal", "SMAA + temporal") : "SMAA";
    const bool edges = g_look & 1;
    return edges ? (g_taa ? keymap::tr("Edges + temporal", "Contornos + temporal") : keymap::tr("Edges (FXAA)", "Contornos (FXAA)"))
                 : (g_taa ? keymap::tr("Temporal (TAA)", "Temporal (TAA)") : keymap::tr("Off", "Desligado"));
}
int current_preset();             // the quick menu's presets (before menu_command)
std::string preset_name(int p);
// the notices of the quick saves and the report (runtime/src/quick_keys.inc) in the menu's language
// tr() with %s in it: "Resolution lowered to %s" + "2x"
std::string trf(const char *en, const char *pt, const std::string &a, const std::string &b = std::string()) {
    char out[512];
    std::snprintf(out, sizeof out, keymap::tr(en, pt), a.c_str(), b.c_str());
    return out;
}
std::string notice_text(const std::string &en) {
    if (keymap::language() == 0) return en;
    if (!keymap::portuguese()) {   // French, Spanish, German, Italian, Japanese: the start of the notice from the table
        static const char *const kStarts[] = {"Saved (F5)", "Loaded (F8)", "No quick save yet. Press F5 to make one.", "Problem noted (F9), thank you",
                                              "Could not save (F5)", "Could not load the quick save; the game goes on where it was"};
        for (const char *a : kStarts)
            if (en.rfind(a, 0) == 0) return keymap::tr(a, a) + en.substr(std::strlen(a));
        return en;
    }
    static const std::pair<const char *, const char *> kPt[] = {
        {"Saved (F5)", "Guardado (F5)"}, {"Loaded (F8)", "Carregado (F8)"},
        {"No quick save yet. Press F5 to make one.", "Ainda n\xC3\xA3o h\xC3\xA1 save r\xC3\xA1pido. Carrega em F5 para criar um."},
        {"Problem noted (F9), thank you", "Problema registado (F9), obrigado"},
        {"Could not save (F5)", "N\xC3\xA3o foi poss\xC3\xADvel guardar (F5)"},
        {"Could not load the quick save; the game goes on where it was", "N\xC3\xA3o foi poss\xC3\xADvel carregar o save r\xC3\xA1pido; o jogo continua onde estava"}};
    for (const auto &[a, b] : kPt)
        if (en.rfind(a, 0) == 0) return b + en.substr(std::strlen(a));
    return en;
}
// The game's sound volume, percent (the quick menu's Volume, keys.ini 'volume'): the sound device's thread scales what it plays.
std::atomic<int> g_volume{100};
// Fast forward (the quick menu's Game speed, F6): the game runs 1, 2 or 4 times its speed, for this run only (above 1x the speed stays in yellow in the bottom left corner). Above 1x the clock paces the
// game at that many frames a second (pace), the presents leave as they come (gpu set_fast) and the sound is muted (it would be dropped
// in pieces). F6 (and L3 alone on a controller) goes round 1x, 2x, 4x (2026-12-19, the user).
std::atomic<int> g_speed{1};
// A scripted scene that is skipped (ps2::scene) is a cut for the player: black and silence until it is over (scene_dark, curtain_tick). True from the skip's first frame until the game has made fresh
// pictures and one of them is on the screen. g_hurry, the first part of it: the emulation runs as fast as the machine goes and hands over no picture and no sound; it ends with the frame g_fresh_from,
// from which on the pictures are those of the place where the player is now.
std::atomic<bool> g_dark{false}, g_hurry{false};
std::atomic<std::uint64_t> g_fresh_from{0};
std::atomic<std::uint64_t> g_copied{0};   // the pictures SDL's own drawing has shown
Uint32 g_skip_asked = 0;   // SDL ticks the skip of a scene was asked for at: a third press right after it is the same hand, not a wish to see the scene
constexpr Uint32 kThirdPressMs = 500;
// The quick menu's Quick load: which quick save Enter loads, counted back from the newest (left and right choose; F8 is the newest)
int g_load_pick = 0;
std::string load_choice_text() {
    const std::vector<std::string> names = ps2::quick_state_names();
    if (names.empty()) return keymap::tr("none yet (F5 saves)", "nenhum (F5 grava)");
    g_load_pick = std::clamp(g_load_pick, 0, static_cast<int>(names.size()) - 1);
    // quick_2026-12-17_17-45-14_f085968.state -> 17/12 17:45
    const std::string &n = names[static_cast<std::size_t>(g_load_pick)];
    std::string when;
    if (n.size() >= 22 && n.compare(0, 6, "quick_") == 0) when = n.substr(14, 2) + "/" + n.substr(11, 2) + " " + n.substr(17, 2) + ":" + n.substr(20, 2);
    return std::to_string(g_load_pick + 1) + "/" + std::to_string(names.size()) + (when.empty() ? std::string() : "  " + when);
}
int g_speed_last = 2;

// The title shows the speed; for a few seconds after F5, F8 or F9 a message is put in front of it.
std::string g_speed_title = "ps2-native-recomp";
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
const char *const kStartNotice = "F1 = menu";  // the title for the first 30 s
Uint32 g_notice_until = 0;
// A short tone mixed into the game's sound says that a key worked, which the title cannot do in full screen. 0 none, else the kind of
// the message (1 saved, 2 loaded, 3 report written, 4 trouble). PS2_NO_BEEP=1 turns it off.
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;

// The quick menu (F1, the extra menu key of keys.ini (none by default), or L3 + R3 (both sticks pressed in) on a controller; Select + Start
// and the Guide button no longer open it, so Select and Start always reach the game at once;
// host/quickmenu.cpp). While it is open the
// emulation thread waits at the end of its frame (on_vblank), so the game stands still and makes no sound, and the window thread keeps
// drawing the last picture with the panel over it. The game's controller ports get nothing while it is open, and after it a port gets
// nothing until its buttons are all let go (the Enter or Cross that chose "Resume" must not reach the game).
quickmenu::Menu g_menu;
std::atomic<int> g_menu_steps{0};        // under the open menu: the vblanks the game still goes on for, to make its picture in a new shape (cycle_shape, menu_step)
std::atomic<bool> g_menu_quiet{false};   // ... without a sound
std::atomic<bool> g_menu_hold{false};
std::string g_key_note;  // the keys page's message line: what the last change did

// The game's own options for the quick menu's Game options page (King, 19/12: whoever starts the game from a Steam shortcut never sees
// the launcher): a file of the game's (PS2_GAME_OPTIONS, the launchers set it), one option a line, the same as the launchers show:
//   cheat <name> <keys.ini name> | <English> | <Portuguese> [| <note in English> | <note in Portuguese>]   a Cheat (system.cpp cheats::)
//   flag <n> <keys.ini name> | <English> | <Portuguese> [| ...]                                           host flag n (patches .toggles)
//   scene <keys.ini name> | ...   the scripted scenes can be skipped (scene.cpp); only where the game's file for it is there (PS2_SCENE_FILE)
//   bonus <keys.ini name> | ...   the voices of this disc in the scenes the other one does not have (voices.cpp); it waits, dimmed, while the lines are this disc's
// Switched at once (ps2::set_cheat, ps2::set_host_flag) and written to keys.ini under its name, which the launchers read. After the keys.ini name: R3, that button alone switches it too, while playing (button_option); normal, a cheat that leaves the achievements as they are (cheats.txt says it too).
struct GameOption {
    bool cheat = false, voices = false, bonus = false, scene = false;   // (voices: the spoken lines of another edition's disc, voices.cpp; bonus: this one's where that one has none)
    bool r3 = false, casual = false;      // R3 alone switches it; on, it makes the achievements of the run casual
    int flag = 0;
    std::string name, key, en, pt, note_en, note_pt;
};
std::vector<GameOption> g_options_list;
std::string g_option_note;
void load_game_options() {
    const std::string path = ps2::os::env("PS2_GAME_OPTIONS");
    if (path.empty()) return;
    std::FILE *f = ps2::os::open(path, "rb");
    if (!f) {
        std::fprintf(stderr, "[options] cannot open %s\n", path.c_str());
        return;
    }
    std::string text;
    char buffer[4096];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) text.append(buffer, n);
    std::fclose(f);
    const auto trim = [](std::string t) {
        while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r')) t.pop_back();
        std::size_t a = 0;
        while (a < t.size() && (t[a] == ' ' || t[a] == '\t')) ++a;
        return t.substr(a);
    };
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t end = text.find('\n', pos);
        std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? text.size() : end + 1;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> parts;
        for (std::size_t a = 0;;) {
            const std::size_t bar = line.find('|', a);
            parts.push_back(trim(line.substr(a, bar == std::string::npos ? std::string::npos : bar - a)));
            if (bar == std::string::npos) break;
            a = bar + 1;
        }
        char kind[16] = {}, first[64] = {}, second[64] = {}, more[2][16] = {};
        const int got = std::sscanf(parts[0].c_str(), "%15s %63s %63s %15s %15s", kind, first, second, more[0], more[1]);
        GameOption o;
        o.casual = std::string(kind) == "cheat";
        for (const std::string word : more) o.r3 = o.r3 || word == "R3", o.casual = o.casual && word != "normal";
        if (got >= 3 && std::string(kind) == "cheat") o.cheat = true, o.name = first, o.key = second;
        else if (got >= 3 && std::string(kind) == "flag") o.flag = std::atoi(first), o.key = second;
        else if (got >= 2 && std::string(kind) == "voices") o.voices = true, o.key = first;
        else if (got >= 2 && std::string(kind) == "bonus") o.bonus = true, o.key = first;
        else if (got >= 2 && std::string(kind) == "scene") o.scene = true, o.key = first;
        if ((o.voices || o.bonus) && !ps2::voices::offered()) continue;   // (no disc to take them from)
        if (o.scene && !ps2::scene::offered()) continue;   // (a disc whose places are not known)
        if ((!o.cheat && !o.voices && !o.bonus && !o.scene && (o.flag < 1 || o.flag > 3)) || parts.size() < 3) {
            std::fprintf(stderr, "[options] line not understood: %s\n", line.c_str());
            continue;
        }
        o.en = parts[1];
        o.pt = parts[2];
        if (parts.size() >= 5) o.note_en = parts[3], o.note_pt = parts[4];
        g_options_list.push_back(o);
    }
    std::fprintf(stderr, "[options] %zu game options for the quick menu (%s)\n", g_options_list.size(), path.c_str());
}
bool option_on(const GameOption &o) { return o.scene ? ps2::scene::wanted() : o.voices ? ps2::voices::on() : o.bonus ? ps2::voices::bonus() : o.cheat ? ps2::cheat_on(o.name) : ps2::host_flag(o.flag); }
bool films_skip() {
    for (const GameOption &o : g_options_list)
        if (o.key == "film_skip") return option_on(o);
    return true;
}
// what Triangle would skip now: a film, a tutorial, or a scripted scene (or it stops the skip of one)
bool skip_offered() {
    return ps2::iop::kernel::film_streaming() && !ps2::scene::skipping() ? films_skip() : ps2::tutorial_session() || ps2::scene::skipping() || (ps2::scene::wanted() && ps2::scene::can_skip());
}
bool g_menu_redraw = false;  // show the picture again: the panel changed while the game sends none
quickmenu::Picture g_menu_picture;
SDL_Texture *g_menu_texture = nullptr;  // the panel for the SDL renderer (PS2_SDL_RENDERER=1)
int g_menu_texture_w = 0, g_menu_texture_h = 0;
Uint32 g_menu_opened_ticks = 0;
bool g_block_input[2] = {};
int g_stick_step[2] = {};  // the left stick moving the highlight: -1 up, 1 down, 0 near the middle
// The inner resolution (PS2_SCALE): the one of this run, and the one keys.ini holds for the next start (the menu changes that one).
int g_scale_now = 1, g_scale_next = 1;
bool g_scale_locked = false;  // PS2_SCALE was set before the start: keys.ini does not count
bool g_scale_auto = false;    // the resolution is chosen by the screen (keys.ini "scale = auto" or no line): keys.ini keeps "auto"
// The resolution by the screen (the main display's height): up to 900 lines 2x, up to 1200 lines 3x (a 1080p screen), else 4x, the same
// rule as the launcher's. Drawing more lines than the screen shows only costs the graphics chip: a Steam Deck (800 lines) at 3x ran at 25
// to 33 ms a picture instead of 20 (2026-12-16). gpu.cpp lowers it to 2x on a graphics chip inside the processor (PS2_SCALE_AUTO).
int auto_scale(int *lines = nullptr) {
    SDL_DisplayMode mode{};
    if (SDL_GetDesktopDisplayMode(0, &mode) != 0 || mode.h <= 0) return 2;
    if (lines) *lines = mode.h;
    const int card = std::atoi(ps2::os::env("PS2_SCALE_CARD").c_str());   // the highest for this graphics card, from the launcher (2x inside the processor or under 4 GB, 3x under 8 GB); none: not said
    return std::min((mode.h <= 900 ? 2 : mode.h <= 1200 ? 3 : 4) + (card >= 4 ? 1 : 0), card >= 1 ? card : 4);   // (a card with power to spare takes a step more than the screen needs)
}
// The resolution "auto" learns (2026-12-20: a laptop with a GTX 1050 and a 1080p screen got 3x from auto and the game could hardly run):
// when the graphics chip cannot keep up, auto goes one step down while the game runs and keeps that as its highest from then on, in
// auto_resolution.txt beside keys.ini ("max 2"). A resolution picked by hand and Default settings forget it. (auto_lower, in show_speed)
// "room 3" in the same file (27/12, room_second): it kept its speed, but the heavy moments did not, a spell or a change of camera. The resolution goes a step down and nothing else: the preset stays (pc_preset).
std::filesystem::path auto_cap_path() { return ps2::os::path(g_keys_path).parent_path() / "auto_resolution.txt"; }
int auto_learnt(const char *what) {
    int cap = 4;
    const std::size_t n = std::strlen(what);
    if (std::FILE *f = ps2::os::open(auto_cap_path().string(), "rb")) {
        char line[128] = {};
        while (std::fgets(line, sizeof line, f))
            if (std::strncmp(line, what, n) == 0 && line[n] == ' ') cap = std::clamp(std::atoi(line + n), 1, 4);
        std::fclose(f);
    }
    return cap;
}
int auto_cap() { return auto_learnt("max"); }
void auto_learn(int cap, int room) {
    if (cap >= 4 && room >= 4) {
        std::error_code ec;
        std::filesystem::remove(auto_cap_path(), ec);
        return;
    }
    if (std::FILE *f = ps2::os::open(auto_cap_path().string(), "wb")) {
        std::fprintf(f, "# The highest resolution \"auto\" uses on this PC: lowered by the game when the graphics chip could not keep up (max), or had no room left for the heavy moments (room).\n"
                        "# Delete this file (or pick a resolution in the game's menu) to let auto choose by the screen again.\n");
        if (cap < 4) std::fprintf(f, "max %d\n", cap);
        if (room < 4) std::fprintf(f, "room %d\n", room);
        std::fclose(f);
    }
}
void auto_cap_set(int cap) { auto_learn(cap, cap >= 4 ? 4 : auto_learnt("room")); }   // (4: picked by hand, all of it is forgotten)
int room_scale() { return std::min(ps2::gs::gpu::card_is_slow() ? 3 : 4, auto_learnt("room")); }   // what leaves this card room for the heavy moments (gpu.cpp chip_ready measures it)
// The filter of upscaled 2D art (PS2_SHARP_2D: 0 soft, 1 sharp, 2 sharpest), the same way: this run's and keys.ini's for the next start.
int g_sharp_now = 1, g_sharp_next = 1;
bool g_sharp_locked = false;
// A short note drawn over the picture for a moment after the menu is closed ("Saved", "Loaded"): the menu asked for a quick save or load
bool g_note_wanted = false;  // a save or load was asked by the menu: the next message about it is shown over the picture
std::string g_note_text;  // not empty while the note is up
// The film skip: Triangle (Y) while a film plays shows "Press [triangle] again to skip" in the bottom right corner for 5 seconds; a
// second press in that time ends the film (cdvdfsv hands the game the end of the film's program). Films only (an MPEG stream).
// Only with the game's option "Skip films" on (issue #6, 24/12: "Press [triangle] to skip" at the start of every film broke the mood): a flag
// line of its options.txt with the keys.ini name film_skip. Nothing shows until the player presses. A game without that line: always on.
Uint32 g_skip_until = 0;   // SDL ticks the prompt goes away at; 0 when it is not up
bool g_skip_again = false; // the prompt is "again to skip" (after a first press), not the film's start hint "to skip"
bool g_last_keyboard = false;   // the player's last input was the keyboard (or mouse): the prompt shows the key, not a pad button
constexpr Uint32 kSkipMs = 5000, kSkipHintMs = 3000;   // the second press's time; the hint at the start of each film
Uint32 g_note_until = 0;
// The FPS box (quick menu "Show FPS", keys.ini "fps", the key left of Backspace): the same box as every recomp's (framework.md 4.1,
// host/fps_meter.cpp, painted by Crypt Killer's code): frames a second, the average frame time and a line of the last 120 frame times.
// show_speed keeps the numbers; menu_paint lays the box over the picture when neither the menu nor a note is shown.
bool g_fps_on = false;
bool g_vram_on = false;
int g_vsync_pick = 1;   // V-Sync (keys.ini "vsync", the quick menu's V-Sync), whole pictures only: 0 off, 1 auto, 2 on
void pick_vsync(int how);
bool g_vram_refresh = false;   // Show VRAM was just switched on: the line is read at the next look, not a second later   // the video memory line in the corner (keys.ini "vram", the quick menu's Show VRAM; apart from the FPS box since 21/12)
bool key_is_bound(int scancode);   // a game button has this key (keys.ini): it does not also switch the FPS box
constexpr int kFtFrames = 120;
float g_ft_ms[kFtFrames] = {};   // the last frame times, oldest first from g_ft_head
int g_ft_head = 0, g_ft_count = 0;
float g_ft_fps = 0, g_ft_avg = 0, g_ft_worst = 0;   // twice a second
std::string g_vram_text;   // the line under the FPS box, read once a second while the box is on
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, or the note)
// "Compiling effects 120/563" in the bottom right corner while the launcher's "Skip and play" compiles the programs of the disc beside the
// game (PS2_PRE_PROGRESS: the file that process writes, "<done> <total>"; gone, finished or not written for 2 minutes: nothing shown)
std::string g_compile_text;   // (or that another resolution is being prepared: scale_ahead)
void read_compile_progress(bool now = false);
// The start's screen (PS2_PREPARE=0: none; seen only where something is still to be made after 2.5 s): what is still to be compiled, the effects of the disc and the graphics card's programs, is made with the game waiting, all the processor on it, and a button plays at
// once. Beside the game it took the first half hour, and the game went down to 35 of its 50 pictures a second while the card's were made (28/12, a Deck's logs). 0 not, 1 looking (nothing shown), 2 shown
int g_wait = 0;
struct WaitSeen { Uint32 since = 0, first = 0; int effects = -1, effects_all = 0, effects_first = -1, card = 0, card_all = 0, card_first = -1, minutes = -1; bool effects_seen = false; } g_wait_seen;
void wait_end(const char *why);
bool wait_event(const SDL_Event &e);
std::uint64_t g_script_extra = 0;  // the pad script's clock goes on while the menu is open (the game's frames stand still)

void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

bool create_renderer() {
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

#ifdef __APPLE__
void destroy_metal_view() {
    if (!g_metal_view) return;
    SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
}
#endif

bool attach_gpu() {
    if (std::getenv("PS2_SDL_RENDERER")) return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) return false;
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
    case SDL_SYSWM_COCOA:
        g_metal_view = SDL_Metal_CreateView(g_window);
        if (!g_metal_view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(g_metal_view);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        break;
#endif
    default: return false;
    }
    const bool attached = ps2::attach_window(target);
#ifdef __APPLE__
    if (!attached) destroy_metal_view();
#endif
    return attached;
}

// A controller's stick, stretched from the pad's round gate to the console's square one (host/stick_map.hpp). An axis the keyboard
// or the mouse already pushed (not 0x80) is left alone; the keyboard's own diagonal is shorter on purpose (push_stick).
void stick(SDL_GameController *pad, SDL_GameControllerAxis ax, SDL_GameControllerAxis ay, std::uint8_t &x, std::uint8_t &y) {
    std::uint8_t px, py;
    stick_map::to_bytes(SDL_GameControllerGetAxis(pad, ax), SDL_GameControllerGetAxis(pad, ay), px, py);
    if (x == 0x80) x = px;
    if (y == 0x80) y = py;
}

void rumble(int port) {
    static double last_strong[2] = {};
    static bool last_weak[2] = {};
    static Uint32 sent[2] = {}, started[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (!pad) return;
    const std::uint16_t motors = ps2::pad_rumble(port);
    // The large motor: its speed 0-255, as PCSX2 sends it on (in proportion). (The floor of half speed that was here came from the
    // wrong motor mapping after a loaded state, which turned Final Fantasy X's speed into the small motor's switch and its switch, 1,
    // into the large motor's speed: sio2.cpp, map_known.)
    const double strong = (motors >> 8) / 255.0;
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    // a rumble lasts at least 150 ms: the game's shortest ones (two frames, 33 ms) were over before the motor got going
    const bool on = strong > 0.0 || weak, was_on = last_strong[port] > 0.0 || last_weak[port];
    if (!on && was_on && now - started[port] < 150) return;
    if (on && !was_on) started[port] = now;
    if (g_pad_log && (strong != last_strong[port] || weak != last_weak[port]))
        std::fprintf(stderr, "[pad] frame %llu port %d rumble: large motor %u, small motor %s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     motors >> 8, weak ? "on" : "off");
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    SDL_GameControllerRumble(pad, static_cast<Uint16>(strong * 65535.0), weak ? 0xFFFF : 0, strong > 0.0 || weak ? 200 : 0);
}

const char *pad_kind(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox One/Series";
    case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
    case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
    case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "virtual";
    default: return "generic";
    }
}

const char *or_unknown(const char *name) { return name ? name : "a controller"; }

// a new controller takes the first free port, the second one plugs in player 2
void open_pad(int device) {
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pads)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int port = 0; port < 2; ++port)
        if (!g_pads[port]) {
            g_pads[port] = SDL_GameControllerOpen(device);
            if (g_pads[port]) std::fprintf(stderr, "[pad] %s (%s) in port %d\n", or_unknown(SDL_GameControllerName(g_pads[port])), pad_kind(g_pads[port]), port + 1);
            // PS2_RUMBLE_TEST=1: the controller rumbles for 0.6 s as it is opened, and the log says whether the system took it
            if (g_pads[port] && !ps2::os::env("PS2_RUMBLE_TEST").empty() && ps2::os::env("PS2_RUMBLE_TEST") != "0") {
                if (SDL_GameControllerRumble(g_pads[port], 0x8000, 0x8000, 600) == 0) std::fprintf(stderr, "[pad] rumble test: sent to port %d\n", port + 1);
                else std::fprintf(stderr, "[pad] rumble test: port %d cannot rumble: %s\n", port + 1, SDL_GetError());
            }
            if (!g_pads[port]) std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", device, SDL_GetError());
            return;
        }
    std::fprintf(stderr, "[pad] %s is not used: both ports have a controller\n", or_unknown(SDL_GameControllerNameForIndex(device)));
}

void close_pad(SDL_JoystickID id) {
    for (int port = 0; port < 2; ++port) {
        SDL_GameController *&pad = g_pads[port];
        if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != id) continue;
        std::fprintf(stderr, "[pad] %s unplugged from port %d\n", or_unknown(SDL_GameControllerName(pad)), port + 1);
        SDL_GameControllerClose(pad);
        pad = nullptr;
    }
}

// The button icons of the game's prompts (framework.md 4.4; keys.ini "icons", the quick menu and the launcher): PlayStation (the game's
// own), Xbox, Nintendo or the keys of the keyboard (ours, laid over them by the gpu). Auto follows what is being played with: the keyboard while its keys are
// used last (or no controller is there), else the controller: a DualShock or DualSense keeps PlayStation, a Switch Pro Controller or Joy-Cons are Nintendo,
// any other kind is Xbox. Picked again when a controller is plugged in or out, and when the player goes from one to the other.
int g_icons_choice = -1;  // -1 auto, 0 PlayStation, 1 Xbox, 2 Nintendo, 3 the keyboard
bool g_nintendo_layout = true;  // keys.ini nintendo_layout: with a Nintendo controller A, at the right, confirms (off: the button at the bottom)
// PS2_CONFIRM=circle: a game where the circle, at the right, confirms (a Japanese one): a Nintendo controller has it right by its places alone, and there is nothing to choose
bool circle_confirms() {
    static const bool circle = ps2::os::env("PS2_CONFIRM") == "circle";
    return circle;
}
// ... and there the keys that confirm (keys.ini "cross") press the circle, those that cancel (keys.ini "circle") the cross: Enter confirms with any disc
int confirm_action(bool confirms) { return confirms != circle_confirms() ? keymap::Cross : keymap::Circle; }   // the line of the keys that press the cross (true), the circle (false)
// A 50 Hz game made to run at 60 (the whole of it faster). PS2_DISC_HZ=60: it is a 60 Hz game, and goes at its own pace
bool sped_up() {
    static const bool own = ps2::os::env("PS2_DISC_HZ") == "60";
    return !own && ps2::refresh_rate() > 55;
}
const char *icons_name(int layout) { return layout == 4 ? "Keyboard" : layout >= 2 ? "Nintendo" : layout ? "Xbox" : "PlayStation"; }
bool nintendo_pad(SDL_GameController *pad) {
    const SDL_GameControllerType type = pad ? SDL_GameControllerGetType(pad) : SDL_CONTROLLER_TYPE_UNKNOWN;
    return type == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO || type == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT ||
           type == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT || type == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR;
}
int pad_icons() {   // the controller's: 0 PlayStation, 1 Xbox, 2 Nintendo (A confirms), 3 Nintendo (the button at the bottom confirms)
    if (g_icons_choice == 2) return g_nintendo_layout ? 2 : 3;
    if (g_icons_choice >= 0 && g_icons_choice < 2) return g_icons_choice;
    for (SDL_GameController *pad : g_pads) {
        if (!pad) continue;
        const SDL_GameControllerType type = SDL_GameControllerGetType(pad);
        if (nintendo_pad(pad)) return g_nintendo_layout ? 2 : 3;
        return type == SDL_CONTROLLER_TYPE_PS3 || type == SDL_CONTROLLER_TYPE_PS4 || type == SDL_CONTROLLER_TYPE_PS5 ? 0 : 1;
    }
    return 1;
}
int icons_in_use() {   // (ps2::button_icons) the same, or 4: the keyboard's keys
    if (g_icons_choice == 3 || (g_icons_choice < 0 && (g_last_keyboard || std::none_of(std::begin(g_pads), std::end(g_pads), [](SDL_GameController *p) { return p != nullptr; })))) return 4;
    return pad_icons();
}
// What a face button does (A Cross, B Circle, X Square, Y Triangle, SDL's names). SDL names a Nintendo pad's buttons by their letters and every
// other pad's by their places. nintendo_layout on: as in the game's Switch version, A, at the right, confirms, B cancels, X, at the top, is the
// triangle and Y the square; with the Xbox icons on a Nintendo pad the letters go before the places (as Steam does it). Off: the places of a
// PlayStation pad, the button at the bottom confirms.
SDL_GameControllerButton face_button(SDL_GameController *pad, SDL_GameControllerButton b) {
    if (b > SDL_CONTROLLER_BUTTON_Y || b < SDL_CONTROLLER_BUTTON_A) return b;
    const int icons = pad_icons();
    const bool letters = nintendo_pad(pad);
    bool ab = false, xy = false;   // the two pairs changed over
    if (letters && !g_nintendo_layout) ab = xy = true;
    else if (letters) xy = icons == 2;
    else ab = icons == 2;
    switch (b) {
    case SDL_CONTROLLER_BUTTON_A: return ab ? SDL_CONTROLLER_BUTTON_B : b;
    case SDL_CONTROLLER_BUTTON_B: return ab ? SDL_CONTROLLER_BUTTON_A : b;
    case SDL_CONTROLLER_BUTTON_X: return xy ? SDL_CONTROLLER_BUTTON_Y : b;
    default: return xy ? SDL_CONTROLLER_BUTTON_X : b;
    }
}
// The keyboard's keys, drawn the first time they are needed and again when the player gives a button another key (or the keyboard another layout)
void draw_key_icons() {
#ifdef PS2_GPU
    static const int kOf[14] = {keymap::Triangle, confirm_action(true), confirm_action(false), keymap::Square, keymap::L1, keymap::L2, keymap::R1, keymap::R2, keymap::Select, keymap::Start,
                                    keymap::DpadUp, keymap::DpadDown, keymap::DpadLeft, keymap::DpadRight};
    static std::array<std::string, 14> drawn = {"?"};
    std::array<std::string, 14> labels;
    for (std::size_t i = 0; i < labels.size(); ++i)
        if (const std::vector<int> &keys = g_keys.inputs[kOf[i]]; !keys.empty()) labels[i] = keymap::key_label(keys.front());
    if (labels == drawn) return;
    drawn = labels;
    quickmenu::Picture hd, lo;
    quickmenu::Menu::draw_keys(labels, hd, lo);
    std::uint8_t r1[8], r2[8];
    const bool small = quickmenu::Menu::small_letter(labels[6], r1) && quickmenu::Menu::small_letter(labels[7], r2);
    if (const std::string to = ps2::os::env("PS2_KEY_ICONS_SHOT"); !to.empty())   // (tests: the sheet as it was drawn, 1024 x 512 RGBA)
        if (std::FILE *f = ps2::os::open(to, "wb")) std::fwrite(hd.rgba.data(), 4, hd.rgba.size(), f), std::fclose(f);
    ps2::gs::gpu::set_key_icons(std::move(hd.rgba), std::move(lo.rgba), small ? r1 : nullptr, small ? r2 : nullptr);
#endif
}
void apply_icons() {
    const int now = icons_in_use();
    if (now == 4) draw_key_icons();
    if (static_cast<std::uint32_t>(now) != ps2::button_icons())
        std::fprintf(stderr, "[pad] button icons: %s%s\n", icons_name(now), g_icons_choice < 0 ? " (auto)" : "");
    ps2::set_button_icons(static_cast<std::uint32_t>(now));
}

// --- PS2_PAD_SCRIPT: virtual controllers, to test without hardware ---
//
// PS2_PAD_SCRIPT=<file> plugs in virtual game controllers (SDL's virtual joysticks, which go through the same game controller
// code as a real pad) and plays a sequence on them, one step per line, at a video frame of the game:
//   <frame> plug <n>                          plugs in virtual controller n (0 to 3)
//   <frame> unplug <n>                        pulls it out again
//   <frame> button <n> <name> <frames>        holds a button: a b x y back guide start leftstick rightstick leftshoulder
//                                             rightshoulder dpup dpdown dpleft dpright
//   <frame> axis <n> <name> <value> <frames>  holds a stick or a trigger: leftx lefty rightx righty from -32768 to 32767 (0 is
//                                             the middle, negative is left or up), lefttrigger righttrigger from 0 to 32767
// Lines starting with # are comments. Controller input then counts while the window is in the background too, so a test
// does not depend on which window has the focus.
struct Step {
    enum Kind { kPlug, kUnplug, kButton, kAxis };
    std::uint64_t frame = 0, frames = 0;
    Kind kind = kPlug;
    int pad = 0, control = 0, value = 0;
};

struct Hold {
    std::uint64_t until = 0;
    int pad = 0, control = 0;
    bool axis = false;
};

struct VirtualPad {
    SDL_Joystick *joystick = nullptr;
    Uint16 low = 0, high = 0;
};

std::vector<Step> g_script;
std::size_t g_next_step = 0;
std::vector<Hold> g_holds;
VirtualPad g_virtual[4];

int SDLCALL virtual_rumble(void *user, Uint16 low, Uint16 high) {
    const int n = static_cast<int>(reinterpret_cast<std::intptr_t>(user));
    VirtualPad &v = g_virtual[n];
    if (low != v.low || high != v.high)
        std::fprintf(stderr, "[pad] frame %llu virtual controller %d rumbles: low %u high %u\n", static_cast<unsigned long long>(ps2::frames_run()), n, low, high);
    v.low = low;
    v.high = high;
    return 0;
}

Sint16 raw_axis(int control, int value) {
    // the game controller layer maps a trigger's whole joystick range onto 0..32767, so a trigger at rest is the joystick minimum
    if (control == SDL_CONTROLLER_AXIS_TRIGGERLEFT || control == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
        return static_cast<Sint16>(std::clamp(value * 2 - 32768, -32768, 32767));
    return static_cast<Sint16>(std::clamp(value, -32768, 32767));
}

void load_pad_script(const std::string &path) {
    std::FILE *f = ps2::os::open(path, "r");
    if (!f) {
        std::fprintf(stderr, "[pad] cannot read %s\n", path.c_str());
        return;
    }
    char line[256];
    int number = 0;
    while (std::fgets(line, sizeof line, f)) {
        ++number;
        char what[32] = {}, name[32] = {};
        unsigned long long frame = 0, frames = 0;
        int pad = 0, value = 0;
        if (line[0] == '#') continue;
        const int fields = std::sscanf(line, "%llu %31s %d %31s", &frame, what, &pad, name);
        if (fields <= 0) continue;
        Step step;
        step.frame = frame;
        step.pad = pad;
        const std::string w = what;
        bool ok = fields >= 3 && pad >= 0 && pad < 4;
        if (ok && (w == "plug" || w == "unplug")) step.kind = w == "plug" ? Step::kPlug : Step::kUnplug;
        else if (ok && w == "button" && std::sscanf(line, "%*u %*s %*d %*s %llu", &frames) == 1) {
            step.kind = Step::kButton;
            step.control = SDL_GameControllerGetButtonFromString(name);
            ok = step.control != SDL_CONTROLLER_BUTTON_INVALID;
        } else if (ok && w == "axis" && std::sscanf(line, "%*u %*s %*d %*s %d %llu", &value, &frames) == 2) {
            step.kind = Step::kAxis;
            step.control = SDL_GameControllerGetAxisFromString(name);
            step.value = value;
            ok = step.control != SDL_CONTROLLER_AXIS_INVALID;
        } else ok = false;
        if (!ok) {
            std::fprintf(stderr, "[pad] %s line %d is not a step: %s", path.c_str(), number, line);
            continue;
        }
        step.frames = frames;
        g_script.push_back(step);
    }
    std::fclose(f);
    std::stable_sort(g_script.begin(), g_script.end(), [](const Step &a, const Step &b) { return a.frame < b.frame; });
    std::fprintf(stderr, "[pad] playing %zu steps from %s on virtual controllers\n", g_script.size(), path.c_str());
}

void plug_virtual(int n, bool on) {
    VirtualPad &v = g_virtual[n];
    if (on == (v.joystick != nullptr)) return;
    if (!on) {
        const SDL_JoystickID id = SDL_JoystickInstanceID(v.joystick);
        SDL_JoystickClose(v.joystick);
        v.joystick = nullptr;
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
            if (SDL_JoystickGetDeviceInstanceID(i) == id) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        return;
    }
    static const char *const kNames[4] = {"ps2run virtual controller 0", "ps2run virtual controller 1", "ps2run virtual controller 2",
                                          "ps2run virtual controller 3"};
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1;
    desc.name = kNames[n];
    if (ps2::os::env("PS2_PAD_SCRIPT_KIND") == "switch") desc.vendor_id = 0x057E, desc.product_id = 0x2009;   // (a Switch Pro Controller)
    desc.userdata = reinterpret_cast<void *>(static_cast<std::intptr_t>(n));
    desc.Rumble = virtual_rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    v.joystick = device >= 0 ? SDL_JoystickOpen(device) : nullptr;
    if (!v.joystick) {
        std::fprintf(stderr, "[pad] cannot attach virtual controller %d: %s\n", n, SDL_GetError());
        return;
    }
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
}

// runs before SDL reads its events, which apply the values set here (and bring the plug and unplug events)
void play_pad_script() {
    static Uint32 last_ticks = SDL_GetTicks(), menu_ms = 0;
    const Uint32 ticks = SDL_GetTicks();
    if (g_menu.is_open() || g_menu_hold.load()) {
        menu_ms += ticks - last_ticks;
        g_script_extra += menu_ms / 17;  // about one frame of the script per 1/60 s while the game waits
        menu_ms %= 17;
    }
    last_ticks = ticks;
    const std::uint64_t now = ps2::frames_run() + g_script_extra;
    for (auto h = g_holds.begin(); h != g_holds.end();) {
        if (now < h->until) {
            ++h;
            continue;
        }
        if (SDL_Joystick *j = g_virtual[h->pad].joystick) {
            if (h->axis) SDL_JoystickSetVirtualAxis(j, h->control, raw_axis(h->control, 0));
            else SDL_JoystickSetVirtualButton(j, h->control, SDL_RELEASED);
        }
        h = g_holds.erase(h);
    }
    for (; g_next_step < g_script.size() && g_script[g_next_step].frame <= now; ++g_next_step) {
        const Step &s = g_script[g_next_step];
        if (s.kind == Step::kPlug || s.kind == Step::kUnplug) {
            plug_virtual(s.pad, s.kind == Step::kPlug);
            continue;
        }
        SDL_Joystick *j = g_virtual[s.pad].joystick;
        if (!j) {
            std::fprintf(stderr, "[pad] frame %llu: virtual controller %d is not plugged in\n", static_cast<unsigned long long>(now), s.pad);
            continue;
        }
        if (s.kind == Step::kAxis) SDL_JoystickSetVirtualAxis(j, s.control, raw_axis(s.control, s.value));
        else SDL_JoystickSetVirtualButton(j, s.control, SDL_PRESSED);
        g_holds.push_back(Hold{now + s.frames, s.pad, s.control, s.kind == Step::kAxis});
    }
}

// --- the key file and the key card ---

void apply_mouse_mode() {
    // a mouse that pushes a stick needs the pointer locked in the window, else it runs into the window's edge
    const bool want = g_window && g_keys.mouse_stick != 0 && !g_menu.is_open() && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    if ((SDL_GetRelativeMouseMode() == SDL_TRUE) != want) SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
    g_mouse_sum_x = g_mouse_sum_y = 0;
    g_mouse_vx = g_mouse_vy = 0.0;
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

// Reads keys.ini; writes it with the defaults when it is missing. A line that cannot be read is logged and ignored.
// The picture shape (F3, and the quick menu): 0 the console's 4:3, 1 16:9, 2 the whole window, 3 16:10. It lives in ps2::g_options (widescreen, wide_10,
// stretch), which the WebGPU present pass and the SDL renderer read; keys.ini keeps it ('shape = ...'). --widescreen starts at 16:9.
// 16:9 and 16:10 are pictures drawn wider: the game's switched instructions and its rules (system.cpp WideRules, gs.cpp wide_hud; the launcher names the rules in
// PS2_WIDE_RULES). A game without them is stretched to it, so a new player of such a game starts with the whole window, as before.
// A new player gets the one that leaves the smaller bars: 16:10 on a screen that is not as wide as 16:9 (many laptops), and always on a Steam Deck.
int default_shape() {
    if (ps2::os::env("PS2_GPU_DECK") == "1" && std::getenv("PS2_WIDE_RULES")) return 3;
    static const int shape = [] {
        if (!std::getenv("PS2_WIDE_RULES")) return 2;
        SDL_DisplayMode screen{};
        return SDL_GetDesktopDisplayMode(0, &screen) == 0 && screen.h > 0 && screen.w * 100 < screen.h * 169 ? 3 : 1;
    }();
    return shape;
}
int current_shape() { return ps2::g_options.stretch ? 2 : ps2::g_options.widescreen ? (ps2::g_options.wide_10 ? 3 : 1) : 0; }

// The SDL renderer's shape for a picture `w` pixels wide (the WebGPU present pass works it out itself, picture_aspect in gpu.cpp).
void set_logical_size(std::uint32_t w) {
    if (!g_renderer || !w) return;
    if (ps2::g_options.stretch) SDL_RenderSetLogicalSize(g_renderer, 0, 0);  // no logical size: the picture fills the window
    else SDL_RenderSetLogicalSize(g_renderer, static_cast<int>(w), static_cast<int>(w) * (ps2::g_options.widescreen ? ps2::g_options.wide_10 ? 10 : 9 : 12) / 16);
}

void apply_shape(int shape) {
    ps2::g_options.wide_10 = shape == 3;
    ps2::g_options.widescreen = shape == 1 || shape == 3;
    ps2::g_options.wide_bars = false;
    ps2::g_options.stretch = shape == 2;
    set_logical_size(g_tex_w);
}

void load_keys() {
    std::string text;
    bool have = false;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
        have = true;
    } else if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
        const std::string defaults = keymap::default_file_text();
        std::fwrite(defaults.data(), 1, defaults.size(), out);
        std::fclose(out);
        std::fprintf(stderr, "[keys] wrote %s with the default keys\n", g_keys_path.c_str());
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the default keys are used and cannot be changed\n", g_keys_path.c_str());
    }
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    g_keys = config;
    if (config.language >= 0) keymap::set_language(config.language);  // the quick menu's flags (or the launcher) wrote it
    g_icons_choice = config.icons;
    g_nintendo_layout = config.nintendo != 0 && !circle_confirms();
    apply_icons();
    if (!g_look_forced && config.look >= 0) g_look = config.look;
    g_keys.look = g_look;
    if (config.taa >= 0) g_taa = config.taa != 0;
    g_keys.taa = g_taa ? 1 : 0;
    if (config.smaa >= 0) g_smaa = config.smaa != 0;
    g_keys.smaa = g_smaa ? 1 : 0;
    if (config.volume >= 0) g_volume = config.volume;
    g_keys.volume = g_volume;
    g_keys.speed = config.speed;   // the speed at the start: applied in run_window, when the graphics are up
    if (config.shape >= 0) apply_shape(config.shape);
    else if (!ps2::g_options.widescreen) apply_shape(default_shape());
    g_keys.shape = current_shape();
    ps2::set_video_options(video_options_now());
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s; mouse stick %s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s", g_keys.mouse_stick == 0 ? "off" : g_keys.mouse_stick == 1 ? "left" : "right");
    apply_mouse_mode();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

void close_menu_if_open(const char *why);

// what happens after the box: the cursor back, the mouse mode again, the button that was chosen
void key_card_answer(int chosen) {
    SDL_ShowCursor(g_menu.is_open() ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    if (chosen == kCardSave || chosen == kCardLoad) {
        close_menu_if_open("a button of the key card");  // the card was opened from the menu, which still holds the game
        g_note_wanted = true;
        ps2::quick_request(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
    }
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += std::string(keymap::tr("\nTo change keys: \"Change keys\" in the quick menu, or edit this file (the game reads it again when you come back):\n",
                                              "\nPara mudar teclas: \"Mudar teclas\" no menu r\xC3\xA1pido, ou edita este ficheiro (o jogo l\xC3\xAA-o outra vez quando voltas):\n")) + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the box needs the pointer
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, keymap::tr("Close", "Fechar")},
            {0, kCardSave, keymap::tr("Quick save (F5)", "Save r\xC3\xA1pido (F5)")},
            {0, kCardLoad, keymap::tr("Quick load (F8)", "Carregar save r\xC3\xA1pido (F8)")},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = keymap::tr("Keys (F1)", "Teclas (F1)");
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons));
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, keymap::tr("Close", "Fechar")},
        {0, kCardSave, keymap::tr("Quick save (F5)", "Save r\xC3\xA1pido (F5)")},
        {0, kCardLoad, keymap::tr("Quick load (F8)", "Carregar save r\xC3\xA1pido (F8)")},
#ifdef _WIN32
        {0, kCardEdit, keymap::tr("Edit keys.ini", "Editar keys.ini")},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = keymap::tr("Keys (F1)", "Teclas (F1)");
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
}

// A stick pushed by keys: all the way in a direction; two keys make a diagonal that is as far from the middle as a straight push
// (not 1.4 times as far, which the game would take as a push past the stick's circle).
void push_stick(int dx, int dy, std::uint8_t &x, std::uint8_t &y) {
    const bool diagonal = dx != 0 && dy != 0;
    if (dx) x = diagonal ? static_cast<std::uint8_t>(0x80 + dx * 90) : (dx < 0 ? 0x00 : 0xFF);
    if (dy) y = diagonal ? static_cast<std::uint8_t>(0x80 + dy * 90) : (dy < 0 ? 0x00 : 0xFF);
}

// the mouse as a stick: how fast it moves, sampled every 16 ms (the window thread runs more often than the game's frames)
void mouse_stick_value(std::uint8_t &x, std::uint8_t &y) {
    const Uint32 now = SDL_GetTicks();
    const Uint32 dt = now - g_mouse_sample;
    if (dt >= 16) {
        g_mouse_vx = g_mouse_vx * 0.5 + 0.5 * g_mouse_sum_x / dt;
        g_mouse_vy = g_mouse_vy * 0.5 + 0.5 * g_mouse_sum_y / dt;
        g_mouse_sum_x = g_mouse_sum_y = 0;
        g_mouse_sample = now;
    }
    const auto level = [&](double v) {
        double d = v * 60.0 * g_keys.mouse_speed;
        // past the game's own dead zone at once, so slow mouse moves still turn the camera
        if (std::abs(d) > 2.0) d += std::copysign(g_keys.mouse_deadzone * 127.0, d);
        return static_cast<std::uint8_t>(std::clamp(128.0 + d, 0.0, 255.0));
    };
    x = level(g_keys.mouse_invert & 1 ? -g_mouse_vx : g_mouse_vx);
    y = level(g_keys.mouse_invert & 2 ? -g_mouse_vy : g_mouse_vy);
}

// the keyboard and the mouse as the first controller
void read_keyboard(std::uint16_t &pressed, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    static const std::uint16_t kDpad[] = {kUp, kDown, kLeft, kRight};
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    // mouse buttons only count while the window is the one in front (a click on another window is not for the game)
    const bool focus = !g_window || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    const Uint32 mouse = focus ? SDL_GetMouseState(nullptr, nullptr) : 0;
    const Uint32 now = SDL_GetTicks();
    const auto down = [&](int input) {
        switch (input) {
        case keymap::kMouseLeft: return (mouse & SDL_BUTTON_LMASK) != 0;
        case keymap::kMouseMiddle: return (mouse & SDL_BUTTON_MMASK) != 0;
        case keymap::kMouseRight: return (mouse & SDL_BUTTON_RMASK) != 0;
        case keymap::kMouseX1: return (mouse & SDL_BUTTON_X1MASK) != 0;
        case keymap::kMouseX2: return (mouse & SDL_BUTTON_X2MASK) != 0;
        case keymap::kWheelUp: return static_cast<Sint32>(g_wheel_up_until - now) > 0;
        case keymap::kWheelDown: return static_cast<Sint32>(g_wheel_down_until - now) > 0;
        default: return input > 0 && input < SDL_NUM_SCANCODES && keys[input] != 0;
        }
    };
    const auto any = [&](int action) {
        for (int input : g_keys.inputs[action])
            if (down(input)) return true;
        return false;
    };
    for (int i = 0; i < 4; ++i)
        if (any(keymap::DpadUp + i)) pressed |= kDpad[i];
    static const struct {
        int action;
        std::uint16_t mask;
    } kButtons[] = {
        {confirm_action(true), kCross}, {confirm_action(false), kCircle}, {keymap::Square, kSquare}, {keymap::Triangle, kTriangle},
        {keymap::L1, kL1},       {keymap::R1, kR1},         {keymap::L2, kL2},         {keymap::R2, kR2},
        {keymap::L3, kL3},       {keymap::R3, kR3},         {keymap::Start, kStart},   {keymap::Select, kSelect},
    };
    for (const auto &b : kButtons)
        if (any(b.action)) pressed |= b.mask;
    if (any(keymap::Rage)) pressed |= kL3 | kR3;
    // two opposite keys together cancel each other
    const int ldx = (any(keymap::LeftRight) ? 1 : 0) - (any(keymap::LeftLeft) ? 1 : 0);
    const int ldy = (any(keymap::LeftDown) ? 1 : 0) - (any(keymap::LeftUp) ? 1 : 0);
    const int rdx = (any(keymap::RightRight) ? 1 : 0) - (any(keymap::RightLeft) ? 1 : 0);
    const int rdy = (any(keymap::RightDown) ? 1 : 0) - (any(keymap::RightUp) ? 1 : 0);
    push_stick(ldx, ldy, lx, ly);
    push_stick(rdx, rdy, rx, ry);
    if (ldx || ldy) {
        g_last_dx = ldx;
        g_last_dy = ldy;
    }
    // The roll: God of War's evade is a push of the right stick. While the roll key is held the walk keys push it too (the left
    // stick keeps its push, so Kratos faces the way he rolls); held with no walk key, it rolls the way he was last walking.
    if (any(keymap::Roll)) {
        const bool walking = ldx || ldy;
        push_stick(walking ? ldx : g_last_dx, walking ? ldy : g_last_dy, rx, ry);
    }
    if (g_keys.mouse_stick) {
        std::uint8_t mx = 0x80, my = 0x80;
        mouse_stick_value(mx, my);
        std::uint8_t &sx = g_keys.mouse_stick == 1 ? lx : rx, &sy = g_keys.mouse_stick == 1 ? ly : ry;
        if (sx == 0x80) sx = mx;
        if (sy == 0x80) sy = my;
    }
}

void menu_paint(bool show_again = true);
// The menu's hints show the controller's buttons when it is used with one: opened by L3 + R3, or a button pressed last; a key or the
// mouse brings the keys back (the user, 20/12: opened with L3 + R3 it showed F1, Enter and Esc).
bool g_menu_pad = false;
// Triangle (Y) pressed while a film plays: the first press puts up the prompt, a second one within kSkipMs ends the film
// After a film skip the game runs as fast as it can (the fast mode of 4x, without the pacing: sound muted, no speed badge) until the
// vblank the film would have ended at: the scene the game's script keeps waiting for meanwhile goes by in a moment (the airship film
// skipped half way: 5.6 s of waiting). PS2_FILM_FAST=0 leaves it at the normal speed.
std::atomic<std::uint64_t> g_skip_fast_until{0};   // (pace() reads it on the emulation thread)
std::uint32_t g_skip_fast_serial = 0;               // the film that was skipped: another one starting ends the hurry
std::uint64_t g_skip_fast_from = 0;                 // the frame it began at: a state from before it was loaded, and the frames to count to are of a game that is gone
constexpr std::uint64_t kSkipFastMax = 60000;   // 20 min of the game's time: the longest film (the ending, 14 min) whole; Zanarkand's film skipped at 318 of 3958 left 7280 frames (2.4 min) and a cap of 1500 left the screen still for 2 minutes
void skip_fast_start() {
    static const bool off = ps2::os::env("PS2_FILM_FAST") == "0";
    const std::uint64_t until = ps2::iop::kernel::film_skip_until();
    if (g_dark.load(std::memory_order_relaxed) || off || !until || g_speed.load() > 1) return;
    g_skip_fast_from = ps2::frames_run();
    g_skip_fast_until = std::min(until, g_skip_fast_from + kSkipFastMax);
    g_skip_fast_serial = ps2::iop::kernel::film_serial();
    g_speed = 4;
    ps2::gs::gpu::set_fast(true);
    std::fprintf(stderr, "[film] the rest of the film's time as fast as it goes, until frame %llu (%.2f s)\n", static_cast<unsigned long long>(until), SDL_GetTicks() / 1000.0);
}
void skip_fast_end(const char *what) {
    g_skip_fast_until = 0;
    if (g_speed.load() != 4) return;   // the player changed the speed meanwhile: theirs stays
    g_speed = 1;
    ps2::gs::gpu::set_fast(false);
    const bool music = ps2::twin::heard();
    ps2::twin::want(1);
    if (g_pipe && !music) g_pipe->flush();
    std::fprintf(stderr, "[%s] normal speed again (frame %llu, %.2f s)\n", what, static_cast<unsigned long long>(ps2::frames_run()), SDL_GetTicks() / 1000.0);
}
void skip_fast_tick() {
    const std::uint64_t f = ps2::frames_run();
    if (!g_skip_fast_until || (f < g_skip_fast_until && f >= g_skip_fast_from && ps2::iop::kernel::film_serial() == g_skip_fast_serial)) return;
    skip_fast_end("film");
}
// The same skip closes a tutorial (outside battles, after the game's start; ps2::tutorial_session, the game's film file): the second
// press, on any of its pages, makes the program press Cross (the button that confirms) for the player, once for each page, until the tutorial is over, with the
// game as fast as it goes meanwhile, as after a film skip (FFX's Sphere Grid tutorial: 40 pages, about 50 s at the normal speed).
// While a tutorial page is in use Triangle does not reach the game (2026-12-20)
std::uint64_t g_tutorial_skip_from = 0;   // the frame the program's presses started at; 0 when not skipping
bool g_tutorial_fast = false;             // the tutorial skip may make the game go fast: while a page is in use or the game's menu is open
bool g_tutorial_fast_on = false;          // ... and it does now (skip_fast_end when it stops)
constexpr std::uint64_t kTutorialSkipMost = 9000;   // 3 min of the game's time at most
void skip_press() {
    const Uint32 now = SDL_GetTicks();
    if (g_skip_asked && now - g_skip_asked < kThirdPressMs) return;
    if (ps2::scene::skipping()) {   // once more while a scene goes by: the player wants to see the rest
        ps2::scene::stop();
        return;
    }
    if (g_skip_until && g_skip_again && now < g_skip_until) {
        if (ps2::iop::kernel::film_streaming()) {
            ps2::iop::kernel::skip_film();
            skip_fast_start();
        } else if (ps2::tutorial_session()) {
            g_tutorial_skip_from = std::max<std::uint64_t>(1, ps2::frames_run());
            std::fprintf(stderr, "[tutorial] skip at frame %llu\n", static_cast<unsigned long long>(ps2::frames_run()));
            static const bool slow = ps2::os::env("PS2_FILM_FAST") == "0";
            g_tutorial_fast = !slow && g_speed.load() == 1 && !g_skip_fast_until;   // fast while the tutorial is busy (poll_port)
        } else {
            ps2::scene::skip();
            g_skip_asked = std::max<Uint32>(1, now);
        }
        g_skip_until = 0;
        g_skip_again = false;
    } else {   // the first press (with or without the film's start hint up): "again to skip"
        g_skip_until = std::max<Uint32>(1, now + kSkipMs);
        g_skip_again = true;
    }
    menu_paint();
}
// The skip's button. Where the option Skip scenes is on and the game's program is one its rules do not know, the button could do nothing for a scene: that is said once, on the picture
void skip_button() {
    if (skip_offered()) return skip_press();
    static bool told = false;
    if (told || !ps2::scene::wanted() || ps2::scene::offered()) return;
    told = true;
    g_note_text = keymap::tr("Skip scenes does not work with this version of the game", "Saltar cenas n\xC3\xA3o funciona com esta vers\xC3\xA3o do jogo");
    g_note_until = SDL_GetTicks() + 6000;
    std::fprintf(stderr, "[scene] the button at frame %llu: said on the picture that no scene can be skipped\n", static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint(false);
}
void set_speed(int speed);
void menu_command(quickmenu::Command c, int step);
void button_script_tick();
// PS2_SHAPE_AT=<frame>,... (tests): F3 at those frames
void shape_script_tick() {
    static const std::string text = ps2::os::env("PS2_SHAPE_AT");
    static std::size_t at = 0;
    if (at >= text.size() || ps2::frames_run() < std::strtoull(text.c_str() + at, nullptr, 10)) return;
    const std::size_t end = text.find(',', at);
    at = end == std::string::npos ? text.size() : end + 1;
    menu_command(quickmenu::Command::shape, 1);
}
// PS2_SPEED_AT=<frame>:<speed>,... (tests): the game speed changes at those frames, as F6 would
void speed_script_tick() {
    static std::vector<std::pair<std::uint64_t, int>> steps = [] {
        std::vector<std::pair<std::uint64_t, int>> v;
        const std::string text = ps2::os::env("PS2_SPEED_AT");
        std::size_t at = 0;
        while (at < text.size()) {
            std::size_t end = text.find(',', at);
            if (end == std::string::npos) end = text.size();
            const std::string item = text.substr(at, end - at);
            if (const std::size_t colon = item.find(':'); colon != std::string::npos)
                v.push_back({std::strtoull(item.c_str(), nullptr, 10), std::atoi(item.c_str() + colon + 1)});
            at = end + 1;
        }
        return v;
    }();
    static std::size_t next = 0;
    if (next < steps.size() && ps2::frames_run() >= steps[next].first) set_speed(steps[next++].second);
}
// The black itself (the window's thread, each time round): down in kFadeMs over the last picture, and up again over the first fresh ones. Behind it a small sign after kSignMs, so that a long scene does
// not look like a game that hangs.
constexpr Uint32 kFadeMs = 200, kSignMs = 1000;
std::atomic<float> g_black{0.0f};   // how much of it
void curtain_tick();
void poll();
// Each frame of the emulation (its thread): is the scene being skipped, or are the game's pictures still those of the skip? Then the frame is not paced. True: its picture is not handed over either.
bool scene_dark(bool own_window) {   // own_window: this thread is the window's too
    if (ps2::scene::hidden()) {
        if (!g_hurry.load(std::memory_order_relaxed)) g_fresh_from = 0, g_hurry = true, g_dark = true, ps2::scene::black(true, false);
        return !ps2::scene::picture(g_black >= 1.0f && ps2::quick_picture_wanted());   // (one for a quick save: it stays behind the black)
    }
    if (!g_hurry.load(std::memory_order_relaxed)) return false;
    // The place where the player is now is not seen before the black is whole: a skip can be shorter than its fall. The game waits for it.
    for (const Uint32 since = SDL_GetTicks(); g_black < 1.0f && SDL_GetTicks() - since < 2 * kFadeMs;) {
        if (own_window) poll(), curtain_tick();
        SDL_Delay(own_window ? 5 : 1);
    }
    if (g_pipe) g_pipe->flush();
    g_last = 0;   // (the pace counts from now on)
#ifdef PS2_GPU
    if (g_gpu_present) ps2::gs::gpu::cut(ps2::frames_run());
#endif
    g_fresh_from = ps2::frames_run();
    g_hurry = false;
    return false;
}
// The first of those pictures is on the screen (the window's thread)? Between the emulation and the screen some more can be on their way, and the pictures in between (60 FPS) are shown later than they are made.
constexpr Uint32 kFreshMs = 500;   // (a window that is minimized shows none)
bool fresh_shown(Uint32 now) {
    static std::uint64_t from = 0, copied = 0;
    static Uint32 since = 0;
    const std::uint64_t f = g_fresh_from.load();
    if (g_hurry.load() || !f) return false;
    if (f != from) from = f, since = now, copied = g_copied;
    if (now - since >= kFreshMs) return true;
#ifdef PS2_GPU
    if (g_gpu_present) return ps2::gs::gpu::cut_shown();
#endif
    return g_copied - copied >= 4;   // (read back from the chip a picture or two later)
}
Uint32 g_black_since = 0;   // SDL ticks it began to fall at, 0: it is up
void menu_show_again();
void curtain_tick() {
    static Uint32 last = 0, shown = 0;
    static std::uint64_t from = 0;
    const Uint32 now = SDL_GetTicks();
    if (g_dark.load(std::memory_order_relaxed) && g_black >= 1.0f && fresh_shown(now)) {
        g_dark = false;
        ps2::scene::black(false, false);
        if (g_hurry.load()) g_dark = true, ps2::scene::black(true, true);   // (another skip began this moment)
    }
    const bool dark = g_dark.load(std::memory_order_relaxed);
    if (dark && !g_black_since) g_black_since = std::max<Uint32>(1, now), from = ps2::frames_run();
    if (!dark && g_black <= 0.0f) {
        last = now;
        return;
    }
    const float was = g_black, step = static_cast<float>(now - last) / static_cast<float>(kFadeMs);
    last = now;
    g_black = std::clamp(was + (dark ? step : -step), 0.0f, 1.0f);
    if (dark && g_black >= 1.0f) ps2::scene::black(true, true);
    const bool sign = dark && now - g_black_since >= kSignMs;
#ifdef PS2_GPU
    if (g_gpu_present) ps2::gs::gpu::set_curtain(g_black);
#endif
    if (dark && (g_black != was || (sign && now - shown >= 60))) {   // (the game hands over no pictures now: the last one again)
        shown = now;
        if (sign) menu_paint(false);
        menu_show_again();
    }
    if (!dark && g_black_since) {
        std::fprintf(stderr, "[scene] black for %.2f s (frame %llu to %llu)\n", (now - g_black_since) / 1000.0, static_cast<unsigned long long>(from), static_cast<unsigned long long>(ps2::frames_run()));
        g_black_since = 0;
        menu_paint(false);   // (the sign goes)
    }
}
// PS2_SKIP_PRESS_AT=<frame>,... (tests): the skip's button pressed at those frames, as the player would (only where it does something)
void scene_tick() {
    static const std::string presses = ps2::os::env("PS2_SKIP_PRESS_AT");
    static std::size_t at = 0;
    if (at < presses.size() && ps2::frames_run() >= std::strtoull(presses.c_str() + at, nullptr, 10)) {
        const std::size_t end = presses.find(',', at);
        at = end == std::string::npos ? presses.size() : end + 1;
        std::fprintf(stderr, "[skip] the button at frame %llu: %s\n", static_cast<unsigned long long>(ps2::frames_run()), skip_offered() ? "pressed" : "nothing to skip here");
        skip_button();
    }
    ps2::scene::with_films(films_skip());
}
// each vblank: the prompt goes away after its time, or when the film ends
void skip_tick() {
    scene_tick();
    speed_script_tick();
    shape_script_tick();
    button_script_tick();
    skip_fast_start();   // a skip from elsewhere (PS2_FILM_SKIP_AT) too
    skip_fast_tick();
    static std::uint32_t tutorials = 0;   // from 0, as the count: a tutorial already up in a loaded save state gets its hint too
    if (const std::uint32_t now = ps2::tutorial_serial(); now != tutorials) {
        tutorials = now;   // a tutorial window comes up: the same hint as for a film
        if (ps2::tutorial_shown() && !g_tutorial_skip_from && !ps2::scene::skipping()) {
            std::fprintf(stderr, "[tutorial] the skip hint is up (frame %llu)\n", static_cast<unsigned long long>(ps2::frames_run()));
            // PS2_TUTORIAL_TEST (tests): "save" makes a quick save here (as F5), "skip" presses the skip twice, as the player would
            static const std::string test = ps2::os::env("PS2_TUTORIAL_TEST");
            if (test == "save") ps2::quick_request(ps2::QuickKey::save);
            if (test == "skip") {
                g_skip_until = std::max<Uint32>(1, SDL_GetTicks() + kSkipMs);
                g_skip_again = true;
                skip_press();
                return;
            }
            g_skip_until = std::max<Uint32>(1, SDL_GetTicks() + kSkipHintMs);
            g_skip_again = false;
            menu_paint();
            return;
        }
    }
    static std::uint32_t serial = ps2::iop::kernel::film_serial();
    if (const std::uint32_t now = ps2::iop::kernel::film_serial(); now != serial && ps2::iop::kernel::film_on_screen()) {
        serial = now;   // a film's pictures start: nothing is said (the option's own text, and the README, say which button)
        std::fprintf(stderr, "[film] a film starts, it %s be skipped (frame %llu)\n", films_skip() ? "can" : "cannot", static_cast<unsigned long long>(ps2::frames_run()));
    }
    if (!g_skip_until) return;
    if (SDL_GetTicks() < g_skip_until && skip_offered()) return;
    g_skip_until = 0;
    g_skip_again = false;
    menu_paint();
}

void poll_port(int port) {
    static bool plugged[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    std::uint16_t pressed = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    if (pad) {
        for (const PadBinding &b : kPadButtons)
            if (SDL_GameControllerGetButton(pad, face_button(pad, b.button))) pressed |= b.mask;   // Select too, at once (Select + Start no longer opens the menu)
        const auto trigger = [&](SDL_GameControllerAxis a, std::uint16_t bit, std::uint8_t &pressure) {
            const int v = SDL_GameControllerGetAxis(pad, a);
            if (v <= 2000 || (pressed & bit)) return;
            pressed |= bit;
            pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
        };
        trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT, kL2, l2);
        trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, kR2, r2);
        stick(pad, SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, lx, ly);
        stick(pad, SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, rx, ry);
    }
    if (g_menu.is_open() || g_wait) g_block_input[port] = true;
    if (g_block_input[port]) {
        if (!pressed) g_block_input[port] = false;  // all let go: from the next pass on the game gets this port again
        pressed = 0;
        lx = ly = rx = ry = 0x80;
        l2 = r2 = 0xFF;
    } else {
        rumble(port);  // while the game waits its rumble is not sent again, so it stops after 200 ms
    }
    {   // the film skip (g_skip_until)
        static bool held[2] = {};
        const bool now_held = (pressed & kTriangle) != 0;
        if (now_held && !held[port]) skip_button();
        held[port] = now_held;
    }
    if (ps2::tutorial_shown() || g_tutorial_skip_from) pressed &= static_cast<std::uint16_t>(~kTriangle);   // the skip's button, not the game's, on a tutorial page
    if (port == 0 && g_tutorial_skip_from) {   // the tutorial skip: Cross held 3 frames, let go 4, while a page waits, until the tutorial is over
        static bool pressing = false;
        static std::uint64_t since_change = 0;
        const std::uint64_t f = ps2::frames_run(), since = f - std::min(f, g_tutorial_skip_from);
        if (f < since_change) since_change = 0;   // (a state from before was loaded)
        if (!ps2::tutorial_session() || since > kTutorialSkipMost) {
            std::fprintf(stderr, "[tutorial] skip done at frame %llu%s\n", static_cast<unsigned long long>(f), since > kTutorialSkipMost ? " (time up)" : "");
            g_tutorial_skip_from = 0;
            pressing = false;
            g_tutorial_fast = false;
            if (g_tutorial_fast_on) {
                g_tutorial_fast_on = false;
                if (g_skip_fast_until) skip_fast_end("tutorial");
            }
        } else {   // by frames, not by passes here: at the fast speed one pass can cover several of the game's frames
            // fast while a page is in use or the menu is open (the tutorial's own pauses), the normal speed in a pause with the menu closed
            const bool want = g_tutorial_fast && ps2::tutorial_busy();
            if (want && !g_tutorial_fast_on && !g_skip_fast_until && g_speed.load() == 1) {
                g_skip_fast_from = f, g_skip_fast_until = f + kTutorialSkipMost;
                g_skip_fast_serial = ps2::iop::kernel::film_serial();
                g_speed = 4;
                if (ps2::twin::heard()) ps2::twin::want(4);   // (the music goes on as it was, if it already goes on its own)
                ps2::gs::gpu::set_fast(true);
                g_tutorial_fast_on = true;
            } else if (!want && g_tutorial_fast_on) {
                g_tutorial_fast_on = false;
                if (g_skip_fast_until) skip_fast_end("tutorial");
            }
            if (pressing && f >= since_change + 3) { pressing = false; since_change = f; }
            else if (!pressing && ps2::tutorial_up() && f >= since_change + 4) { pressing = true; since_change = f; }
            if (pressing) pressed |= circle_confirms() ? kCircle : kCross;
        }
    }
    static std::uint64_t last[2] = {~0ull, ~0ull};
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    if (!port) ps2::note_pads_read();
    if (state == last[port]) return;
    last[port] = state;
    if (g_pad_log) {
        static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                               "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
        std::string names;
        for (int i = 0; i < 16; ++i)
            if (pressed & (1u << i)) names += std::string(" ") + kNames[i];
        std::fprintf(stderr, "[pad] frame %llu port %d buttons %04X%s, left stick %u %u, right stick %u %u, l2 %u r2 %u\n",
                     static_cast<unsigned long long>(ps2::frames_run()), port + 1, pressed, names.empty() ? " none" : names.c_str(), lx, ly, rx, ry,
                     pressed & kL2 ? l2 : 0, pressed & kR2 ? r2 : 0);
    }
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    ps2::set_pad_buttons(pressed, port);
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

// keys.ini with some lines changed (`change` maps the file's text to the new text, e.g. with keymap::with_look), the other lines as they are
void rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {
    if (g_keys_path.empty()) return;
    std::string text;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
    } else {
        text = keymap::default_file_text();
    }
    text = change(text);
    if (std::FILE *out = ps2::os::open(g_keys_path, "wb")) {
        std::fwrite(text.data(), 1, text.size(), out);
        std::fclose(out);
        remember_keys_time();
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the %s is kept until the game closes\n", g_keys_path.c_str(), what);
    }
}

// F2: the next look (step -1: the one before, from the quick menu). The title says which one, and the choice goes into keys.ini (the
// other lines of the file stay as they are).
void cycle_look(int step = 1) {
    g_look = (g_look + step + keymap::kLookCount) % keymap::kLookCount;
    g_keys.look = g_look;
    ps2::set_video_options(video_options_now());
    g_notice_text = std::string("Picture look (F2): ") + keymap::look_name(g_look);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture look %d: %s\n", g_look, keymap::look_name(g_look));
    if (g_look_forced) return;
    rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
}

// Texture detail (blit.wgsl detail_look; the quick menu's Picture page and the launcher, keys.ini 'detail', 21/12, first the test of
// 20/12): used at once. PS2_DETAIL=1 starts it on whatever keys.ini says (tests, captures); PS2_DETAIL_TEST=1 lets F7 switch it too.
// (read at the first key press, not at start-up: env.txt is applied in main, after the globals; 21/12)
static bool detail_test() {
    static const bool on = ps2::os::env("PS2_DETAIL_TEST") == "1";
    return on;
}
bool g_detail_now = ps2::os::env("PS2_DETAIL") != "0";  // texture detail: on by default since 22/12 (the user's choice)
// Distant textures smoothed (gs.wgsl MIN_FILTER, keys.ini 'distant_textures'): a constant of the draw program, so from the next start
// (as Text and menus). PS2_MIN_FILTER, when set, wins over keys.ini.
bool g_distant_now = false, g_distant_next = false, g_distant_locked = false;
// the painted scenery made HD on this PC (gpu.cpp init_made, keys.ini 'hd_scenery'), from the next start: 1 on, 0 off, -1 auto (on unless the
// card is integrated graphics, which gpu.cpp says when it has picked it)
int g_hd_run = 0, g_hd_pick = 0;
bool g_hd_locked = false;
// the films made HD (gpu.cpp film::init, keys.ini 'film_hd'), from the next start; 60 FPS (gpu.cpp mid, keys.ini 'fps60'), at once
bool g_film_run = false, g_film_pick = false, g_film_locked = false;
bool g_world_run = false, g_world_pick = false, g_world_locked = false;   // the 3D world made HD (gpu.cpp g_tex_made, keys.ini 'hd_world'), from the next start
void pick_vsync(int how) {
    g_vsync_pick = g_keys.vsync = how;
    ps2::gs::gpu::set_vsync(how);
    rewrite_keys_file([](const std::string &t) { return keymap::with_vsync(t, g_vsync_pick); }, "V-Sync");
}
// the game's letters drawn again (gpu.cpp load_letters, keys.ini 'hd_letters'), shown or not at once: 1 on, 2 slim (their other design), 0 off, -1 auto (with any of the HD options)
int g_letters_pick = -1;
bool g_letters_locked = false;
bool g_mods_on = !ps2::os::env("PS2_MODS").empty();   // the mods the game was started with (the launcher's Mods tab), shown or not at once (keys.ini 'mods')
bool g_fps60 = false;
bool on_deck() { return ps2::os::env("PS2_GPU_DECK") == "1"; }   // the game draws on a Steam Deck's graphics (gpu.cpp says so when it has picked the card)
bool hd_state(int pick) { return pick < 0 ? ps2::os::env("PS2_GPU_INTEGRATED") != "1" || on_deck() : pick == 1; }
int letters_state() { return g_letters_pick < 0 ? ps2::gs::gpu::letters_loaded() || hd_state(g_hd_pick) || g_world_pick || g_film_pick : g_letters_pick; }
int letters_shown() {
    if (!ps2::gs::gpu::letters_loaded()) return 0;
    const std::string locked = g_letters_locked ? ps2::os::env("PS2_HD_LETTERS") : "";
    return g_letters_locked ? (locked == "hide" ? 0 : locked == "slim" ? 2 : 1) : g_letters_pick < 0 ? 1 : g_letters_pick;
}
void toggle_detail() {
    g_detail_now = !g_detail_now;
    ps2::gs::gpu::set_detail(g_detail_now);
    g_notice_text = std::string("Detail (F7, test): ") + (g_detail_now ? "on" : "off");
    g_notice_until = SDL_GetTicks() + 2500;
    std::fprintf(stderr, "[video] detail look %s (F7)\n", g_detail_now ? "on" : "off");
}

void cycle_shape(int step = 1) {
    const auto &order = keymap::kShapeOrder;   // 4:3, 16:9, 16:10, the whole window
    const int at = static_cast<int>(std::find(std::begin(order), std::end(order), current_shape()) - std::begin(order));
    const int shape = order[(at + (step < 0 ? keymap::kShapeCount - 1 : 1)) % keymap::kShapeCount];
    apply_shape(shape);
    g_keys.shape = shape;
    g_notice_text = std::string("Picture shape (F3): ") + keymap::shape_name(shape);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture shape %s\n", keymap::shape_word(shape));
    rewrite_keys_file([](const std::string &t) { return keymap::with_shape(t, g_keys.shape); }, "picture shape");
    if (g_menu.is_open()) {   // the game waits under the menu: its last picture is of the old shape, so it goes on for a moment (0.2 s) and makes some in the new one
        g_menu_redraw = true;
        g_menu_quiet = true;
        g_menu_steps = 12;
    }
}

// --- the quick menu ---

void set_fullscreen(bool on) {
    SDL_SetWindowFullscreen(g_window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    g_keys.fullscreen = on ? 1 : 0;
    rewrite_keys_file([on](const std::string &t) { return keymap::with_fullscreen(t, on); }, "full screen");
}

void toggle_fullscreen() { set_fullscreen(!(SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN)); }

void window_pixels(int &w, int &h) {
    w = h = 0;
    if (g_renderer) SDL_GetRendererOutputSize(g_renderer, &w, &h);
    else SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

// Makes the panel (the menu, or the note after it) for the window's size and hands it to the one who draws (or takes it away).
void menu_paint(bool show_again) {
    if (show_again) g_menu_redraw = true;
    const bool badge = g_speed.load(std::memory_order_relaxed) > 1 && !g_skip_fast_until;   // the game speed in the bottom left corner while above 1x (not while a skipped film's time goes by)
    const bool skip = g_skip_until != 0;                                // the film skip prompt in the bottom right corner
    const bool sign = g_black_since && g_dark.load(std::memory_order_relaxed) && SDL_GetTicks() - g_black_since >= kSignMs;   // a scene that takes a while to skip (curtain_tick)
    const bool compiling = !g_compile_text.empty() && !skip && !sign && g_wait != 2;   // (that screen says it itself)
               // the effects compiled beside the game (same corner, under the prompt)
    g_overlay_on = g_menu.is_open() || g_wait == 2 || !g_note_text.empty() || (g_fps_on && g_ft_count > 1) || (g_vram_on && !g_vram_text.empty()) || badge || skip || sign || compiling;
    if (!g_overlay_on) {
#ifdef PS2_GPU
        if (g_gpu_present) ps2::gs::gpu::set_overlay(nullptr, 0, 0, 0, 0);
#endif
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    bool fps_box = false;           // the FPS box is drawn: the video memory line goes under it
    quickmenu::Picture vram_pic;
    if (g_wait == 2 && !g_menu.is_open()) {
        const WaitSeen &s = g_wait_seen;
        quickmenu::WaitText t;
        t.title = keymap::tr("Preparing the game for this device", "A preparar o jogo para este aparelho");
        t.note = keymap::tr("Usually only once. After it the game runs smoother.", "Normalmente s\xC3\xB3 uma vez. Depois disto o jogo corre mais suave.");
        if (s.effects_all > 0) t.lines.push_back(std::string(keymap::tr("Spells and effects", "Magias e efeitos")) + "  " + std::to_string(s.effects) + "/" + std::to_string(s.effects_all));
        else if (s.effects == 0) t.lines.push_back(std::string(keymap::tr("Spells and effects", "Magias e efeitos")) + "  " + keymap::tr("reading the disc...", "a ler o disco..."));
        if (s.card_first > 0) t.lines.push_back(std::string(keymap::tr("Graphics programs", "Programas da placa gr\xC3\xA1" "fica")) + "  " + std::to_string(s.card_all - s.card) + "/" + std::to_string(s.card_all));
        const double e = s.effects_all > 0 ? static_cast<double>(s.effects) / s.effects_all : 0.0, g = s.card_all > 0 ? static_cast<double>(s.card_all - s.card) / s.card_all : 1.0;
        t.done = static_cast<float>(!s.effects_seen ? g : s.card_first > 0 ? 0.7 * e + 0.3 * g : e);
        if (s.minutes >= 0) t.left = s.minutes <= 1 ? std::string(keymap::tr("about a minute left", "falta cerca de um minuto")) : trf("about %s minutes left", "faltam cerca de %s minutos", std::to_string(s.minutes));
        t.play = keymap::tr("to play now (the rest is made while you play)", "para jogar j\xC3\xA1 (o resto \xC3\xA9 feito enquanto jogas)");
        bool pad = false;
        for (SDL_GameController *one : g_pads) pad = pad || one;
        g_menu.draw_wait(w, h, pad ? pad_icons() : -1, circle_confirms(), t, g_menu_picture);
    } else if (g_menu.is_open()) {
        g_scale_now = g_scale_next = static_cast<int>(ps2::video_scale());
        quickmenu::Values v;
        v.look = keymap::look_name(g_look);
        v.aa = aa_name();
        v.preset = preset_name(current_preset());
        v.shape = keymap::shape_name(current_shape());
        v.scale_now = g_scale_now;
        v.scale_next = g_scale_next;
        v.scale_auto = g_scale_auto;
        v.scale_ahead = ps2::gs::gpu::scale_ahead() != 0;
        v.scale_locked = false;
        v.sharp_now = g_sharp_now;
        v.sharp_next = g_sharp_next;
        v.sharp_locked = g_sharp_locked;
        v.detail = g_detail_now;
        v.distant_now = g_distant_now;
        v.hd_now = hd_state(g_hd_run);
        v.hd_next = hd_state(g_hd_pick);
        v.hd_locked = g_hd_locked;
        v.world_now = g_world_run, v.world_next = g_world_pick, v.world_locked = g_world_locked;
        v.film_now = g_film_run, v.film_next = g_film_pick, v.film_locked = g_film_locked;
        v.letters_now = letters_shown(), v.letters_next = letters_state(), v.letters_locked = g_letters_locked;
        v.mods = g_mods_on;
        v.fps60 = g_fps60;
        v.distant_next = g_distant_next;
        v.distant_locked = g_distant_locked;
        v.fullscreen = SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN;
        v.show_fps = g_fps_on;
        v.show_vram = g_vram_on;
        v.vsync = g_vsync_pick;
        v.vsync_now = ps2::gs::gpu::whole_pictures();
        v.volume = g_volume;
        v.speed = g_speed;
        v.load_choice = load_choice_text();
        {  // the chosen quick save's picture, read again only when the choice or the newest save changes
            static std::string thumb_of;
            static std::vector<std::uint32_t> thumb;
            static int thumb_w = 0, thumb_h = 0;
            static Uint32 opened_at = 0;
            if (opened_at != g_menu_opened_ticks) opened_at = g_menu_opened_ticks, thumb_of.clear();   // read again each time the menu opens
            const std::vector<std::string> names = ps2::quick_state_names();
            const std::string key = names.empty() ? std::string() : names[static_cast<std::size_t>(std::clamp(g_load_pick, 0, static_cast<int>(names.size()) - 1))] + "|" + names.front();
            if (key != thumb_of) {
                thumb_of = key;
                if (key.empty() || !ps2::quick_state_thumb(g_load_pick, thumb, thumb_w, thumb_h)) thumb.clear(), thumb_w = thumb_h = 0;
            }
            v.load_thumb = thumb;
            v.load_thumb_w = thumb_w;
            v.load_thumb_h = thumb_h;
        }
        v.icons_choice = g_icons_choice;
        v.nintendo = g_nintendo_layout;
        v.icons_now = icons_in_use(), v.icons_pad = pad_icons();
        v.pad = g_menu_pad;
        if (g_menu.on_options_page()) {
            for (const GameOption &o : g_options_list)
                v.option_rows.push_back({keymap::tr(o.en.c_str(), o.pt.c_str()), keymap::tr(o.note_en.c_str(), o.note_pt.c_str()), option_on(o), o.casual, o.r3 ? "R3" : "", o.bonus && !ps2::voices::on()});
            v.option_note = g_option_note;
        }
        if (g_menu.on_keys_page()) {
            for (int a = 0; a < keymap::kChangeableCount; ++a) v.key_rows.push_back({keymap::action_label(a), keymap::keys_text(g_keys, a)});
            v.key_note = g_key_note;
        }
        g_menu.draw(w, h, v, g_menu_picture);
    } else if (!g_note_text.empty()) {
        quickmenu::Menu::draw_note(w, h, g_note_text, g_menu_picture);
    } else if (!(g_fps_on && g_ft_count > 1)) {
        g_menu_picture = {};
    } else {
        fps_box = true;
        float ms[kFtFrames];
        for (int i = 0; i < g_ft_count; ++i) ms[i] = g_ft_ms[(g_ft_head - g_ft_count + i + kFtFrames) % kFtFrames];
        int bw = 0, bh = 0;
        const unsigned char *rgba = ::fps_meter_paint(h, 1, 1, g_ft_fps, g_ft_avg, g_ft_worst, ms, g_ft_count, &bw, &bh);
        quickmenu::Picture &p = g_menu_picture;
        if (!rgba || bw <= 0 || bh <= 0) {
            p.width = p.height = 0;
            p.rgba.clear();
        } else {
            // where fps_meter.cpp puts it: 10 window pixels from the corner at 1080 lines (less the room of its shadow)
            const float s = std::clamp(static_cast<float>(h) / 1080.0f, 0.75f, 4.0f), m = std::round(8.0f * s);
            p.x = p.y = static_cast<int>(std::lround(10.0f * s - m));
            p.width = bw;
            p.height = bh;
            p.rgba.resize(static_cast<std::size_t>(bw) * bh);
            for (std::size_t i = 0; i < p.rgba.size(); ++i) {  // premultiplied -> straight, red in the low byte
                const unsigned char *q = rgba + 4 * i;
                const unsigned a = q[3];
                const auto un = [a](unsigned v) { return a ? std::min(255u, (v * 255u + a / 2) / a) : 0u; };
                p.rgba[i] = un(q[0]) | (un(q[1]) << 8) | (un(q[2]) << 16) | (a << 24);
            }
            if (g_vram_on && !g_vram_text.empty()) {   // the video memory line, under the box's own edge (drawn again only when it changes)
                static quickmenu::Picture line;
                static std::string line_text;
                static int line_at[4] = {};
                const int lx = p.x + static_cast<int>(m), ly = p.y + p.height - static_cast<int>(m) + static_cast<int>(std::round(4.0f * s));
                if (line_text != g_vram_text || line_at[0] != lx || line_at[1] != ly || line_at[2] != w || line_at[3] != h) {
                    quickmenu::Menu::draw_line(w, h, lx, ly, g_vram_text, line);
                    line_text = g_vram_text, line_at[0] = lx, line_at[1] = ly, line_at[2] = w, line_at[3] = h;
                }
                vram_pic = line;
            }
        }
    }
    const auto lay_in = [](quickmenu::Picture &&b) {  // laid in with the note or the FPS box: one picture over both
        quickmenu::Picture &a = g_menu_picture;
        if (a.width <= 0 || a.height <= 0 || a.rgba.empty()) {
            a = std::move(b);
        } else {
            const int x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y), x1 = std::max(a.x + a.width, b.x + b.width), y1 = std::max(a.y + a.height, b.y + b.height);
            quickmenu::Picture m;
            m.x = x0, m.y = y0, m.width = x1 - x0, m.height = y1 - y0;
            m.rgba.assign(static_cast<std::size_t>(m.width) * m.height, 0u);
            for (const quickmenu::Picture *q : {&a, &b})
                for (int y = 0; y < q->height; ++y)
                    for (int x = 0; x < q->width; ++x)
                        if (const std::uint32_t v = q->rgba[static_cast<std::size_t>(y) * q->width + x]; v >> 24)
                            m.rgba[static_cast<std::size_t>(y + q->y - y0) * m.width + (x + q->x - x0)] = v;
            a = std::move(m);
        }
    };
    if (!fps_box && g_vram_on && !g_vram_text.empty() && !g_menu.is_open() && g_note_text.empty()) {
        // Show VRAM without Show FPS (21/12): the line alone, where the box would be (10 window pixels from the corner at 1080 lines)
        static quickmenu::Picture alone;
        static std::string alone_text;
        static int alone_at[2] = {};
        const float s = std::clamp(static_cast<float>(h) / 1080.0f, 0.75f, 4.0f);
        const int lx = static_cast<int>(std::lround(10.0f * s)), ly = static_cast<int>(std::lround(10.0f * s));
        if (alone_text != g_vram_text || alone_at[0] != w || alone_at[1] != h) {
            quickmenu::Menu::draw_line(w, h, lx, ly, g_vram_text, alone);
            alone_text = g_vram_text, alone_at[0] = w, alone_at[1] = h;
        }
        if (alone.width > 0 && !alone.rgba.empty()) {
            if (!g_menu_picture.rgba.empty() && g_menu_picture.width > 0) lay_in(quickmenu::Picture(alone));
            else g_menu_picture = alone;
        }
    }
    if (fps_box && vram_pic.width > 0 && !vram_pic.rgba.empty()) lay_in(std::move(vram_pic));
    if (badge && !g_menu.is_open()) {
        quickmenu::Picture b;
        quickmenu::Menu::draw_badge(w, h, std::to_string(g_speed.load()) + "x", b);
        lay_in(std::move(b));
    }
    if (skip && !g_menu.is_open()) {
        quickmenu::Picture b;
        std::string key;   // a keyboard player sees the key of Triangle (the first one keys.ini gives it)
        if (g_last_keyboard || icons_in_use() == 4) {
            key = keymap::keys_text(g_keys, keymap::Triangle);
            if (const auto comma = key.find(','); comma != std::string::npos) key.erase(comma);
            if (key == "none") key.clear();
            if (const auto &keys = g_keys.inputs[keymap::Triangle]; !keys.empty())   // (a letter as it is on the player's own keyboard)
                if (const std::string own = keymap::key_label(keys.front()); own.size() == 1) key = own;
        }
        quickmenu::Menu::draw_skip(w, h, pad_icons(), g_skip_again, key, b);
        lay_in(std::move(b));
    }
    if (sign && !g_menu.is_open()) {
        quickmenu::Picture b;
        quickmenu::Menu::draw_dots(w, h, static_cast<float>(SDL_GetTicks() - g_black_since - kSignMs) / 1000.0f, b);
        lay_in(std::move(b));
    }
    if (compiling && !g_menu.is_open()) {
        quickmenu::Picture b;
        quickmenu::Menu::draw_status(w, h, g_compile_text, b);
        lay_in(std::move(b));
    }
    const quickmenu::Picture &p = g_menu_picture;
#ifdef PS2_GPU
    if (g_gpu_present) {
        ps2::gs::gpu::set_overlay(p.rgba.data(), static_cast<std::uint32_t>(p.width), static_cast<std::uint32_t>(p.height), static_cast<std::uint32_t>(p.x),
                                  static_cast<std::uint32_t>(p.y));
        return;
    }
#endif
    if (!g_renderer) return;
    if (!g_menu_texture || g_menu_texture_w != p.width || g_menu_texture_h != p.height) {
        if (g_menu_texture) SDL_DestroyTexture(g_menu_texture);
        // ABGR8888 is a packed format: red in the low byte of the 32-bit value, as the panel is made
        g_menu_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, p.width, p.height);
        if (g_menu_texture) SDL_SetTextureBlendMode(g_menu_texture, SDL_BLENDMODE_BLEND);
        g_menu_texture_w = p.width;
        g_menu_texture_h = p.height;
    }
    if (g_menu_texture) SDL_UpdateTexture(g_menu_texture, nullptr, p.rgba.data(), p.width * 4);
}

// the SDL renderer: the panel on top of the game's picture, in window pixels (the game's picture is drawn with a logical size)
void draw_menu_sdl() {
    const bool panel = g_overlay_on && g_menu_texture;
    if (!panel && g_black <= 0.0f) return;
    int lw = 0, lh = 0;
    SDL_RenderGetLogicalSize(g_renderer, &lw, &lh);
    SDL_RenderSetLogicalSize(g_renderer, 0, 0);
    if (g_black > 0.0f) {   // the black of a skipped scene, under the panel
        SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, static_cast<Uint8>(std::lround(g_black * 255.0f)));
        SDL_RenderFillRect(g_renderer, nullptr);
        SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 255);
    }
    if (!panel) {
        if (lw && lh) SDL_RenderSetLogicalSize(g_renderer, lw, lh);
        return;
    }
    const SDL_Rect place{g_menu_picture.x, g_menu_picture.y, g_menu_picture.width, g_menu_picture.height};
    SDL_RenderCopy(g_renderer, g_menu_texture, nullptr, &place);
    if (lw && lh) SDL_RenderSetLogicalSize(g_renderer, lw, lh);
}

// the last picture once more, with the panel as it is now: the game sends no new ones while it waits
void menu_show_again() {
    g_menu_redraw = false;
#ifdef PS2_GPU
    if (g_gpu_present) {
        ps2::gs::gpu::present_again();
        return;
    }
#endif
    if (!g_renderer || !g_texture) return;
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void open_menu(const char *why) {
    if (g_menu.is_open()) return;
    g_menu_pad = std::strstr(why, "controller") != nullptr || (std::strstr(why, "PS2_MENU_TEST") && ps2::os::env("PS2_MENU_TEST_PAD") == "1");
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_menu.open();
    g_menu.set_key_rows(keymap::kChangeableCount);
    std::erase_if(g_options_list, [](const GameOption &o) { return o.scene && !ps2::scene::offered(); });   // (the program turned out to be another one)
    g_menu.set_option_rows(static_cast<int>(g_options_list.size()));
    g_option_note.clear();
    g_menu_hold.store(true, std::memory_order_release);
    g_menu_opened_ticks = SDL_GetTicks();
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the pointer can click the entries
    SDL_ShowCursor(SDL_ENABLE);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game waits\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint();
}

void close_menu(const char *why) {
    if (!g_menu.is_open()) return;
    g_menu.close();
    g_block_input[0] = g_block_input[1] = true;
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    SDL_ShowCursor(SDL_DISABLE);
    apply_mouse_mode();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    g_menu_steps = 0, g_menu_quiet = false;
    if (g_wait) return;   // (opened over the start's screen: the game goes on waiting)
    g_menu_hold.store(false, std::memory_order_release);
}

void close_menu_if_open(const char *why) { close_menu(why); }

void set_notice(const std::string &text) {
    g_notice_text = text;
    g_notice_until = SDL_GetTicks() + 5000;
    refresh_title();
}

// A game option switched, at once and for the next start (keys.ini): what it says about it, "No random battles (cheat): on"
std::string switch_option(const GameOption &o, const char *who) {
    if (o.bonus && !ps2::voices::on()) return keymap::tr("Only with the Japanese voices on", "S\xC3\xB3 com as vozes japonesas ligadas");
    const bool on = !option_on(o);
    if (o.scene) ps2::scene::want(on);
    else if (o.voices) ps2::voices::set(on);
    else if (o.bonus) ps2::voices::set_bonus(on);
    else if (o.cheat) ps2::set_cheat(o.name, on);
    else ps2::set_host_flag(o.flag, on);
    const std::string key = o.key, value = on ? "on" : "off";
    rewrite_keys_file([&](const std::string &t) { return keymap::with_setting(t, key, value); }, "game option");
    std::fprintf(stderr, "%s game option %s: %s\n", who, o.en.c_str(), on ? "on" : "off");
    return std::string(keymap::tr(o.en.c_str(), o.pt.c_str())) + ": " + (on ? keymap::tr("on", "ligado") : keymap::tr("off", "desligado"));
}
// R3 alone while playing: the option that has it in the game's list (Final Fantasy X's random battles; the user, 27/12) is switched, with a word over the picture. A stick is pressed in without meaning to: only for
// an option that takes nothing from the player (not one that makes the achievements casual)
void button_option() {
    for (const GameOption &o : g_options_list) {
        if (!o.r3) continue;
        g_note_text = switch_option(o, "[R3]");
        g_note_until = SDL_GetTicks() + 2500;
        menu_paint();
        return;
    }
}
// PS2_R3_AT=<frame>,... (tests): R3 alone at those frames
void button_script_tick() {
    static const std::string text = ps2::os::env("PS2_R3_AT");
    static std::size_t at = 0;
    if (at >= text.size() || ps2::frames_run() < std::strtoull(text.c_str() + at, nullptr, 10)) return;
    const std::size_t end = text.find(',', at);
    at = end == std::string::npos ? text.size() : end + 1;
    button_option();
}

constexpr int kSpeeds[] = {1, 2, 4};     // the game speeds offered (quick menu, F6)
void set_speed(int speed) {
    speed = std::clamp(speed, 1, 4);   // (6x is gone: no faster than 4x where it counts, 2026-12-18)
    if (speed == 3) speed = 4;
    g_speed = speed;
    if (speed > 1) g_speed_last = speed;
    ps2::gs::gpu::set_fast(speed > 1);
    ps2::twin::want(speed);   // the sound goes on at its own pace meanwhile (runtime/src/twin.cpp)
    if (speed == 1 && g_pipe && !ps2::twin::heard()) g_pipe->flush();   // the muted sound made while faster is not played afterwards
    set_notice(speed > 1 ? keymap::tr("Game speed ", "Velocidade do jogo ") + std::to_string(speed) + "x" : keymap::tr("Game speed normal", "Velocidade do jogo normal"));
    std::fprintf(stderr, "[speed] game speed %dx%s\n", speed, speed > 1 ? " (its sound: see the [twin] lines)" : "");
    // for this run only: every start is at 1x (2026-12-18, the user: the speed is chosen in the quick menu and with F6 only, not in
    // the launchers; a keys.ini speed line from 1.0.8's tests is read and ignored)
    menu_paint(false);   // the yellow speed in the corner comes and goes with it
}

void toggle_speed() { const int now = g_speed.load(); set_speed(now >= 4 ? 1 : now >= 2 ? 4 : 2); }   // 1x -> 2x -> 4x -> 1x

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
void write_key_lines(const std::vector<int> &actions) {
    if (actions.empty()) return;
    rewrite_keys_file(
        [&](const std::string &text) {
            std::string out = text;
            for (int a : actions) out = keymap::with_inputs(out, a, g_keys.inputs[a]);
            return out;
        },
        "new keys");
    apply_icons();   // (the game's prompts show them at once)
}

// the key card's and the menu's idea of a mouse button
int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}

// The keys page waits for a key: the next key or mouse button (wheel too) is the highlighted button's new key. Esc or a controller button
// cancels. Always true for the events that belong to input (nothing reaches the game).
bool capture_event(const SDL_Event &e) {
    int input = 0;
    switch (e.type) {
    case SDL_KEYDOWN:
        if (e.key.repeat) return true;
        if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
            g_menu.stop_capture();
            g_key_note = keymap::tr("Nothing changed.", "Nada mudou.");
            menu_paint();
            return true;
        }
        input = e.key.keysym.scancode;
        break;
    case SDL_MOUSEBUTTONDOWN: input = mouse_input(e.button.button); break;
    case SDL_MOUSEWHEEL: input = e.wheel.y > 0 ? keymap::kWheelUp : e.wheel.y < 0 ? keymap::kWheelDown : 0; break;
    case SDL_CONTROLLERBUTTONDOWN:
        g_menu.stop_capture();
        g_key_note = keymap::tr("Nothing changed.", "Nada mudou.");
        menu_paint();
        return true;
    case SDL_KEYUP: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION: return true;
    default: return false;
    }
    if (input == 0) return true;
    std::vector<int> changed;
    std::string message;
    const int action = g_menu.key_row();
    if (!keymap::assign_input(g_keys, action, input, changed, message)) {
        g_key_note = message;  // (it stays waiting)
    } else {
        g_menu.stop_capture();
        g_key_note = message;
        write_key_lines(changed);
        std::fprintf(stderr, "[menu] keys: %s\n", message.c_str());
    }
    menu_paint();
    return true;
}

// Presets (2026-12-20, the same as the launcher's; with the HD options since 26/12): resolution, anti-aliasing, look, text, texture detail, distant textures and the HD options at once. Light: no HD; Balanced: HD
// scenery; Quality: everything HD and 60 FPS; Steam Deck (25/12): what the Deck can take. aa as the launcher's (0 off, 1 edges, 2 temporal, 3 edges + temporal, 4 SMAA, 5 SMAA + temporal); look 0 crisp,
// 1 soft, 2 sharp; text 0 soft .. 2 sharpest.
struct Preset { int scale, aa, look, text; bool hd, world, film, distant, fps60; const char *en, *pt; };
const Preset kPresets[4] = {{2, 1, 2, 1, false, false, false, false, false, "Light (2x)", "Leve (2x)"}, {3, 4, 2, 2, true, false, false, false, false, "Balanced (3x)", "Equilibrado (3x)"},
                            {4, 4, 2, 2, true, true, true, true, true, "Quality (4x)", "Qualidade (4x)"}, {2, 1, 2, 1, true, false, false, false, false, "Steam Deck", "Steam Deck"}};
constexpr int kPresetDeck = 3, kPresetCustom = 4;
bool deck_chosen() { return g_keys.deck < 0 ? on_deck() : g_keys.deck == 1; }
int own_scale() { return std::min(auto_scale(), ps2::os::env("PS2_GPU_INTEGRATED") == "1" ? 2 : 4); }   // what Auto gives, before what it learnt
int auto_now() { return std::max(1, std::min({own_scale(), auto_cap(), room_scale()})); }                  // ... and after it
// 60 FPS stopped three times in one run: this PC does not keep up. The launcher reads it the next time it opens, turns it off where a preset had it on, and says so. Turned on by hand it is tried again.
std::filesystem::path no_60_path() { return ps2::os::path(g_keys_path).parent_path() / "auto_60fps.txt"; }
bool no_60() { std::error_code ec; return std::filesystem::exists(no_60_path(), ec); }
void no_60_set(bool on) {
    std::error_code ec;
    if (!on) std::filesystem::remove(no_60_path(), ec);
    else if (std::FILE *f = ps2::os::open(no_60_path().string(), "wb")) {
        std::fprintf(f, "# 60 FPS: the game could not keep its speed with it on this PC, and stopped it by itself (three times in one run). The launcher reads this the next time it opens.\n"
                        "# Delete this file, or turn 60 FPS on again, to have it tried again.\nat %dx\n", static_cast<int>(ps2::video_scale()));
        std::fclose(f);
    }
}
bool no_world() { static const bool v = ps2::os::env("PS2_WORLD_CARD") == "0"; return v; }   // the card was measured, and is not fast enough for the HD 3D world (the launcher says so): a preset goes without it
int pc_preset() { return on_deck() ? kPresetDeck : std::clamp(std::min(own_scale(), auto_cap()) - 2, 0, 2); }   // the one for this PC's screen and card (the launcher's pc_preset)
int aa_index() { return g_smaa ? (g_taa ? 5 : 4) : (g_look & 1) | (g_taa ? 2 : 0); }
int current_preset() {
    const int own = pc_preset();
    for (const int p : {kPresetDeck, 0, 1, 2}) {
        const Preset &k = kPresets[p];
        const bool fast = sped_up();   // (the game at 60 Hz: no pictures in between, whatever the preset)
        if (p == kPresetDeck && (!deck_chosen() || fast)) continue;
        if (g_fps60 != (k.fps60 && !fast) && !(k.fps60 && no_60())) continue;
        if (const int now = static_cast<int>(ps2::video_scale()); p == own ? !g_scale_auto && now != auto_now() : now != k.scale) continue;   // (this PC's own one: with what Auto gives)
        if (aa_index() == k.aa && (g_look >> 1) == k.look && g_sharp_next == k.text && g_detail_now && g_distant_next == k.distant && hd_state(g_hd_pick) == k.hd && (g_world_pick == (k.world && !on_deck()) || (k.world && !g_world_pick && no_world())) &&
            g_film_pick == (k.film && !on_deck()))   // (a Deck has no HD 3D world and no HD films)
            return p;
    }
    return kPresetCustom;
}
std::string preset_name(int p) {   // (this PC's own one with the resolution that Auto gives: Quality on a card that 4x leaves without room says 3x)
    if (p >= kPresetCustom) return keymap::tr("Custom", "Personalizado");
    std::string s = keymap::tr(kPresets[p].en, kPresets[p].pt);
    const std::string was = std::to_string(kPresets[p].scale) + "x";
    if (const std::size_t at = p == pc_preset() ? s.find(was) : std::string::npos; at != std::string::npos) s.replace(at, was.size(), std::to_string(auto_now()) + "x");
    return s;
}
// The options of a preset that are used from the next start (HD, distant textures), and 60 FPS and texture detail, used at once
void take_preset(int p) {
    const Preset &k = kPresets[p];
    if (deck_chosen() != (p == kPresetDeck)) {
        g_keys.deck = p == kPresetDeck ? 1 : 0;
        rewrite_keys_file([&](const std::string &t) { return keymap::with_deck(t, p == kPresetDeck); }, "preset");
    }
    if (!g_hd_locked && hd_state(g_hd_pick) != k.hd) {
        g_hd_pick = g_keys.hd_scenery = hd_state(-1) == k.hd ? -1 : k.hd ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_hd_scenery(t, g_hd_pick); }, "HD scenery");
    }
    if (const bool world = k.world && !on_deck() && !no_world(); !g_world_locked && g_world_pick != world) {
        g_world_pick = world, g_keys.hd_world = world ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_hd_world(t, g_world_pick); }, "HD 3D world");
    }
    if (const bool film = k.film && !on_deck(); !g_film_locked && g_film_pick != film) {
        g_film_pick = film, g_keys.film_hd = film ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_film_hd(t, g_film_pick); }, "HD films");
    }
    if (!g_distant_locked && g_distant_next != k.distant) {
        g_distant_next = k.distant, g_keys.distant = k.distant ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_distant(t, g_distant_next); }, "distant textures");
    }
    if (const bool fps60 = k.fps60 && !sped_up(); g_fps60 != fps60) {   // (at once)
        g_fps60 = fps60, g_keys.fps60 = fps60 ? 1 : 0;
        ps2::gs::gpu::mid_rate(fps60 ? 60 : 0);
        rewrite_keys_file([](const std::string &t) { return keymap::with_fps60(t, g_fps60); }, "60 FPS");
    }
    if (p == kPresetDeck && on_deck() && current_shape() != 3) {   // (its screen's)
        apply_shape(3), g_keys.shape = 3;
        rewrite_keys_file([](const std::string &t) { return keymap::with_shape(t, 3); }, "picture shape");
    }
    if (p == kPresetDeck && !g_vsync_pick) pick_vsync(1);   // (its own compositor shows whole pictures anyway)
    if (!g_detail_now) {
        g_detail_now = true, g_keys.detail = 1;
        ps2::gs::gpu::set_detail(true);
        rewrite_keys_file([](const std::string &t) { return keymap::with_detail(t, true); }, "texture detail");
    }
}
void apply_preset(int p) {
    if (p < 0 || p >= kPresetCustom) return;
    const Preset &k = kPresets[p];
    no_60_set(false);   // (chosen by hand)
    take_preset(p);
    g_smaa = k.aa >= 4;
    g_taa = k.aa == 5 || (!g_smaa && (k.aa & 2) != 0);
    g_look = k.look * 2 + (!g_smaa && (k.aa & 1) ? 1 : 0);
    g_keys.look = g_look;
    g_keys.taa = g_taa ? 1 : 0;
    g_keys.smaa = g_smaa ? 1 : 0;
    ps2::set_video_options(video_options_now());
    if (!g_look_forced) rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
    rewrite_keys_file([](const std::string &t) { return keymap::with_taa(t, g_taa); }, "anti-aliasing");
    rewrite_keys_file([](const std::string &t) { return keymap::with_smaa(t, g_smaa); }, "SMAA");
    auto_cap_set(4);   // picked by hand: auto forgets what it learnt
    const bool own = p == pc_preset();   // this PC's own one: Auto, which goes a step down by itself when the card does not keep up; another: its number
    if (const int scale = own ? auto_now() : k.scale; static_cast<int>(ps2::video_scale()) != scale || g_scale_auto != own) {
        g_scale_now = g_scale_next = scale;
        ps2::set_video_scale(static_cast<std::uint32_t>(scale));
        g_scale_auto = own;
        g_keys.scale = own ? 0 : scale;
        rewrite_keys_file([](const std::string &t) { return keymap::with_scale(t, g_scale_auto ? 0 : g_scale_next); }, "resolution");
    }
    if (!g_sharp_locked && g_sharp_next != k.text) {
        g_sharp_next = k.text;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
    }
    const bool later = hd_state(g_hd_run) != hd_state(g_hd_pick) || g_world_run != g_world_pick || g_film_run != g_film_pick;
    set_notice(keymap::tr("Preset: ", "Predefini\xC3\xA7\xC3\xA3o: ") + preset_name(p) +
               (later ? keymap::tr(" (the HD options: at the next start)", " (as op\xC3\xA7\xC3\xB5" "es HD: no pr\xC3\xB3ximo arranque)")
                      : g_sharp_next != g_sharp_now ? keymap::tr(" (the text: at the next start)", " (o texto: no pr\xC3\xB3ximo arranque)") : ""));
    std::fprintf(stderr, "[menu] preset %s: %s%dx, anti-aliasing %s, look %d, text %d, HD scenery %s, HD 3D world %s, HD films %s, distant textures %s, 60 FPS %s\n", kPresets[p].en, g_scale_auto ? "auto, " : "", g_scale_next, aa_name(), g_look,
                 g_sharp_next, hd_state(g_hd_pick) ? "on" : "off", g_world_pick ? "on" : "off", g_film_pick ? "on" : "off", g_distant_next ? "smooth" : "normal", g_fps60 ? "on" : "off");
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click go forward)
void menu_command(quickmenu::Command c, int step) {
    using quickmenu::Command;
    switch (c) {
    case Command::none: menu_paint(); return;  // (Quit asked once: the entry shows the question)
    case Command::resume: close_menu("Resume"); return;
    case Command::save:
        close_menu("Quick save");
        g_note_wanted = true;  // the answer ("Saved") is shown over the picture
        ps2::quick_request(ps2::QuickKey::save);
        return;
    case Command::load:
        close_menu("Quick load");
        g_note_wanted = true;
        ps2::quick_load_pick(g_load_pick);   // the one chosen in the menu (left and right); the newest unless another was chosen
        g_load_pick = 0;
        ps2::quick_request(ps2::QuickKey::load);
        return;
    case Command::volume: {
        g_volume = std::clamp(g_volume.load() + step * 10, 0, 100);
        g_keys.volume = g_volume;
        rewrite_keys_file([](const std::string &t) { return keymap::with_volume(t, g_volume.load()); }, "volume");
        set_notice("Volume " + std::to_string(g_volume.load()) + "%");
        std::fprintf(stderr, "[audio] volume %d%%\n", g_volume.load());
        break;
    }
    case Command::speed: {
        int i = 0;
        while (i < 2 && kSpeeds[i] != g_speed.load()) ++i;
        set_speed(kSpeeds[(i + step + 3) % 3]);
        menu_paint();
        break;
    }
    case Command::look: cycle_look(step); break;
    case Command::preset: {
        const int p = current_preset();
        apply_preset(p == kPresetCustom ? (step > 0 ? 0 : kPresetDeck) : (p + step + kPresetCustom) % kPresetCustom);
        break;
    }
    case Command::aa: {
        // Off, edges (FXAA: the look's 'smooth edges'), temporal (TAA), both, SMAA, SMAA + temporal: the edges are the looks' bit 0
        const int now = g_smaa ? (g_taa ? 5 : 4) : (g_look & 1) | (g_taa ? 2 : 0);
        const int next = (now + step + 6) % 6;
        g_smaa = next >= 4;
        g_look = (g_look & ~1) | (!g_smaa && (next & 1) ? 1 : 0);
        g_taa = next == 5 || (!g_smaa && (next & 2) != 0);
        g_keys.look = g_look;
        g_keys.taa = g_taa ? 1 : 0;
        g_keys.smaa = g_smaa ? 1 : 0;
        ps2::set_video_options(video_options_now());
        set_notice(std::string("Anti-aliasing: ") + aa_name());
        std::fprintf(stderr, "[video] anti-aliasing: %s\n", aa_name());
        if (!g_look_forced) rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
        rewrite_keys_file([](const std::string &t) { return keymap::with_taa(t, g_taa); }, "anti-aliasing");
        rewrite_keys_file([](const std::string &t) { return keymap::with_smaa(t, g_smaa); }, "SMAA");
        break;
    }
    case Command::shape: cycle_shape(step); break;
    case Command::scale: {
        // Auto, then 1x to 4x (Auto came back as a choice on 21/12: a resolution picked once could not be put back to Auto, Tiago). 6x
        // and 8x are gone: the battle's entry (a picture of the screen read back and drawn again) took 40 to 70 ms a picture at 6x on an
        // RTX 4090 and stuttered (2026-12-14); 4x does not.
        static const int kScales[4] = {1, 2, 3, 4};
        int at = 3;
        for (int i = 0; i < 4; ++i)
            if (kScales[i] == static_cast<int>(ps2::video_scale())) at = i;
        const int pos = (g_scale_auto ? 0 : at + 1) + step;
        const int to = ((pos % 5) + 5) % 5;
        if (to == 0) {   // Auto: by the screen (2x at most on a chip inside the processor), no higher than it learnt (auto_lower)
            g_scale_auto = true;
            g_scale_now = g_scale_next = auto_now();
            g_keys.scale = 0;
            rewrite_keys_file([](const std::string &t) { return keymap::with_scale(t, 0); }, "resolution");
        } else {
            g_scale_auto = false;
            g_scale_now = g_scale_next = kScales[to - 1];
            g_keys.scale = g_scale_next;
            auto_cap_set(4);   // picked by hand: auto forgets what it learnt
            rewrite_keys_file([](const std::string &t) { return keymap::with_scale(t, g_scale_next); }, "resolution");
        }
        ps2::set_video_scale(static_cast<std::uint32_t>(g_scale_next));
        set_notice((g_scale_auto ? "Resolution Auto (" + std::to_string(g_scale_next) + "x)" : "Resolution " + std::to_string(g_scale_next) + "x") +
                   (g_scale_locked ? " (PS2_SCALE still sets the next start)" : ""));
        std::fprintf(stderr, "[menu] resolution switched live to %s%dx\n", g_scale_auto ? "auto, " : "", g_scale_next);
        break;
    }
    case Command::sharp_2d:
        if (g_sharp_locked) {
            set_notice("Text and menus are set by PS2_SHARP_2D; remove it to choose here");
            break;
        }
        g_sharp_next = (g_sharp_next + step + 3) % 3;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        set_notice(std::string("Text and menus: ") + keymap::sharp_2d_word(g_sharp_next) + (g_sharp_next == g_sharp_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] 2D art %s for the next start (this run: %s)\n", keymap::sharp_2d_word(g_sharp_next), keymap::sharp_2d_word(g_sharp_now));
        break;
    case Command::detail:
        g_detail_now = !g_detail_now;
        ps2::gs::gpu::set_detail(g_detail_now);
        g_keys.detail = g_detail_now ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_detail(t, g_detail_now); }, "texture detail");
        set_notice(std::string("Texture detail: ") + (g_detail_now ? "on" : "off"));
        std::fprintf(stderr, "[menu] texture detail %s\n", g_detail_now ? "on" : "off");
        break;
    case Command::hd_scenery:
        if (g_hd_locked) {
            set_notice("PS2_HD_SCENERY is set");
            break;
        }
        g_hd_pick = hd_state(g_hd_pick) ? 0 : 1;
        g_keys.hd_scenery = g_hd_pick;
        rewrite_keys_file([](const std::string &t) { return keymap::with_hd_scenery(t, g_hd_pick); }, "HD scenery");
        set_notice(std::string("HD scenery: ") + (g_hd_pick ? "on" : "off") + (hd_state(g_hd_run) == hd_state(g_hd_pick) ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] HD scenery %s for the next start (this run: %s)\n", g_hd_pick ? "on" : "off", hd_state(g_hd_run) ? "on" : "off");
        if (!g_hd_pick && g_world_pick && !g_world_locked) {   // (the 3D world goes through the same network)
            g_world_pick = false, g_keys.hd_world = 0;
            rewrite_keys_file([](const std::string &t) { return keymap::with_hd_world(t, false); }, "HD 3D world");
        }
        break;
    case Command::hd_world:
        if (g_world_locked) {
            set_notice("PS2_HD_TEXTURES is set");
            break;
        }
        if (!g_world_pick && on_deck()) {   // (other integrated graphics are measured at the next start: some are as fast as a card of the middle)
            set_notice(keymap::tr("HD 3D world is off: it needs a faster graphics card and at least 2x resolution", "Mundo 3D em HD desligado: precisa de uma placa gr\xC3\xA1" "fica mais r\xC3\xA1pida e de resolu\xC3\xA7\xC3\xA3o 2x ou mais"));
            break;
        }
        g_world_pick = !g_world_pick;
        if (g_world_pick && !hd_state(g_hd_pick) && !g_hd_locked && ps2::os::env("PS2_GPU_INTEGRATED") != "1") {   // (it goes through the network of the HD scenery)
            g_hd_pick = g_keys.hd_scenery = 1;
            rewrite_keys_file([](const std::string &t) { return keymap::with_hd_scenery(t, 1); }, "HD scenery");
        }
        g_keys.hd_world = g_world_pick ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_hd_world(t, g_world_pick); }, "HD 3D world");
        set_notice(std::string("HD 3D world: ") + (g_world_pick ? "on" : "off") + (g_world_run == g_world_pick ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] HD 3D world %s for the next start (this run: %s)\n", g_world_pick ? "on" : "off", g_world_run ? "on" : "off");
        break;
    case Command::film_hd:
        if (g_film_locked) {
            set_notice("PS2_FILM_HD is set");
            break;
        }
        g_film_pick = !g_film_pick;
        g_keys.film_hd = g_film_pick ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_film_hd(t, g_film_pick); }, "HD films");
        set_notice(std::string("HD films: ") + (g_film_pick ? "on" : "off") + (g_film_run == g_film_pick ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] HD films %s for the next start (this run: %s)\n", g_film_pick ? "on" : "off", g_film_run ? "on" : "off");
        break;
    case Command::hd_letters: {
        if (g_letters_locked) {
            set_notice("PS2_HD_LETTERS is set");
            break;
        }
        g_letters_pick = g_keys.hd_letters = (letters_state() + (step < 0 ? 2 : 1)) % 3;
        ps2::gs::gpu::set_letters(g_letters_pick);
        rewrite_keys_file([](const std::string &t) { return keymap::with_hd_letters(t, g_letters_pick); }, "HD letters");
        const bool later = g_letters_pick && !ps2::gs::gpu::letters_loaded();
        const char *const word = g_letters_pick == 2 ? "slim" : g_letters_pick ? "on" : "off";
        set_notice(std::string("HD letters: ") + word + (later ? ", used when the game starts the next time" : ""));
        std::fprintf(stderr, "[menu] HD letters %s%s\n", word, later ? ", from the next start" : "");
        break;
    }
    case Command::mods:
        g_mods_on = !g_mods_on, g_keys.mods = g_mods_on ? 1 : 0;
        ps2::gs::gpu::set_mods(g_mods_on);
        rewrite_keys_file([](const std::string &t) { return keymap::with_mods(t, g_mods_on); }, "Mods");
        set_notice(std::string("Mods: ") + (g_mods_on ? "on" : "off"));
        std::fprintf(stderr, "[menu] mods %s (%u with pictures)\n", g_mods_on ? "on" : "off", ps2::gs::gpu::mods_loaded());
        break;
    case Command::fps60:
        if (!g_fps60 && sped_up()) {   // (the pictures in between are made for the game's own 50)
            set_notice(keymap::tr("The game is at 60 Hz: choose 60 FPS in the launcher instead (Display)", "O jogo est\xC3\xA1 a 60 Hz: escolhe antes 60 FPS no launcher (Ecr\xC3\xA3)"));
            break;
        }
        g_fps60 = !g_fps60;
        if (g_fps60) no_60_set(false);
        ps2::gs::gpu::mid_rate(g_fps60 ? 60 : 0);
        g_keys.fps60 = g_fps60 ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_fps60(t, g_fps60); }, "60 FPS");
        set_notice(std::string("60 FPS: ") + (g_fps60 ? keymap::tr("on (almost complete: small glitches may still appear)", "ligados (quase completo: ainda podem aparecer pequenas falhas)") : keymap::tr("off", "desligado")));
        std::fprintf(stderr, "[menu] 60 FPS %s\n", g_fps60 ? "on" : "off");
        break;
    case Command::distant:
        if (g_distant_locked) {
            set_notice("Distant textures are set by PS2_MIN_FILTER; remove it to choose here");
            break;
        }
        g_distant_next = !g_distant_next;
        g_keys.distant = g_distant_next ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_distant(t, g_distant_next); }, "distant textures");
        set_notice(std::string("Distant textures: ") + (g_distant_next ? "smooth" : "normal") + (g_distant_next == g_distant_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] distant textures %s for the next start (this run: %s)\n", g_distant_next ? "smooth" : "normal", g_distant_now ? "smooth" : "normal");
        break;
    case Command::fullscreen: toggle_fullscreen(); break;
    case Command::fps:
        g_fps_on = !g_fps_on;
        g_keys.fps = g_fps_on ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_fps(t, g_fps_on); }, "Show FPS");
        std::fprintf(stderr, "[menu] FPS box %s\n", g_fps_on ? "on" : "off");
        if (!g_menu.is_open()) menu_paint(false);
        break;
    case Command::vsync:
        pick_vsync((g_vsync_pick + (step < 0 ? 2 : 1)) % 3);   // auto, on, off
        break;
    case Command::vram:
        g_vram_on = !g_vram_on;
        g_keys.vram = g_vram_on ? 1 : 0;
        g_vram_refresh = g_vram_on;   // read at once (show_speed), not at the next second
        if (!g_vram_on) g_vram_text.clear();
        rewrite_keys_file([](const std::string &t) { return keymap::with_vram(t, g_vram_on); }, "Show VRAM");
        std::fprintf(stderr, "[menu] VRAM line %s\n", g_vram_on ? "on" : "off");
        if (!g_menu.is_open()) menu_paint(false);
        break;
    case Command::icons: {  // Auto, PlayStation, Xbox, Nintendo, Keyboard
        g_icons_choice = (g_icons_choice + 1 + step + 5) % 5 - 1;
        g_keys.icons = g_icons_choice;
        rewrite_keys_file([](const std::string &t) { return keymap::with_icons(t, g_icons_choice); }, "button icons");
        apply_icons();
        set_notice(std::string("Button icons: ") + (g_icons_choice < 0 ? "auto" : icons_name(g_icons_choice == 3 ? 4 : g_icons_choice)));
        std::fprintf(stderr, "[menu] button icons: %s\n", keymap::icons_word(g_icons_choice));
        break;
    }
    case Command::nintendo:
        g_nintendo_layout = !g_nintendo_layout;
        g_keys.nintendo = g_nintendo_layout ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_nintendo(t, g_nintendo_layout); }, "Nintendo layout");
        apply_icons();
        set_notice(std::string("Nintendo layout: ") + (g_nintendo_layout ? "on" : "off"));
        std::fprintf(stderr, "[menu] Nintendo layout %s\n", g_nintendo_layout ? "on" : "off");
        break;
    case Command::defaults: {
        // every setting of the menu as it is when keys.ini has none of them: sharp, SMAA, the shape, Auto, sharpest text and menus (from
        // the next start), full screen; the keys are left as they are (Change keys has its own). The look without its smooth edges
        // (FXAA), as the launcher writes it with SMAA (framework.md 4.2). What the presets hold is that of this PC's own one, as the launcher's
        // defaults (26/12; before, the Light one's edges and text on a small screen or a chip inside the processor).
        auto_cap_set(4), no_60_set(false);
        const int default_scale = auto_now();
        const Preset &own = kPresets[pc_preset()];
        take_preset(pc_preset());
        if (!g_look_forced) {
            g_look = own.look * 2 + (own.aa == 1 ? 1 : 0);
            g_keys.look = g_look;
            rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
        }
        g_taa = false;
        g_keys.taa = 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_taa(t, false); }, "anti-aliasing");
        g_smaa = own.aa >= 4;
        g_keys.smaa = g_smaa ? 1 : 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_smaa(t, g_smaa); }, "SMAA");
        g_volume = 100;
        g_keys.volume = 100;
        rewrite_keys_file([](const std::string &t) { return keymap::with_volume(t, 100); }, "volume");
        set_speed(1);
        ps2::set_video_options(video_options_now());
        apply_shape(default_shape());
        g_keys.shape = default_shape();
        rewrite_keys_file([](const std::string &t) { return keymap::with_shape(t, default_shape()); }, "picture shape");
        g_scale_now = g_scale_next = default_scale;  // by the screen and the card
        ps2::set_video_scale(static_cast<std::uint32_t>(g_scale_now));
        g_keys.scale = 0;
        g_scale_auto = true;
        rewrite_keys_file([](const std::string &t) { return keymap::with_scale(t, 0); }, "resolution");
        if (!g_sharp_locked) {
            g_sharp_next = own.text;
            g_keys.sharp_2d = g_sharp_next;
            rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        }
        g_fps_on = false;
        g_keys.fps = 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_fps(t, false); }, "Show FPS");
        g_vram_on = false;
        g_vram_text.clear();
        g_keys.vram = 0;
        rewrite_keys_file([](const std::string &t) { return keymap::with_vram(t, false); }, "Show VRAM");
        if (g_vsync_pick != 1) pick_vsync(1);
        g_icons_choice = -1;
        g_keys.icons = -1;
        g_nintendo_layout = !circle_confirms();
        g_keys.nintendo = 1;
        rewrite_keys_file([](const std::string &t) { return keymap::with_nintendo(t, true); }, "Nintendo layout");
        rewrite_keys_file([](const std::string &t) { return keymap::with_icons(t, -1); }, "button icons");
        apply_icons();
        if (!g_letters_locked && g_letters_pick >= 0) {
            g_letters_pick = g_keys.hd_letters = -1;
            ps2::gs::gpu::set_letters(1);
            rewrite_keys_file([](const std::string &t) { return keymap::with_hd_letters(t, -1); }, "HD letters");
        }
        if (g_mods_on) {   // (the default is the game as it is)
            g_mods_on = false, g_keys.mods = 0;
            ps2::gs::gpu::set_mods(false);
            rewrite_keys_file([](const std::string &t) { return keymap::with_mods(t, false); }, "Mods");
        }
        set_fullscreen(true);
        refresh_title();
        set_notice("Default settings");
        std::fprintf(stderr, "[menu] default settings: the %s preset, shape %s, resolution Auto (%dx by the screen and the card), full screen, FPS box off\n", own.en, keymap::shape_word(default_shape()), g_scale_now);
        break;
    }
    case Command::change_keys: g_key_note.clear(); break;  // (the menu has switched to its keys page)
    case Command::game_options: g_option_note.clear(); break;  // (the menu has switched to its Game options page)
    case Command::picture_page: case Command::display_page: case Command::controls_page: case Command::back_page: break;  // (the menu has switched page)
    case Command::option_toggle: {
        const int i = g_menu.option_row();
        if (i < 0 || i >= static_cast<int>(g_options_list.size())) break;
        g_option_note = switch_option(g_options_list[static_cast<std::size_t>(i)], "[menu]");
        break;
    }
    case Command::key_edit: g_key_note.clear(); break;     // (the highlighted line waits for a key now)
    case Command::key_defaults: {
        std::vector<int> changed;
        keymap::restore_default_inputs(g_keys, changed);
        write_key_lines(changed);
        g_key_note = changed.empty() ? keymap::tr("These are the default keys already.", "J\xC3\xA1 s\xC3\xA3o as teclas predefinidas.") : keymap::tr("The default keys are back.", "As teclas predefinidas foram repostas.");
        std::fprintf(stderr, "[menu] the default keys are back (%zu button%s changed)\n", changed.size(), changed.size() == 1 ? "" : "s");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::restart:
        // the game from its power-on picture (quick_keys.inc restart): the memory card is written first, as for Quit
        std::fprintf(stderr, "[menu] Restart the game: the memory card is written, the game starts again\n");
        ps2::flush_memory_card();
        g_skip_until = 0;   // a film's or a tutorial's skip hint of the game before, and its hurry (counted in frames: they start again)
        g_skip_again = false;
        g_tutorial_skip_from = 0;
        if (g_skip_fast_until) skip_fast_end("restart");
        close_menu("Restart the game");
        g_note_wanted = true;
        ps2::quick_request(ps2::QuickKey::restart);
        return;
    case Command::quit:
        std::fprintf(stderr, "[menu] Quit the game: the memory card is written, the game ends\n");
        ps2::flush_memory_card();  // right away, as when the window is closed
        ps2::halt("quit from the quick menu");
        close_menu("Quit the game");  // a game that waits for the menu must go on to see the halt
        return;
    }
    menu_paint();
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return k == SDL_SCANCODE_F1 || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// the pointer in window pixels (events can be in the SDL renderer's logical units; the mouse state is not)
void menu_pointer(int &x, int &y) {
    int ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    x = x * pw / std::max(ww, 1);
    y = y * ph / std::max(wh, 1);
}

// The quick menu's flags (English, Portuguese, French, Spanish, German), Tab / Shift+Tab, or L1 / R1: the menu and the key card change
// language at once, and keys.ini keeps it ("language", which the launcher also reads and writes).
void set_language(int lang) {
    lang = (lang + keymap::kLanguageCount) % keymap::kLanguageCount;
    if (lang == keymap::language()) return;
    keymap::set_language(lang);
    g_keys.language = lang;
    rewrite_keys_file([lang](const std::string &t) { return keymap::with_language(t, lang); }, "language");
    std::fprintf(stderr, "[menu] language: %s\n", keymap::language_code(lang));
    refresh_title();
    menu_paint();
}

bool menu_pointer_select() {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    return g_menu.select_at(x * pw / std::max(ww, 1), y * ph / std::max(wh, 1));
}

// Keys, buttons and the mouse for the menu. True when the event was the menu's (while it is open every key and button is).
// Both sticks pressed in exactly together come as two button events at once (and the state already shows both down at the first): the
// first opens (or closes) the menu, and L3 + R3 does nothing more until one of the sticks has gone up again. Before this the second event
// closed the menu it had just opened (the log said "closes (L3 + R3) after 0.0 s").
bool g_sticks_wait_release = false;

// L3 alone (pressed and let go within 600 ms, R3 not pressed meanwhile, no menu opened by it) goes round the game speed as F6 does; L3 +
// R3 stays the quick menu's. Counted when L3 goes up, so the menu's L3 + R3 never changes the speed.
bool g_l3_down = false, g_l3_combo = false;
Uint32 g_l3_at = 0;
bool g_r3_down = false, g_r3_combo = false;   // R3 alone, the same way: the game option that has it (button_option)
Uint32 g_r3_at = 0;

bool menu_event(const SDL_Event &e) {
    using quickmenu::Command;
    if (wait_event(e)) return true;
    if ((e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP) &&
        (e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK || e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK)) {
        SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
        const bool left = e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK, down = e.type == SDL_CONTROLLERBUTTONDOWN;
        if (left && down) {
            g_l3_down = true;
            g_l3_at = SDL_GetTicks();
            g_l3_combo = g_menu.is_open() || (pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK));
            if (g_r3_down) g_r3_combo = true;
        } else if (!left && down) {
            if (g_l3_down) g_l3_combo = true;
            g_r3_down = true;
            g_r3_at = SDL_GetTicks();
            g_r3_combo = g_menu.is_open() || (pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSTICK));
        } else if (left && !down && g_l3_down) {
            g_l3_down = false;
            if (!g_l3_combo && !g_menu.is_open() && SDL_GetTicks() - g_l3_at < 600) toggle_speed();
        } else if (!left && !down && g_r3_down) {
            g_r3_down = false;
            if (!g_r3_combo && !g_menu.is_open() && SDL_GetTicks() - g_r3_at < 600) button_option();
        }
    }
    if (e.type == SDL_CONTROLLERBUTTONUP && (e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK || e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK))
        g_sticks_wait_release = false;
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && std::count(g_keys.inputs[keymap::R3].begin(), g_keys.inputs[keymap::R3].end(), static_cast<int>(e.key.keysym.scancode))) button_option();   // (the key the player gave R3)
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            open_menu((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode)).c_str());
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
            const int b = e.cbutton.button;
            // both sticks pressed in (L3 + R3, LS + RS on an Xbox pad): the second one to go down opens the menu
            const bool sticks = pad && ((b == SDL_CONTROLLER_BUTTON_LEFTSTICK && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) ||
                                        (b == SDL_CONTROLLER_BUTTON_RIGHTSTICK && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSTICK)));
            if (sticks && g_sticks_wait_release) return true;   // the other half of L3 + R3 that just closed the menu
            if (sticks) {   // only L3 + R3 opens it on a controller (not Select + Start, not Guide)
                g_sticks_wait_release = true;
                open_menu("L3 + R3 on the controller");
                return true;
            }
        }
        return false;
    }
    const auto side = [](int step) {
        if (g_menu.side() == quickmenu::Command::load) {   // left and right choose the quick save; Enter loads it
            g_load_pick = std::max(0, g_load_pick + step);
            menu_paint();
            return;
        }
        menu_command(g_menu.side(), step);
    };
    const auto move = [](int step) {
        g_menu.move(step);
        g_option_note.clear();   // the Game options page shows the highlighted option's note again
        menu_paint();
    };
    const auto menu_button = [](SDL_GameControllerButton b) {   // the menu is used with the game's own buttons: the one that confirms there chooses here
        if (!circle_confirms()) return b;
        return b == SDL_CONTROLLER_BUTTON_A ? SDL_CONTROLLER_BUTTON_B : b == SDL_CONTROLLER_BUTTON_B ? SDL_CONTROLLER_BUTTON_A : b;
    };
    // Esc, Circle, the right mouse button: one page back on the keys page, else the menu closes
    const auto back = [](const char *why) {
        if (g_menu.back()) menu_paint();
        else close_menu(why);
    };
    {   // keys or buttons in the hints, by what was used last
        bool pad = g_menu_pad;
        if (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN) pad = false;
        else if (e.type == SDL_CONTROLLERBUTTONDOWN || (e.type == SDL_CONTROLLERAXISMOTION && std::abs(e.caxis.value) > 20000)) pad = true;
        if (pad != g_menu_pad) {
            g_menu_pad = pad;
            menu_paint();
        }
    }
    if (g_menu.capturing()) return capture_event(e);
    switch (e.type) {
    case SDL_KEYDOWN: {
        const SDL_Scancode k = e.key.keysym.scancode;
        if (!e.key.repeat && is_menu_key(k)) {
            close_menu("its key");
            return true;
        }
        switch (k) {
        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: move(-1); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: move(1); break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: side(-1); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: side(1); break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            if (!e.key.repeat) menu_command(g_menu.choose(), 1);
            break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE:
            if (!e.key.repeat) back(k == SDL_SCANCODE_ESCAPE ? "Esc" : "Backspace");
            break;
        case SDL_SCANCODE_TAB:
            if (!e.key.repeat && !g_menu.on_keys_page()) set_language(keymap::language() + ((SDL_GetModState() & KMOD_SHIFT) ? -1 : 1));
            break;
        // the program's keys keep working; those that need the game running close the menu first
        case SDL_SCANCODE_F2: if (!e.key.repeat) menu_command(Command::look, 1); break;
        case SDL_SCANCODE_F3: if (!e.key.repeat) menu_command(Command::shape, 1); break;
        case SDL_SCANCODE_F5: if (!e.key.repeat) menu_command(Command::save, 1); break;
        case SDL_SCANCODE_F8: if (!e.key.repeat) menu_command(Command::load, 1); break;
        case SDL_SCANCODE_F9:
            if (!e.key.repeat) {
                close_menu("F9");
                ps2::quick_request(ps2::QuickKey::report);
            }
            break;
        case SDL_SCANCODE_F11: if (!e.key.repeat) menu_command(Command::fullscreen, 1); break;
        case SDL_SCANCODE_F6: if (!e.key.repeat) toggle_speed(); break;
        case SDL_SCANCODE_EQUALS: if (!e.key.repeat && !key_is_bound(k)) menu_command(Command::fps, 1); break;
        default:
            if (!e.key.repeat && is_help_key(k)) menu_command(Command::keys, 1);
            break;
        }
        return true;
    }
    case SDL_KEYUP: return true;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (menu_button(face_button(SDL_GameControllerFromInstanceID(e.cbutton.which), static_cast<SDL_GameControllerButton>(e.cbutton.button)))) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: side(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: side(1); break;
        case SDL_CONTROLLER_BUTTON_A: menu_command(g_menu.choose(), 1); break;  // Cross (the bottom button; menu_button)
        case SDL_CONTROLLER_BUTTON_B: back("Circle"); break;              // Circle (the right one)
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: if (!g_menu.on_keys_page()) set_language(keymap::language() - 1); break;   // L1: the flag at the left
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: if (!g_menu.on_keys_page()) set_language(keymap::language() + 1); break;  // R1: at the right
        case SDL_CONTROLLER_BUTTON_GUIDE: close_menu("the Guide button"); break;
        case SDL_CONTROLLER_BUTTON_START: close_menu("Start"); break;
        case SDL_CONTROLLER_BUTTON_LEFTSTICK: case SDL_CONTROLLER_BUTTON_RIGHTSTICK: {  // L3 + R3 again closes it
            SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
            const auto other = e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK ? SDL_CONTROLLER_BUTTON_RIGHTSTICK : SDL_CONTROLLER_BUTTON_LEFTSTICK;
            if (pad && SDL_GameControllerGetButton(pad, other) && !g_sticks_wait_release) {
                g_sticks_wait_release = true;
                close_menu("L3 + R3");
            }
            break;
        }
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP: return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            // the left stick moves the highlight once per push
            int &was = g_stick_step[g_pads[1] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[1])) == e.caxis.which ? 1 : 0];
            const int now = e.caxis.value < -20000 ? -1 : e.caxis.value > 20000 ? 1 : (std::abs(e.caxis.value) < 8000 ? 0 : was);
            if (now && now != was) move(now);
            was = now;
        }
        return true;
    case SDL_MOUSEMOTION:
        if (e.motion.xrel || e.motion.yrel) {  // only a pointer that moved (not one that the window moved under)
            int x = 0, y = 0;
            menu_pointer(x, y);
            static int hover = -1;
            const int flag = g_menu.flag_at(x, y);
            const bool repaint = flag != hover;
            hover = flag;
            g_menu.set_flag_hover(flag);
            if (menu_pointer_select() || repaint) menu_paint();
        }
        return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT) {
            int x = 0, y = 0;
            menu_pointer(x, y);
            if (const int flag = g_menu.flag_at(x, y); flag >= 0) {
                set_language(flag);
                return true;
            }
        }
        if (e.button.button == SDL_BUTTON_LEFT && menu_pointer_select()) menu_command(g_menu.choose(), 1);
        else if (e.button.button == SDL_BUTTON_RIGHT) back("the right mouse button");
        return true;
    case SDL_MOUSEBUTTONUP: return true;
    case SDL_MOUSEWHEEL:
        if (e.wheel.y) move(e.wheel.y > 0 ? -1 : 1);
        return true;
    default: return false;
    }
}

// How fast the effects are made beside the game (ee_live.cpp, pretranslate): a word in a file beside their progress
void set_pace(const char *word) {
    static const std::string path = ps2::os::env("PS2_PRE_PROGRESS");
    static std::string then = "?";
    if (path.empty()) return;
    const std::filesystem::path file = ps2::os::path(path).parent_path() / "pre-pace.txt";
    std::error_code error;
    if (then == word && (!*word || std::filesystem::exists(file, error))) return;   // (written again when it is not there: on a first start its folder comes a moment later)
    then = word;
    if (!*word) std::filesystem::remove(file, error);
    else if (std::FILE *f = ps2::os::open(file.string(), "wb")) std::fputs(word, f), std::fclose(f);
}
void wait_end(const char *why) {
    if (!g_wait) return;
    const bool shown = g_wait == 2;
    g_wait = 0;
    if (shown) std::fprintf(stderr, "[prepare] the start's screen closes (%s) after %.1f s: effects %d of %d, graphics programs %d of %d still to come\n", why, (SDL_GetTicks() - g_wait_seen.since) / 1000.0, std::max(0, g_wait_seen.effects), g_wait_seen.effects_all, g_wait_seen.card, g_wait_seen.card_all);
    g_block_input[0] = g_block_input[1] = true;
    menu_paint(shown);
    if (!g_menu.is_open()) g_menu_hold.store(false, std::memory_order_release);
}
void prepare_step() {
#ifdef PS2_GPU
    static Uint32 next = 0;
    if (SDL_GetTicks() < next) return;
    next = SDL_GetTicks() + 250;
    static const bool small = std::thread::hardware_concurrency() <= 8 && ps2::os::env("PS2_GPU_INTEGRATED") == "1";
    ps2::gs::gpu::set_hurry(g_wait || g_menu.is_open());
    set_pace(g_wait || g_menu.is_open() ? "fast" : small && ps2::gs::gpu::programs_building() ? "hold" : "");
    if (!g_wait) return;
    if (ps2::gs::gpu::has_picture()) g_menu_hold.store(true, std::memory_order_release);
    WaitSeen &s = g_wait_seen;
    static const std::string path = ps2::os::env("PS2_PRE_PROGRESS");
    s.effects_seen = !path.empty();
    ps2::gs::gpu::programs_left(s.card, s.card_all);
    if (s.card_first < 0) s.card_first = s.card;
    bool effects_left = s.effects_seen;
    if (s.effects_seen) {
        std::error_code error;
        const std::filesystem::path p = ps2::os::path(path);
        const auto when = std::filesystem::last_write_time(p, error);
        unsigned done = 0, all = 0;
        if (!error)
            if (std::FILE *f = ps2::os::open(path, "rb")) {
                if (std::fscanf(f, "%u %u", &done, &all) != 2) all = 0;
                std::fclose(f);
            }
        if (all) s.effects = static_cast<int>(done), s.effects_all = static_cast<int>(all);
        else if (s.effects < 0) s.effects = 0;
        if (all && s.effects_first < 0) s.effects_first = s.effects, s.first = SDL_GetTicks();
        if (error && s.effects_all) s.effects = s.effects_all, effects_left = false;                                        // (the file goes when they are done)
        else if (error && SDL_GetTicks() - s.since > 90000) effects_left = false;                                           // nobody makes them
        else if (!error && std::filesystem::file_time_type::clock::now() - when > std::chrono::minutes(3)) effects_left = false;   // nor any more
        else if (all && done >= all) effects_left = false;
    }
    const Uint32 now = SDL_GetTicks();
    if (g_wait == 1) {   // what the card's driver kept comes back in a few milliseconds each: nothing to show then
        if (!s.card && !effects_left) return wait_end("nothing to wait for");
        if (now - s.since < 2500 || !ps2::gs::gpu::has_picture()) return;
        s.card_first = s.card;
        g_wait = 2, s.since = now;
        std::fprintf(stderr, "[prepare] the start's screen: effects %s, %d of %d graphics programs to compile\n", effects_left ? "to compile" : "there", s.card, s.card_all);
    }
    if (!s.card && !effects_left) return wait_end("all of it is ready");
    static Uint32 painted = 0;
    if (now - painted < 500) return;
    painted = now;
    // How long still: by the pace of each so far (they run side by side)
    double most = -1;
    if (const double t = (now - s.since) / 1000.0; t > 12 && s.card_first > s.card && s.card) most = std::max(most, t * s.card / (s.card_first - s.card));
    if (const double t = (now - s.first) / 1000.0; effects_left && s.effects_first >= 0 && t > 12 && s.effects > s.effects_first) most = std::max(most, t * (s.effects_all - s.effects) / (s.effects - s.effects_first));
    if (most >= 0) s.minutes = static_cast<int>(most / 60 + 0.99);
    menu_paint();
#endif
}
bool wait_event(const SDL_Event &e) {   // the buttons of that screen: the one that confirms, Enter, Space or a click plays now
    if (g_wait != 2 || g_menu.is_open()) return false;
    bool play = false;
    if (e.type == SDL_CONTROLLERBUTTONDOWN) {
        const bool a = e.cbutton.button == SDL_CONTROLLER_BUTTON_A, b = e.cbutton.button == SDL_CONTROLLER_BUTTON_B;
        play = circle_confirms() ? b : a;
    }
    if (e.type == SDL_KEYDOWN && !e.key.repeat) play = e.key.keysym.scancode == SDL_SCANCODE_RETURN || e.key.keysym.scancode == SDL_SCANCODE_KP_ENTER || e.key.keysym.scancode == SDL_SCANCODE_SPACE;
    if (!play) return false;
    wait_end("play now");
    return true;
}

void show_notice() {
    prepare_step();
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        g_notice_text = notice_text(n.text);
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        // the answer to a save or load that the menu asked for, and every quick save (F5 or its button; 2026-12-19, the user's request):
        // a small note at the top of the picture for a moment, which the title cannot show in full screen
        if ((g_note_wanted && n.kind > 0) || n.kind == 1) {
            g_note_wanted = false;
            if (!g_menu.is_open()) {
                g_note_text = notice_text(n.text);
                g_note_until = SDL_GetTicks() + 2500;
                menu_paint(false);
            }
        }
        if (n.kind == 2 && g_pipe) g_pipe->flush();  // the sound from before the load (the tone comes on top of the game's sound, so it stays)
        if (g_beep_on && n.kind > 0) g_beep_request = n.kind;
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (static bool told = false; !told && ps2::gs::gpu::g_world_refused && g_note_text.empty() && !g_menu.is_open()) {   // the HD 3D world is not for this card, or not at 1x
        told = true;
        g_note_text = keymap::tr("HD 3D world is off: it needs a faster graphics card and at least 2x resolution", "Mundo 3D em HD desligado: precisa de uma placa gr\xC3\xA1" "fica mais r\xC3\xA1pida e de resolu\xC3\xA7\xC3\xA3o 2x ou mais");
        g_note_until = SDL_GetTicks() + 10000;
        menu_paint(false);
    }
    static int ahead = 0;   // another resolution, while the card's driver compiles what it needs (5 to 20 s, the first time): its row in the menu says so, or the corner
    if (const int to = ps2::gs::gpu::scale_ahead(); to != ahead) {
        ahead = to;
        read_compile_progress(true);
        if (g_menu.is_open()) menu_paint();
    }
    static bool no_60_told = false;
    if (no_60_told && !ps2::gs::gpu::mid::g_gave_up) no_60_told = false, no_60_set(false);   // (tried again at a lower resolution)
    if (!no_60_told && ps2::gs::gpu::mid::g_gave_up) {   // 60 FPS went off by itself
        no_60_told = true;
        no_60_set(true);
        g_note_text = keymap::tr("60 FPS turned off: this PC could not keep up (try a lower resolution)",
                                 "60 FPS desligados: este PC n\xC3\xA3o acompanhava (experimenta uma resolu\xC3\xA7\xC3\xA3o mais baixa)");
        g_note_until = SDL_GetTicks() + 10000;
        menu_paint(false);
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        if (!g_menu.is_open()) menu_paint(false);
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of
// one event, took long (docs/hitches.md).
bool timed_poll_event(SDL_Event &e) {
    window_stage("asking the system for window events (SDL_PollEvent)");
    if (!ps2::hitch::on()) return SDL_PollEvent(&e) != 0;
    const auto t0 = ps2::hitch::Clock::now();
    const bool got = SDL_PollEvent(&e) != 0;
    const double ms = ps2::hitch::ms_since(t0);
    if (ms > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] SDL_PollEvent took %.1f ms (it returned %s, event type 0x%x)%s", ms, got ? "an event" : "nothing", got ? e.type : 0u, "\n");
    return got;
}

// PS2_MENU_TEST=<frame>:<file prefix> (tests): at that frame the quick menu opens on Game options, switches its first two options and
// writes the panel after each step to <prefix>_1.ppm .. _3.ppm (on dark grey), then closes
void menu_test_tick() {
    static const std::string spec = ps2::os::env("PS2_MENU_TEST");
    static bool done = false;
    if (spec.empty() || done) return;
    const std::size_t colon = spec.find(':');
    if (colon == std::string::npos || ps2::frames_run() < std::strtoull(spec.c_str(), nullptr, 10)) return;
    done = true;
    const std::string prefix = spec.substr(colon + 1);
    const auto shot = [&](int n) {
        menu_paint();
        const quickmenu::Picture &p = g_menu_picture;
        if (p.width <= 0 || p.height <= 0) return;
        std::FILE *f = ps2::os::open(prefix + "_" + std::to_string(n) + ".ppm", "wb");
        if (!f) return;
        std::fprintf(f, "P6\n%d %d\n255\n", p.width, p.height);
        for (std::uint32_t c : p.rgba) {
            const unsigned a = c >> 24;
            const unsigned char px[3] = {static_cast<unsigned char>(((c & 255u) * a + 40u * (255u - a)) / 255u),
                                         static_cast<unsigned char>((((c >> 8) & 255u) * a + 40u * (255u - a)) / 255u),
                                         static_cast<unsigned char>((((c >> 16) & 255u) * a + 40u * (255u - a)) / 255u)};
            std::fwrite(px, 1, 3, f);
        }
        std::fclose(f);
    };
    open_menu("test (PS2_MENU_TEST)");
    shot(0);
    g_menu.move(5);
    menu_command(g_menu.choose(), 1);
    shot(1);
    menu_command(g_menu.choose(), 1);   // the first option
    shot(2);
    g_menu.move(1);
    g_option_note.clear();
    menu_command(g_menu.choose(), 1);   // the second
    shot(3);
    g_menu.back();          // the main page, on Game options
    g_menu.move(1);         // Picture
    menu_command(g_menu.choose(), 1);
    shot(4);
    menu_command(quickmenu::Command::preset, 1);   // the presets: the next one, twice (_6, _7)
    shot(6);
    menu_command(quickmenu::Command::preset, 1);
    shot(7);
    g_menu.back();
    g_menu.move(1);         // Display
    menu_command(g_menu.choose(), 1);
    shot(8);
    menu_command(quickmenu::Command::fps60, 1);
    shot(9);
    g_menu.back();
    g_menu.move(1);         // Controls
    menu_command(g_menu.choose(), 1);
    shot(5);
    close_menu("test");
}


struct EventTimer {
    Uint32 type;
    ps2::hitch::Clock::time_point t0 = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    ~EventTimer() {
        if (!ps2::hitch::on()) return;
        const double ms = ps2::hitch::ms_since(t0);
        if (ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] handling the event of type 0x%x took %.1f ms%s", type, ms, "\n");
    }
};

void skip_tick();
void poll() {
    skip_tick();   // the film skip prompt: comes up at the start of a film, goes away after its time (window thread)
    {   // PS2_SPEED_TEST=2|4 (tests): the game speed from the first look at the window, as F6 would set it
        static bool done = false;
        if (!done) {
            done = true;
            const std::string v = ps2::os::env("PS2_SPEED_TEST");
            if (!v.empty()) set_speed(std::atoi(v.c_str()));
            if (!ps2::os::env("PS2_SKIP_KEY_TEST").empty()) g_last_keyboard = true, apply_icons();   // (tests: the film skip prompt as for the keyboard)
        }
    }
    {   // PS2_MODS_TEST=<frame>,<frame>... (tests): the mods shown or not at those frames, as the quick menu does
        static std::string left = ps2::os::env("PS2_MODS_TEST");
        if (!left.empty() && ps2::frames_run() >= std::strtoull(left.c_str(), nullptr, 10)) {
            left = left.find(',') == std::string::npos ? std::string() : left.substr(left.find(',') + 1);
            menu_command(quickmenu::Command::mods, 1);
        }
    }
    {   // PS2_LETTERS_TEST=<frame>,<frame>... (tests): HD letters switched at those frames, as the quick menu does
        static std::string left = ps2::os::env("PS2_LETTERS_TEST");
        if (!left.empty() && ps2::frames_run() >= std::strtoull(left.c_str(), nullptr, 10)) {
            left = left.find(',') == std::string::npos ? std::string() : left.substr(left.find(',') + 1);
            menu_command(quickmenu::Command::hd_letters, 1);
        }
    }
    window_stage("window thread: starting a pass of poll()");
    if (!g_script.empty()) play_pad_script();
    ps2::quick_watchdog();
    take_key_card_answer();
    menu_test_tick();
    {   // PS2_SAVE_TEST=<frame> (tests, with --quick-dir to a folder of its own): a quick save at that frame, as F5 asks for it
        static const std::uint64_t at = std::strtoull(ps2::os::env("PS2_SAVE_TEST").c_str(), nullptr, 10);
        static bool done = false;
        if (at && !done && ps2::frames_run() >= at) {
            done = true;
            ps2::quick_request(ps2::QuickKey::save);
        }
    }
    SDL_Event e;
    while (timed_poll_event(e)) {
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        const bool was_keyboard = g_last_keyboard;
        if (e.type == SDL_KEYDOWN && !e.key.repeat && key_is_bound(e.key.keysym.scancode)) g_last_keyboard = true;   // (a key of the game's: F5 on a controller's back button is not the keyboard)
        else if (e.type == SDL_CONTROLLERBUTTONDOWN || (e.type == SDL_CONTROLLERAXISMOTION && std::abs(static_cast<int>(e.caxis.value)) > 16000)) g_last_keyboard = false;
        if (g_last_keyboard != was_keyboard || e.type == SDL_KEYMAPCHANGED) apply_icons();
        if (e.type == SDL_QUIT) {
            ps2::flush_memory_card();  // right away: a save made a moment ago must not wait for the emulation to wind down
            ps2::halt("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        if (menu_event(e)) continue;
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F11 && !e.key.repeat) toggle_fullscreen();
        // F1 the quick menu (menu_event), F5 quick save, F8 quick load, F9 "something is wrong here" (the game's own buttons: keys.ini,
        // host/keymap.cpp); a help key of the player's own shows the key card at once
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (is_help_key(e.key.keysym.scancode))
                show_key_card((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode) + " went down").c_str());
            if (e.key.keysym.scancode == SDL_SCANCODE_F2) cycle_look();
            if (e.key.keysym.scancode == SDL_SCANCODE_EQUALS && !key_is_bound(SDL_SCANCODE_EQUALS)) menu_command(quickmenu::Command::fps, 1);
            if (e.key.keysym.scancode == SDL_SCANCODE_F3) cycle_shape();
            if (e.key.keysym.scancode == SDL_SCANCODE_F6) toggle_speed();
            if (e.key.keysym.scancode == SDL_SCANCODE_F7 && detail_test()) toggle_detail();
            if (e.key.keysym.scancode == SDL_SCANCODE_F5) ps2::quick_request(ps2::QuickKey::save);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F8) ps2::quick_request(ps2::QuickKey::load);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F9) ps2::quick_request(ps2::QuickKey::report);
        }
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && g_gpu_present) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                reload_keys_if_changed();
            }
            apply_mouse_mode();
        }
        if (e.type == SDL_MOUSEMOTION && g_keys.mouse_stick) {
            g_mouse_sum_x += e.motion.xrel;
            g_mouse_sum_y += e.motion.yrel;
        }
        if (e.type == SDL_MOUSEWHEEL) {
            // a turn of the wheel is a press of about a tenth of a second, which the game sees for a few frames
            (e.wheel.y > 0 ? g_wheel_up_until : g_wheel_down_until) = SDL_GetTicks() + 100;
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) open_pad(e.cdevice.which), apply_icons();
        if (e.type == SDL_CONTROLLERDEVICEREMOVED) close_pad(e.cdevice.which), apply_icons();
        if (e.type == SDL_JOYDEVICEADDED && !SDL_IsGameController(e.jdevice.which))
            std::fprintf(stderr, "[pad] %s is not used: SDL knows no button layout for it (docs/sound-pad.md: gamecontrollerdb.txt)\n",
                         or_unknown(SDL_JoystickNameForIndex(e.jdevice.which)));
    }
    window_stage("reading the controllers");
    const auto after_events = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    poll_port(0);
    poll_port(1);
    show_notice();
    if (g_menu_redraw) menu_show_again();
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
}

// Between two passes of poll(), while this thread waits for the turn of a picture: only the game's own buttons. What else a button can do (the menus, the skips) waits for poll()
void poll_buttons() {
    if (g_menu.is_open() || g_block_input[0] || g_block_input[1] || g_tutorial_skip_from || g_skip_until || (ps2::scene::wanted() && (ps2::scene::can_skip() || ps2::scene::skipping())) || ps2::tutorial_shown() || ps2::tutorial_session() || ps2::iop::kernel::film_streaming()) return;
    SDL_PumpEvents();
    poll_port(0);
    poll_port(1);
}

void show_pixels(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    if (w != g_tex_w || h != g_tex_h) {
        if (g_texture) SDL_DestroyTexture(g_texture);
        g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(w), static_cast<int>(h));
        set_logical_size(w);
        g_tex_w = w;
        g_tex_h = h;
    }
    SDL_UpdateTexture(g_texture, nullptr, rgba, static_cast<int>(w * 4));
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
    ++g_copied;
}

void present() {
    if (g_gpu_present) {
        ps2::present_frame();
        return;
    }
    std::uint32_t w = 0, h = 0;
    if (ps2::display_frame(g_pixels, w, h)) show_pixels(g_pixels.data(), w, h);
}

double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time

void write_audio_dumps();
void note_audio();

// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
bool no_limit() {
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// PS2_PACE=audio: the sound device paces the game (the game waits while more than ~80 ms of sound is waiting), as before. A device
// that takes its sound in large blocks (wireless headsets over WASAPI) then makes the frames uneven: seven of 20 ms, one of 30 ms, one
// of 3 ms, about six times a second (measured with Urban Reign and a Corsair HS80), which shows as judder in every camera pan even
// at a steady 50 fps. By default the clock paces the game instead, one frame every 1/50 or 1/60 s, and the sound only steers that
// clock: frames up to 1% longer while more sound than kSteerMs is waiting, up to 1% shorter while less. The sound stretcher still
// covers a game that runs slow.
bool audio_paced() {
    static const bool on = ps2::os::env("PS2_PACE") == "audio";
    return on;
}

constexpr double kSteerMs = 90.0;  // the sound the clock-paced game keeps waiting for the device: enough that a device taking large blocks does not dip it under the stretcher's gap guard (~45 ms with a 20 ms frame), which would stretch the sound for no reason

// Waits until the performance counter reaches `target`: sleeps while more than 2 ms are left, then spins, for a frame edge within
// a few microseconds (SDL_Delay alone wakes up to a millisecond late, which is the unevenness this is meant to remove).
void wait_until(std::uint64_t target) {
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    for (;;) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (now >= target) return;
        const double left_ms = static_cast<double>(target - now) * 1000.0 / static_cast<double>(frequency);
        if (left_ms > 2.0) SDL_Delay(static_cast<Uint32>(left_ms - 1.5));
        else std::this_thread::yield();
    }
}

void pace() {
    if (no_limit() || g_hurry.load(std::memory_order_relaxed)) return;
    if (g_skip_fast_until) return;   // a skipped film's time: as fast as the machine goes (skip_fast_start)
    if (const int speed = g_speed.load(std::memory_order_relaxed); speed > 1) {
        const std::uint64_t frequency = SDL_GetPerformanceFrequency();
        const std::uint64_t period = frequency / (static_cast<std::uint64_t>(ps2::refresh_rate()) * static_cast<std::uint64_t>(speed));
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (g_last && now < g_last + 2 * period) {
            g_last += period;
            wait_until(g_last);
        } else {
            g_last = now;
        }
        if (g_audio && ps2::twin::heard()) {   // the sound at its own pace: as much of it waiting for the device as at 1x
            g_pipe->frame(audio_seconds());
            ps2::twin::steer(std::clamp((g_pipe->queued_ms() - ps2::twin::ahead_ms() - kSteerMs) / kSteerMs * 0.02, -0.01, 0.01));
            note_audio();
        }
        return;
    }
    static bool stuck = false;  // the device took no sound for a second; the clock paces the game until it takes some again
    if (g_audio && !audio_paced() && !stuck) {
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
        const double early = ps2::twin::ahead_ms();   // (music made before its time waits there too, just after 2x or 4x: it does not hold the game)
        const double steer = std::clamp((g_pipe->queued_ms() - early - kSteerMs) / kSteerMs * 0.02, -0.01, 0.01);
        const auto period = static_cast<std::uint64_t>(frequency / static_cast<double>(ps2::refresh_rate()) * (1.0 + steer));
        const std::uint64_t now = SDL_GetPerformanceCounter();
        // more than two frames behind (a load, a hold): start counting again from now rather than rushing to catch up
        if (g_last && now < g_last + 2 * period) {
            g_last += period;
            wait_until(g_last);
        } else {
            g_last = now;
        }
        // a device that takes far less than the game makes (or none at all) must still hold the game: the old wait, as a ceiling
        const double hold = audio_seconds();
        while (g_pipe->queued_ms() - early > 3.0 * kSteerMs && audio_seconds() - hold < 1.0) SDL_Delay(1);
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (audio_seconds() - hold >= 1.0) {
            std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
            stuck = true;
        }
        return;
    }
    if (g_audio && !(stuck && g_pipe->full())) {
        // The audio device clock paces emulation: wait while more than ~80 ms of sound is waiting. The pipe times the game between
        // the frames (how much it slows down decides how much the sound is stretched) and does not count this wait as slowness.
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        while (g_pipe->full() && audio_seconds() - started < 1.0) SDL_Delay(1);  // at most a second: a stopped device must not hold the game
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (!stuck && waited >= 1.0) std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        stuck = waited >= 1.0;
        return;
    }
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const std::uint64_t period = frequency / static_cast<std::uint64_t>(ps2::refresh_rate());
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (g_last && now - g_last < period) {
        SDL_Delay(static_cast<Uint32>((period - (now - g_last)) * 1000 / frequency));
        g_last += period;
    } else {
        g_last = now;
    }
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

// The video memory line under the FPS box (asked by the Tiago, 2026-12-20): how much of the graphics card's memory this game uses, and the
// card's in all. Windows: DXGI gives this process's use of the card (the Task Manager's number) and PDH the card's in all. Linux, and
// Windows programs under Wine/Proton (the Steam Deck, the Tiago's Linux): the kernel's files, /proc/self/fdinfo (this process, AMD and
// Intel drivers) and /sys/class/drm (the card in all, AMD), through Z: under Wine. What cannot be read is left out of the line.
namespace vram {
struct Info {
    long long game = -1, game_shared = -1;   // this process: on the card, and in the memory shared with the processor (GTT)
    long long used = -1, total = -1;         // the card in all
};
bool read_text(const std::string &path, std::string &out) {
    out.clear();
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[4096];
    std::size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && out.size() < 65536) out.append(buf, n);
    std::fclose(f);
    return !out.empty();
}
long long size_of(const std::string &v) {   // "123456 KiB", "12 MiB", "4096"
    char *end = nullptr;
    const double n = std::strtod(v.c_str(), &end);
    std::string unit = end ? std::string(end) : std::string();
    unit.erase(0, unit.find_first_not_of(" \t"));
    double k = 1.0;
    if (unit.rfind("KiB", 0) == 0 || unit.rfind("kB", 0) == 0 || unit.rfind("KB", 0) == 0) k = 1024.0;
    else if (unit.rfind("MiB", 0) == 0 || unit.rfind("MB", 0) == 0) k = 1048576.0;
    else if (unit.rfind("GiB", 0) == 0 || unit.rfind("GB", 0) == 0) k = 1073741824.0;
    return static_cast<long long>(n * k);
}
void read_linux(const std::string &root, std::uint32_t device_id, Info &o) {
    std::error_code ec;
    std::vector<std::string> clients;   // one drm client can be open on several fds
    long long vram = 0, gtt = 0;
    bool any = false, any_gtt = false;
    // Under Proton the process's fdinfo is read through Wine's files: every fd, ~280 ms a time on Tiago's PC (20/12), and the game's
    // part was not there anyway. It is looked at once: when it gives nothing, never again.
    static bool fdinfo_works = true;
    std::filesystem::directory_iterator it, end;   // the folder is not even opened once it gave nothing
    if (fdinfo_works) it = std::filesystem::directory_iterator(root + "/proc/self/fdinfo", ec);
    for (; fdinfo_works && !ec && it != end; it.increment(ec)) {
        std::string text;
        if (!read_text(it->path().string(), text) || text.find("drm-driver:") == std::string::npos) continue;
        std::vector<std::pair<std::string, std::string>> kv;
        for (std::size_t at = 0; at < text.size();) {
            const std::size_t nl = std::min(text.find('\n', at), text.size()), colon = text.find(':', at);
            if (colon != std::string::npos && colon < nl) {
                std::string v = text.substr(colon + 1, nl - colon - 1);
                v.erase(0, v.find_first_not_of(" \t"));
                kv.emplace_back(text.substr(at, colon - at), v);
            }
            at = nl + 1;
        }
        const auto get = [&kv](const char *key) -> const std::string * {
            for (const auto &[k, v] : kv)
                if (k == key) return &v;
            return nullptr;
        };
        const std::string *driver = get("drm-driver"), *client = get("drm-client-id");
        const std::string id = (driver ? *driver : std::string()) + "/" + (client ? *client : it->path().filename().string());
        if (std::find(clients.begin(), clients.end(), id) != clients.end()) continue;
        clients.push_back(id);
        const auto first = [&get](std::initializer_list<const char *> keys) -> long long {
            for (const char *k : keys)
                if (const std::string *v = get(k)) return size_of(*v);
            return -1;
        };
        // amdgpu: drm-memory-vram / -gtt; newer kernels: drm-resident-<region> / drm-total-<region>; xe: vram0, gtt; i915: local0, system0
        const long long v = first({"drm-resident-vram", "drm-memory-vram", "drm-total-vram", "drm-resident-vram0", "drm-total-vram0", "drm-resident-local0", "drm-total-local0"});
        const long long g = first({"drm-resident-gtt", "drm-memory-gtt", "drm-total-gtt", "drm-resident-system0", "drm-total-system0"});
        if (v >= 0) vram += v, any = true;
        if (g >= 0) gtt += g, any_gtt = true;
    }
    if (any) o.game = vram;
    if (any_gtt) o.game_shared = gtt;
    if (!any && !any_gtt) fdinfo_works = false;
    static std::string card_dir;   // the card's sysfs folder, found once
    if (!card_dir.empty()) {
        std::string t, u;
        if (read_text(card_dir + "mem_info_vram_total", t) && read_text(card_dir + "mem_info_vram_used", u)) {
            o.total = std::atoll(t.c_str());
            o.used = std::atoll(u.c_str());
        }
        return;
    }
    for (std::filesystem::directory_iterator it(root + "/sys/class/drm", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos) continue;   // card0, not card0-DP-1
        const std::string dev = it->path().string() + "/device/";
        std::string t, u, d;
        if (!read_text(dev + "mem_info_vram_total", t) || !read_text(dev + "mem_info_vram_used", u)) continue;
        const bool match = device_id && read_text(dev + "device", d) && std::strtoul(d.c_str(), nullptr, 16) == device_id;
        if (o.total < 0 || match) {
            o.total = std::atoll(t.c_str());
            o.used = std::atoll(u.c_str());
            card_dir = dev;
            if (match) break;
        }
    }
}
#ifdef _WIN32
bool under_wine() {
    static const bool wine = [] { const HMODULE nt = GetModuleHandleW(L"ntdll.dll"); return nt && GetProcAddress(nt, "wine_get_version"); }();
    return wine;
}
struct Dxgi {
    IDXGIAdapter3 *adapter = nullptr;
    LUID luid{};
    long long dedicated = -1;
};
bool dxgi_open(Dxgi &d, std::uint32_t vendor, std::uint32_t device) {
    const HMODULE m = LoadLibraryW(L"dxgi.dll");
    if (!m) return false;
    using Create = HRESULT(WINAPI *)(REFIID, void **);
    const auto create = reinterpret_cast<Create>(reinterpret_cast<void *>(GetProcAddress(m, "CreateDXGIFactory1")));
    static const GUID kFactory1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
    static const GUID kAdapter3 = {0x645967a4, 0x1392, 0x4310, {0xa7, 0x98, 0x80, 0x53, 0xce, 0x3e, 0x93, 0xfd}};
    IDXGIFactory1 *f = nullptr;
    if (!create || FAILED(create(kFactory1, reinterpret_cast<void **>(&f))) || !f) return false;
    IDXGIAdapter1 *best = nullptr;
    DXGI_ADAPTER_DESC1 best_desc{};
    for (UINT i = 0;; ++i) {
        IDXGIAdapter1 *a = nullptr;
        if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND || !a) break;
        DXGI_ADAPTER_DESC1 desc{};
        a->GetDesc1(&desc);
        const bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        const bool match = vendor && desc.VendorId == vendor && (!device || desc.DeviceId == device);
        if (!software && (match || !best)) {
            if (best) best->Release();
            best = a, best_desc = desc;
            if (match) break;
        } else {
            a->Release();
        }
    }
    f->Release();
    if (!best) return false;
    IDXGIAdapter3 *a3 = nullptr;
    const HRESULT hr = best->QueryInterface(kAdapter3, reinterpret_cast<void **>(&a3));
    best->Release();
    if (FAILED(hr) || !a3) return false;
    d.adapter = a3, d.luid = best_desc.AdapterLuid, d.dedicated = static_cast<long long>(best_desc.DedicatedVideoMemory);
    return true;
}
// The card in all: the performance counter "GPU Adapter Memory(luid_..._phys_0)\Dedicated Usage", pdh.dll loaded when first asked
long long pdh_used(const LUID &luid) {
    using Open = PDH_STATUS(WINAPI *)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
    using Add = PDH_STATUS(WINAPI *)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
    using Collect = PDH_STATUS(WINAPI *)(PDH_HQUERY);
    using Array = PDH_STATUS(WINAPI *)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
    static Collect collect = nullptr;
    static Array array = nullptr;
    static PDH_HQUERY query = nullptr;
    static PDH_HCOUNTER counter = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (const HMODULE m = LoadLibraryW(L"pdh.dll")) {
            const auto open = reinterpret_cast<Open>(reinterpret_cast<void *>(GetProcAddress(m, "PdhOpenQueryW")));
            const auto add = reinterpret_cast<Add>(reinterpret_cast<void *>(GetProcAddress(m, "PdhAddEnglishCounterW")));
            collect = reinterpret_cast<Collect>(reinterpret_cast<void *>(GetProcAddress(m, "PdhCollectQueryData")));
            array = reinterpret_cast<Array>(reinterpret_cast<void *>(GetProcAddress(m, "PdhGetFormattedCounterArrayW")));
            if (!open || !add || !collect || !array || open(nullptr, 0, &query) != ERROR_SUCCESS ||
                add(query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &counter) != ERROR_SUCCESS)
                query = nullptr;
        }
    }
    if (!query || collect(query) != ERROR_SUCCESS) return -1;
    DWORD size = 0, count = 0;
    array(counter, PDH_FMT_LARGE, &size, &count, nullptr);
    if (!size) return -1;
    std::vector<unsigned char> buf(size);
    auto *items = reinterpret_cast<PPDH_FMT_COUNTERVALUE_ITEM_W>(buf.data());
    if (array(counter, PDH_FMT_LARGE, &size, &count, items) != ERROR_SUCCESS) return -1;
    wchar_t want[64];
    std::swprintf(want, 64, L"luid_0x%08lx_0x%08lx", static_cast<unsigned long>(luid.HighPart), static_cast<unsigned long>(luid.LowPart));
    long long sum = -1;
    for (DWORD i = 0; i < count; ++i) {
        std::wstring name = items[i].szName ? items[i].szName : L"";
        for (wchar_t &c : name) c = static_cast<wchar_t>(std::towlower(c));
        if (name.find(want) == 0) sum = (sum < 0 ? 0 : sum) + items[i].FmtValue.largeValue;
    }
    return sum;
}
#endif
Info read_now() {
    Info o;
    [[maybe_unused]] std::uint32_t vendor = 0, device = 0;
#ifdef PS2_GPU
    ps2::gs::gpu::adapter_ids(vendor, device);
#endif
#ifdef _WIN32
    if (under_wine()) {
        read_linux("Z:", device, o);
        if (o.game >= 0 || o.total >= 0) return o;
    }
    static Dxgi d;
    static bool opened = dxgi_open(d, vendor, device);
    if (!opened || !d.adapter) return o;
    DXGI_QUERY_VIDEO_MEMORY_INFO local{}, shared{};
    if (SUCCEEDED(d.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local))) o.game = static_cast<long long>(local.CurrentUsage);
    if (SUCCEEDED(d.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared))) o.game_shared = static_cast<long long>(shared.CurrentUsage);
    if (d.dedicated > 0) o.total = d.dedicated;
    if (!under_wine()) o.used = pdh_used(d.luid);
    // a graphics chip inside the processor: its own memory is a small part (the Radeon of a 7950X3D: 486 MB, the game used 666) and
    // the rest is the computer's; then the card's part says what the system lets the game use
    if (o.game > o.total && local.Budget > 0) o.total = static_cast<long long>(local.Budget), o.used = -1;
#elif !defined(__APPLE__)
    read_linux("", device, o);
#endif
    return o;
}
// What the overlay, the [speed] lines and gpu_profile.txt use: the last reading, made every 2 s by a thread of its own. Read where it
// was asked (on the drawing thread), the Proton reading held a picture ~280 ms twice a second: 20 fps (Tiago, 20/12).
Info read() {
    static std::mutex m;
    static Info last;
    static std::atomic<bool> started{false};
    if (!started.exchange(true))
        std::thread([] {
            for (;;) {
                const Info now = read_now();
                {
                    std::lock_guard<std::mutex> lock(m);
                    last = now;
                }
                std::this_thread::sleep_for(std::chrono::seconds(2));
            }
        }).detach();
    std::lock_guard<std::mutex> lock(m);
    return last;
}
std::string amount(long long b, bool pt) {
    const double mb = static_cast<double>(b) / 1048576.0;
    char s[32];
    if (mb < 1000.0) std::snprintf(s, sizeof s, "%.0f MB", mb);
    else std::snprintf(s, sizeof s, "%.1f GB", mb / 1024.0);
    std::string out = s;
    if (pt)
        for (char &c : out)
            if (c == '.') c = ',';
    return out;
}
// "VRAM: jogo 850 MB (+120 MB partilhada) - placa 3,1 / 24,0 GB"; empty when nothing could be read
std::string line(const Info &i, bool shown) {   // shown: in the menu's language (and 0,7 GB), else English for the log
    const bool pt = shown && keymap::decimal_comma();
    const auto w = [shown](const char *en, const char *p) { return std::string(shown && keymap::language() != 6 ? keymap::tr(en, p) : en); };   // (the FPS box has Latin letters only: in Japanese its words are the English ones)
    std::string s;
    if (i.game >= 0) {
        s = w("game ", "jogo ") + amount(i.game, pt);
        if (i.game_shared >= 64ll * 1048576ll) s += " (+" + amount(i.game_shared, pt) + w(" shared)", " partilhada)");
    }
    if (i.total > 0) {
        if (!s.empty()) s += " - ";
        s += w("card ", "placa ") + (i.used >= 0 ? amount(i.used, pt) + " / " : std::string()) + amount(i.total, pt);
    }
    return s.empty() ? s : "VRAM: " + s;
}
}  // namespace vram

// The graphics chip's time at each resolution while playing, for the launcher's advice (gpu_profile.txt beside keys.ini, 2026-12-20):
// one value a second (ms a picture), at 1x game speed with no menu, no film hurry and no tutorial skip; the last 15 minutes of each
// resolution; written every 30 s. The launcher says from it which resolution fits this card ("Recommended for your ...").
namespace gprof {
std::vector<float> secs[5];   // by resolution 1..4
long long vram_mb[5] = {-1, -1, -1, -1, -1};   // the game's video memory (on the card + shared) by resolution, MB
long long card_mb = -1;                         // the card's own
bool changed = false;
std::filesystem::path path() { return ps2::os::path(g_keys_path).parent_path() / "gpu_profile.txt"; }
void add(int scale, float ms, long long vram, long long card) {
    if (scale < 1 || scale > 4) return;
    if (card > 0) card_mb = card / 1048576;
    std::vector<float> &v = secs[scale];
    v.push_back(ms);
    if (v.size() > 900) v.erase(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() - 900));
    if (vram >= 0) vram_mb[scale] = vram / 1048576;
    changed = true;
}
void write() {
    if (!changed || g_keys_path.empty()) return;
    changed = false;
    std::string card;
#ifdef PS2_GPU
    card = ps2::gs::gpu::adapter_name();
#endif
    // the resolutions not played this time keep their lines of before (the same card): a short play at 2x does not forget the hours at 4x
    std::string kept[5];
    if (std::FILE *o = ps2::os::open(path().string(), "rb")) {
        std::string t;
        char b[4096];
        std::size_t n;
        while ((n = std::fread(b, 1, sizeof b, o)) > 0) t.append(b, n);
        std::fclose(o);
        if (t.find("card " + card + "\n") != std::string::npos)
            for (std::size_t at = 0; at < t.size();) {
                std::size_t nl = t.find('\n', at);
                if (nl == std::string::npos) nl = t.size();
                const std::string line = t.substr(at, nl - at);
                at = nl + 1;
                int sc = 0;
                if (std::sscanf(line.c_str(), "scale %d", &sc) == 1 && sc >= 1 && sc <= 4 && secs[sc].size() < 10) kept[sc] = line + "\n";
            }
    }
    std::FILE *f = ps2::os::open(path().string(), "wb");
    if (!f) return;
    std::fprintf(f, "# The graphics chip's time a picture while playing, by resolution: written by the game, read by the launcher's advice.\n"
                    "# Delete it to start again. avg and p95 in ms a picture (p95: the heavy moments, spells and battle entries).\ncard %s\nrate %u\n",
                 card.c_str(), static_cast<unsigned>(ps2::refresh_rate()));
    if (card_mb > 0) std::fprintf(f, "vram_card %lld\n", card_mb);
    for (int s = 1; s <= 4; ++s) {
        if (secs[s].size() < 10) {
            std::fputs(kept[s].c_str(), f);
            continue;
        }
        std::vector<float> v = secs[s];
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (float x : v) sum += x;
        const float p95 = v[std::min(v.size() - 1, v.size() * 95 / 100)];
        std::fprintf(f, "scale %d seconds %zu avg %.2f p95 %.2f vram %lld\n", s, v.size(), sum / static_cast<double>(v.size()), static_cast<double>(p95), vram_mb[s]);
    }
    std::fclose(f);
}
}  // namespace gprof

void read_compile_progress(bool now) {
    static const std::string path = ps2::os::env("PS2_PRE_PROGRESS");
    static Uint32 next = 0;
    if (!now && (path.empty() || SDL_GetTicks() < next)) return;
    next = SDL_GetTicks() + 1000;
    std::string text;
    std::error_code error;
    const std::filesystem::path p = ps2::os::path(path);
    const auto when = std::filesystem::last_write_time(p, error);
    if (const int to = ps2::gs::gpu::scale_ahead()) {
        text = trf("Preparing resolution %s", "A preparar a resolu\xC3\xA7\xC3\xA3o %s", std::to_string(to) + "x");
    } else if (!error && std::filesystem::file_time_type::clock::now() - when < std::chrono::minutes(2)) {
        unsigned done = 0, total = 0;
        if (std::FILE *f = ps2::os::open(path, "rb")) {
            if (std::fscanf(f, "%u %u", &done, &total) != 2) total = 0;
            std::fclose(f);
        }
        if (total && done < total)
            text = std::string(keymap::tr("Compiling effects ", "A compilar efeitos ")) + std::to_string(done) + "/" + std::to_string(total);
    }
    if (text == g_compile_text) return;
    g_compile_text = text;
    if (!g_menu.is_open()) menu_paint(false);
}

// Every 10 s log (show_speed): at 1x game speed with no menu and no film hurry, when the pictures came at under 92% of the game's rate and
// the graphics chip was busy over 90% of the time, twice in a row, "auto" goes one step down at once (to 1x only when still under 80%);
// a resolution the player chose gets a note instead. Not when the chip's time cannot be measured (since 20/12 AMD's is, in ticks of
// 10 ns: gpu.cpp scales them); the Steam Deck is held at 2x by gpu.cpp anyway.
void auto_lower(double pictures_per_s, double busy_pct, bool measured) {
    static int bad = 0;
    static const bool test = ps2::os::env("PS2_AUTO_LOWER_TEST") == "1";   // tests: every log counts as the chip not keeping up
    if (test) {
        pictures_per_s = 30.0;
        busy_pct = 99.0;
        measured = true;
    }
    const double rate = static_cast<double>(ps2::refresh_rate());
    if (g_scale_locked || !measured || g_speed.load() != 1 || g_menu.is_open() || g_skip_fast_until || g_dark.load(std::memory_order_relaxed) ||
        pictures_per_s >= 0.92 * rate || busy_pct < 90.0) {
        bad = 0;
        return;
    }
    if (++bad < 2) return;
    bad = 0;
    const int now = static_cast<int>(ps2::video_scale());
    if (!g_scale_auto) {
        // A resolution the player chose stays: a note says once a run which one should keep up, by the chip's time now (it goes with the
        // pixels, 1/4 of them a step down from 2x to 1x; the GTX 1660 SUPER player of 20/12 had chosen 4x and never heard of it)
        static bool told = false;
        if (told || now <= 1) return;
        told = true;
        int to = now - 1;
        while (to > 1 && busy_pct * (static_cast<double>(to) * to) / (static_cast<double>(now) * now) > 75.0) --to;
        std::fprintf(stderr, "[video] the graphics chip does not keep up at %dx (%.1f pictures a second, busy %.0f%%): %dx should (a note; the resolution stays)\n", now,
                     pictures_per_s, busy_pct, to);
        const std::string x = std::to_string(now) + "x", y = std::to_string(to) + "x";
        g_note_text = trf("The graphics card cannot keep up at %s: try %s in F1 \xE2\x80\xBA Picture \xE2\x80\xBA Resolution",
                          "A placa gr\xC3\xA1" "fica n\xC3\xA3o acompanha a %s: experimenta %s em F1 \xE2\x80\xBA Imagem \xE2\x80\xBA Resolu\xC3\xA7\xC3\xA3o", x, y);
        g_note_until = SDL_GetTicks() + 10000;
        menu_paint(false);
        return;
    }
    if (now <= 1 || (now == 2 && pictures_per_s >= 0.80 * rate)) return;
    const int to = now - 1;
    ps2::set_video_scale(static_cast<std::uint32_t>(to));
    g_scale_now = g_scale_next = to;
    auto_cap_set(to);
    std::fprintf(stderr, "[video] auto: the graphics chip could not keep up at %dx (%.1f pictures a second, busy %.0f%%): %dx from now on (%s)\n", now,
                 pictures_per_s, busy_pct, to, auto_cap_path().string().c_str());
    const std::string x = std::to_string(to) + "x";
    g_note_text = trf("Resolution lowered to %s: the graphics card could not keep up (F1 \xE2\x80\xBA Picture to change)",
                      "Resolu\xC3\xA7\xC3\xA3o baixada para %s: a placa gr\xC3\xA1" "fica n\xC3\xA3o acompanhava (F1 \xE2\x80\xBA Imagem para mudar)", x);
    g_note_until = SDL_GetTicks() + 8000;
    menu_paint(false);
}

// Every second of play (show_speed), for "auto": the rule above sees a game that is slow for 20 s, and not a card that keeps the speed with nothing left, where each spell and each change of camera slows the game and
// its sound for a second or two (27/12, a player's RTX 4060 laptop at 4x with 60 FPS). A second without room: the graphics chip busy for three quarters of it, and late (as the governor of the pictures in between
// has it), or with an eighth of those left out. Six of them, each forgotten after a minute with room (the chip less busy than that): one step down, once, and never under 2x, before the third time that 60 FPS stops
// takes it away. Not while the draw programs are being built. A resolution the player chose gets the note.
void room_second(double seconds, std::uint64_t vblanks, double gpu_ms) {
    static int tight = 0, good = 0;
    static std::uint64_t left = 0;
    static bool done = false;
    static const double test = std::atof(ps2::os::env("PS2_ROOM_TEST").c_str());   // tests: 1, every second counts as one without room; more, as on a card that many times slower
    if (test > 1) gpu_ms *= test;
    const std::uint64_t out = ps2::gs::gpu::mid::left_out(), more = out >= left ? out - left : 0;
    left = out;
    if (done || g_scale_locked || seconds > 3 || ps2::gs::gpu::programs_building()) return;
    const int now = static_cast<int>(ps2::video_scale()), to = now - 1;
    const bool late = static_cast<double>(vblanks) < 0.97 * static_cast<double>(ps2::refresh_rate()) * seconds || (test > 1 && gpu_ms > 1000.0 * seconds), uneven = g_fps60 && static_cast<double>(more) > 7.5 * seconds;
    if (test != 1 && gpu_ms < 750.0 * seconds) {
        if (++good >= 60) good = 0, tight = std::max(0, tight - 1);
        return;
    }
    if (test != 1 && !late && !uneven) return;   // (full, but it keeps up)
    ++tight;
    std::fprintf(stderr, "[video] a second without room at %dx: %.0f of %u vblanks, %llu pictures in between left out, the graphics chip busy %.0f%% (%d of 6)\n", now, static_cast<double>(vblanks) / seconds,
                 static_cast<unsigned>(ps2::refresh_rate()), static_cast<unsigned long long>(more), gpu_ms / seconds / 10.0, tight);
    if (tight < 6) return;
    tight = 0, done = true;
    if (now <= 2 || (g_scale_auto && now < own_scale())) return;   // (a step down already)
    const std::string x = std::to_string(now) + "x", y = std::to_string(to) + "x";
    if (!g_scale_auto) {
        std::fprintf(stderr, "[video] the graphics chip has no room for the heavy moments at %dx: %dx should (a note; the resolution stays)\n", now, to);
        g_note_text = trf("The graphics card cannot keep up at %s: try %s in F1 \xE2\x80\xBA Picture \xE2\x80\xBA Resolution",
                          "A placa gr\xC3\xA1" "fica n\xC3\xA3o acompanha a %s: experimenta %s em F1 \xE2\x80\xBA Imagem \xE2\x80\xBA Resolu\xC3\xA7\xC3\xA3o", x, y);
        g_note_until = SDL_GetTicks() + 10000;
        menu_paint(false);
        return;
    }
    ps2::set_video_scale(static_cast<std::uint32_t>(to));
    g_scale_now = g_scale_next = to;
    auto_learn(auto_cap(), to);
    std::fprintf(stderr, "[video] auto: no room for the heavy moments at %dx (a second at %.0f of %u vblanks, %llu pictures in between left out, busy %.0f%%): %dx from now on (%s)\n", now, static_cast<double>(vblanks) / seconds,
                 static_cast<unsigned>(ps2::refresh_rate()), static_cast<unsigned long long>(more), gpu_ms / seconds / 10.0, to, auto_cap_path().string().c_str());
    g_note_text = trf("Resolution lowered to %s: the graphics card could not keep up (F1 \xE2\x80\xBA Picture to change)",
                      "Resolu\xC3\xA7\xC3\xA3o baixada para %s: a placa gr\xC3\xA1" "fica n\xC3\xA3o acompanhava (F1 \xE2\x80\xBA Imagem para mudar)", y);
    g_note_until = SDL_GetTicks() + 8000;
    menu_paint(false);
}

void show_speed() {
    read_compile_progress();
    static std::uint64_t start = 0, frames = 0;
    static double cpu_start = 0.0, gpu_start = 0.0;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    const int cur_scale = static_cast<int>(ps2::video_scale());
    if (cur_scale != g_scale_now) {
        g_scale_now = g_scale_next = cur_scale;
        if (!g_scale_auto) {  // (lowered by gpu.cpp under "auto": keys.ini keeps "auto")
            g_keys.scale = cur_scale;
            rewrite_keys_file([cur_scale](const std::string &t) { return keymap::with_scale(t, cur_scale); }, "resolution");
        }
    }
    if (!start) {
        start = now;
        cpu_start = process_cpu_seconds();
        gpu_start = ps2::gpu_busy_ms();
    }
    ++frames;
    {  // the time of each frame (between two pictures): the box twice a second, the log every 10 s (what a player's log shows)
        static std::uint64_t last = 0, box_start = 0, box_frames = 0, log_start = 0, log_frames = 0, box_seen = 0;
        static double box_sum = 0, box_max = 0, log_sum = 0, log_max = 0, log_cpu = 0, log_gpu = 0;
        static int log_slow = 0;  // frames over 1.5 times the refresh (a stutter that can be seen)
        constexpr std::size_t kKinds = static_cast<std::size_t>(ps2::crash::Thread::Count);
        static double log_threads[kKinds] = {};   // the threads' processor time at log_start (crash::thread_cpu_seconds)
        const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
        if (last) {
            const double ms = static_cast<double>(now - last) * 1000.0 / freq;
            const auto add = [](double gap) {
                if (gap >= 250.0) return;   // (a pause: the menu, a load; as fps_meter.cpp)
                g_ft_ms[g_ft_head] = static_cast<float>(gap);
                g_ft_head = (g_ft_head + 1) % kFtFrames;
                g_ft_count = std::min(g_ft_count + 1, kFtFrames);
            };
#ifdef PS2_GPU
            // the line: the gaps between presents, as the screen gets them (like RTSS); the window thread renders unevenly by design
            static std::uint64_t seen = 0;
            if (g_gpu_present) {
                const std::uint64_t now_seen = ps2::gs::gpu::present_gaps_seen();
                if (now_seen - seen > 200) seen = now_seen - 200;
                for (; seen < now_seen; ++seen) add(ps2::gs::gpu::present_gap(seen));
            } else
#endif
                add(ms);
            if (ms < 1000.0) {
                box_sum += ms, box_max = std::max(box_max, ms), ++box_frames;
                log_sum += ms, log_max = std::max(log_max, ms), ++log_frames;
                if (ms > 1500.0 / static_cast<double>(ps2::refresh_rate())) ++log_slow;
            }
        } else {
            box_start = log_start = now;
            log_cpu = process_cpu_seconds();
            log_gpu = ps2::gpu_busy_ms();
            ps2::crash::thread_cpu_seconds(log_threads);
        }
        last = now;
        const double box_s = static_cast<double>(now - box_start) / freq;
        if (box_s >= 0.5 && box_frames) {   // the numbers twice a second (as fps_meter.cpp)
            g_ft_fps = static_cast<float>(static_cast<double>(box_frames) / box_s);
            g_ft_avg = static_cast<float>(box_s * 1000.0 / static_cast<double>(box_frames));
            g_ft_worst = static_cast<float>(box_max);
#ifdef PS2_GPU
            if (g_gpu_present) {   // the pictures that reach the screen, as RTSS counts them (not the game's vblanks)
                const std::uint64_t shown = ps2::gs::gpu::present_gaps_seen(), n = shown - box_seen;
                if (box_seen && n) {
                    float worst = 0;
                    for (std::uint64_t i = shown - std::min<std::uint64_t>(n, 200); i < shown; ++i) worst = std::max(worst, ps2::gs::gpu::present_gap(i));
                    g_ft_fps = static_cast<float>(static_cast<double>(n) / box_s), g_ft_avg = static_cast<float>(box_s * 1000.0 / static_cast<double>(n)), g_ft_worst = worst;
                }
                box_seen = shown;
            }
#endif
            box_start = now, box_frames = 0, box_sum = box_max = 0;
        }
        {   // the graphics chip's time each second for gpu_profile.txt (gprof)
            static std::uint64_t sec_start = 0, sec_frames = 0;
            static double sec_gpu = 0.0;
            static Uint32 write_next = 0;
            if (!sec_start) sec_start = now, sec_gpu = ps2::gpu_busy_ms();
            ++sec_frames;
            if (static_cast<double>(now - sec_start) / freq >= 1.0) {
                const double gpu_now = ps2::gpu_busy_ms(), ms = (gpu_now - sec_gpu) / static_cast<double>(sec_frames);
                if (ms >= 0.05 && g_speed.load() == 1 && !g_menu.is_open() && !g_skip_fast_until && !g_dark.load(std::memory_order_relaxed) && !g_tutorial_skip_from) {
                    static Uint32 vram_at = 0;
                    long long game_vram = -1, card_vram = -1;
                    if (SDL_GetTicks() >= vram_at) {
                        vram_at = SDL_GetTicks() + 10000;
                        const vram::Info vi = vram::read();
                        if (vi.game >= 0) game_vram = vi.game + std::max(0LL, vi.game_shared);
                        card_vram = vi.total;
                    }
                    gprof::add(static_cast<int>(ps2::video_scale()), static_cast<float>(ms), game_vram, card_vram);
                    room_second(static_cast<double>(now - sec_start) / freq, sec_frames, gpu_now - sec_gpu);
                }
                sec_start = now, sec_frames = 0, sec_gpu = gpu_now;
            }
            if (SDL_GetTicks() >= write_next) write_next = SDL_GetTicks() + 30000, gprof::write();
        }
        {   // the video memory line (under the FPS box, or alone in the corner), once a second while it is shown
            static Uint32 vram_next = 0;
            if (!g_vram_on) {
                g_vram_text.clear();
            } else if (SDL_GetTicks() >= vram_next || g_vram_refresh) {
                vram_next = SDL_GetTicks() + 1000;
                g_vram_refresh = false;
                std::string now_text = vram::line(vram::read(), true);
                const bool changed = now_text != g_vram_text;
                g_vram_text = std::move(now_text);
                // alone (no FPS box, which repaints every frame): the corner is drawn again when the line changes
                if (changed && !g_fps_on && !g_menu.is_open() && g_note_text.empty()) menu_paint(false);
            }
        }
        if (g_fps_on && !g_menu.is_open() && g_note_text.empty()) menu_paint(false);   // the line moves every frame
        const double log_s = static_cast<double>(now - log_start) / freq;
        // PS2_SPEED_EVERY=<seconds> (tests, env.txt): the line more often (1: the cost of one spell or one battle transition), 10 by default
        static const double log_every = [] { const double v = std::atof(ps2::os::env("PS2_SPEED_EVERY").c_str()); return v >= 0.5 && v <= 60.0 ? v : 10.0; }();
        if (log_s >= log_every && log_frames) {
            const double cpu_now = process_cpu_seconds(), gpu_now = ps2::gpu_busy_ms();
            // the card's time comes from timestamps around one pass a submit; some drivers (RADV under Proton) give none or ~0:
            // then the line says so instead of "busy 0.0 ms"
            const double gpu_frame = (gpu_now - log_gpu) / static_cast<double>(log_frames);
            char gpu_text[96];
            if (gpu_frame >= 0.05)
                std::snprintf(gpu_text, sizeof gpu_text, "graphics chip busy %.1f ms a picture (%.0f%%)", gpu_frame, (gpu_now - log_gpu) / (log_s * 10.0));
            else
                std::snprintf(gpu_text, sizeof gpu_text, "graphics chip not measured on this system");
            if (log_every >= 9.5) auto_lower(static_cast<double>(log_frames) / log_s, (gpu_now - log_gpu) / (log_s * 10.0), gpu_frame >= 0.05);   // its rule is for 10 s
            std::fprintf(stderr, "[speed] last %.0f s: %.1f pictures a second, %.1f ms a frame on average, longest %.0f ms, %d over %.0f ms; "
                         "processor %.0f%% of one core, %s, resolution %ux, to frame %llu\n",
                         log_s, static_cast<double>(log_frames) / log_s, log_sum / static_cast<double>(log_frames), log_max, log_slow,
                         1500.0 / static_cast<double>(ps2::refresh_rate()), (cpu_now - log_cpu) / log_s * 100.0,
                         gpu_text, ps2::video_scale(), static_cast<unsigned long long>(ps2::frames_run()));
            {  // which part of the program used the processor: each kind of thread in % of one core (those over 2%)
                static const char *const kNames[kKinds] = {"main", "game", "vector unit", "drawing", "sound", "live EE compile",
                                                           "live VU compile", "log", "watchdog", "drawing helpers"};
                double now_threads[kKinds];
                const Uint64 t0 = SDL_GetPerformanceCounter();
                ps2::crash::thread_cpu_seconds(now_threads);
                const double took = static_cast<double>(SDL_GetPerformanceCounter() - t0) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency());
                if (took >= 15.0) std::fprintf(stderr, "[speed]   (reading the threads' times took %.0f ms)\n", took);   // a slow system call (Proton?)
                std::string parts;
                for (std::size_t k = 0; k < kKinds; ++k) {
                    const double pct = (now_threads[k] - log_threads[k]) / log_s * 100.0;
                    if (pct < 2.0) continue;
                    char one[64];
                    std::snprintf(one, sizeof one, "%s%s %.0f%%", parts.empty() ? "" : ", ", kNames[k], pct);
                    parts += one;
                }
                if (!parts.empty()) std::fprintf(stderr, "[speed]   threads, %% of one core: %s\n", parts.c_str());
#ifdef PS2_GPU
                if (g_gpu_present) {   // who waited for whom, a picture: a slow PC's log says which part is the slow one (and the Steam Deck's driver gives no times of its own)
                    static double before[6] = {};
                    double w[6], d[6];
                    ps2::gs::gpu::waits_ms(w);
                    for (int i = 0; i < 6; ++i) d[i] = (w[i] - before[i]) / static_cast<double>(log_frames), before[i] = w[i];
                    static std::uint64_t let_go_before = 0;
                    const std::uint64_t let_go_now = ps2::gs::gpu::let_go();
                    char shower[64] = "", gone[64] = "";
                    if (let_go_now != let_go_before) std::snprintf(gone, sizeof gone, "; %llu shown again without waiting", static_cast<unsigned long long>(let_go_now - let_go_before));
                    let_go_before = let_go_now;
                    if (d[5] >= 0.05) std::snprintf(shower, sizeof shower, ", the thread that shows them %.1f", d[5]);
                    std::fprintf(stderr, "[speed]   waits, ms a picture: the game for the drawing %.1f; the drawing for the game %.1f, for the screen %.1f (its turn %.1f, a free picture %.1f, showing %.1f%s)%s\n", d[0], d[1],
                                 d[2] + d[3] + d[4] + d[5], d[3], d[2], d[4], shower, gone);
                }
#endif
                if (const std::string mem = vram::line(vram::read(), false); !mem.empty()) std::fprintf(stderr, "[speed]   %s\n", mem.c_str());
                std::copy(now_threads, now_threads + kKinds, log_threads);
            }
            log_start = now, log_frames = 0, log_sum = log_max = 0, log_slow = 0, log_cpu = cpu_now, log_gpu = gpu_now;
        }
    }
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const double cpu = process_cpu_seconds(), gpu = ps2::gpu_busy_ms();
    char title[192];
    const double queued = queued_ms();
    char stretched[40] = "";  // "audio 62 ms" is the game's sound waiting; when it is played slower, by how much
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    std::snprintf(title, sizeof title, "ps2-native-recomp  %.1f fps  CPU %.0f%%  GPU %.0f%%  RAM %.0f MB  audio %.0f ms%s", static_cast<double>(frames) / seconds,
                  (cpu - cpu_start) / seconds * 100.0, (gpu - gpu_start) / (seconds * 10.0), resident_mb(), queued, stretched);
    g_speed_title = title;
    refresh_title();
    start = now;
    frames = 0;
    cpu_start = cpu;
    gpu_start = gpu;
}

// PS2_PRESENT_LOG=1: once a second, how long the emulation thread waited per frame for the window thread (post_present: the
// window thread is two pictures behind) and for the sound (pace), and how the window thread's time was spent (docs/speed.md).
struct WaitLog {
    using Clock = std::chrono::steady_clock;
    bool on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    Clock::time_point since = Clock::now();
    double post = 0, sound = 0, seen_working = 0, seen_idle = 0;
    std::atomic<double> working{0}, idle{0};  // written by the window thread, read by the emulation thread
    std::uint32_t frames = 0;
    static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
    void emulation_frame() {
        if (++frames < 60) return;
        const double seconds = std::chrono::duration<double>(Clock::now() - since).count();
        std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: waiting for the window thread %.2f ms, for the sound %.2f ms; window thread per second: rendering %.0f ms, no work %.0f ms\n",
                     frames / seconds, post / frames, sound / frames, (working.load() - seen_working) / seconds, (idle.load() - seen_idle) / seconds);
        since = Clock::now();
        post = sound = 0;
        seen_working = working.load();
        seen_idle = idle.load();
        frames = 0;
    }
};
WaitLog g_waits;

// PS2_STALL_TRACE=<ms>: when the emulation thread has not reached a vblank for that long, where it is: its stack (module + offset of
// each return address, up to 24), sampled at the limit and every 25 ms after it while the stall lasts (up to 8 samples a stall).
// Windows only; the offsets of ps2run.exe are turned into function names with llvm-symbolizer (docs/hitches.md).
namespace stall {
std::atomic<long long> g_beat{0};
long long g_limit_ns = 0;
#ifdef _WIN32
HANDLE g_emulation = nullptr;
#endif
long long now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void beat() { g_beat.store(now_ns(), std::memory_order_relaxed); }
void this_is_the_emulation_thread() {
#ifdef _WIN32
    if (g_limit_ns)
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_emulation, THREAD_ALL_ACCESS, FALSE, 0);
#endif
    beat();
}
#ifdef _WIN32
void where(const char *what, double ms) {
    if (SuspendThread(g_emulation) == static_cast<DWORD>(-1)) return;
    CONTEXT ctx{};
    ctx.ContextFlags = CONTEXT_FULL;
    std::string line;
    if (GetThreadContext(g_emulation, &ctx)) {
        for (int i = 0; i < 24 && ctx.Rip; ++i) {
            HMODULE module = nullptr;
            char name[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(ctx.Rip), &module)) {
                char full[MAX_PATH] = {};
                GetModuleFileNameA(module, full, MAX_PATH);
                const char *base = std::strrchr(full, '\\');
                std::snprintf(name, sizeof name, "%s", base ? base + 1 : full);
            }
            char part[MAX_PATH + 40];
            std::snprintf(part, sizeof part, " %s+0x%llx", name, static_cast<unsigned long long>(ctx.Rip - reinterpret_cast<DWORD64>(module)));
            line += part;
            DWORD64 image = 0;
            PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(ctx.Rip, &image, nullptr);
            if (!fe) {
                ctx.Rip = *reinterpret_cast<DWORD64 *>(ctx.Rsp);
                ctx.Rsp += 8;
            } else {
                PVOID handler = nullptr;
                DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, ctx.Rip, fe, &ctx, &handler, &frame, nullptr);
            }
        }
    }
    ResumeThread(g_emulation);
    std::fprintf(stderr, "[stall] frame %llu, %s %.0f ms without a vblank:%s\n", static_cast<unsigned long long>(ps2::frames_run()), what, ms, line.c_str());
}
#endif
void start_watch() {
    const std::string v = ps2::os::env("PS2_STALL_TRACE");
    if (v.empty() || v == "0") return;
    g_limit_ns = static_cast<long long>(std::atof(v.c_str()) * 1e6);
#ifdef _WIN32
    std::fprintf(stderr, "[stall] PS2_STALL_TRACE: the emulation thread's stack when it has not reached a vblank for %s ms\n", v.c_str());
    std::thread([] {
        long long sampled_beat = 0, next_at = 0;
        int samples = 0;
        for (;;) {
            Sleep(2);
            if (!g_emulation) continue;
            const long long beat_at = g_beat.load(std::memory_order_relaxed), late = now_ns() - beat_at;
            if (late < g_limit_ns) continue;
            if (beat_at != sampled_beat) { sampled_beat = beat_at; samples = 0; next_at = g_limit_ns; }
            if (samples >= 8 || late < next_at) continue;
            where(samples ? "still" : "stuck", static_cast<double>(late) / 1e6);
            ++samples;
            next_at = late + 25000000;
        }
    }).detach();
#endif
}
}  // namespace stall

// PS2_FRAME_LOG=<file>: one line per emulated frame, to find what happens when a scene suddenly gets slow (docs/speed.md, the arena).
// Columns: frame number, milliseconds since the previous frame, CPU milliseconds all the threads used meanwhile, milliseconds the emulation
// thread waited for the window thread and for the sound, shapes drawn, vector programs run by the slow interpreter, sound queued (ms).
struct FrameLog {
    std::FILE *file = nullptr;
    std::uint64_t last_counter = 0, last_prims = 0, last_interpreted = 0;
    double last_cpu = 0;
    FrameLog() {
        const std::string path = ps2::os::env("PS2_FRAME_LOG");
        if (!path.empty()) {
            file = ps2::os::open(path, "w");
            if (file) std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n");
        }
    }
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double cpu = process_cpu_seconds();
        const std::uint64_t prims = ps2::primitives_drawn(), interpreted = ps2::vu1_interpreted_calls();
        if (last_counter)
            std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %llu %.0f\n", static_cast<unsigned long long>(ps2::frames_run()),
                         static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                         wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims - last_prims), static_cast<unsigned long long>(interpreted - last_interpreted), queued_ms);
        last_counter = now;
        last_cpu = cpu;
        last_prims = prims;
        last_interpreted = interpreted;
        if (ps2::frames_run() % 60 == 0) std::fflush(file);
    }
};
FrameLog g_frame_log;

// One of the vblanks the game goes on for under the menu
bool menu_step() {
    if (g_menu_steps.load() <= 0) return false;
    --g_menu_steps;
    return true;
}

void on_vblank() {
    static Uint32 seen = 0;
    const bool hidden = scene_dark(true);
    if (hidden && SDL_GetTicks() - seen < 15 && !g_menu.is_open()) return;   // (nothing to show: the window is looked after 60 times a second, whatever the game's pace)
    seen = SDL_GetTicks();
    if (!hidden) show_speed();
    poll();
    curtain_tick();
    if (!hidden) present();
    pace();
    if (g_frame_log.file) g_frame_log.frame(0.0, 0.0, queued_ms());
    if (g_menu.is_open()) {  // the quick menu: this thread is the window's too, so it answers the window while the game waits
        const double since = audio_seconds();
        while (g_menu.is_open() && !menu_step()) {
            poll();
            SDL_Delay(10);
        }
        if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
        g_last = 0;
    }
}

// The quick menu with threads: the emulation thread waits here, at the end of its frame, until the menu closes.
void hold_for_menu() {
    if (!g_menu_hold.load(std::memory_order_acquire)) return;
    const double since = audio_seconds();
    while (g_menu_hold.load(std::memory_order_acquire) && !menu_step()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_last = 0;
}

// PS2_AUDIO_DUMP=<file.wav>: the sound exactly as the stretcher hands it to the sound device (no silence where it ran short),
// PS2_AUDIO_HEARD=<file.wav>: what the speaker got, silence included. 48000 Hz 16-bit stereo. The header is brought up to date
// about once a second, so a run that is killed keeps a file that plays up to there.
class WavOut {
public:
    ~WavOut() { close(); }
    bool open(const std::string &path) {
        file_ = ps2::os::open(path, "wb");
        if (!file_) std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
        path_ = path;
        if (file_) header();
        return file_ != nullptr;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > (0xFFFFFFFFull - 36) / 4) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

WavOut g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog g_pushlog;

struct Tone {
    int hz, ms;
};
constexpr Tone kBeepSaved[] = {{1047, 90}};
constexpr Tone kBeepLoaded[] = {{784, 80}, {0, 40}, {1047, 80}};
constexpr Tone kBeepReport[] = {{1047, 70}, {0, 40}, {784, 70}, {0, 40}, {523, 110}};
constexpr Tone kBeepTrouble[] = {{196, 300}};
bool g_beep_running = false;

// Adds the tone that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    static const Tone *seq = nullptr;
    static std::size_t count = 0, index = 0;
    static int left = 0, total = 0;
    static double phase = 0.0;
    if (const int kind = g_beep_request.exchange(0)) {
        seq = kind == 1 ? kBeepSaved : kind == 2 ? kBeepLoaded : kind == 3 ? kBeepReport : kBeepTrouble;
        count = kind == 1 ? std::size(kBeepSaved) : kind == 2 ? std::size(kBeepLoaded) : kind == 3 ? std::size(kBeepReport) : std::size(kBeepTrouble);
        index = 0;
        total = left = seq[0].ms * 48;
        phase = 0.0;
    }
    g_beep_running = seq != nullptr;
    for (std::size_t i = 0; seq && i < frames; ++i) {
        while (left == 0) {
            if (++index >= count) {
                seq = nullptr;
                g_beep_running = false;
                return;
            }
            total = left = seq[index].ms * 48;
            phase = 0.0;
        }
        const int position = total - left--;
        if (!seq[index].hz) continue;
        const double ramp = std::min({1.0, position / 240.0, left / 240.0});  // 5 ms in and out, so the tone does not click
        const int v = static_cast<int>(std::sin(phase) * ramp * 3500.0);
        phase += 2.0 * 3.14159265358979 * seq[index].hz / 48000.0;
        for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
    }
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    const double now = audio_seconds();
    if (g_hurry.load(std::memory_order_relaxed)) return;   // (a scene that is skipped: nothing of it is heard)
    g_pushlog.add(0, static_cast<int>(frames), now);
    g_pipe->allow_more(ps2::twin::ahead_ms());
    g_pipe->push(samples, frames, now);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top.
void audio_callback(void *, Uint8 *stream, int length) {
    static thread_local bool named = false;  // the sound device's own thread
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    ps2::crash::test_poll(ps2::crash::Thread::Sound);
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);
    if (const int volume = g_menu_quiet.load(std::memory_order_relaxed) || (g_speed.load(std::memory_order_relaxed) > 1 && !ps2::twin::heard()) ? 0 : g_volume.load(std::memory_order_relaxed); volume < 100) {
        std::int16_t *s = reinterpret_cast<std::int16_t *>(stream);
        const int n = length / 2;
        for (int i = 0; i < n; ++i) s[i] = static_cast<std::int16_t>(s[i] * volume / 100);
    }
    static float heard = 1.0f;   // a skipped scene: the sound goes in 50 ms, and comes back in 200 with the picture
    if (const bool dark = g_dark.load(std::memory_order_relaxed); dark || heard < 1.0f) {
        std::int16_t *s = reinterpret_cast<std::int16_t *>(stream);
        for (int i = 0; i < length / 4; ++i) {
            heard = std::clamp(heard + (dark ? -1.0f / 2400.0f : 1.0f / 9600.0f), 0.0f, 1.0f);
            for (int ch = 0; ch < 2; ++ch) s[i * 2 + ch] = static_cast<std::int16_t>(static_cast<float>(s[i * 2 + ch]) * heard);
        }
    }
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// once per video frame (from pace): the dump files, and a line when the sound had to stop for lack of sound
void note_audio() {
    static std::uint64_t seen = 0, last_report = 0;
    write_audio_dumps();
    g_pushlog.add(1, 0, audio_seconds());
    const std::uint64_t dry = g_pipe->stats().dry;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (dry > seen && (!last_report || now - last_report > 5 * SDL_GetPerformanceFrequency())) {
        std::fprintf(stderr, "[audio] the sound ran dry at frame %llu (%llu times so far): the game runs slower than real time%s\n", static_cast<unsigned long long>(ps2::frames_run()),
                     static_cast<unsigned long long>(dry), g_pipe->config().stretch ? " than the sound can be stretched to" : "");
        last_report = now;
    }
    seen = dry;
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    if (g_audio && g_pipe) {
        SDL_CloseAudioDevice(g_audio);  // the device thread stops here
        g_audio = 0;
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.pushed) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->config().stretch)
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0)\n");
        g_pushlog.write();
        g_dump.close();
        g_heard.close();
    }
}

}

void poll_input() { poll(); }

bool open_window(bool fullscreen) {
    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG"), no_beep = ps2::os::env("PS2_NO_BEEP");
    g_beep_on = no_beep.empty() || no_beep == "0";
    g_pad_log = !pad_log.empty() && pad_log != "0";
    if (!script.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // Xbox controllers through XInput, not Raw Input: through Raw Input, SDL can make one rumble only once it has matched the device to
    // its XInput slot, which waits for a button press, and may not happen at all ("Controller isn't correlated yet"), so the game's
    // vibration was lost. PS2_SDL_RAWINPUT=1 keeps Raw Input.
    if (ps2::os::env("PS2_SDL_RAWINPUT") != "1") SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    // Windows: the window is measured in the screen's own pixels, whatever the display scaling (125 %, 150 %...). Without this Windows draws the finished picture larger, blurred (2026-12-29)
    if (ps2::os::env("PS2_DPI") != "0") SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    if (char *base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        SDL_free(base);
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) load_pad_script(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");  // next to the memory card, like the quick saves
    if (const std::string word = ps2::os::env("PS2_LOOK"); !word.empty()) {
        for (int i = 0; i < keymap::kLookCount; ++i)
            if (word == keymap::look_word(i) || word == std::to_string(i)) g_look = i, g_look_forced = true;
        if (!g_look_forced) std::fprintf(stderr, "[video] PS2_LOOK=%s is not crisp, crisp_edges, soft, soft_edges, sharp, sharp_edges or 0 to 5, ignored\n", word.c_str());
    }
    load_keys();
    load_game_options();
    g_fps_on = g_keys.fps == 1 || ps2::os::env("PS2_SHOW_FPS") == "1";
    g_vram_on = g_keys.vram == 1 || ps2::os::env("PS2_SHOW_VRAM") == "1";
    g_vsync_pick = g_keys.vsync < 0 ? 1 : g_keys.vsync;
    ps2::gs::gpu::set_vsync(g_vsync_pick);
    // The inner resolution: PS2_SCALE when it is set, else the 'scale' line of keys.ini (the quick menu writes it), else 1. It is read
    // when the graphics start (run_window, after this), so setting it here is in time.
    // env.txt beside keys.ini (2026-12-20, framework 6.2): one PS2_NAME=value a line ('#' starts a comment), set before the engine
    // reads them, unless the variable is set already. For testers who cannot set environment variables easily (Proton, Steam Deck,
    // the RecompLauncher): a file we send them switches a diagnostic on or a part of the drawing off, one test at a time.
    if (!g_keys_path.empty()) {
        const std::filesystem::path env_path = ps2::os::path(g_keys_path).parent_path() / "env.txt";
        if (std::FILE *f = ps2::os::open(env_path.string(), "rb")) {
            char line[512];
            std::string set;
            while (std::fgets(line, sizeof line, f)) {
                std::string t = line;
                if (const auto hash = t.find('#'); hash != std::string::npos) t.resize(hash);
                while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ' || t.back() == '\t')) t.pop_back();
                while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.erase(t.begin());
                const auto eq = t.find('=');
                if (eq == std::string::npos || t.compare(0, 4, "PS2_") != 0) continue;
                std::string name = t.substr(0, eq), value = t.substr(eq + 1);
                while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
                while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
                if (!ps2::os::env(name.c_str()).empty()) continue;
                ps2::os::set_env(name.c_str(), value);
                set += " " + name + "=" + value;
            }
            std::fclose(f);
            std::fprintf(stderr, "[env] from %s:%s\n", env_path.string().c_str(), set.empty() ? " nothing new" : set.c_str());
        }
    }
    g_scale_locked = !ps2::os::env("PS2_SCALE").empty();
    if (!g_scale_locked && g_keys.scale >= 1) {
        g_keys.scale = std::min(g_keys.scale, 4);  // (6x and 8x are gone: see Command::scale)
        ps2::os::set_env("PS2_SCALE", std::to_string(g_keys.scale));
        std::fprintf(stderr, "[video] resolution %dx from %s (scale = %d)\n", g_keys.scale, g_keys_path.c_str(), g_keys.scale);
    } else if (!g_scale_locked) {
        int lines = 0;
        const int by_screen = auto_scale(&lines), cap = std::min(auto_cap(), auto_learnt("room"));  // the default: by the screen, no higher than it learnt (auto_lower, room_second)
        const int s = std::min(by_screen, cap);
        if (cap < by_screen) std::fprintf(stderr, "[video] auto: %dx by the screen, %dx on this PC (the graphics chip did not keep up before; %s)\n", by_screen, s,
                                          auto_cap_path().string().c_str());
        g_scale_auto = true;
        ps2::os::set_env("PS2_SCALE", std::to_string(s));
        ps2::os::set_env("PS2_SCALE_AUTO", "1");
        std::fprintf(stderr, "[video] resolution %dx by the screen and the card (%d lines; scale = auto)\n", s, lines);
    }
    // The picture pace (ps2/pace.hpp): the 'pace' line of keys.ini, unless PS2_PACE is set. The runtime reads it at boot, after this.
    if (!g_keys.pace.empty() && ps2::os::env("PS2_PACE").empty()) {
        ps2::os::set_env("PS2_PACE", g_keys.pace);
        ps2::os::set_env("PS2_PACE_FROM", g_keys_path);
    }
    g_scale_now = std::clamp(std::atoi(ps2::os::env("PS2_SCALE").c_str()), 1, 8);  // (PS2_SCALE itself may still ask for more, for tests)
    g_scale_next = g_scale_now;
    ps2::set_video_scale(static_cast<std::uint32_t>(g_scale_now));
    // the 2D art filter the same way: PS2_SHARP_2D, else the 'sharp_2d' line of keys.ini, else sharp (gpu.cpp reads it at its start)
    g_sharp_locked = !ps2::os::env("PS2_SHARP_2D").empty();
    if (!g_sharp_locked && g_keys.sharp_2d >= 0) ps2::os::set_env("PS2_SHARP_2D", std::to_string(g_keys.sharp_2d));
    else if (!g_sharp_locked) ps2::os::set_env("PS2_SHARP_2D", "2");  // the default: sharpest
    g_sharp_now = ps2::os::env("PS2_SHARP_2D").empty() ? 1 : std::clamp(std::atoi(ps2::os::env("PS2_SHARP_2D").c_str()), 0, 2);
    g_sharp_next = g_sharp_locked ? g_sharp_now : (g_keys.sharp_2d >= 0 ? g_keys.sharp_2d : g_sharp_now);
    // distant textures the same way: PS2_MIN_FILTER, else the 'distant_textures' line, else normal (gpu.cpp reads it when it builds its programs)
    g_hd_locked = !ps2::os::env("PS2_HD_SCENERY").empty();   // the painted scenery made HD: PS2_HD_SCENERY, else the 'hd_scenery' line, else auto
    if (!g_hd_locked) ps2::os::set_env("PS2_HD_SCENERY", g_keys.hd_scenery < 0 ? "auto" : g_keys.hd_scenery ? "1" : "0");
    g_hd_run = g_hd_pick = ps2::os::env("PS2_HD_SCENERY") == "auto" ? -1 : ps2::os::env("PS2_HD_SCENERY") == "1";
    g_film_locked = !ps2::os::env("PS2_FILM_HD").empty();   // the films made HD: PS2_FILM_HD, else the 'film_hd' line, else off
    if (!g_film_locked && g_keys.film_hd == 1) ps2::os::set_env("PS2_FILM_HD", "1");
    g_film_run = g_film_pick = !ps2::os::env("PS2_FILM_HD").empty() && ps2::os::env("PS2_FILM_HD") != "0";
    g_world_locked = !ps2::os::env("PS2_HD_TEXTURES").empty();   // the 3D world made HD: PS2_HD_TEXTURES, else the 'hd_world' line, else off
    if (!g_world_locked && g_keys.hd_world == 1) ps2::os::set_env("PS2_HD_TEXTURES", "1");
    g_world_run = g_world_pick = ps2::os::env("PS2_HD_TEXTURES") == "1";
    g_letters_locked = !ps2::os::env("PS2_HD_LETTERS").empty();   // the letters drawn again: PS2_HD_LETTERS, else the 'hd_letters' line, else with any of the HD options
    g_letters_pick = g_keys.hd_letters;
    if (!g_letters_locked && g_letters_pick >= 0) ps2::os::set_env("PS2_HD_LETTERS", g_letters_pick == 2 ? "slim" : g_letters_pick ? "1" : "hide"), ps2::gs::gpu::set_letters(g_letters_pick);
    // 60 FPS: PS2_MID, else the 'fps60' line, else off. Not with the game at 60 Hz (the pictures in between are made for its own 50)
    if (ps2::os::env("PS2_MID").empty() && g_keys.fps60 == 1 && !sped_up()) ps2::os::set_env("PS2_MID", "60");
    g_fps60 = std::atof(ps2::os::env("PS2_MID").c_str()) >= 2;
    g_distant_locked = !ps2::os::env("PS2_MIN_FILTER").empty();
    if (!g_distant_locked && g_keys.distant >= 0) ps2::os::set_env("PS2_MIN_FILTER", g_keys.distant ? "1" : "0");
    g_distant_now = ps2::os::env("PS2_MIN_FILTER") == "1";
    g_distant_next = g_distant_locked || g_keys.distant < 0 ? g_distant_now : g_keys.distant == 1;
    // the graphics card: the 'gpu' line (the launcher's Advanced › Graphics card), unless PS2_GPU_NAME is set (gpu.cpp picks the card by it)
    if (!g_keys.gpu.empty() && ps2::os::env("PS2_GPU_NAME").empty()) ps2::os::set_env("PS2_GPU_NAME", g_keys.gpu);
    // texture detail: the 'detail' line (used at once; no line = on, the default since 22/12), unless PS2_DETAIL is set (1 on, 0 off)
    if (g_keys.detail >= 0 && ps2::os::env("PS2_DETAIL").empty()) g_detail_now = g_keys.detail == 1;
    ps2::gs::gpu::set_detail(g_detail_now);
    std::fprintf(stderr, "[video] texture detail %s\n", g_detail_now ? "on" : "off");
    // full screen: --fullscreen, else the 'fullscreen' line of keys.ini, else on (the default)
    if (!fullscreen && g_keys.fullscreen != 0) fullscreen = true;
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __APPLE__
    if (!std::getenv("PS2_SDL_RENDERER")) flags |= SDL_WINDOW_METAL;
#endif
    g_game_title = ps2::os::env("PS2_WINDOW_TITLE");
    const std::string initial_title = g_game_title.empty() ? g_speed_title : g_game_title + "   |   " + g_speed_title;
    // PS2_WINDOW_DISPLAY=<n> or <w>x<h> (tests): the window opens on that screen (SDL's numbering from 0, or the screen of that size), so a test can run on a second
    // screen while the user plays on the first (2026-12-20)
    int place = SDL_WINDOWPOS_CENTERED;
    if (const std::string d = ps2::os::env("PS2_WINDOW_DISPLAY"); !d.empty()) {
        int n = std::atoi(d.c_str());
        if (const auto x = d.find('x'); x != std::string::npos) {  // "1920x720": the screen of that size
            const int w = std::atoi(d.c_str()), h = std::atoi(d.c_str() + x + 1);
            n = -1;
            for (int i = 0; i < SDL_GetNumVideoDisplays(); ++i) {
                SDL_Rect b{};
                if (SDL_GetDisplayBounds(i, &b) == 0 && b.w == w && b.h == h) n = i;
            }
        }
        SDL_Rect r{};
        if (n >= 0 && n < SDL_GetNumVideoDisplays() && SDL_GetDisplayBounds(n, &r) == 0) {
            place = static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(n));
            std::fprintf(stderr, "[window] on screen %d (%s, %dx%d at %d,%d) (PS2_WINDOW_DISPLAY)\n", n, SDL_GetDisplayName(n) ? SDL_GetDisplayName(n) : "?", r.w, r.h, r.x, r.y);
        }
    }
    // a test window (PS2_WINDOW_DISPLAY) does not take the focus from the game the user plays on another screen
    const bool test_window = !ps2::os::env("PS2_WINDOW_DISPLAY").empty();
    if (test_window) SDL_SetHint("SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN", "1");  // SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN (SDL 2.0.22)
    // PS2_WINDOW_SIZE=<w>x<h> (tests): the window's size, e.g. 1920x1080 to see the picture as on a 1080p screen (it may be bigger than the screen it is on)
    int win_w = ps2::g_options.widescreen && ps2::g_options.wide_10 ? 1152 : ps2::g_options.widescreen || ps2::g_options.stretch ? 1280 : 960, win_h = 720;
    if (const std::string sz = ps2::os::env("PS2_WINDOW_SIZE"); !sz.empty())
        if (const auto x = sz.find('x'); x != std::string::npos && std::atoi(sz.c_str()) >= 320 && std::atoi(sz.c_str() + x + 1) >= 240) {
            win_w = std::atoi(sz.c_str());
            win_h = std::atoi(sz.c_str() + x + 1);
        }
#ifdef _WIN32
    if (float dpi = 0; ps2::os::env("PS2_WINDOW_SIZE").empty() && ps2::os::env("PS2_DPI") != "0" && SDL_GetDisplayDPI(0, &dpi, nullptr, nullptr) == 0 && dpi > 96 && dpi <= 480)
        win_w = static_cast<int>(win_w * dpi / 96), win_h = static_cast<int>(win_h * dpi / 96);   // (the window looks as large as before: its size is in the screen's pixels now)
#endif
    // PS2_WINDOW_HIDDEN=1: a window that is never shown, for the launcher's comparison pictures (PS2_PRESENT_SHOT of a quick save with each option)
    const bool hidden = ps2::os::env("PS2_WINDOW_HIDDEN") == "1";
    if (hidden) flags = (flags & ~static_cast<Uint32>(SDL_WINDOW_FULLSCREEN_DESKTOP)) | SDL_WINDOW_HIDDEN;
    g_window = SDL_CreateWindow(initial_title.c_str(), place, place, win_w, win_h, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    if (!hidden) SDL_ShowWindow(g_window);
    if (!test_window && !hidden) SDL_RaiseWindow(g_window);
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        if (!hidden) ShowWindow(static_cast<HWND>(wm_info.info.win.window), test_window ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
        if (!test_window && !hidden) SetForegroundWindow(static_cast<HWND>(wm_info.info.win.window));
        // the game's icon on the window and its taskbar button: PS2_WINDOW_ICON=<.ico> (the launcher passes the game's own; the program
        // built on the player's PC has no icon of its own)
        const std::string icon = ps2::os::env("PS2_WINDOW_ICON");
        if (!icon.empty()) {
            const std::wstring wicon = ps2::os::path(icon).wstring();
            const HWND hwnd = static_cast<HWND>(wm_info.info.win.window);
            for (const int big : {1, 0}) {
                const int side = GetSystemMetrics(big ? SM_CXICON : SM_CXSMICON);
                if (HANDLE h = LoadImageW(nullptr, wicon.c_str(), IMAGE_ICON, side, side, LR_LOADFROMFILE))
                    SendMessageW(hwnd, WM_SETICON, big ? ICON_BIG : ICON_SMALL, reinterpret_cast<LPARAM>(h));
            }
        }
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    // PS2_AUDIO_STRETCH=0 plays the sound as it comes (silence where it runs short); PS2_AUDIO_STRETCH_MAX=<ratio> changes the limit
    static ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    config.stretch = stretch != "0";
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    want.callback = audio_callback;
    g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_audio) {
        // SDL converts the 48000 Hz stereo queue to whatever the device itself runs at
        SDL_AudioSpec device{};
        char *name = nullptr;
        if (SDL_GetDefaultAudioInfo(&name, &device, 0) == 0)
            std::fprintf(stderr, "[audio] sound device %s (%s): %d Hz, %d channels; the game's sound is 48000 Hz stereo\n", name ? name : "?",
                         SDL_GetCurrentAudioDriver(), device.freq, device.channels);
        SDL_free(name);
        const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
        if (!dump.empty() && g_dump.open(dump)) {
            g_pipe->device_tap.on = true;
            std::fprintf(stderr, "[audio] writing the sound that goes to the device to %s\n", dump.c_str());
        }
        const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
        if (!heard.empty() && g_heard.open(heard)) {
            g_pipe->heard_tap.on = true;
            std::fprintf(stderr, "[audio] writing what the speaker plays (silence included) to %s\n", heard.c_str());
        }
        std::fprintf(stderr, "[audio] %s\n", config.stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                          : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
        SDL_PauseAudioDevice(g_audio, 0);
        ps2::set_audio_sink(queue_audio);
    } else {
        std::fprintf(stderr, "[audio] no sound device: %s\n", SDL_GetError());
    }
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) open_pad(i);
    SDL_ShowCursor(SDL_DISABLE);  // no pointer over the game (the title bar and the window's edge still show it)
    g_notice_text = kStartNotice;
    std::fprintf(stderr, "[menu] the quick menu: F1%s on the keyboard, or L3 + R3 (both sticks pressed in) on a controller\n",
                 g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    apply_mouse_mode();
    return true;
}

#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    {
        const ps2::hitch::PresentStage &stage = ps2::hitch::present_stage();
        const char *where = stage.name.load(std::memory_order_acquire);
        if (where)
            std::fprintf(stderr, "[watchdog] the window thread has been in \"%s\" for %.1f s\n", where,
                         static_cast<double>(ps2::hitch::now_ns() - stage.since_ns.load(std::memory_order_relaxed)) / 1e9);
        else
            std::fprintf(stderr, "[watchdog] the window thread is not in the hand-over of a picture to the screen\n");
        const char *loop = g_window_stage.load(std::memory_order_acquire);
        if (loop)
            std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                         static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
        if (g_card.state.load() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    }
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (g_menu_hold.load()) since = now;  // the game waits for the quick menu: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif

int run_window(const std::function<int()> &emulate) {
    ps2::init_graphics();
    g_gpu_present = attach_gpu();
    if (g_world_run && g_hd_run == 0 && ps2::os::env("PS2_GPU_INTEGRATED") != "1") g_hd_run = g_hd_pick = 1;   // (the 3D world brings the scenery along: gpu.cpp init_made)
    std::fprintf(stderr, "[window] %s\n", g_gpu_present ? "presenting through WebGPU" : "presenting through SDL");
    // The FPS box is green while the game keeps its own pace: 20 ms at 50 Hz (PAL), 16.7 at 60 (framework.md 4.1)
    ::host_frametime_set_target_ms(1000.0f / static_cast<float>(ps2::refresh_rate()));
    {  // The game at 50 Hz on a 60 Hz screen repeats one picture in five: motion judders even when the game keeps up (a Steam Deck,
       // 2026-12-16). Said once at the start; screens of 100 Hz and more (often with a variable refresh) are left alone.
        SDL_DisplayMode mode{};
        const int display = g_window ? SDL_GetWindowDisplayIndex(g_window) : 0;
        if (SDL_GetCurrentDisplayMode(display < 0 ? 0 : display, &mode) == 0 && mode.refresh_rate > 0) {
            const int game = static_cast<int>(ps2::refresh_rate());
            // Under gamescope (the Steam Deck, Steam's Big Picture on Linux) the game sees the panel's own mode (90 Hz on a Deck OLED),
            // not the rate the Deck's own setting runs it at: the King had it at 50 Hz and was still told to set 50 (2026-12-20). There
            // the rate cannot be known, so it is said as such and there is no note. (Proton passes the Linux environment to the game.)
            const bool gamescope = !ps2::os::env("GAMESCOPE_WAYLAND_DISPLAY").empty() || ps2::os::env("SteamDeck") == "1";
            if (gamescope)
                std::fprintf(stderr, "[video] the screen reports %d Hz, the game runs at %d Hz; under gamescope (Steam Deck) the screen's real rate is the one "
                             "set in the Deck's own menu and cannot be seen from here, so no note about it\n", mode.refresh_rate, game);
            else
                std::fprintf(stderr, "[video] the screen refreshes at %d Hz, the game at %d Hz\n", mode.refresh_rate, game);
            // Said there once and never again (28/12: "FPS is not smooth at all even on the steam deck preset"; the King, who had it at 50 already, was told at every start)
            if (std::error_code ec; ps2::os::env("SteamDeck") == "1" && game == 50 && g_keys.refresh_note != 0 && !std::getenv("PS2_MID") && !std::filesystem::exists(auto_cap_path().parent_path() / "deck_note.txt", ec)) {
                if (std::FILE *f = ps2::os::open((auto_cap_path().parent_path() / "deck_note.txt").string(), "wb")) std::fputs("The note about the Steam Deck's screen at 50 Hz was shown.\n", f), std::fclose(f);
                g_note_text = keymap::tr("Steam Deck: for the smoothest motion, set the screen to 50 Hz (the ... button, Performance)", "Steam Deck: para o movimento mais fluido, p\xC3\xB5" "e o ecr\xC3\xA3 a 50 Hz (bot\xC3\xA3o ..., Desempenho)");
                g_note_until = SDL_GetTicks() + 12000;
                menu_paint(false);
            }
            if (!gamescope && game == 50 && mode.refresh_rate >= 55 && mode.refresh_rate < 100 && g_keys.refresh_note != 0 && !std::getenv("PS2_MID")) {   // (off: keys.ini refresh_note)
                // A 60 Hz screen (55-65): 60 Hz in the launcher fits it. Another (a Steam Deck OLED at 90, a 75 Hz monitor): 60 Hz does not
                // fit it either, the screen at 50 Hz does (the King's Deck, 2026-12-17).
                const bool sixty = mode.refresh_rate <= 65;
                std::fprintf(stderr, "[video] 50 Hz on a %d Hz screen: some pictures are shown longer than others, motion is uneven; %s makes "
                             "it even\n", mode.refresh_rate, sixty ? "60 Hz in the launcher, or the screen at 50 Hz," : "the screen at 50 Hz");
                const std::string hz = std::to_string(mode.refresh_rate);
                if (sixty && ps2::os::env("PS2_GPU_INTEGRATED") != "1")   // (a card of its own: new pictures in between, at the game's own speed)
                    g_note_text = trf("Your screen is %s Hz: for smoother motion, turn on 60 FPS (F1 \xE2\x80\xBA Display)",
                                      "O teu ecr\xC3\xA3 \xC3\xA9 de %s Hz: para movimento mais fluido, liga os 60 FPS (F1 \xE2\x80\xBA Ecr\xC3\xA3)", hz);
                else if (sixty)
                    g_note_text = trf("Your screen is %s Hz: for smoother motion, choose 60 Hz in the launcher (the game runs faster)",
                                      "O teu ecr\xC3\xA3 \xC3\xA9 de %s Hz: para movimento mais fluido, escolhe 60 Hz no launcher (o jogo corre mais depressa)", hz);
                else
                    g_note_text = trf("Your screen is %s Hz: for smoother motion, set the screen to 50 Hz",
                                      "O teu ecr\xC3\xA3 \xC3\xA9 de %s Hz: para movimento mais fluido, p\xC3\xB5" "e o ecr\xC3\xA3 a 50 Hz", hz);
                g_note_until = SDL_GetTicks() + 8000;
                menu_paint(false);
            }
        }
    }
    if (!g_gpu_present && !create_renderer()) return 1;
    // The game was given the graphics chip inside the processor though a dedicated card is there (gpu.cpp: a laptop whose Windows or
    // NVIDIA settings send the game to the integrated chip; issue #3, a GTX 1050 laptop): one note at the start, the way out in it.
    if (const std::string other = ps2::os::env("PS2_GPU_DEDICATED_IDLE"); !other.empty()) {
        g_note_text = trf("The game is on the graphics inside the processor; %s is faster: choose it in the launcher \xE2\x80\xBA Advanced \xE2\x80\xBA Graphics card",
                          "O jogo est\xC3\xA1 na gr\xC3\xA1" "fica do processador; a %s \xC3\xA9 mais r\xC3\xA1pida: escolhe-a no launcher \xE2\x80\xBA Avan\xC3\xA7" "ado \xE2\x80\xBA Placa gr\xC3\xA1" "fica", other);
        g_note_until = SDL_GetTicks() + 10000;
        menu_paint(false);
    }
    if (const std::string said = ps2::os::env("PS2_START_NOTE"); !said.empty()) {   // the launcher's, when its own window is not seen (RecompLauncher's Big Picture mode): it changed the preset
        g_note_text = said;
        g_note_until = SDL_GetTicks() + 10000;
        menu_paint(false);
    }
    const bool threads = !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
#ifdef PS2_GPU
    if (const std::string want = ps2::os::env("PS2_PREPARE"); threads && g_gpu_present && want != "0" && ps2::g_options.load_state_path.empty()) {
        g_wait = 1, g_wait_seen = WaitSeen{};
        g_wait_seen.since = SDL_GetTicks();
        ps2::gs::gpu::set_hurry(true);   // (the game itself is held in prepare_step, from its first picture on: the screen is laid over one)
    }
#endif
    if (!threads) {
        ps2::g_options.on_vblank = on_vblank;
        // The game runs on this thread, so while it waits for a live translation (15 to 35 s) it must still take the window's messages, or
        // Windows marks the window "not responding" and ends the program when it is clicked (ee_live.cpp, while_pumping).
        ps2::g_options.keep_alive = [] { poll(); };
        const int result = emulate();
        finish_audio();
#ifdef __APPLE__
        destroy_metal_view();
#endif
        return result;
    }
    ps2::g_options.on_vblank = [] {
        stall::beat();
        const bool hidden = scene_dark(false);
        const auto t0 = WaitLog::Clock::now();
        if (!hidden) ps2::post_present();
        const auto t1 = WaitLog::Clock::now();
#ifdef PS2_GPU
        ps2::gs::gpu::note_emulation_wait(std::chrono::duration<double, std::milli>(t1 - t0).count());
#endif
        pace();
        hold_for_menu();
#ifdef PS2_GPU
        static const bool pads_first = ps2::os::env("PS2_PADS_FIRST") == "1";
        ps2::gs::gpu::note_buttons(ps2::frames_run(), ps2::pads_read_at(pads_first));
#endif
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a frame of the emulation thread that took long, and what it waited for (docs/hitches.md)
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            ps2::hitch::stacks_watch(1);
            if (frame_ms > ps2::hitch::threshold_ms()) {
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: waited for the window thread %.1f ms, for the sound %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(ps2::frames_run()), frame_ms, std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), cpu - last_cpu, queued_ms());
                ps2::hitch::stacks_tell(1, frame_ms);
            }
            last = now;
            last_cpu = cpu;
        }
        if (g_frame_log.file)
            g_frame_log.frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), queued_ms());
        if (g_waits.on) {
            g_waits.post += std::chrono::duration<double, std::milli>(t1 - t0).count();
            g_waits.sound += WaitLog::ms(t1);
            g_waits.emulation_frame();
        }
    };
#ifdef PS2_GPU
    if (ps2::os::env("PS2_PADS_FIRST") != "1") ps2::gs::gpu::set_while_waiting(poll_buttons);
#endif
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread(ps2::run_vu_thread).detach();
    }
#ifdef __linux__
    if (!std::getenv("PS2_NO_WATCHDOG")) std::thread(watchdog).detach();
#endif
    std::atomic<bool> done{false};
    int result = 0;
    stall::start_watch();
    ps2::host::BigStackThread emulation([&] {
        stall::this_is_the_emulation_thread();
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> copy = show_pixels, none;
    while (!done.load()) {
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
            const auto p0 = WaitLog::Clock::now();
            poll();
            const double p_ms = WaitLog::ms(p0);
            if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
        } else {
            poll();
        }
        curtain_tick();
        window_stage("drawing the pictures of the emulation (render_pending)");
        if (!g_waits.on) {
            if (ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle) {
                window_stage("waiting for the emulation to post work (wait_render_work)");
                ps2::wait_render_work(2);
            }
            continue;
        }
        const auto t0 = WaitLog::Clock::now();
        const bool idle = ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle;
        const auto t1 = WaitLog::Clock::now();
        if (idle) {
            window_stage("waiting for the emulation to post work (wait_render_work)");
            ps2::wait_render_work(4);
        }
        g_waits.working.store(g_waits.working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
        if (idle) g_waits.idle.store(g_waits.idle.load() + WaitLog::ms(t1));
    }
    emulation.join();
    ps2::hitch::stacks_end();
    ps2::flush_memory_card();
    finish_audio();
#ifdef __APPLE__
    destroy_metal_view();
#endif
    if (g_card.state.load() == 0) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    std::fflush(nullptr);
    std::_Exit(result);
}
