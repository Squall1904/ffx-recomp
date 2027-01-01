#pragma once
#include <cstdint>

namespace ps2 {
struct Cpu;
}

// The scene skip (runtime/src/scene.cpp, the game's file PS2_SCENE_FILE)
namespace ps2::scene {
bool at(Cpu &c, std::uint32_t pc);   // called where toggles.txt has a "hook" line
void frame();                        // each vblank
bool offered();                      // the game's file for it is there and whole, and the program is the one it is of (as far as that is known: once the game runs)
bool wanted();                       // the player's option (PS2_SCENE_SKIP=1: on from the start)
void want(bool on);
void state_loaded();                 // another moment of the game: a skip is over
bool can_skip();                     // a scene goes on and can be skipped now
bool skipping();                     // nothing of the game is seen or heard, and it hurries: no picture, no pace, no sound, no time for the disc
bool hidden();                       // ... and after it, until the picture on the screen was drawn whole since then (Veil)
bool picture(bool wanted);           // each vblank of that time: somebody wants a picture all the same (a quick save): it is drawn, and true once it is on the screen
void black(bool on, bool whole);     // the window's: the screen is black or gets so, also after hidden(); whole: nothing of a picture is seen any more
bool black_falls();                  // not whole yet: a picture that is shown now would be seen
bool hands_off();                    // the game gets no button and no stick: the player sees nothing of what they would do (Hold, Hands)
void skip();
void stop();
// For the recording of the pads (quick_keys.inc): what was asked for at a vblank is noted in it, and in a replay what was noted there takes its place
enum Asked { kNothing = -1, kStop = 0, kSkip = 1, kSkipFilms = 2 };
void recorded(int &asked);
void with_films(bool on);            // a film that starts in a skipped scene is skipped too (else it ends the skip)
}
