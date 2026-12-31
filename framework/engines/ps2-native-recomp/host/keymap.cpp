#include "keymap.hpp"

#include "ps2/pace.hpp"
#include "ps2/os.hpp"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <map>

namespace keymap {
namespace {

struct Info {
    const char *name;     // the word in keys.ini
    const char *comment;  // the line in keys.ini
};

// One row for every Action, in the order of the enum.
constexpr Info kInfo[ActionCount] = {
    {"dpad_up", "D-pad: move and the menus"},
    {"dpad_down", ""},
    {"dpad_left", ""},
    {"dpad_right", ""},
    {"left_up", "left stick: move (all the way in one direction; two keys make a diagonal)"},
    {"left_down", ""},
    {"left_left", ""},
    {"left_right", ""},
    {"right_up", "right stick: Final Fantasy X does not use it"},
    {"right_down", ""},
    {"right_left", ""},
    {"right_right", ""},
    {"cross", "the four buttons on the right: cross (A) confirm and talk, circle (B) cancel and, held, walk, square (X), triangle (Y) the menu and, in battle, defend (with the Japanese disc the keys of cross confirm and those of circle cancel too)"},
    {"circle", ""},
    {"square", ""},
    {"triangle", ""},
    {"l1", "the shoulder buttons: L1 and R1 switch characters, L2 and R2 scroll the menus"},
    {"r1", ""},
    {"l2", ""},
    {"r2", ""},
    {"l3", "the sticks pressed in (both on a controller: the quick menu)"},
    {"r3", ""},
    {"start", "Start pauses; Select zooms the Sphere Grid"},
    {"select", ""},
    {"roll", "roll (God of War; not used by Final Fantasy X): while it is held, the walk keys push the right stick as well"},
    {"rage", "one key that presses L3 and R3 together (God of War; not used by Final Fantasy X)"},
    {"help", "a key that shows the key card at once (none by default: F1 opens the quick menu, whose Keys entry shows the card)"},
    {"menu", "another key for the quick menu (none by default: F1 opens it; on a controller: L3 + R3, both sticks pressed in)"},
};

constexpr int kScancodes = SDL_NUM_SCANCODES;

std::string squash(const std::string &text) {
    std::string out;
    for (unsigned char c : text)
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    return out;
}

std::string trim(const std::string &s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// every name a key or mouse button may be written with, squashed (lower case, letters and digits only) -> input
const std::map<std::string, int> &names() {
    static const std::map<std::string, int> table = [] {
        std::map<std::string, int> t;
        for (int sc = 1; sc < kScancodes; ++sc) {
            const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
            if (name && *name && !squash(name).empty()) t.emplace(squash(name), sc);
        }
        const auto add = [&](const char *name, int input) { t[squash(name)] = input; };
        add("Ctrl", SDL_SCANCODE_LCTRL), add("Control", SDL_SCANCODE_LCTRL), add("Strg", SDL_SCANCODE_LCTRL);
        add("LCtrl", SDL_SCANCODE_LCTRL), add("RCtrl", SDL_SCANCODE_RCTRL);
        add("Shift", SDL_SCANCODE_LSHIFT), add("LShift", SDL_SCANCODE_LSHIFT), add("RShift", SDL_SCANCODE_RSHIFT);
        add("Alt", SDL_SCANCODE_LALT), add("LAlt", SDL_SCANCODE_LALT), add("RAlt", SDL_SCANCODE_RALT);
        add("Enter", SDL_SCANCODE_RETURN), add("Esc", SDL_SCANCODE_ESCAPE), add("Leertaste", SDL_SCANCODE_SPACE);
        add("KPEnter", SDL_SCANCODE_KP_ENTER), add("NumEnter", SDL_SCANCODE_KP_ENTER), add("NumpadEnter", SDL_SCANCODE_KP_ENTER);
        add("Del", SDL_SCANCODE_DELETE), add("Ins", SDL_SCANCODE_INSERT), add("PgUp", SDL_SCANCODE_PAGEUP), add("PgDn", SDL_SCANCODE_PAGEDOWN);
        add("Caps", SDL_SCANCODE_CAPSLOCK), add("Comma", SDL_SCANCODE_COMMA), add("Period", SDL_SCANCODE_PERIOD);
        add("Semicolon", SDL_SCANCODE_SEMICOLON), add("Minus", SDL_SCANCODE_MINUS), add("Plus", SDL_SCANCODE_EQUALS);
        add("Left Mouse", kMouseLeft), add("LMB", kMouseLeft), add("Mouse1", kMouseLeft), add("MouseLeft", kMouseLeft);
        add("Right Mouse", kMouseRight), add("RMB", kMouseRight), add("Mouse2", kMouseRight), add("MouseRight", kMouseRight);
        add("Middle Mouse", kMouseMiddle), add("MMB", kMouseMiddle), add("Mouse3", kMouseMiddle), add("MouseMiddle", kMouseMiddle);
        add("Wheel Click", kMouseMiddle);
        add("Mouse X1", kMouseX1), add("Mouse4", kMouseX1), add("MouseBack", kMouseX1), add("Mouse Side 1", kMouseX1);
        add("Mouse X2", kMouseX2), add("Mouse5", kMouseX2), add("MouseForward", kMouseX2), add("Mouse Side 2", kMouseX2);
        add("Wheel Up", kWheelUp), add("Mouse Wheel Up", kWheelUp), add("Wheel Down", kWheelDown), add("Mouse Wheel Down", kWheelDown);
        return t;
    }();
    return table;
}

bool lookup(const std::string &text, int &input) {
    const std::string key = squash(text);
    if (key.empty()) return false;
    const auto it = names().find(key);
    if (it == names().end()) {
        // "key 123": a key by its SDL scancode number, which is how keys.ini holds a key that has no name (written by the quick menu's Change keys)
        if (key.size() > 3 && key.size() <= 6 && key.compare(0, 3, "key") == 0 && std::all_of(key.begin() + 3, key.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
            const int number = std::atoi(key.c_str() + 3);
            if (number > 0 && number < kScancodes) {
                input = number;
                return true;
            }
        }
        return false;
    }
    input = it->second;
    return true;
}

}  // namespace

static int g_language = -1;  // set_language: 0 English .. 5 Italian; -1: PS2_LANG decides

int language_of(const std::string &code) {
    std::string v;
    for (char ch : code) v += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    static const char *const kCodes[kLanguageCount] = {"en", "pt", "fr", "es", "de", "it", "ja"};
    static const char *const kWords[kLanguageCount] = {"english", "portugu", "fran", "espa", "deutsch", "ital", "\xE6\x97\xA5\xE6\x9C\xAC"};
    for (int l = 0; l < kLanguageCount; ++l)
        if (v.rfind(kCodes[l], 0) == 0 || v.rfind(kWords[l], 0) == 0) return l;
    if (v.rfind("french", 0) == 0) return 2;
    if (v.rfind("spanish", 0) == 0) return 3;
    if (v.rfind("german", 0) == 0) return 4;
    if (v.rfind("japan", 0) == 0) return 6;
    return -1;
}
int language() {
    static const int from_env = [] {
        const char *v = std::getenv("PS2_LANG");
        const int l = v ? language_of(v) : -1;
        return l < 0 ? 0 : l;
    }();
    return g_language < 0 ? from_env : g_language;
}
bool portuguese() { return language() == 1; }
bool decimal_comma() { return language() != 0 && language() != 6; }   // (Japanese writes 0.7 as English does)
void set_language(int lang) { g_language = std::clamp(lang, 0, kLanguageCount - 1); }
const char *language_code(int lang) {
    static const char *const kCodes[kLanguageCount] = {"en", "pt", "fr", "es", "de", "it", "ja"};
    return kCodes[std::clamp(lang, 0, kLanguageCount - 1)];
}
const char *language_name(int lang) {
    static const char *const kNames[kLanguageCount] = {"English", "Portugu\xC3\xAAs", "Fran\xC3\xA7" "ais", "Espa\xC3\xB1ol", "Deutsch", "Italiano", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"};
    return kNames[std::clamp(lang, 0, kLanguageCount - 1)];
}

namespace {
struct Translation { const char *en, *fr, *es, *de, *it, *ja; };
const Translation kTranslations[] = {
#include "lang.inc"
};
// the texts by their English: the engine's, then the game's file (its lines can add or replace)
const std::map<std::string, std::array<std::string, 5>> &translations() {
    static const std::map<std::string, std::array<std::string, 5>> table = [] {
        std::map<std::string, std::array<std::string, 5>> m;
        for (const Translation &t : kTranslations) m[t.en] = {t.fr, t.es, t.de, t.it, t.ja};
        if (const std::string file = ps2::os::env("PS2_LANG_FILE"); !file.empty())
            if (std::FILE *f = ps2::os::open(file, "rb")) {
                std::string text;
                char b[4096];
                std::size_t n;
                while ((n = std::fread(b, 1, sizeof b, f)) > 0) text.append(b, n);
                std::fclose(f);
                for (std::size_t at = 0; at < text.size();) {
                    std::size_t nl = text.find('\n', at);
                    if (nl == std::string::npos) nl = text.size();
                    std::string line = text.substr(at, nl - at);
                    at = nl + 1;
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (line.empty() || line[0] == '#') continue;
                    std::array<std::string, 6> cell;   // English, French, Spanish, German, Italian, Japanese
                    std::size_t c0 = 0;
                    for (int k = 0; k < 6; ++k) {
                        const std::size_t tab = line.find('\t', c0);
                        cell[static_cast<std::size_t>(k)] = line.substr(c0, tab == std::string::npos ? std::string::npos : tab - c0);
                        if (tab == std::string::npos) break;
                        c0 = tab + 1;
                    }
                    if (!cell[0].empty()) m[cell[0]] = {cell[1], cell[2], cell[3], cell[4], cell[5]};
                }
            }
        return m;
    }();
    return table;
}
}  // namespace

const char *tr(const char *en, const char *pt) {
    const int l = language();
    if (l == 0 || !en) return en;
    if (l == 1) return pt;
    const auto &m = translations();
    const auto at = m.find(en);
    if (at == m.end()) return en;
    const std::string &s = at->second[static_cast<std::size_t>(l - 2)];
    return s.empty() ? en : s.c_str();
}

const char *action_name(int action) { return kInfo[action].name; }

const char *look_name(int look) {
    static const char *const names[kLookCount] = {"Crisp", "Crisp + smooth edges", "Soft", "Soft + smooth edges", "Sharp", "Sharp + smooth edges"};
    static const char *const nomes[kLookCount] = {"Pixel a pixel", "Pixel a pixel + contornos suaves", "Suave", "Suave + contornos suaves", "N\xC3\xADtida", "N\xC3\xADtida + contornos suaves"};
    const int i = look < 0 || look >= kLookCount ? 0 : look;
    return tr(names[i], nomes[i]);
}

const char *look_word(int look) {
    static const char *const words[kLookCount] = {"crisp", "crisp_edges", "soft", "soft_edges", "sharp", "sharp_edges"};
    return words[look < 0 || look >= kLookCount ? 0 : look];
}

std::uint32_t look_options(int look) { return static_cast<std::uint32_t>(look < 0 || look >= kLookCount ? 0 : look); }

namespace {
// keys.ini text with its `name` line set to `line` (other lines untouched; the line is added at the end when missing). When the name
// stands on several lines the last one is replaced, because the reader lets a later line win.
std::string with_line(const std::string &file_text, const std::string &name, const std::string &line) {
    std::vector<std::string> rows;
    std::size_t pos = 0;
    while (pos < file_text.size()) {
        const std::size_t end = file_text.find('\n', pos);
        rows.push_back(file_text.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
        pos = end == std::string::npos ? file_text.size() : end + 1;
    }
    const bool final_newline = file_text.empty() || file_text.back() == '\n';
    int found = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const std::string t = trim(rows[i]);
        const std::size_t eq = t.find('=');
        if (eq != std::string::npos && t[0] != '#' && t[0] != ';' && squash(t.substr(0, eq)) == name) found = i;
    }
    if (found >= 0) rows[found] = line + (!rows[found].empty() && rows[found].back() == '\r' ? "\r" : "");
    else rows.push_back(line);
    std::string out;
    for (std::size_t i = 0; i < rows.size(); ++i) out += rows[i] + (i + 1 < rows.size() || final_newline || found < 0 ? "\n" : "");
    return out;
}

}  // namespace

std::string with_look(const std::string &file_text, int look) { return with_line(file_text, "look", std::string("look = ") + look_word(look)); }

std::string with_scale(const std::string &file_text, int scale) { return with_line(file_text, "scale", "scale = " + (scale < 1 ? std::string("auto") : std::to_string(scale))); }

std::string with_taa(const std::string &file_text, bool on) { return with_line(file_text, "taa", std::string("taa = ") + (on ? "on" : "off")); }
std::string with_fps(const std::string &file_text, bool on) { return with_line(file_text, "fps", std::string("fps = ") + (on ? "on" : "off")); }
std::string with_vram(const std::string &file_text, bool on) { return with_line(file_text, "vram", std::string("vram = ") + (on ? "on" : "off")); }
std::string with_vsync(const std::string &file_text, int how) { return with_line(file_text, "vsync", std::string("vsync = ") + (how == 2 ? "always" : how ? "on" : "off")); }
std::string with_hdr(const std::string &file_text, int percent) { return with_line(file_text, "hdr", "hdr = " + (percent ? std::to_string(percent) : std::string("off"))); }
std::string with_hdr_white(const std::string &file_text, int percent) { return with_line(file_text, "hdrwhite", "hdr_white = " + std::to_string(percent)); }
std::string with_hdr_limit(const std::string &file_text, int percent) { return with_line(file_text, "hdrlimit", "hdr_limit = " + (percent ? std::to_string(percent) : std::string("off"))); }
std::string with_nintendo(const std::string &file_text, bool on) { return with_line(file_text, "nintendolayout", std::string("nintendo_layout = ") + (on ? "on" : "off")); }
std::string with_detail(const std::string &file_text, bool on) { return with_line(file_text, "detail", std::string("detail = ") + (on ? "on" : "off")); }
std::string with_hd_scenery(const std::string &file_text, int pick) { return with_line(file_text, "hdscenery", std::string("hd_scenery = ") + (pick < 0 ? "auto" : pick ? "on" : "off")); }
std::string with_fps60(const std::string &file_text, bool on) { return with_line(file_text, "fps60", std::string("fps60 = ") + (on ? "on" : "off")); }
std::string with_hd_world(const std::string &file_text, bool on) { return with_line(file_text, "hdworld", std::string("hd_world = ") + (on ? "on" : "off")); }
std::string with_film_hd(const std::string &file_text, bool on) { return with_line(file_text, "filmhd", std::string("film_hd = ") + (on ? "on" : "off")); }
std::string with_mods(const std::string &file_text, bool on) { return with_line(file_text, "mods", std::string("mods = ") + (on ? "on" : "off")); }
std::string with_hd_letters(const std::string &file_text, int pick) { return with_line(file_text, "hdletters", std::string("hd_letters = ") + (pick < 0 ? "auto" : pick == 2 ? "slim" : pick ? "on" : "off")); }
std::string with_deck(const std::string &file_text, bool on) { return with_line(file_text, "preset", std::string("preset = ") + (on ? "deck" : "none")); }
std::string with_distant(const std::string &file_text, bool smooth) {
    return with_line(file_text, "distanttextures", std::string("distant_textures = ") + (smooth ? "smooth" : "normal"));
}
std::string with_setting(const std::string &file_text, const std::string &name, const std::string &value) { return with_line(file_text, squash(name), name + " = " + value); }
std::string with_fullscreen(const std::string &file_text, bool on) { return with_line(file_text, "fullscreen", std::string("fullscreen = ") + (on ? "on" : "off")); }
std::string with_language(const std::string &file_text, int lang) { return with_line(file_text, "language", std::string("language = ") + language_code(lang)); }
const char *icons_word(int icons) { return icons == 0 ? "playstation" : icons == 1 ? "xbox" : icons == 2 ? "nintendo" : icons == 3 ? "keyboard" : "auto"; }
std::string with_icons(const std::string &file_text, int icons) { return with_line(file_text, "icons", std::string("icons = ") + icons_word(icons)); }

const char *sharp_2d_word(int sharp) {
    static const char *const kWords[] = {"soft", "sharp", "sharpest"};
    return kWords[sharp >= 0 && sharp <= 2 ? sharp : 1];
}

const char *shape_name(int shape) {
    static const char *const kNames[kShapeCount] = {"4:3", "16:9", "Stretch to window", "16:10"};
    static const char *const kNomes[kShapeCount] = {"4:3", "16:9", "Esticar \xC3\xA0 janela", "16:10"};
    const int i = shape >= 0 && shape < kShapeCount ? shape : 0;
    return tr(kNames[i], kNomes[i]);
}

const char *shape_word(int shape) {
    static const char *const kWords[kShapeCount] = {"4:3", "16:9", "stretch", "16:10"};
    return kWords[shape >= 0 && shape < kShapeCount ? shape : 0];
}

std::string with_shape(const std::string &file_text, int shape) { return with_line(file_text, "shape", std::string("shape = ") + shape_word(shape)); }

std::string with_smaa(const std::string &file_text, bool on) { return with_line(file_text, "smaa", std::string("smaa = ") + (on ? "on" : "off")); }
std::string with_volume(const std::string &file_text, int percent) { return with_line(file_text, "volume", "volume = " + std::to_string(percent)); }
std::string with_speed(const std::string &file_text, int speed) { return with_line(file_text, "speed", "speed = " + std::to_string(speed)); }
std::string with_sharp_2d(const std::string &file_text, int sharp) { return with_line(file_text, "sharp2d", std::string("sharp_2d = ") + sharp_2d_word(sharp)); }

bool is_reserved(int input) {
    return input == SDL_SCANCODE_F1 || input == SDL_SCANCODE_F2 || input == SDL_SCANCODE_F3 || input == SDL_SCANCODE_F5 || input == SDL_SCANCODE_F6 || input == SDL_SCANCODE_F8 || input == SDL_SCANCODE_F9 || input == SDL_SCANCODE_F11;
}

Config defaults() {
    Config c;
    const auto set = [&](Action a, std::vector<int> inputs) { c.inputs[a] = std::move(inputs); };
    set(DpadUp, {SDL_SCANCODE_UP}), set(DpadDown, {SDL_SCANCODE_DOWN}), set(DpadLeft, {SDL_SCANCODE_LEFT}), set(DpadRight, {SDL_SCANCODE_RIGHT});
    set(LeftUp, {SDL_SCANCODE_W}), set(LeftDown, {SDL_SCANCODE_S}), set(LeftLeft, {SDL_SCANCODE_A}), set(LeftRight, {SDL_SCANCODE_D});
    // Final Fantasy X: the right stick, L3, R3, roll and rage are not used by the game, so they have no key
    set(RightUp, {}), set(RightDown, {}), set(RightLeft, {}), set(RightRight, {});
    set(Cross, {SDL_SCANCODE_RETURN, SDL_SCANCODE_SPACE, SDL_SCANCODE_KP_ENTER});   // confirm, talk
    set(Circle, {SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_LSHIFT});                     // cancel; held: walk
    set(Square, {SDL_SCANCODE_F});
    set(Triangle, {SDL_SCANCODE_TAB});                                              // the menu; in battle: defend
    set(L1, {SDL_SCANCODE_Q});
    set(R1, {SDL_SCANCODE_E});
    set(L2, {SDL_SCANCODE_Z});
    set(R2, {SDL_SCANCODE_C});
    set(L3, {});
    set(R3, {});
    set(Start, {SDL_SCANCODE_ESCAPE, SDL_SCANCODE_P});
    set(Select, {SDL_SCANCODE_M});
    set(Roll, {});
    set(Rage, {});
    set(Help, {});  // H used to be the key card; it was easy to hit by mistake, F1 opens the quick menu now
    set(Menu, {});
    return c;
}

std::string input_name(int input) {
    switch (input) {
    case kMouseLeft: return "Left Mouse";
    case kMouseRight: return "Right Mouse";
    case kMouseMiddle: return "Middle Mouse";
    case kMouseX1: return "Mouse X1";
    case kMouseX2: return "Mouse X2";
    case kWheelUp: return "Wheel Up";
    case kWheelDown: return "Wheel Down";
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_KP_ENTER: return "Keypad Enter";
    default: break;
    }
    if (input > 0 && input < kScancodes) {
        const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
        if (name && *name) return name;
    }
    return "key " + std::to_string(input);
}

std::string key_label(int input) {
    switch (input) {
    case 0: return "";
    case kMouseLeft: return "@lmb";
    case kMouseRight: return "@rmb";
    case kMouseMiddle: return "@mmb";
    case kMouseX1: return "M4";
    case kMouseX2: return "M5";
    case kWheelUp: return "@wup";
    case kWheelDown: return "@wdn";
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return "@enter";
    case SDL_SCANCODE_BACKSPACE: return "@back";
    case SDL_SCANCODE_SPACE: return "@space";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "@shift";
    case SDL_SCANCODE_UP: return "@up";
    case SDL_SCANCODE_DOWN: return "@down";
    case SDL_SCANCODE_LEFT: return "@left";
    case SDL_SCANCODE_RIGHT: return "@right";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    case SDL_SCANCODE_TAB: return "Tab";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "Ctrl";
    case SDL_SCANCODE_LALT: return "Alt";
    case SDL_SCANCODE_RALT: return "Alt\nGr";
    case SDL_SCANCODE_LGUI: case SDL_SCANCODE_RGUI: return "Win";
    case SDL_SCANCODE_CAPSLOCK: return "Caps";
    case SDL_SCANCODE_DELETE: return "Del";
    case SDL_SCANCODE_INSERT: return "Ins";
    case SDL_SCANCODE_PAGEUP: return "Page\nUp";
    case SDL_SCANCODE_PAGEDOWN: return "Page\nDn";
    case SDL_SCANCODE_PRINTSCREEN: return "Prt";
    case SDL_SCANCODE_SCROLLLOCK: return "Scrl";
    case SDL_SCANCODE_NUMLOCKCLEAR: return "Num";
    case SDL_SCANCODE_APPLICATION: return "Menu";
    case SDL_SCANCODE_KP_DIVIDE: return "Num\n/";
    case SDL_SCANCODE_KP_MULTIPLY: return "Num\n*";
    case SDL_SCANCODE_KP_MINUS: return "Num\n-";
    case SDL_SCANCODE_KP_PLUS: return "Num\n+";
    case SDL_SCANCODE_KP_0: return "Num\n0";
    case SDL_SCANCODE_KP_PERIOD: return "Num\n.";
    default: break;
    }
    if (input >= SDL_SCANCODE_KP_1 && input <= SDL_SCANCODE_KP_9) return "Num\n" + std::to_string(input - SDL_SCANCODE_KP_1 + 1);
    if (input < 0 || input >= kScancodes) return "";
    const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(input));
    if ((input >= SDL_SCANCODE_A && input <= SDL_SCANCODE_Z) || (input >= SDL_SCANCODE_MINUS && input <= SDL_SCANCODE_SLASH) || input == SDL_SCANCODE_NONUSBACKSLASH) {
        const SDL_Keycode key = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(input));   // (by the keyboard's own layout)
#ifdef _WIN32
        const bool drawn = key > 32 && key < 0x2000;
#else
        const bool drawn = key > 32 && key < 127;   // (the pixel font has no others)
#endif
        if (const char *own = drawn ? SDL_GetKeyName(key) : nullptr; own && *own) name = own;
    }
    return name ? name : "";
}

void parse(const std::string &text, Config &config, std::vector<std::string> &problems) {
    std::map<std::string, int> actions;
    for (int a = 0; a < ActionCount; ++a) actions[kInfo[a].name] = a;
    // a few spellings people will try
    actions["jump"] = Cross, actions["x"] = Cross, actions["pause"] = Start, actions["keycard"] = Help;
    int number = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++number;
        const auto bad = [&](const std::string &why) { problems.push_back("line " + std::to_string(number) + " (" + line + "): " + why); };
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        // a comment after the value: " # ..."
        if (const std::size_t hash = line.find(" #"); hash != std::string::npos) line = trim(line.substr(0, hash));
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            bad("not 'name = keys', ignored");
            continue;
        }
        const std::string name = squash(line.substr(0, eq));
        std::string name_with_underscore;
        for (char c : trim(line.substr(0, eq))) name_with_underscore += c == ' ' || c == '-' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::string value = trim(line.substr(eq + 1));
        if (name == "mousestick") {
            const std::string v = squash(value);
            if (v == "off" || v == "no" || v == "none" || v == "0") config.mouse_stick = 0;
            else if (v == "left") config.mouse_stick = 1;
            else if (v == "right") config.mouse_stick = 2;
            else bad("mouse_stick is off, left or right, ignored");
            continue;
        }
        if (name == "mouseinvert") {
            const std::string v = squash(value);
            if (v == "off" || v == "no" || v == "none" || v == "0") config.mouse_invert = 0;
            else if (v == "x") config.mouse_invert = 1;
            else if (v == "y") config.mouse_invert = 2;
            else if (v == "both" || v == "xy") config.mouse_invert = 3;
            else bad("mouse_invert is off, x, y or both, ignored");
            continue;
        }
        if (name == "mousedeadzone") {
            char *tail = nullptr;
            const double v = std::strtod(value.c_str(), &tail);
            if (value.empty() || *tail || !(v >= 0 && v <= 90)) bad("mouse_deadzone is a number from 0 to 90 (percent), ignored");
            else config.mouse_deadzone = v / 100.0;
            continue;
        }
        if (name == "look") {
            const std::string v = squash(value);
            int found = -1;
            for (int i = 0; i < kLookCount; ++i)
                if (v == squash(look_word(i)) || v == std::to_string(i)) found = i;
            if (found < 0) bad("look is sharp edges, sharp, crisp, crisp edges, soft or soft edges, ignored");
            else config.look = found;
            continue;
        }
        if (name == "shape") {
            const std::string v = squash(value);
            int found = -1;
            if (v == "4:3" || v == "43" || v == "0" || v == "normal") found = 0;
            else if (v == "16:9" || v == "169" || v == "1" || v == "widescreen" || v == "wide") found = 1;
            else if (v == "stretch" || v == "2" || v == "fill" || v == "window") found = 2;
            else if (v == "16:10" || v == "1610") found = 3;
            else if (v == "16:9-bars" || v == "169bars" || v == "3" || v == "16:9bars") found = 1;   // gone (2026-12-18)
            if (found < 0) bad("shape is 4:3, 16:9, 16:10 or stretch, ignored");
            else config.shape = found;
            continue;
        }
        if (name == "scale") {
            const std::string v = squash(value);
            if (v == "auto") config.scale = 0;  // by the screen (window.cpp, auto_scale): the same as no line
            else if (v == "1" || v == "2" || v == "3" || v == "4") config.scale = v[0] - '0';
            else if (v == "6" || v == "8") config.scale = 4;   // 6x and 8x are gone (the battle's entry stuttered there): 4x
            else bad("scale is auto, 1, 2, 3 or 4, ignored");
            continue;
        }
        if (name == "nintendolayout") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.nintendo = 1;
            else if (v == "off" || v == "0" || v == "no") config.nintendo = 0;
            else bad("nintendo_layout is on or off, ignored");
            continue;
        }
        if (name == "icons") {
            const std::string v = squash(value);
            if (v == "auto") config.icons = -1;
            else if (v == "playstation" || v == "ps" || v == "ps2") config.icons = 0;
            else if (v == "xbox") config.icons = 1;
            else if (v == "nintendo" || v == "switch") config.icons = 2;
            else if (v == "keyboard" || v == "keys") config.icons = 3;
            else bad("icons is auto, playstation, xbox, nintendo or keyboard, ignored");
            continue;
        }
        if (name == "language") {
            const int l = language_of(squash(value));
            if (l >= 0) config.language = l;
            else bad("language is en, pt, fr, es or de, ignored");
            continue;
        }
        if (name == "refreshnote") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.refresh_note = 1;
            else if (v == "off" || v == "0" || v == "no") config.refresh_note = 0;
            else bad("refresh_note is on or off, ignored");
            continue;
        }
        if (name == "fps") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.fps = 1;
            else if (v == "off" || v == "0" || v == "no") config.fps = 0;
            else bad("fps is on or off, ignored");
            continue;
        }
        if (name == "vram") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.vram = 1;
            else if (v == "off" || v == "0" || v == "no") config.vram = 0;
            else bad("vram is on or off, ignored");
            continue;
        }
        if (name == "hdr") {
            const std::string v = squash(value);
            char *end = nullptr;
            const long n = std::strtol(v.c_str(), &end, 10);
            if (v == "off" || v == "no") config.hdr = 0;
            else if (!v.empty() && end && !*end && (n == 0 || (n >= 110 && n <= 1000))) config.hdr = static_cast<int>(n);
            else bad("hdr is off or 110 to 1000 (percent of white), ignored");
            continue;
        }
        if (name == "hdrwhite" || name == "hdrlimit") {
            const std::string v = squash(value);
            char *end = nullptr;
            const long n = std::strtol(v.c_str(), &end, 10);
            const bool number = !v.empty() && end && !*end;
            if (name == "hdrwhite" && number && n >= 50 && n <= 300) config.hdr_white = static_cast<int>(n);
            else if (name == "hdrlimit" && (v == "off" || (number && (n == 0 || (n >= 110 && n <= 2000))))) config.hdr_limit = v == "off" ? 0 : static_cast<int>(n);
            else bad("hdr_white is 50 to 300, hdr_limit is off or 110 to 2000 (percent of white), ignored");
            continue;
        }
        if (name == "vsync") {
            const std::string v = squash(value);
            if (v == "always") config.vsync = 2;
            else if (v == "auto" || v == "on" || v == "1" || v == "yes") config.vsync = 1;   // ("on" is auto: what 1.0.14 wrote for everybody)
            else if (v == "off" || v == "0" || v == "no") config.vsync = 0;
            else bad("vsync is on, always or off, ignored");
            continue;
        }
        if (name == "detail") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.detail = 1;
            else if (v == "off" || v == "0" || v == "no") config.detail = 0;
            else bad("detail is on or off, ignored");
            continue;
        }
        if (name == "mods") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.mods = 1;
            else if (v == "off" || v == "0" || v == "no") config.mods = 0;
            else bad("mods is on or off, ignored");
            continue;
        }
        if (name == "hdletters") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.hd_letters = 1;
            else if (v == "off" || v == "0" || v == "no") config.hd_letters = 0;
            else if (v == "slim") config.hd_letters = 2;
            else if (v == "auto") config.hd_letters = -1;
            else bad("hd_letters is auto, on, slim or off, ignored");
            continue;
        }
        if (name == "fps60" || name == "filmhd" || name == "hdworld") {
            const std::string v = squash(value);
            int &to = name == "fps60" ? config.fps60 : name == "filmhd" ? config.film_hd : config.hd_world;
            if (v == "on" || v == "1" || v == "yes") to = 1;
            else if (v == "off" || v == "0" || v == "no") to = 0;
            else bad(name == "fps60" ? "fps60 is on or off, ignored" : name == "filmhd" ? "film_hd is on or off, ignored" : "hd_world is on or off, ignored");
            continue;
        }
        if (name == "preset") {
            config.deck = squash(value) == "deck" ? 1 : 0;
            continue;
        }
        if (name == "hdscenery") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.hd_scenery = 1;
            else if (v == "off" || v == "0" || v == "no") config.hd_scenery = 0;
            else if (v == "auto") config.hd_scenery = -1;
            else bad("hd_scenery is auto, on or off, ignored");
            continue;
        }
        if (name == "distanttextures") {
            const std::string v = squash(value);
            if (v == "smooth" || v == "on" || v == "1") config.distant = 1;
            else if (v == "normal" || v == "off" || v == "0") config.distant = 0;
            else bad("distant_textures is smooth or normal, ignored");
            continue;
        }
        if (name == "fullscreen") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.fullscreen = 1;
            else if (v == "off" || v == "0" || v == "no") config.fullscreen = 0;
            else bad("fullscreen is on or off, ignored");
            continue;
        }
        if (name == "taa") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.taa = 1;
            else if (v == "off" || v == "0" || v == "no") config.taa = 0;
            else bad("taa is on or off, ignored");
            continue;
        }
        if (name == "smaa") {
            const std::string v = squash(value);
            if (v == "on" || v == "1" || v == "yes") config.smaa = 1;
            else if (v == "off" || v == "0" || v == "no") config.smaa = 0;
            else bad("smaa is on or off, ignored");
            continue;
        }
        if (name == "speed") {
            std::string v = squash(value);
            if (!v.empty() && (v.back() == 'x' || v.back() == 'X')) v.pop_back();
            if (v == "1" || v == "2" || v == "4") config.speed = v[0] - '0';
            else if (v == "6" || v == "8") config.speed = 4;   // 6x is gone (2026-12-18): 4x
            else bad("speed is 1, 2 or 4, ignored");
            continue;
        }
        if (name == "volume") {
            const std::string v = squash(value);
            char *end = nullptr;
            const long n = std::strtol(v.c_str(), &end, 10);
            if (v.empty() || (end && *end && *end != '%') || n < 0 || n > 100) bad("volume is 0 to 100, ignored");
            else config.volume = static_cast<int>(n);
            continue;
        }
        if (name == "sharp2d") {
            const std::string v = squash(value);
            int found = -1;
            for (int i = 0; i < 3; ++i)
                if (v == squash(sharp_2d_word(i)) || v == std::to_string(i)) found = i;
            if (found < 0) bad("sharp_2d is soft, sharp or sharpest, ignored");
            else config.sharp_2d = found;
            continue;
        }
        if (name == "gpu") {   // the card's name as the launcher wrote it (letters and spaces kept), or auto
            config.gpu = squash(value) == "auto" ? std::string() : value;
            continue;
        }
        if (name == "pace") {
            if (ps2::pace::parse(value)) config.pace = value;
            else bad("pace is 30, 20, 15, 60 or off, ignored");
            continue;
        }
        if (name.rfind("cheat", 0) == 0) continue;   // cheat_<name> = on / off: the launchers' Cheats (they pass them to the game, PS2_CHEATS)
        if (name == "albhedsubtitles") continue;   // the launchers' Al Bhed option (they pass it to the game, PS2_HOST_FLAG1)
        if (name == "japanesevoices") continue;    // the launchers' Voices (they pass it to the game, PS2_VOICES)
        if (name == "filmskip") continue;          // and Skip films (PS2_HOST_FLAG2)
        if (name == "mousespeed") {
            char *tail = nullptr;
            const double v = std::strtod(value.c_str(), &tail);
            if (value.empty() || *tail || !(v >= 0.1 && v <= 10.0)) bad("mouse_speed is a number from 0.1 to 10, ignored");
            else config.mouse_speed = v;
            continue;
        }
        auto it = actions.find(name_with_underscore);
        if (it == actions.end()) it = actions.find(name);
        if (it == actions.end()) {
            bad("unknown name '" + trim(line.substr(0, eq)) + "', ignored");
            continue;
        }
        std::vector<int> inputs;
        // 'help = H' and 'menu = M' were the keys of earlier versions (H showed the key card and was easy to hit by mistake): files
        // that still have them from the old default are not honoured; any other key written there is
        if (squash(value) == "h" && it->second == Help) continue;
        if (squash(value) == "m" && it->second == Menu) continue;
        const bool none = squash(value) == "none" || value.empty();
        std::size_t from = 0;
        while (!none && from <= value.size()) {
            std::size_t comma = value.find(',', from);
            if (comma == std::string::npos) comma = value.size();
            std::string token = trim(value.substr(from, comma - from));
            from = comma + 1;
            if (token.empty()) continue;  // the comma key itself is written "Comma"
            int input = 0;
            if (!lookup(token, input)) {
                bad("'" + token + "' is not a key or mouse button, that one is ignored");
            } else if (is_reserved(input)) {
                bad("'" + token + "' is one of the program's own keys (F1, F2, F3, F5, F6, F8, F9, F11), that one is ignored");
            } else if (std::find(inputs.begin(), inputs.end(), input) == inputs.end()) {
                inputs.push_back(input);
            }
        }
        if (inputs.empty() && !none) {
            problems.push_back("line " + std::to_string(number) + ": nothing usable for " + kInfo[it->second].name + ", the default stays");
            continue;
        }
        config.inputs[it->second] = inputs;
    }
}

namespace {

std::string list(const Config &c, int action) {
    std::string out;
    for (int input : c.inputs[action]) out += (out.empty() ? "" : ", ") + input_name(input);
    return out.empty() ? "none" : out;
}

// the same for showing (the key card, the quick menu's keys page): "none" in the menu's language; keys.ini always gets "none"
std::string shown(const Config &c, int action) {
    const std::string s = list(c, action);
    return s == "none" ? std::string(tr("none", "nenhuma")) : s;
}

}  // namespace

std::string default_file_text() {
    const Config c = defaults();
    std::string t =
        "# keys.ini: which key or mouse button works which button of the game's controller.\n"
        "#\n"
        "# Change a line, save the file, click back into the game window: the new keys are used at once.\n"
        "# Delete the file to get the original keys back (it is written again the next time the game starts).\n"
        "#\n"
        "# A line is   name = key, key, key   (several keys for one button are fine; 'none' means no key).\n"
        "# Keys are written the English way: Space, Enter, Esc, Tab, Left Shift, Left Ctrl, Backspace, Up, Down, A, B, 1, 2, ...\n"
        "# and mean the place on the keyboard, whatever is printed there: on a German keyboard 'Z' is the key labelled Y.\n"
        "# Mouse: Left Mouse, Right Mouse, Middle Mouse, Mouse X1 and Mouse X2 (the two side buttons), Wheel Up, Wheel Down.\n"
        "# F1, F2, F3, F5, F6, F8, F9 and F11 belong to the program (quick menu, picture look, picture shape, quick save, game speed, quick load,\n"
        "# problem report, full screen). On some laptops they need the Fn key: Fn + F1 opens the quick menu.\n"
        "# A line that cannot be read is ignored and written to the log (logs folder); the rest still works.\n"
        "\n";
    for (int a = 0; a < ActionCount; ++a) {
        if (kInfo[a].comment[0]) t += std::string(a ? "\n" : "") + "# " + kInfo[a].comment + "\n";
        t += std::string(kInfo[a].name) + std::string(12 - std::min<std::size_t>(11, std::strlen(kInfo[a].name)), ' ') + "= " + list(c, a) + "\n";
    }
    t +=
        "\n# The mouse can also push a stick (off, left or right). Off: the mouse only clicks. On: the pointer is locked in the window\n"
        "# and moving the mouse pushes that stick; mouse_speed is how far (1 is a good start). mouse_invert turns a direction\n"
        "# round: off, x (left and right), y (up and down) or both. mouse_deadzone (0 to 90 percent) pushes the stick that far\n"
        "# as soon as the mouse moves, for games that ignore a stick pushed only a little.\n"
        "mouse_stick = off\n"
        "mouse_speed = 1\n"
        "mouse_invert = off\n"
        "mouse_deadzone = 0\n"
        "\n# How the picture is enlarged to the window (F2 in the game goes through these and writes the choice here):\n"
        "#   sharp_edges   sharp, and the jagged stairs along edges are smoothed (the default)\n"
        "#   sharp         a cubic enlargement plus light sharpening: text and the health bar keep their edges\n"
        "#   crisp         hard pixels, only their borders blend\n"
        "#   crisp_edges   crisp, and the jagged stairs along edges are smoothed\n"
        "#   soft          a smooth blend, like an old TV\n"
        "#   soft_edges    soft, and the jagged stairs along edges are smoothed\n"
        "look = " + std::string(look_word(kDefaultLook)) + "\n"
        "\n# The picture shape (F3 in the game goes through these and writes the choice here):\n"
        "#   4:3       the console's TV shape, black bars at the sides of a wide window\n"
        "#   16:9      the game drawn wider: more of the scenery at the sides, nothing stretched (for a game made ready for it: the default)\n"
        "#   16:10     the same for a 16:10 screen, as the Steam Deck's and many laptops' (the default on one)\n"
        "#   stretch   the console's picture fills the whole window, whatever its shape\n"
        "# shape = 16:9\n"
        "\n# The inner resolution: 1, 2, 3 or 4 times the console's (sharper, and more work for the graphics chip). Used when the game\n"
        "# starts; the quick menu (F1) writes it here. The environment variable PS2_SCALE, when it is set, wins over this line.\n"
        "# scale = auto  (by the screen: 2x up to 900 lines, 3x up to 1200, else 4x; at most 2x on a graphics chip inside the processor)\n"
        "\n# Text, icons and menus drawn at the console's own size, when the inner resolution is above 1: soft (plain bilinear, as\n"
        "# before), sharp (the default: each texel keeps its colour, its edges stay smooth) or sharpest. Used when the game starts;\n"
        "# the quick menu (F1) writes it here. PS2_SHARP_2D (0, 1, 2), when it is set, wins over this line.\n"
        "# sharp_2d = sharp\n"
        "\n# Show VRAM: the video memory in use (the game's and the card's), a line in the corner, under the FPS box when that is on.\n"
        "# on or off (the default); the quick menu (F1) and the launcher write it here (21/12: apart from Show FPS).\n"
        "# vram = off\n"
        "\n# V-Sync: only whole pictures go to the screen, at its refresh, so nothing looks cut when it moves (tearing). off: a little\n"
        "# less delay. on (the default; Auto in the menus): but not where it would make the game wait (AMD cards in Windows). always, on or off;\n"
        "# the quick menu (F1) and the launcher write it here; used at once.\n"
        "# vsync = on\n"
        "\n# HDR: on a screen that can do it, light the console had to cut off at white is shown brighter than white: how far, in percent of white\n"
        "# (200 is twice as bright), or off (the default). Used when the game starts. On a Mac for now.\n"
        "# hdr = off\n"
        "# With it, at once: how bright white is (50 to 300 percent of the screen's own), and the most the screen can show (the quick menu's HDR page finds it), or off (not known).\n"
        "# hdr_white = 100\n"
        "# hdr_limit = off\n"
        "\n# Texture detail: the last step brings out the detail inside the textures (no halos; a little more work for the graphics\n"
        "# chip). on (the default) or off; the quick menu (F1) and the launcher write it here; used at once.\n"
        "# detail = on\n"
        "\n# Distant textures: smooth reads a texture seen small (a floor running into the distance) at four places and averages them,\n"
        "# so its pattern does not shimmer (about a fifth more work for the graphics chip); normal (the default) reads it once, like\n"
        "# the console. Used when the game starts. PS2_MIN_FILTER (1 or 0), when it is set, wins over this line.\n"
        "# distant_textures = normal\n"
        "\n# HD scenery: the painted backgrounds made sharper on this PC (auto, on or off, at 2x and up). Each one is made the first time it shows,\n"
        "# by the graphics card or on spare processor cores, and kept in cache/hd_scenery. auto: on with a dedicated graphics card and on a Steam\n"
        "# Deck, off with other integrated graphics. The quick menu (F1) and the launcher write it here; used when the game starts.\n"
        "# hd_scenery = auto\n"
        "\n# HD 3D world: the textures of the 3D world (characters, floors, walls, objects) made sharper on this PC while you play, at 2x and\n"
        "# up. on or off (the default). A fast graphics card has them ready as a room opens, a middle one adds them little by little, a slow one\n"
        "# cannot make them. The quick menu (F1) and the launcher write it here; used when the game starts.\n"
        "# hd_world = off\n"
        "\n# HD films: the films made sharper on this PC while they play. on or off (the default). For a dedicated graphics card. The quick menu\n"
        "# (F1) and the launcher write it here; used when the game starts.\n"
        "# film_hd = off\n"
        "\n# HD letters: the game's letters and numbers drawn again, sharp at 2x and up (a game that comes with them). auto (with any of the HD\n"
        "# options), on, slim (narrower: the ones of version 1.0.13) or off (the game's own). The quick menu (F1) and the launcher write it\n"
        "# here; used at once.\n"
        "# hd_letters = auto\n"
        "\n# Mods: the pictures of the mods switched on in the launcher's Mods tab, in the place of the game's own. on or off (the default). The quick\n"
        "# menu (F1, only when the game was started with mods) and the launcher write it here; used at once.\n"
        "# mods = off\n"
        "\n# 60 FPS: pictures in between the game's own, one for each refresh of a 60 Hz screen; the game itself keeps its speed (50 Hz). on or\n"
        "# off (the default). For a dedicated graphics card. The quick menu (F1) and the launcher write it here; used at once.\n"
        "# fps60 = off\n"
        "\n# The graphics card that draws the game, by its name (the launcher's Advanced > Graphics card writes it), or auto (the\n"
        "# default: the fastest one, the dedicated card of a laptop). Used when the game starts. PS2_GPU_NAME, when it is set, wins.\n"
        "# gpu = auto\n"
        "\n# The picture pace, for a game that runs too fast because it moves on once per picture: 30 holds it to one new picture every\n"
        "# second TV refresh, as a real PS2 shows it (20: every third). 60 or off turns it off, also for a game the program paces by\n"
        "# itself. Used when the game starts. PS2_PACE, when it is set, wins over this line.\n"
        "# pace = 30\n"
        "\n# The button icons in the game's prompts: auto (the default: what you play with, the controller's own or the keys of the\n"
        "# keyboard), playstation, xbox, nintendo or keyboard. The quick menu (F1) and the launcher write it here; used at once.\n"
        "# icons = auto\n"
        "\n# With a Nintendo controller: on (the default) lays the buttons out as the game's Switch version does (A, at the right, confirms,\n"
        "# B cancels); off keeps the places of a PlayStation pad (the button at the bottom confirms). The quick menu and the launcher write it.\n"
        "# nintendo_layout = on\n";
    return t;
}

// a game where the circle confirms (PS2_CONFIRM=circle, window.cpp): there the keys of "cross" press the circle and those of "circle" the cross, so what confirms and what cancels stays the same
static bool circle_confirms() {
    static const bool circle = ps2::os::env("PS2_CONFIRM") == "circle";
    return circle;
}

std::string card_text(const Config &c) {
    std::string t = tr("The game window must be in front.\n\n", "A janela do jogo tem de estar \xC3\xA0 frente.\n\n");
    const auto line = [&](const std::string &label, const std::string &keys) { t += label + ":  " + keys + "\n"; };
    line(tr("Move (left stick: up, left, down, right)", "Mover (anal\xC3\xB3gico esquerdo: cima, esquerda, baixo, direita)"), shown(c, LeftUp) + ", " + shown(c, LeftLeft) + ", " + shown(c, LeftDown) + ", " + shown(c, LeftRight));
    line(tr("D-pad (move, menus)", "Direcional (mover, menus)"), shown(c, DpadUp) + ", " + shown(c, DpadDown) + ", " + shown(c, DpadLeft) + ", " + shown(c, DpadRight));
    if (circle_confirms()) {
        line(tr("Circle / B (confirm, talk, examine)", "C\xC3\xADrculo / B (confirmar, falar, examinar)"), shown(c, Cross));
        line(tr("Cross / A (cancel; hold while moving: walk)", "Cruz / A (cancelar; manter enquanto se move: andar)"), shown(c, Circle));
    } else {
        line(tr("Cross / A (confirm, talk, examine)", "Cruz / A (confirmar, falar, examinar)"), shown(c, Cross));
        line(tr("Circle / B (cancel; hold while moving: walk)", "C\xC3\xADrculo / B (cancelar; manter enquanto se move: andar)"), shown(c, Circle));
    }
    line(tr("Triangle / Y (menu; in battle: defend)", "Tri\xC3\xA2ngulo / Y (menu; em combate: defender)"), shown(c, Triangle));
    line(tr("Square / X", "Quadrado / X"), shown(c, Square));
    line(tr("L1 / LB, R1 / RB (switch characters)", "L1 / LB, R1 / RB (trocar personagem)"), shown(c, L1) + "; " + shown(c, R1));
    line(tr("L2 / LT, R2 / RT (scroll the menus)", "L2 / LT, R2 / RT (mudar de p\xC3\xA1gina nos menus)"), shown(c, L2) + "; " + shown(c, R2));
    line(tr("Start (pause)", "Start (pausa)"), shown(c, Start));
    line(tr("Select / Back (Sphere Grid zoom)", "Select / Back (zoom no Sphere Grid)"), shown(c, Select));
    t += tr("\nF1: the quick menu (save, load, picture look, resolution, full screen, show or change keys, quit)",
            "\nF1: o menu r\xC3\xA1pido (guardar, carregar, imagem, resolu\xC3\xA7\xC3\xA3o, ecr\xC3\xA3 inteiro, ver ou mudar teclas, sair)");
    if (!c.inputs[Menu].empty()) t += tr("; also ", "; tamb\xC3\xA9m ") + shown(c, Menu);
    t += tr("\nOn a controller: press both sticks in (L3 + R3)\n", "\nNo comando: carregar nos dois anal\xC3\xB3gicos (L3 + R3)\n");
    t += tr("F5 quick save   F6 game speed   F8 quick load   F9 something is wrong   F11 full screen\n",
            "F5 save r\xC3\xA1pido   F6 velocidade   F8 carregar save r\xC3\xA1pido   F9 algo est\xC3\xA1 mal   F11 ecr\xC3\xA3 inteiro\n");
    t += tr("F3 picture shape, now: ", "F3 formato da imagem, agora: ") + std::string(shape_name(c.shape < 0 ? 0 : c.shape)) + "\n";
    t += tr("F2 picture look, now: ", "F2 estilo da imagem, agora: ") + std::string(look_name(c.look < 0 ? kDefaultLook : c.look)) + "\n";
    t += tr("On some laptops the F keys need the Fn key held down: Fn + F1 opens the quick menu.\n",
            "Nalguns port\xC3\xA1teis as teclas F precisam da tecla Fn: Fn + F1 abre o menu r\xC3\xA1pido.\n");
    if (!c.inputs[Help].empty()) t += tr("This card at once: ", "Este cart\xC3\xA3o de imediato: ") + shown(c, Help) + "\n";
    return t;
}

const char *action_label(int action) {
    if (circle_confirms() && action == Cross) return tr("Circle / B: confirm, talk", "C\xC3\xADrculo / B: confirmar, falar");
    if (circle_confirms() && action == Circle) return tr("Cross / A: cancel, hold to walk", "Cruz / A: cancelar, manter p/ andar");
    static const char *const labels[kChangeableCount] = {
        "D-pad Up: move, menus", "D-pad Down: move, menus", "D-pad Left: move, menus", "D-pad Right: move, menus",
        "Left stick Up: move", "Left stick Down: move", "Left stick Left: move", "Left stick Right: move",
        "Right stick Up (not used)", "Right stick Down (not used)", "Right stick Left (not used)", "Right stick Right (not used)",
        "Cross / A: confirm, talk", "Circle / B: cancel, hold to walk", "Square / X", "Triangle / Y: menu, defend",
        "L1 / LB: switch character", "R1 / RB: switch character", "L2 / LT: scroll back", "R2 / RT: scroll forward",
        "L3 / LS (L3 + R3: quick menu)", "R3 / RS (L3 + R3: quick menu)", "Start: pause", "Select / Back: Sphere Grid zoom"};
    static const char *const rotulos[kChangeableCount] = {
        "Direcional cima: mover, menus", "Direcional baixo: mover, menus", "Direcional esquerda: mover, menus", "Direcional direita: mover, menus",
        "Anal\xC3\xB3gico esq. cima: mover", "Anal\xC3\xB3gico esq. baixo: mover", "Anal\xC3\xB3gico esq. esquerda: mover", "Anal\xC3\xB3gico esq. direita: mover",
        "Anal\xC3\xB3gico dir. cima (n\xC3\xA3o usado)", "Anal\xC3\xB3gico dir. baixo (n\xC3\xA3o usado)", "Anal\xC3\xB3gico dir. esquerda (n\xC3\xA3o usado)", "Anal\xC3\xB3gico dir. direita (n\xC3\xA3o usado)",
        "Cruz / A: confirmar, falar", "C\xC3\xADrculo / B: cancelar, manter p/ andar", "Quadrado / X", "Tri\xC3\xA2ngulo / Y: menu, defender",
        "L1 / LB: trocar personagem", "R1 / RB: trocar personagem", "L2 / LT: p\xC3\xA1gina anterior", "R2 / RT: p\xC3\xA1gina seguinte",
        "L3 / LS (L3 + R3: menu r\xC3\xA1pido)", "R3 / RS (L3 + R3: menu r\xC3\xA1pido)", "Start: pausa", "Select / Back: zoom no Sphere Grid"};
    return action >= 0 && action < kChangeableCount ? tr(labels[action], rotulos[action]) : action_name(action);
}

std::string keys_text(const Config &config, int action) { return shown(config, action); }

namespace {

// the way a key is written in keys.ini: its name when reading that name gives the key back, else "key <scancode number>"
std::string file_name(int input) {
    const std::string name = input_name(input);
    int back = 0;
    if (lookup(name, back) && back == input) return name;
    return "key " + std::to_string(input);
}

}  // namespace

std::string with_inputs(const std::string &file_text, int action, const std::vector<int> &inputs) {
    std::string keys;
    for (int input : inputs) keys += (keys.empty() ? "" : ", ") + file_name(input);
    if (keys.empty()) keys = "none";
    const std::string name = kInfo[action].name;
    return with_line(file_text, squash(name), name + std::string(12 - std::min<std::size_t>(11, name.size()), ' ') + "= " + keys);
}

bool assign_input(Config &config, int action, int input, std::vector<int> &changed, std::string &message) {
    changed.clear();
    if (action < 0 || action >= kChangeableCount) return false;
    if (is_reserved(input)) {
        message = input_name(input) + tr(" belongs to the program. Press another key.", " pertence ao programa. Carrega noutra tecla.");
        return false;
    }
    const std::vector<int> old = config.inputs[action];
    if (old.size() == 1 && old[0] == input) {
        message = std::string(action_label(action)) + tr(" already has ", " j\xC3\xA1 tem ") + input_name(input) + ".";
        return true;
    }
    // what moves to the other button: the keys this line had (without the one it takes)
    std::vector<int> moved;
    for (int k : old)
        if (k != input) moved.push_back(k);
    config.inputs[action] = {input};
    changed.push_back(action);
    std::string swapped;
    for (int other = 0; other < ActionCount; ++other) {
        if (other == action) continue;
        std::vector<int> &keys = config.inputs[other];
        if (std::find(keys.begin(), keys.end(), input) == keys.end()) continue;
        keys.erase(std::remove(keys.begin(), keys.end(), input), keys.end());
        if (other < kChangeableCount)  // (help and menu only lose the key)
            for (int k : moved)
                if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
        changed.push_back(other);
        std::string what;
        for (int k : moved)
            if (std::find(keys.begin(), keys.end(), k) != keys.end()) what += (what.empty() ? "" : ", ") + input_name(k);
        swapped += std::string(" ") + action_label(other) + (what.empty() ? std::string(tr(" lost it.", " ficou sem ela.")) : tr(" got ", " ficou com ") + what + ".");
    }
    message = std::string(action_label(action)) + tr(" now has ", " fica com ") + input_name(input) + "." + swapped;
    return true;
}

void restore_default_inputs(Config &config, std::vector<int> &changed) {
    changed.clear();
    const Config d = defaults();
    for (int a = 0; a <= Rage; ++a) {   // roll and rage too: they lose the keys an earlier version gave them
        if (config.inputs[a] == d.inputs[a]) continue;
        config.inputs[a] = d.inputs[a];
        changed.push_back(a);
    }
}

}  // namespace keymap
