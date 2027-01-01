#pragma once

#include "ps2/state.hpp"
#include <memory>
#include "../gs.hpp"

#include <cstdint>
#include <vector>

namespace ps2::gs::gpu {

enum class Mode { off, mirror, primary };

struct DisplaySource {
    std::uint32_t fbp, fbw, psm, dbx, dby, width, height;
    bool halved;
    DisplayOverlay overlay;
    bool flat = false;   // made for 4:3: a room that is a painting, or a film (gs.cpp g_flat_of): cut to the wide shape at the top and the bottom
};

struct SurfaceTarget {
    enum Kind { X11, Wayland, Canvas, Win32, Metal } kind;
    void *display;
    std::uint64_t window;
    void *surface;
    const char *selector;
    std::uint32_t width, height;
};

extern Mode g_current_mode;  // set by init(); read through mode() on every shape, so it is not a call
inline Mode mode() { return g_current_mode; }
bool init(Mode m);
// What the shapes that draw() gets now are (gs.cpp wide_hud; word 1 of a shape, gs.wgsl): kFine, squeezed for the wide screen, so its corners lie between the console's
// pixels; kOpen, a strip of a picture: it goes on in the next one; kLow, squeezed downwards too; kTen, for a 16:10 picture: to 5/6, not to 3/4; kPage, of a menu's page: to 21/26 (16:10: 35/39).
// Drawing thread only
inline constexpr std::uint32_t kFine = 0x800u, kOpen = 0x1000u, kLow = 0x2000u, kTen = 0x4000u, kPage = 0x8000u;
// How much wider, and higher, a shape with these marks was before
constexpr float wide_by(std::uint32_t marks) { return !(marks & kFine) ? 1.0f : marks & kPage ? (marks & kTen ? 39.0f / 35.0f : 26.0f / 21.0f) : marks & kTen ? 6.0f / 5.0f : 4.0f / 3.0f; }
constexpr float high_by(std::uint32_t marks) { return !(marks & kLow) ? 1.0f : marks & kTen ? 39.0f / 35.0f : 26.0f / 21.0f; }   // (gs.cpp lowered)
extern std::uint32_t g_marks;
void draw(const State &s, const Vertex *v, int count);
void image_begin(const State &s);
void image_data(const std::uint8_t *data, std::size_t bytes);
void local_copy(const State &s);
void load_clut(std::uint64_t tex0, std::uint64_t texclut);
void flush();
// The frame of the vblank the GS side has reached (the window thread runs behind the game with the queue): the clock of the film
// smoothing (g_upload_frame), so that an upload and the picture that shows it are timed alike.
void vblank_seen(std::uint64_t frame);
void mid_mark(std::uint32_t reg, std::uint64_t value);
void mid_rate(int hz);     // 60 FPS on (60) or off (0) while the game runs: from the next picture
void mid_corner(const Vertex &v);   // a corner that VU1 made of a model's (gs/mesh.hpp), whether a shape is drawn with it or not
double mid_refreshing();    // the seconds that the pictures in between took so far, and
void mid_drew(double seconds);   // those that this thread drew for the game, without them (how much it can give them)
void mid_excuse(double seconds, bool anew = false);   // what is lost from now on for so long is not because of the pictures in between: a change of the window (anew: for so long and no longer, though it was more)
void mid_seen(bool seen);          // nor does anything while nobody sees the window
bool mid_excused(double seconds);  // whether the last so many seconds say nothing (that, or a stall)
std::uint64_t mid_shown();         // the pictures in between that were shown so far
void mid_tick();            // PS2_MID=<pictures a second> (prototype): shows a picture when the screen is due one
int mid_wait(int timeout_ms);
void mid_hold();            // the game waits for a piece of its picture, and will for the next one: nothing comes in between
void note_idle(std::uint64_t ns);   // the drawing thread waited that long for something to draw
void texflush();
void wait_idle();
void download(std::uint8_t *memory, std::uint32_t offset = 0, std::uint32_t bytes = kMemorySize);
bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial);
bool finish_download(std::uint32_t serial);
// The depth round trip: trip_save copies graphics memory offset..offset+bytes (every sample) into one of
// kTripSlots copies, trip_restore puts it back in place of the upload under way (false, and nothing done, unless that upload has had
// no data yet), trip_read gives the copy's bytes as a download would have. trip_supported: the compute path only, not PS2_GPU_HW.
inline constexpr std::uint32_t kTripSlots = 4;
bool trip_supported();
// A picture the game reads back (a download, TRXDIR 1) is kept with every sample when upscaled; an upload of the same pixels later puts
// those samples back instead of the console-size ones (Final Fantasy X saves the frame when it pauses and uploads it again, 32 rows at a
// time, in every frame of the pause). The rectangle in BITBLTBUF/TRXPOS/TRXREG terms.
void capture_download(std::uint64_t bitbltbuf, std::uint64_t trxpos, std::uint64_t trxreg);
void trip_save(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes);
bool trip_restore(std::uint32_t slot, std::uint32_t offset, std::uint32_t bytes);
void trip_read(std::uint32_t slot, std::uint32_t bytes, std::uint8_t *out);
void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut);
// The same without waiting (ps2/state.hpp, Later): false when it cannot be done now (read_state then). state_copy_poll: the drawing
// thread, often: hands the copy over once the chip has made it, and lets it go once it was read.
bool copy_state(const std::shared_ptr<ps2::state::Later> &later);
void state_copy_poll();
void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut);
bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool attach_surface(const SurfaceTarget &target);
void resize_surface(std::uint32_t width, std::uint32_t height);
bool has_surface();
bool present(const DisplaySource &src);
std::uint32_t scale();
void set_scale(std::uint32_t s);
double busy_ms();
void stats();

}
