#pragma once

// The keyboard and mouse layout of a window run (docs/keys.md): which key or mouse button works which button of the console's
// controller, the key file the player can edit (keys.ini), and the key card (the quick menu's Keys entry) made from what is in force.

#include <cstdint>
#include <string>
#include <vector>

namespace keymap {

// The language of the quick menu and the key card (five from 2026-12-20): 0 English, 1 Portuguese, 2 French, 3 Spanish, 4 German. From
// PS2_LANG (the launcher sets it to its own language) or keys.ini "language". tr(en, pt) picks the text (UTF-8); for French, Spanish
// and German it looks the English text up in the engine's table (host/lang.inc) and in the game's (PS2_LANG_FILE: lines of English,
// French, Spanish and German separated by tabs), and keeps the English when neither has it.
constexpr int kLanguageCount = 7;   // (27/12: Japanese)
int language();
bool portuguese();                     // language() == 1
void set_language(int lang);           // the quick menu's flags (and keys.ini "language"): the menu and the key card change at once
const char *tr(const char *en, const char *pt);
const char *language_code(int lang);   // "en", "pt", "fr", "es", "de", "it"
const char *language_name(int lang);   // in its own language: "Fran\xC3\xA7" "ais"
int language_of(const std::string &code);   // "fr", "french", "fran\xC3\xA7" "ais"...: 2; -1 when none
bool decimal_comma();                  // 0,7 rather than 0.7 (all but English)
inline void set_portuguese(bool pt) { set_language(pt ? 1 : 0); }

// What a key can do. The first 16 are the pad's buttons in the order of the controller layout in window.cpp.
enum Action {
    DpadUp, DpadDown, DpadLeft, DpadRight,
    LeftUp, LeftDown, LeftLeft, LeftRight,      // left stick, pushed all the way
    RightUp, RightDown, RightLeft, RightRight,  // right stick, pushed all the way
    Cross, Circle, Square, Triangle,
    L1, R1, L2, R2, L3, R3,
    Start, Select,
    Roll,  // while held, the direction keys of the left stick push the right stick as well (God of War's evade roll)
    Rage,  // L3 and R3 pressed together, which one key can do and two keys can hardly
    Help,  // a key for the key card (none by default; the quick menu's Keys entry shows it)
    Menu,  // another key for the quick menu (none by default; F1 always opens it), host/quickmenu.cpp
    ActionCount
};

// An input is a number: a keyboard scancode (SDL's, below 512: the key by its place on the keyboard), or one of these.
constexpr int kMouseLeft = 1000, kMouseMiddle = 1001, kMouseRight = 1002, kMouseX1 = 1003, kMouseX2 = 1004;
constexpr int kWheelUp = 1010, kWheelDown = 1011;

struct Config {
    std::vector<int> inputs[ActionCount];
    int mouse_stick = 0;       // 0 the mouse moves no stick, 1 it pushes the left stick, 2 the right stick
    double mouse_speed = 1.0;  // 0.1 to 10
    int mouse_invert = 0;      // 0 none, 1 left-right, 2 up-down, 3 both
    double mouse_deadzone = 0; // 0 to 0.9: how far the stick jumps out as soon as the mouse moves
    int look = -1;             // the picture look (F2) written in keys.ini, -1 when the file has no 'look' line
    int scale = 0;             // the inner resolution (1, 2, 3, 4 or 6 times the console's) used at the next start, 0 when the file has no 'scale' line
    int taa = -1;              // temporal anti-aliasing (the quick menu's Anti-aliasing): 1 on, 0 off, -1 when the file has no 'taa' line
    int smaa = -1;             // SMAA (the quick menu's Anti-aliasing): 1 on, 0 off, -1 when the file has no 'smaa' line
    int volume = -1;           // the game's sound volume in percent (0 to 100, the quick menu's Volume), -1 when the file has no 'volume' line
    int speed = -1;            // the game speed at the start (1, 2 or 4: the quick menu's Game speed, F6, the launcher), -1 no line (1x)
    int nintendo = -1;         // a Nintendo controller's buttons: 0 by their places (B, at the bottom, confirms), else as in the game's Switch version (A does)
    int refresh_note = -1;     // the note at the start on a 60 Hz screen with the game at 50 Hz: 0 off (launcher, Advanced), else on
    int fps = -1;              // the speed box (frames a second and time a frame) in the corner: 1 on, 0 off, -1 no line (off)
    int vram = -1;             // the video memory line in the corner (under the speed box when it is on): 1 on, 0 off, -1 no line (off)
    int hdr_white = -1, hdr_limit = -1;   // with HDR: how bright white is (50 to 300 percent of the screen's, -1: 100); the most the screen can show (percent of its white, 0 or -1: not known)
    int hdr = -1;              // light above white on an HDR screen, how far, in percent of white (at the next start); 0 off, -1 no line (off)
    int vsync = -1;            // whole pictures only on the screen: 2 always, 1 auto, 0 off, -1 no line (auto)
    int fullscreen = -1;       // full screen at the start (F11 and the quick menu write it): 1 on, 0 off, -1 when the file has no line (on)
    int sharp_2d = -1;         // how upscaled 2D art is filtered (0 soft, 1 sharp, 2 sharpest) at the next start, -1 when the file has no line
    int shape = -1;            // the picture shape (F3): 0 4:3, 1 16:9, 2 stretch to the window, 3 16:10; -1 no line
    int language = -1;         // the language of the quick menu and the key card: 0 en, 1 pt, 2 fr, 3 es, 4 de; -1 when the file has no line (PS2_LANG)
    int detail = -1;           // texture detail (the last step sharpens the textures' own detail, blit.wgsl detail_look): 1 on, 0 off, -1 no line (on, since 22/12)
    int hd_scenery = -1;       // the painted scenery made HD on this PC (at the next start): 1 on, 0 off, -1 auto (on unless integrated graphics)
    int fps60 = -1;            // pictures in between the game's own, up to 60 a second (used at once): 1 on, 0 off, -1 no line (off)
    int hd_world = -1;         // the textures of the 3D world made HD on this PC while playing (at the next start): 1 on, 0 off, -1 no line (off)
    int film_hd = -1;          // the films made HD on this PC while they play (at the next start): 1 on, 0 off, -1 no line (off)
    int mods = -1;             // the mods the player switched on in the launcher (PS2_MODS), shown at once: 1 on, 0 off, -1 nothing said (off: the launcher starts the game without them)
    int hd_letters = -1;       // the game's letters drawn again (a game that comes with them), used at once: 1 on, 2 in their other design (slim), 0 off, -1 auto (with any of the HD options)
    int deck = -1;             // the Steam Deck preset is the one chosen ('preset = deck'): 1 yes, 0 no, -1 no line (yes on a Steam Deck)
    int distant = -1;          // distant textures smoothed (gs.wgsl MIN_FILTER, at the next start): 1 smooth, 0 normal, -1 no line (normal)
    int icons = -1;            // the button icons of the game's prompts: 0 PlayStation, 1 Xbox, 2 Nintendo, 3 the keyboard's keys, -1 auto (what is being played with: the controller's kind, or the keyboard)
    std::string gpu;           // the graphics card (the launcher's Advanced › Graphics card): its name, "" or "auto" for the fastest one
    std::string pace;          // the picture pace ('30', '60', 'off', ...; ps2/pace.hpp) used at the next start, "" when the file has no 'pace' line
};

// The picture looks the F2 key goes through. The number is also the video option bits (ps2/video.hpp): bit 0 smooth edges, bit 1 soft, bit 2 sharp (look 4: cubic enlargement + light sharpening; look 5 = sharp + smooth edges).
constexpr int kLookCount = 6;
constexpr int kDefaultLook = 5;
const char *look_name(int look);           // "Soft + smooth edges", for the title and the key card
const char *look_word(int look);           // the word written in keys.ini
std::uint32_t look_options(int look);      // the video option bits of a look (ps2/video.hpp): the look's number
// keys.ini text with its 'look' line set to `look` (other lines untouched; the line is added at the end when missing)
std::string with_look(const std::string &file_text, int look);
// the same for the 'scale' line (the quick menu's resolution, used when the game starts the next time)
std::string with_scale(const std::string &file_text, int scale);
// the same for the 'taa' line (temporal anti-aliasing, used at once)
std::string with_taa(const std::string &file_text, bool on);
// the same for the 'smaa' line (SMAA anti-aliasing, used at once) and the 'volume' line (percent)
std::string with_smaa(const std::string &file_text, bool on);
std::string with_volume(const std::string &file_text, int percent);
std::string with_speed(const std::string &file_text, int speed);
// the same for the 'fullscreen' line (full screen at the start)
std::string with_fullscreen(const std::string &file_text, bool on);
std::string with_fps(const std::string &file_text, bool on);
std::string with_vram(const std::string &file_text, bool on);
std::string with_hdr(const std::string &file_text, int percent);   // (0 off)
std::string with_hdr_white(const std::string &file_text, int percent);
std::string with_hdr_limit(const std::string &file_text, int percent);   // (0 off)
std::string with_vsync(const std::string &file_text, int how);
// the 'detail' line (texture detail, used at once) and the 'distant_textures' line (smooth or normal, used at the next start)
std::string with_detail(const std::string &file_text, bool on);
std::string with_nintendo(const std::string &file_text, bool on);  // the 'nintendo_layout' line
std::string with_distant(const std::string &file_text, bool smooth);
std::string with_hd_scenery(const std::string &file_text, int pick);
std::string with_fps60(const std::string &file_text, bool on);     // the 'fps60' line (60 FPS, used at once)
std::string with_hd_world(const std::string &file_text, bool on);  // the 'hd_world' line (HD 3D world, used at the next start)
std::string with_film_hd(const std::string &file_text, bool on);   // the 'film_hd' line (HD films, used at the next start)
std::string with_mods(const std::string &file_text, bool on);   // the 'mods' line (the pictures of the mods shown, used at once)
std::string with_hd_letters(const std::string &file_text, int pick);   // the 'hd_letters' line (HD letters, used at once): 1 on, 2 slim, 0 off, -1 auto
std::string with_deck(const std::string &file_text, bool on);      // the 'preset' line: deck, or none (the other presets are what the lines of the picture say)
// any "name = value" line (the game options of the quick menu: "cheat_ap2 = on", "albhed_subtitles = off"), the name compared squashed
std::string with_setting(const std::string &file_text, const std::string &name, const std::string &value);
// the same for the 'language' line (pt or en: the quick menu and the key card; the launcher reads it too)
std::string with_language(const std::string &file_text, int lang);
// the same for the 'icons' line (auto, playstation, xbox or nintendo: the game's button icons; the launcher reads and writes it too)
std::string with_icons(const std::string &file_text, int icons);
const char *icons_word(int icons);  // "auto", "playstation", "xbox", "nintendo", "keyboard"
// What is on a key, short enough for a picture of the key: "F", "Esc", "Ctrl", "Num\n4" (two lines), the letters as they are on the player's own keyboard (a French or a German one
// has other letters in some places), or a sign to be drawn: "@enter", "@back", "@space", "@shift", "@up", "@down", "@left", "@right", "@lmb", "@mmb", "@rmb", "@wup", "@wdn".
std::string key_label(int input);
// the same for the 'sharp_2d' line (the quick menu's 2D art filter, used when the game starts the next time)
std::string with_sharp_2d(const std::string &file_text, int sharp);
const char *sharp_2d_word(int sharp);  // "soft", "sharp", "sharpest"
// The picture shapes F3 goes through: the console's 4:3, 16:9 and 16:10 (drawn wider, for a game with a widescreen patch; else stretched to it), or the whole window.
constexpr int kShapeCount = 4;   // 4:3, 16:9, stretch, 16:10
constexpr int kShapeOrder[kShapeCount] = {0, 1, 3, 2};   // as F3 and the menus go through them
const char *shape_name(int shape);  // "4:3", "16:9", "Stretch to window", "16:10"
const char *shape_word(int shape);  // the word written in keys.ini: 4:3, 16:9, stretch, 16:10
// the same for the 'shape' line (F3 and the quick menu write it; used at once)
std::string with_shape(const std::string &file_text, int shape);

const char *action_name(int action);  // the word used in keys.ini

// The quick menu's "Change keys" page (docs/keys.md): one line for every button of the controller and for roll and rage, in the order of
// keys.ini (the actions 0 to kChangeableCount - 1; help and menu are left to the file).
// Final Fantasy X: roll and rage (God of War) are not shown and have no key by default.
constexpr int kChangeableCount = Roll;
const char *action_label(int action);                      // "Cross (A): confirm, talk", "Left stick Up: move"
std::string keys_text(const Config &config, int action);   // "Left Mouse", "Space, Enter, Keypad Enter", "none"
// keys.ini text with the line of `action` set to the keys in `config` (other lines, comments included, untouched; the line is added at the end when missing)
std::string with_inputs(const std::string &file_text, int action, const std::vector<int> &inputs);
// Gives `input` (a key or mouse button) to `action`, which loses the keys it had. A button that already had `input` swaps: it gets the keys
// `action` had. Returns false and a reason in `message` when the input belongs to the program. Otherwise `message` says what happened and
// `changed` holds every action whose keys are different now (the one asked for first).
bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message);
// The keys of the controller's buttons, roll and rage back to the defaults (the mouse and picture lines are not touched). `changed` as above.
void restore_default_inputs(Config &config, std::vector<int> &changed);
Config defaults();

// Reads the text of a key file on top of `config` (which starts as defaults()). Every problem becomes a line in `problems`; the
// line it is about is ignored, the rest still counts.
void parse(const std::string &text, Config &config, std::vector<std::string> &problems);

std::string input_name(int input);              // "Left Shift", "Left Mouse"
std::string default_file_text();                // keys.ini as written on the first start
std::string card_text(const Config &config);    // the lines of the key card
// the program's own keys cannot be given to the game: F1, F2, F5, F8, F9, F11
bool is_reserved(int input);

}  // namespace keymap
