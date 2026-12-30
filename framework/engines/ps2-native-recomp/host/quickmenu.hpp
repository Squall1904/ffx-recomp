#pragma once

// The quick menu (F1, or L3 + R3 on a controller): a panel drawn over the game picture in the window, while the game
// waits. This file only knows the entries, the highlight and how the panel looks; host/window.cpp opens it, holds the game, feeds it the
// keys and does what an entry asks for. The panel is a picture made here on the CPU (rounded shapes drawn with soft edges; the text in
// the system's Segoe UI through GDI on Windows, else a built-in 5 x 8 pixel font, our own), which the window lays over the game's picture: the WebGPU present pass (runtime/src/gs/gpu/overlay.hpp) or the SDL renderer. The game itself,
// its saved pictures and its save states never see it.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace quickmenu {

enum class Command {
    none, resume, save, load, volume, look, aa, shape, scale, sharp_2d, fullscreen, keys, quit,
    defaults,      // put every setting of the menu back to the default (asked once, like Quit)
    change_keys,   // the main menu's entry that opens the keys page (the menu switches page by itself)
    key_edit,      // keys page: the highlighted line waits for a key (capturing() is true from now on)
    key_defaults,  // keys page: put back the default keys (asked once, like Quit)
    nintendo,      // a Nintendo controller's buttons as in the game's Switch version (A confirms): on or off
    icons,         // the button icons of the game's prompts: Auto, PlayStation, Xbox, Nintendo
    fps,           // the FPS box in the corner (host/fps_meter.cpp): on or off
    speed,         // fast forward: 1x (the game's own speed) to 4x, for this run only (F6 switches between 1x and the last speed)
    game_options,  // the main menu's entry that opens the Game options page (the game's own options: what its launcher also shows)
    option_toggle, // Game options page: the highlighted option is switched (option_row() says which)
    picture_page,  // the main menu's entry that opens the Picture page (look, anti-aliasing, shape, resolution, text, full screen, FPS)
    controls_page, // the main menu's entry that opens the Controls page (button icons, show keys, change keys)
    back_page,     // a sub page's Back line
    preset,        // Picture page: resolution, anti-aliasing, look and text at once (Light, Balanced, Quality; Custom when none fits)
    detail,        // Picture page: texture detail (the last step brings out the textures' own detail), on or off, at once
    hd_scenery,    // Picture page: the painted scenery made HD on this PC, on or off, from the next start
    hd_world,      // Picture page: the textures of the 3D world made HD on this PC, on or off, from the next start
    film_hd,       // Picture page: the films made HD on this PC, on or off, from the next start
    hd_letters,    // Picture page: the game's letters drawn again, on, slim or off, at once (only in a game that comes with them: PS2_HD_LETTERS_FILE)
    mods,          // Picture page: the pictures of the mods the game was started with (PS2_MODS), shown or not, at once (without mods there is no such line)
    fps60,         // Display page: pictures in between the game's own, up to 60 a second, on or off, at once
    sound_page,    // the main menu's entry that opens the Sound page
    speakers,      // Sound page: stereo, auto, 5.1 or 7.1, from the next start
    placed,        // Sound page: the sounds the game places come from there (surround), on or off, from the next start (only with the disc that has it)
    speech_level, surround_level, bass_level,   // Sound page: how loud the speech, what is around the player and the subwoofer are with surround, percent, at once
    display_page,  // the main menu's entry that opens the Display page (shape, full screen, 60 FPS, FPS box, video memory), as the launcher's tab
    distant,       // Picture page: distant textures smooth or normal (four reads of a texture seen small), from the next start
    restart,       // the game starts again as at power-on (asked once, like Quit; the memory card stays as it is)
    vram,          // Picture page: the video memory line in the corner, on or off (apart from the FPS box, 21/12)
    vsync          // Display page: whole pictures only on the screen, auto, on or off, at once
};

// What the entries show; the window fills it in before each drawing.
struct Values {
    std::string look;       // "Sharp + smooth edges"
    std::string aa;         // "Edges + temporal"
    std::string preset;     // "Balanced (3x)", "Custom"
    std::string shape;      // "4:3", "16:9", "16:10", "Stretch to window"
    int scale_now = 1;      // the inner resolution the game runs at
    int scale_next = 1;     // the one written in keys.ini for the next start
    bool scale_ahead = false;   // what it needs is still being compiled: the picture changes when that is there
    bool scale_locked = false;  // PS2_SCALE is set: keys.ini does not count
    bool scale_auto = false;    // keys.ini "scale = auto": by the screen (and lowered when the card does not keep up); shown "Auto (3x)"
    int sharp_now = 1, sharp_next = 1;  // the 2D art filter (0 soft, 1 sharp, 2 sharpest): this run's, and keys.ini's for the next start
    bool sharp_locked = false;  // PS2_SHARP_2D is set
    bool detail = false;        // texture detail on
    bool hd_now = false, hd_next = false;  // the painted scenery made HD: this run's, and what keys.ini gives at the next start
    bool hd_locked = false;  // PS2_HD_SCENERY is set
    bool world_now = false, world_next = false;  // the 3D world made HD: this run's, and keys.ini's for the next start
    bool world_locked = false; // PS2_HD_TEXTURES is set
    bool film_now = false, film_next = false;  // the films made HD: this run's, and keys.ini's for the next start
    bool film_locked = false;  // PS2_FILM_HD is set
    bool mods = false;                     // the pictures of the mods, on the screen now
    int letters_now = 0, letters_next = 0;  // the letters drawn again (0 the game's own, 1 ours, 2 slim): on the screen now, and what was chosen (not the same when they were not loaded: from the next start)
    bool letters_locked = false;  // PS2_HD_LETTERS is set
    bool fps60 = false;        // pictures in between, on
    bool distant_now = false, distant_next = false;  // distant textures smooth: this run's, and keys.ini's for the next start
    bool distant_locked = false;  // PS2_MIN_FILTER is set
    bool fullscreen = false;
    bool show_fps = false;  // the speed box in the corner
    bool show_vram = false; // the video memory line in the corner
    int vsync = 1;          // whole pictures only on the screen: 0 off, 1 auto, 2 on
    bool vsync_now = true;  // and whether it is so now
    int volume = 100;       // the game's sound, percent
    int speakers_now = 0, speakers_next = 0;  // 0 stereo, 1 auto, 2 5.1, 3 7.1: this run's, and keys.ini's for the next start
    int speakers_open = 2;                    // the channels that play now: 2, 6 or 8
    bool speakers_locked = false;             // PS2_SURROUND is set
    bool placed_now = false, placed_next = false, placed_locked = false;   // the sounds with a place (PS2_SURROUND_PLACED)
    int speech_level = 100, surround_level = 100, bass_level = 100;
    int speed = 1;          // fast forward, 1 to 4
    std::string load_choice;  // Quick load: which quick save Enter loads ("1/5 · 17/12 17:46"), chosen with left and right
    std::vector<std::uint32_t> load_thumb;  // that save's small picture (RGBA, red in the low byte), shown while Quick load is highlighted
    int load_thumb_w = 0, load_thumb_h = 0;
    bool nintendo = true;   // a Nintendo controller: A confirms
    int icons_choice = -1;  // the button icons: -1 auto, 0 PlayStation, 1 Xbox, 2 Nintendo, 3 the keyboard's keys
    int icons_now = 1;      // the ones in use (as ps2::button_icons; auto: by what is being used)
    int icons_pad = 1;      // the controller's, for the menu's own hints
    bool pad = false;       // the menu is used with a controller (opened by L3 + R3, or its buttons used last): the hints show its buttons
    // the keys page: one row per button (label and its keys, in the order of keys.ini) and a message line (what the last change did)
    struct KeyRow {
        std::string label, keys;
    };
    std::vector<KeyRow> key_rows;
    std::string key_note;
    // the Game options page: one row per option of the game (its label, on or off, and a short note under the list for the highlighted one)
    struct OptionRow {
        std::string label, note;
        bool on = false;
        bool casual = false;  // switching it on makes the run's achievements casual: a small warning sits next to its switch
        std::string button;   // the button that switches it while playing ("R3"), in a small box after its name
        bool waits = false;   // another option has to be on for this one to do anything: dimmed
    };
    std::vector<OptionRow> option_rows;
    std::string option_note;  // what the last switch did ("Double AP: on ...")
};

// The panel: straight (not premultiplied) RGBA, one std::uint32_t per pixel with red in the low byte, placed at x, y in window pixels.
struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

struct WaitText { std::string title, note, left, play; std::vector<std::string> lines; float done = 0; };   // (draw_wait)

class Menu {
public:
    // The start's screen: what is being prepared, how far, and the button that plays now (layout as draw_skip; -1: the Enter key)
    static void draw_wait(int window_width, int window_height, int layout, bool circle, const WaitText &text, Picture &out);
    bool is_open() const { return open_; }
    void open();
    void close() { open_ = false; }
    void move(int delta);                      // up (-1) and down (+1), round at the ends
    Command choose();                          // Enter, Cross, a click: what the highlighted entry does (Quit asks once: the first time it only arms itself)
    Command side() const;                      // left and right: the entries that go through values (look, resolution), else none
    bool quit_armed() const { return quit_armed_; }
    bool select_at(int x, int y);
    // the flags at the top right of the main page (the language of the menu, as in the launcher): 0 English, 1 Portuguese, -1 none under
    // the pointer (window pixels)
    int flag_at(int x, int y) const;
    void set_flag_hover(int flag) { flag_hover_ = flag; }
    // --- the keys page (Change keys): the same panel, one line per button ---
    bool on_keys_page() const { return page_ == Page::keys; }
    void set_key_rows(int count) { key_rows_ = count; }  // how many lines the page has (the window knows)
    bool capturing() const { return capturing_; }        // a line waits for the next key or mouse button
    int key_row() const { return selected_; }            // the highlighted line (a button of the controller, in the order of keys.ini)
    void stop_capture() { capturing_ = false; }
    bool back();                                         // from the keys or options page to the main page; false when already there
    // --- the Game options page: one line per option of the game, switched with Enter or left and right ---
    bool on_options_page() const { return page_ == Page::options; }
    void set_option_rows(int count) { option_rows_ = count; }
    int option_row() const { return selected_; }              // the mouse: highlight the entry under the pointer (window pixels); false when none is
    void draw(int window_width, int window_height, const Values &values, Picture &out);
    // A small panel with one line of text at the top of the window (for a few seconds after the menu is closed: "Saved", "Loaded")
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out);
    // The game speed while it is above 1x ("2x"...): large yellow letters with a dark outline, in the bottom left corner of the window.
    static void draw_badge(int window_width, int window_height, const std::string &text, Picture &out);
    // a small line of status in the bottom right corner, white with a dark outline ("Compiling effects 120/563")
    static void draw_status(int window_width, int window_height, const std::string &text, Picture &out);
    static void draw_line(int window_width, int window_height, int x, int y, const std::string &text, Picture &out);   // small text at x, y (under the FPS box)
    // The film skip prompt in the bottom right corner: "Press [triangle / Y] to skip" at the start of a film, "Press [triangle / Y]
    // again to skip" after the first press (`again`; layout: the button's drawing, as icons_choice)
    static void draw_skip(int window_width, int window_height, int layout, bool again, const std::string &key, Picture &out);   // key: a keyboard key's name in place of the button
    // The keyboard's keys in the places of the game's sheet of buttons (gpu.cpp set_key_icons). labels: keymap::key_label of triangle, cross, circle, square, L1, L2, R1, R2, Select,
    // Start, up, down, left and right. hd is four times the size of the game's sheet, lo as large as it.
    static void draw_keys(const std::array<std::string, 14> &labels, Picture &hd, Picture &lo);
    static bool small_letter(const std::string &label, std::uint8_t (&rows)[8]);   // one letter, 5 x 8 pixels (bit 4 the left one); false: not one letter

private:
    bool open_ = false;
    int selected_ = 0;
    bool quit_armed_ = false;  // Quit was chosen once; the next Enter ends the game, anything else takes it back
    enum class Page { main, keys, options, picture, controls, display, sound } page_ = Page::main;
    int sub_selected_ = 0;     // the Controls page's highlight while the keys page (opened from it) is shown
    int option_rows_ = 0;
    int main_selected_ = 0;    // the main page's highlight while the keys page is shown
    int key_rows_ = 0, top_ = 0;  // keys page: number of lines, first line shown
    int keys_shown_ = 0;       // lines the last drawing showed
    bool capturing_ = false;
    bool defaults_armed_ = false;  // "Put back the default keys" was chosen once
    bool reset_armed_ = false;     // "Default settings" was chosen once
    bool restart_armed_ = false;   // "Restart the game" was chosen once
    struct Hit {
        int y0, y1, index;
    };
    std::vector<Hit> hits_;        // where the last drawing put the lines that can be highlighted (window pixels), for the mouse
    void fit();                // scrolls the keys page so that the highlighted line is shown
    int count() const;         // lines that can be highlighted on the current page
    void draw_keys(int window_width, int window_height, const Values &values, Picture &out);
    void draw_options(int window_width, int window_height, const Values &values, Picture &out);
    int rows_y_ = 0, footer_y_ = 0;
    // where the last drawing put the entries, for the mouse
    int entry_x_ = 0, entry_y_ = 0, entry_w_ = 0, entry_h_ = 0;
    int flag_x_[8] = {}, flag_y_ = 0, flag_w_ = 0, flag_h_ = 0;  // where the last drawing put the flags (window pixels; width 0: none)
    int flag_hover_ = -1;
};

}  // namespace quickmenu
