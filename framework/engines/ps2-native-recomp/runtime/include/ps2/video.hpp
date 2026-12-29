#pragma once
#include <cstdint>

namespace ps2 {
// Display-only options, independent of emulated GS state and save states.
// bit 0: edge antialiasing.
// bit 2: sharp enlargement (cubic plus light contrast-adaptive sharpening), the other two bits are not used with it.
// bit 1: soft enlargement (a smooth blend everywhere) instead of the sharp one (hard pixels, only their borders blend).
void set_video_options(std::uint32_t options);
std::uint32_t video_options();
void set_video_scale(std::uint32_t scale);
std::uint32_t video_scale();
// The button icons the game's prompts show (framework.md 4.4): 0 the game's own (PlayStation), 1 Xbox, 2 Nintendo (A confirms), 3 Nintendo (the button at the bottom confirms) (the gpu lays our icons over them).
void set_button_icons(std::uint32_t layout);   // 0 PlayStation, 1 Xbox, 2 Nintendo (A confirms), 3 Nintendo (by the places), 4 the keyboard's keys, 5 Steam Controller
std::uint32_t button_icons();
}
