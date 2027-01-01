#pragma once

// A picture laid over the game's picture in the window: the quick menu of the native runner (host/quickmenu.cpp). It is drawn in the
// present pass only, after the game's picture, so the game, the pictures it saves (--frames-dir, F9) and its save states never contain it.
// Called on the thread that presents (the window thread in a run with threads, the emulation thread in a run with one).

#include <cstdint>
#include <vector>

namespace ps2::gs::gpu {

// rgba: straight alpha, red in the low byte, `width` x `height`, its top left corner at x, y in window pixels. nullptr takes it away.
void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y);
// Black over the game's picture and under the overlay: 0 none, 1 nothing of the picture is seen (a scene that is skipped). From the next present on.
void set_curtain(float black);
// The pictures from the emulation's frame `from` on have nothing to do with those before (a skipped scene is over): none of the old ones is shown any more, or mixed into a new one. Any thread; and
// whether one of the new ones is on the screen.
void cut(std::uint64_t from);
bool cut_shown();
// The last picture of the game once more, with the picture look of now and the overlay: for a game that waits (the menu is open) and
// sends no new pictures. False when there is no window surface or no picture yet.
bool present_again();
// The gaps between presents (ms), as the screen gets them (gpu.cpp pace_present): present_gaps_seen() counts them, present_gap(i) is the
// i-th; the last 256 are kept. The FPS box draws its line from these.
std::uint64_t present_gaps_seen();
float present_gap(std::uint64_t i);
// Fast forward (the quick menu's Game speed): presents leave as they come, not on the refresh's grid (pace_present).
void set_fast(bool on);
// V-Sync (keys.ini "vsync"): on, no picture is cut in two on the screen; off, the least delay. Before the window opens or while it is open (used at the next picture).
// 0 off; 1 auto: on where the card can do it without making the game wait, else off; 2 always on
void set_vsync(int how);
bool whole_pictures();   // what it is now

// The keyboard's keys as button icons (ps2::button_icons() 4), drawn by the window (quickmenu::Menu::draw_keys) with the names of the keys the player chose: the game's sheet
// of buttons at four times its size and at its size, straight alpha as in the icons' files (0 keeps the texel, 1 clears it); r1, r2: small letters for the turn list's boxes,
// 8 rows of 5 (bit 4 the left one), or null.
void set_key_icons(std::vector<std::uint32_t> hd, std::vector<std::uint32_t> lo, const std::uint8_t *r1, const std::uint8_t *r2);

}  // namespace ps2::gs::gpu
