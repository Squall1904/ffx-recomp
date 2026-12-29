#include "gs.hpp"

#include "gif.hpp"
#include "queue.hpp"
#include "raster.hpp"
#include "../hw.hpp"
#include "../kernel.hpp"
#ifdef PS2_GPU
#include "gpu/gpu.hpp"
#endif

#include "ps2/hitch.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <stdexcept>
#include <string>
#include <functional>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace ps2::vu { extern std::uint32_t g_trace_vu1_pc; void trace_dump(const char *path); }

namespace ps2::gs {

namespace trace {  // defined further down (PS2_TRACE_DRAWS)
extern std::uint64_t g_frame, g_number;
bool traced(std::uint64_t frame);
extern const bool g_any;  // PS2_TRACE_DRAWS is set: kick() looks at this flag instead of calling into the trace code for every shape
}

State g_state;
std::uint32_t g_setup_generation = 0;

void serve_state(const void *payload);

namespace {

alignas(64) std::uint8_t g_memory[kMemorySize];

std::uint64_t g_pmode, g_smode1, g_smode2, g_srfsh, g_synch1, g_synch2, g_syncv;
std::uint64_t g_dispfb[2], g_display[2], g_extbuf, g_extdata, g_extwrite, g_bgcolor;
std::uint64_t g_csr = 0x551B4000ull, g_imr = 0x7F00ull, g_busdir, g_siglblid;
std::uint32_t g_finish_pending = 0;  // FINISH events that arrived while CSR.FINISH was still set; raised as the game clears the bit
bool g_path1_drawing = false;  // one thread: write() is drawing a PATH1 packet (path1_drawing)
std::uint32_t g_finish_queued = 0;   // FINISH writes that came while an earlier one was still on its way; each gets its own event (not in a state)
std::uint64_t g_primitives = 0;
constexpr std::uint64_t kFinishDelay = 1000; // EE cycles from the FINISH write to CSR.FINISH

#ifdef PS2_GPU
bool gpu_on() { return gpu::mode() != gpu::Mode::off; }
bool cpu_raster() { return gpu::mode() != gpu::Mode::primary; }
#else
constexpr bool gpu_on() { return false; }
constexpr bool cpu_raster() { return true; }
#endif

bool trace_display() {
    static const bool enabled = std::getenv("PS2_TRACE_DISPLAY") != nullptr;
    return enabled;
}
// The lines of the picture the video mode displays: DH+1 lines at most, no more than the mode has (PAL 288 a field, NTSC 240; twice
// that interlaced), and fewer when the game moves the display rectangle down. DY counts lines from the top of the frame and the mode's
// first line is `top` (36 PAL, 25 NTSC; doubled interlaced): a rectangle that starts `below` lines under it loses that many lines at
// the bottom of the TV picture. Follows upstream a75fcdd and fe11596 (snuri00/ps2-web-recomp).
// Only the TV modes have those limits: NTSC (2) and PAL (3) of SetGsCrt, and 0 when it was never called. Progressive scan (480p 0x50),
// 1080i, 720p and VGA (the mode values of ps2sdk's graph library) show DH+1 lines whatever DY says, so a game moved to 480p by a
// no-interlacing patch is not cut to half of its height (upstream has this fault).
std::uint32_t shown_lines(std::uint32_t dh, std::uint32_t dy, std::uint64_t smode2) {
    const std::uint32_t mode = hw::crt_mode();
    if (mode != 0u && mode != 2u && mode != 3u) return dh;
    const std::uint32_t scale = (smode2 & 1u) ? 2u : 1u;
    // the lines are the ones of the mode the game set (a PAL game run at 60 Hz with --ntsc keeps its 288 line fields); with no mode set
    // yet, the refresh rate's
    const bool pal = mode == 3u || (mode == 0u && ps2::g_options.pal);
    const std::uint32_t lines = (pal ? 288u : 240u) * scale;
    const std::uint32_t top = (pal ? 36u : 25u) * scale, span = (pal ? 256u : 224u) * scale;
    const std::uint32_t below = dy > top ? std::min(dy - top, span) : 0u;
    return std::min({dh, lines, below ? span - below : lines});
}
// Height of the displayed picture in lines. The display rectangle's height DH+1 counts lines of the video frame, and a TV picture
// cannot have more than 576 of them (PAL; NTSC has 480). A game in interlaced field mode (SMODE2 INT=1, FFMD=0) that still asks for
// more (Silent Hill 2 sets 896 for a 448 line picture) counts the lines of both fields: the picture is half of it.
// `crop` is false for circuit 1 of the merged display: its rectangle sits where it sits to land in the picture, so its DY says nothing
// about lines lost at the bottom (Devil May Cry's message strip).
std::uint32_t display_height(std::uint64_t disp, std::uint64_t smode2, bool crop = true) {
    const std::uint32_t magv = (static_cast<std::uint32_t>(disp >> 27) & 3u) + 1;
    std::uint32_t dh = (static_cast<std::uint32_t>(disp >> 44) & 0x7FFu) + 1;
    if ((smode2 & 3u) == 1u && dh / magv > 576) dh /= 2;
    return shown_lines(dh, crop ? static_cast<std::uint32_t>(disp >> 12) & 0x7FFu : 0u, smode2) / magv;
}
// The two read circuits of the display (PMODE bits EN1 and EN2). With both on, the picture is circuit 2's, and circuit 1 shows over its own
// rectangle of it, blended by PMODE's fixed alpha ALP (MMOD set, bits 8-15). Devil May Cry shows its typed message windows this way: a
// 512x32 strip with the text sits at the end of video memory, circuit 1 puts it at the bottom of the picture, ALP is 0xFF (all of circuit 1),
// and nothing else of the picture shows the text. Positions come from DISPLAY1/DISPLAY2 (DX, DY: where the rectangle starts, in video
// clocks and lines, so the offset between the two is the offset in the picture).
// Only that case is merged: ALP 0xFF, SLBG clear (circuit 2 is the base, not the background colour), the same magnification. Other
// blends stay as they were, circuit 2 alone. In particular God of War and Resident Evil 4 turn both circuits on with ALP 0x80 and
// the same picture one line apart: the hardware's anti-flicker filter, a blur that emulators usually leave out as well.
// Source: the PMODE and DISPLAYx register descriptions of the GS user's manual, and what Devil May Cry shows.
DisplayOverlay display_overlay(std::uint64_t pmode, std::uint64_t smode2, std::uint64_t fb1, std::uint64_t disp1, std::uint64_t disp2) {
    DisplayOverlay o;
    if ((pmode & 3u) != 3u || !(pmode & 0x20u) || (pmode & 0x80u) || ((pmode >> 8) & 0xFFu) != 0xFFu) return o;
    const std::uint32_t magh1 = (static_cast<std::uint32_t>(disp1 >> 23) & 0xFu) + 1, magh2 = (static_cast<std::uint32_t>(disp2 >> 23) & 0xFu) + 1;
    const std::uint32_t magv1 = (static_cast<std::uint32_t>(disp1 >> 27) & 3u) + 1, magv2 = (static_cast<std::uint32_t>(disp2 >> 27) & 3u) + 1;
    if (magh1 != magh2 || magv1 != magv2) return o;
    o.width = ((static_cast<std::uint32_t>(disp1 >> 32) & 0xFFFu) + 1) / magh1;
    o.height = display_height(disp1, smode2, false);
    if (!o.width || !o.height || o.width > 2048 || o.height > 2048) return o;
    o.x = (static_cast<std::int32_t>(disp1 & 0xFFFu) - static_cast<std::int32_t>(disp2 & 0xFFFu)) / static_cast<std::int32_t>(magh2);
    o.y = (static_cast<std::int32_t>((disp1 >> 12) & 0x7FFu) - static_cast<std::int32_t>((disp2 >> 12) & 0x7FFu)) / static_cast<std::int32_t>(magv2);
    o.fbp = (static_cast<std::uint32_t>(fb1) & 0x1FFu) * 32;
    o.fbw = static_cast<std::uint32_t>(fb1 >> 9) & 0x3Fu;
    o.psm = static_cast<std::uint32_t>(fb1 >> 15) & 0x1Fu;
    o.dbx = static_cast<std::uint32_t>(fb1 >> 32) & 0x7FFu;
    o.dby = static_cast<std::uint32_t>(fb1 >> 43) & 0x7FFu;
    o.active = true;
    return o;
}
std::uint64_t g_writes[128];
std::vector<std::uint32_t> g_gpu_frame;
bool g_odd_field = false;

struct Transfer {
    bool active = false;
    std::uint32_t x = 0, y = 0;
    std::uint32_t pending_bits = 0, pending = 0;
} g_transfer;

// Depth formats keep their blocks in another order inside a page than the colour formats (block number XOR 24: PSMZ32 against PSMCT32,
// PSMZ16 against PSMCT16, PSMZ16S against PSMCT16S), and the GS applies that XOR to the whole block address, also when the buffer does
// not start on a page. Final Fantasy X clears its depth buffer before the battle's shattering screen with 16 x 16 uploads in PSMZ24 to
// every 4th block (0x2100, 0x2104, ...): with the XOR they cover the buffer, but added as an offset to the base they missed blocks 0-23
// of its first page, where the depth stayed "nearest" and the pieces of glass were not drawn (a black corner, 64 x 32 less the top-left
// 32 x 16, at the top left of the screen). An upload in a depth format to a base off a page is written here as the same upload in the
// colour format to base XOR 24, when that is the same set of blocks (the colour layout inside a block is the depth one).
struct ZBase {
    bool rewritten = false;
    std::uint64_t original = 0;
} g_zbase;

std::uint64_t z_upload_base(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg) {
    const std::uint32_t dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    const std::uint32_t dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    std::uint32_t colour = 0, bw = 8, bh = 8, pw = 64, ph = 32;
    switch (dpsm) {
    case 0x30: colour = 0x00; break;
    case 0x31: colour = 0x01; break;
    case 0x32: colour = 0x02; bw = 16; ph = 64; break;
    case 0x3A: colour = 0x0A; bw = 16; ph = 64; break;
    default: return buf;
    }
    if ((dbp & 31u) == 0) return buf;
    // the colour block number of each block-sized cell of the rectangle (PSMCT32 / PSMCT16 / PSMCT16S tables, 8 x 8 or 16 x 8 cells)
    static const std::uint8_t kCt32[4][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}, {16, 17, 20, 21, 24, 25, 28, 29}, {18, 19, 22, 23, 26, 27, 30, 31}};
    static const std::uint8_t kCt16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
    static const std::uint8_t kCt16s[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};
    const std::uint32_t x0 = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, y0 = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h || w * h > 64u * 64u) return buf;
    const std::uint32_t per_row = std::max(1u, dbw * 64u / pw), flipped = dbp ^ 24u;
    for (std::uint32_t y = y0 / bh * bh; y < y0 + h; y += bh)
        for (std::uint32_t x = x0 / bw * bw; x < x0 + w; x += bw) {
            const std::uint32_t page = (x / pw + y / ph * per_row) * 32u;
            std::uint32_t block;
            if (colour == 0x00 || colour == 0x01) block = kCt32[(y % ph) / bh][(x % pw) / bw];
            else if (colour == 0x02) block = kCt16[(y % ph) / bh][(x % pw) / bw];
            else block = kCt16s[(y % ph) / bh][(x % pw) / bw];
            if (((dbp + page + block) ^ 24u) != flipped + page + block) return buf;   // not one colour upload: left as it was
        }
    static bool said = false;
    if (!said) {
        said = true;
        std::fprintf(stderr, "[gs] an upload in a depth format to a base off a page (0x%04X psm %02X): written with the depth block order of the GS (as colour to 0x%04X)\n",
                     dbp, dpsm, flipped);
    }
    return (buf & ~((0x3FFFull << 32) | (0x3Full << 56))) | (static_cast<std::uint64_t>(flipped) << 32) | (static_cast<std::uint64_t>(colour) << 56);
}

std::uint32_t g_off32[32][64], g_offz32[32][64];
std::uint32_t g_off16[64][64], g_off16s[64][64], g_offz16[64][64], g_offz16s[64][64];
std::uint32_t g_off8[64][128], g_off4[128][128];

const int kBlock32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
const int kBlockZ32[4][8] = {{24, 25, 28, 29, 8, 9, 12, 13}, {26, 27, 30, 31, 10, 11, 14, 15}, {16, 17, 20, 21, 0, 1, 4, 5}, {18, 19, 22, 23, 2, 3, 6, 7}};
const int kColumn32[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
const int kBlock16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
const int kBlock16S[8][4] = {{0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27}, {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31}};
const int kBlockZ16[8][4] = {{24, 26, 16, 18}, {25, 27, 17, 19}, {28, 30, 20, 22}, {29, 31, 21, 23}, {8, 10, 0, 2}, {9, 11, 1, 3}, {12, 14, 4, 6}, {13, 15, 5, 7}};
const int kBlockZ16S[8][4] = {{24, 26, 8, 10}, {25, 27, 9, 11}, {16, 18, 0, 2}, {17, 19, 1, 3}, {28, 30, 12, 14}, {29, 31, 13, 15}, {20, 22, 4, 6}, {21, 23, 5, 7}};
const int kColumn16[2][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27}, {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31}};
const int kColumnWord[2][2][8] = {{{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}}, {{8, 9, 12, 13, 0, 1, 4, 5}, {10, 11, 14, 15, 2, 3, 6, 7}}};

void build_tables() {
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            const int column = (y & 7) / 2, cy = y & 1, cx = x & 7;
            g_off32[y][x] = static_cast<std::uint32_t>(kBlock32[y / 8][x / 8] * 256 + column * 64 + kColumn32[cy][cx] * 4);
            g_offz32[y][x] = static_cast<std::uint32_t>(kBlockZ32[y / 8][x / 8] * 256 + column * 64 + kColumn32[cy][cx] * 4);
        }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const int column = (y & 7) / 2, cy = y & 1, cx = x & 15;
            const int inner = column * 64 + kColumn16[cy][cx] * 2;
            g_off16[y][x] = static_cast<std::uint32_t>(kBlock16[y / 8][x / 16] * 256 + inner);
            g_off16s[y][x] = static_cast<std::uint32_t>(kBlock16S[y / 8][x / 16] * 256 + inner);
            g_offz16[y][x] = static_cast<std::uint32_t>(kBlockZ16[y / 8][x / 16] * 256 + inner);
            g_offz16s[y][x] = static_cast<std::uint32_t>(kBlockZ16S[y / 8][x / 16] * 256 + inner);
        }
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 128; ++x) {
            const int block = kBlock32[(y / 16) & 3][(x / 16) & 7];
            int wx = x % 16, wy = y % 16;
            const int column = wy / 4;
            wy %= 4;
            std::uint32_t table = static_cast<std::uint32_t>((wy & 2) >> 1);
            const std::uint32_t byte = static_cast<std::uint32_t>(((wx & 8) >> 2) + ((wy & 2) >> 1));
            table ^= static_cast<std::uint32_t>((y / 4) & 1);
            g_off8[y][x] = static_cast<std::uint32_t>(block * 256 + column * 64 + kColumnWord[table][wy & 1][wx & 7] * 4) + byte;
        }
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            const int block = kBlock16[(y / 16) & 7][(x / 32) & 3];
            int wx = x % 32, wy = y % 16;
            const int column = wy / 4;
            wy %= 4;
            const std::uint32_t shift = static_cast<std::uint32_t>((wx & 0x18) + ((wy & 2) << 1));
            const std::uint32_t nibble = shift / 4;
            std::uint32_t table = static_cast<std::uint32_t>((wy & 2) >> 1);
            table ^= static_cast<std::uint32_t>(column & 1);
            g_off4[y][x] = static_cast<std::uint32_t>((column * 64 + block * 256 + kColumnWord[table][wy & 1][wx & 7] * 4) * 2) + nibble;
        }
}

std::uint32_t wrap(std::uint32_t a) { return a & (kMemorySize - 1); }

template <typename T>
T get(std::uint32_t a) {
    T v;
    std::memcpy(&v, g_memory + wrap(a), sizeof v);
    return v;
}

template <typename T>
void put(std::uint32_t a, T v) { std::memcpy(g_memory + wrap(a), &v, sizeof v); }

std::uint32_t page_address(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t pw, std::uint32_t ph) {
    const std::uint32_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    return bp * 256 + ((x / pw) + (y / ph) * per_row) * 8192;
}

void raise(std::uint32_t bit) {
    g_csr |= bit;
    if (!(g_imr & (bit << 8))) hw::intc_raise(0);
}

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: return 8;
    case PSMT4: return 4;
    case PSMT8H: return 8;
    case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

struct DownloadKey {
    std::uint64_t buf, pos, reg;
    std::uint32_t offset, qwords;
    bool operator==(const DownloadKey &) const = default;
};

struct CachedDownload {
    DownloadKey key;
    std::vector<std::uint8_t> data;
    std::uint64_t used;
    std::uint64_t frame = 0;  // the frame the game last asked for this rectangle (frames_run)
};

// A cached download stands in for a fresh one only while the game reads the same rectangle every frame or so (the case the cache is
// for: the answer is then one frame old). A read of a rectangle last asked for longer ago than this waits for the real contents:
// Urban Reign reads its pause background once per pause, and the cache gave it the picture of the pause before.
constexpr std::uint64_t kCacheFrames = 2;

std::mutex g_cache_mutex;
std::vector<CachedDownload> g_download_cache;
std::uint64_t g_cache_clock = 0;
DownloadKey g_shadow{};
// The GS-to-memory download the last TRXDIR seen by the emulation thread started, latched at that write as the GS does (the game may
// set up its next transfer's registers before it is done reading). None while that TRXDIR started no download: a rectangle set up
// where the GIF scan does not see it (REGLIST, PATH1 on the vector thread) then keeps the FIFO reading as full (download_left).
struct ShadowDownload {
    bool active = false;
    std::uint32_t w = 0, h = 0, psm = 0;
    std::uint64_t qwords = 0;  // the rectangle's size, a last part-filled quadword counted
    std::uint32_t reads = 0;   // read_image calls since (PS2_TRACE_DOWNLOADS)
};
ShadowDownload g_shadow_download{};

void remember(const DownloadKey &key, const std::uint8_t *data, std::size_t bytes) {
    std::lock_guard lock(g_cache_mutex);
    auto it = std::find_if(g_download_cache.begin(), g_download_cache.end(), [&](const CachedDownload &c) { return c.key == key; });
    if (it == g_download_cache.end()) {
        if (g_download_cache.size() >= 16)
            g_download_cache.erase(std::min_element(g_download_cache.begin(), g_download_cache.end(),
                                                    [](const CachedDownload &a, const CachedDownload &b) { return a.used < b.used; }));
        it = g_download_cache.insert(g_download_cache.end(), CachedDownload{key, {}, 0});
    }
    it->data.assign(data, data + bytes);
    it->used = ++g_cache_clock;
    it->frame = frames_run();
}

void forget(const DownloadKey &key) {
    std::lock_guard lock(g_cache_mutex);
    std::erase_if(g_download_cache, [&](const CachedDownload &c) { return c.key == key; });
}

#ifdef PS2_GPU
std::vector<std::pair<std::uint32_t, std::uint32_t>> g_seen_ranges;
std::uint32_t g_transfer_serial = 0, g_stale_first = 0, g_stale_bytes = 0;
bool g_transfer_stale = false;

void download_source(const State &s) {
    gpu::capture_download(s.bitbltbuf, s.trxpos, s.trxreg);
    const std::uint32_t sbp = static_cast<std::uint32_t>(s.bitbltbuf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(s.bitbltbuf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(s.bitbltbuf >> 24) & 0x3Fu;
    const std::uint32_t x = static_cast<std::uint32_t>(s.trxpos) & 0x7FFu, y = static_cast<std::uint32_t>(s.trxpos >> 16) & 0x7FFu;
    const std::uint32_t w = static_cast<std::uint32_t>(s.trxreg) & 0xFFFu, h = static_cast<std::uint32_t>(s.trxreg >> 32) & 0xFFFu;
    const bool half = bits_per_pixel(spsm) == 16;
    const std::uint32_t pw = spsm == PSMT8 || spsm == PSMT4 ? 128 : 64, ph = spsm == PSMT4 ? 128 : spsm == PSMT8 || half ? 64 : 32;
    const std::uint32_t first = page_address(sbp, sbw, x, y, pw, ph);
    const std::uint32_t end = page_address(sbp, sbw, x + w - 1, y + h - 1, pw, ph) + 8192;
    ++g_transfer_serial;
    g_transfer_stale = false;
    if (!w || !h || x + w > 2048 || y + h > 2048 || end > kMemorySize) {
        gpu::download(g_memory);
        return;
    }
    const std::pair<std::uint32_t, std::uint32_t> range{first, end - first};
    if (queue::active() && std::find(g_seen_ranges.begin(), g_seen_ranges.end(), range) != g_seen_ranges.end()) {
        gpu::download_async(g_memory, first, end - first, g_transfer_serial);
        g_transfer_stale = true;
        g_stale_first = first;
        g_stale_bytes = end - first;
        return;
    }
    gpu::download(g_memory, first, end - first);
    g_seen_ranges.push_back(range);
    if (g_seen_ranges.size() > 8) g_seen_ranges.erase(g_seen_ranges.begin());
}
#endif

void exact_download() {
#ifdef PS2_GPU
    if (!g_transfer_stale) return;
    g_transfer_stale = false;
    if (!gpu::finish_download(g_transfer_serial)) gpu::download(g_memory, g_stale_first, g_stale_bytes);
#endif
}

void transfer_pixel(std::uint32_t value) {
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const std::uint32_t dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    const std::uint32_t dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    const std::uint32_t dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    const std::uint32_t dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    const std::uint32_t dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    const std::uint32_t rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!g_transfer.active || !rrw) return;
    write_pixel(dpsm, dbp, dbw, (dsax + g_transfer.x) & 0x7FFu, (dsay + g_transfer.y) & 0x7FFu, value);
    if (++g_transfer.x >= rrw) {
        g_transfer.x = 0;
        if (++g_transfer.y >= rrh) g_transfer.active = false;
    }
}

std::uint8_t g_carry[4];
std::size_t g_carried = 0;

void feed_image(const std::uint8_t *data, std::size_t bytes) {
#ifdef PS2_GPU
    if (gpu_on() && (g_state.trxdir & 3u) == 0) gpu::image_data(data, bytes);
#endif
    if (!cpu_raster()) return;
    if (!g_transfer.active || (g_state.trxdir & 3u) != 0) return;
    const std::uint32_t psm = static_cast<std::uint32_t>(g_state.bitbltbuf >> 56) & 0x3Fu;
    const std::uint32_t bits = bits_per_pixel(psm);
    if (bits == 24) {
        for (std::size_t i = 0; i < bytes && g_transfer.active; ++i) {
            g_carry[g_carried++] = data[i];
            if (g_carried == 3) {
                transfer_pixel(g_carry[0] | (g_carry[1] << 8) | (g_carry[2] << 16));
                g_carried = 0;
            }
        }
        return;
    }
    for (std::size_t bit = 0; bit + bits <= bytes * 8 && g_transfer.active; bit += bits) {
        std::uint32_t v = 0;
        if (bits == 4) v = (data[bit / 8] >> (bit & 4)) & 15u;
        else std::memcpy(&v, data + bit / 8, bits / 8);
        transfer_pixel(v);
    }
}

void local_copy() {
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    const std::uint32_t dir = static_cast<std::uint32_t>(pos >> 59) & 3u;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu, rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(rrw) * rrh);
    for (std::uint32_t y = 0; y < rrh; ++y)
        for (std::uint32_t x = 0; x < rrw; ++x)
            pixels[y * rrw + x] = read_pixel(spsm, sbp, sbw, (ssax + x) & 0x7FFu, (ssay + y) & 0x7FFu);
    for (std::uint32_t y = 0; y < rrh; ++y) {
        const std::uint32_t sy = (dir & 2u) ? rrh - 1 - y : y;
        for (std::uint32_t x = 0; x < rrw; ++x) {
            const std::uint32_t sx = (dir & 1u) ? rrw - 1 - x : x;
            write_pixel(dpsm, dbp, dbw, (dsax + x) & 0x7FFu, (dsay + y) & 0x7FFu, pixels[sy * rrw + sx]);
        }
    }
}

void load_clut(std::uint64_t tex0) {
    const std::uint32_t cld = static_cast<std::uint32_t>(tex0 >> 61) & 7u;
    static std::uint32_t cbp0 = ~0u, cbp1 = ~0u;
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu;
    const std::uint32_t before0 = cbp0, before1 = cbp1;
    bool skipped = false;
    switch (cld) {
    case 0: skipped = true; break;
    case 1: break;
    case 2: cbp0 = cbp; break;
    case 3: cbp1 = cbp; break;
    case 4: if (cbp0 == cbp) skipped = true; cbp0 = cbp; break;
    case 5: if (cbp1 == cbp) skipped = true; cbp1 = cbp; break;
    default: skipped = true; break;
    }
    if (trace::traced(trace::g_frame))
        std::fprintf(stderr, "[gs-clut] f%llu after #%llu tex0 %016llX cld %u cbp %X csa %llu csm %llu cpsm %llX psm %llX | cbp0 %X cbp1 %X | %s\n", static_cast<unsigned long long>(trace::g_frame),
                     static_cast<unsigned long long>(trace::g_number), static_cast<unsigned long long>(tex0), cld, cbp, static_cast<unsigned long long>((tex0 >> 56) & 0x1Fu),
                     static_cast<unsigned long long>((tex0 >> 55) & 1u), static_cast<unsigned long long>((tex0 >> 51) & 0xFu), static_cast<unsigned long long>((tex0 >> 20) & 0x3Fu), before0, before1,
                     skipped ? "skipped" : "loaded");
    if (skipped) return;
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t csa = static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu;
#ifdef PS2_GPU
    if (gpu_on()) gpu::load_clut(tex0, g_state.texclut);
#endif
    if (!cpu_raster()) return;
    const bool eight = psm == PSMT8 || psm == PSMT8H;
    const std::uint32_t entries = eight ? 256u : 16u;
    const std::uint32_t texclut = static_cast<std::uint32_t>(g_state.texclut);
    for (std::uint32_t i = 0; i < entries; ++i) {
        std::uint32_t x, y;
        if (csm) {
            const std::uint32_t cbw = texclut & 0x3Fu, cou = (texclut >> 6) & 0x3Fu, cov = (texclut >> 12) & 0x3FFu;
            x = cou * 16 + i;
            y = cov;
            const std::uint32_t c = read_pixel(cpsm == 0 ? PSMCT32 : cpsm, cbp, cbw, x, y);
            const std::uint32_t slot = (csa * 16 + i) & 511u;
            g_state.clut[slot] = c;
            continue;
        }
        if (cpsm == 0u || cpsm == 1u) {
            // CSM1 with a 32-bit CLUT. PCSX2 reads it with clutTableT32I8 (8-bit) / clutTableT32I4
            // (4-bit); unswizzled by the 32-bit page layout this is entry i at:
            if (eight) {
                x = (i & 7u) | ((i & 0x10u) >> 1);
                y = ((i >> 4u) & 0xEu) | ((i >> 3u) & 1u);
            } else {
                x = i & 7u;
                y = i >> 3;
            }
        } else if (eight) {
            // CSM1 with a 16-bit CLUT: the CLUT swizzle cancels the PSMCT16 storage, so it is linear.
            x = i & 15u;
            y = i >> 4;
        } else {
            x = i;
            y = 0u;
        }
        const std::uint32_t c = read_pixel(cpsm == 0 ? PSMCT32 : cpsm, cbp, 1, x, y);
        const std::uint32_t slot = eight ? i : ((csa & 15u) * 16u + i) & 255u;
        g_state.clut[slot] = c;
    }
}

}

std::uint8_t *memory() { return g_memory; }

void swizzle_tables(std::vector<std::uint32_t> &out) {
    out.clear();
    for (auto &row : g_off32) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz32) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off16) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off16s) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz16) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_offz16s) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off8) out.insert(out.end(), std::begin(row), std::end(row));
    for (auto &row : g_off4) out.insert(out.end(), std::begin(row), std::end(row));
}

// The base pointer (in 256-byte blocks) and buffer width of mip levels 0 to 6 (GS User's Manual: TEX0, TEX1 MTBA, MIPTBP1/2; docs/mipmap.md).
// MIPTBP1 holds levels 1 to 3 and MIPTBP2 levels 4 to 6, each as a 14-bit base pointer and a 6-bit width, 20 bits a level.
// With MTBA = 1 the chip works out levels 1 to 3 itself; the rule used here (each level right after the one before, the buffer width halved)
// is the natural packing and a guess in its details: the manual's restrictions on that mode are not checked.
void mip_levels(const Context &c, std::uint32_t bp[7], std::uint32_t bw[7]) {
    bp[0] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    bw[0] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    for (int n = 1; n <= 6; ++n) {
        const std::uint64_t r = n <= 3 ? c.miptbp1 : c.miptbp2;
        const int shift = ((n - 1) % 3) * 20;
        bp[n] = static_cast<std::uint32_t>(r >> shift) & 0x3FFFu;
        bw[n] = static_cast<std::uint32_t>(r >> (shift + 14)) & 0x3Fu;
    }
    if (!((c.tex1 >> 9) & 1u)) return;
    const std::uint32_t psm = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    const std::uint32_t tw = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u), th = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u);
    for (std::uint32_t n = 1; n <= 3; ++n) {
        const std::uint32_t w = 1u << (tw > n - 1 ? tw - (n - 1) : 0u), h = 1u << (th > n - 1 ? th - (n - 1) : 0u);
        const std::uint32_t bytes = w * h * bits_per_pixel(psm) / 8u;
        bp[n] = (bp[n - 1] + std::max(1u, (bytes + 255u) / 256u)) & 0x3FFFu;
        bw[n] = std::max(1u, bw[n - 1] / 2u);
    }
}

std::uint32_t address32(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    return wrap(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
}

std::uint32_t read_pixel(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    switch (psm) {
    case PSMCT32: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
    case PSMCT24: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) & 0xFFFFFFu;
    case PSMZ32: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63]);
    case PSMZ24: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63]) & 0xFFFFFFu;
    case PSMCT16: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16[y & 63][x & 63]);
    case PSMCT16S: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16s[y & 63][x & 63]);
    case PSMZ16: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16[y & 63][x & 63]);
    case PSMZ16S: return get<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16s[y & 63][x & 63]);
    case PSMT8: return get<std::uint8_t>(page_address(bp, bw, x, y, 128, 64) + g_off8[y & 63][x & 127]);
    case PSMT4: {
        const std::uint32_t n = g_off4[y & 127][x & 127];
        const std::uint8_t b = get<std::uint8_t>(page_address(bp, bw, x, y, 128, 128) + n / 2);
        return (n & 1u) ? b >> 4 : b & 15u;
    }
    case PSMT8H: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 24;
    case PSMT4HL: return (get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 24) & 15u;
    case PSMT4HH: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]) >> 28;
    default: return get<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63]);
    }
}

void write_pixel(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t value) {
    switch (psm) {
    case PSMCT32: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63], value); break;
    case PSMZ32: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63], value); break;
    case PSMCT24: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xFF000000u) | (value & 0xFFFFFFu));
        break;
    }
    case PSMZ24: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_offz32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xFF000000u) | (value & 0xFFFFFFu));
        break;
    }
    case PSMCT16: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMCT16S: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_off16s[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMZ16: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMZ16S: put<std::uint16_t>(page_address(bp, bw, x, y, 64, 64) + g_offz16s[y & 63][x & 63], static_cast<std::uint16_t>(value)); break;
    case PSMT8: put<std::uint8_t>(page_address(bp, bw, x, y, 128, 64) + g_off8[y & 63][x & 127], static_cast<std::uint8_t>(value)); break;
    case PSMT4: {
        const std::uint32_t n = g_off4[y & 127][x & 127];
        const std::uint32_t a = page_address(bp, bw, x, y, 128, 128) + n / 2;
        std::uint8_t b = get<std::uint8_t>(a);
        b = (n & 1u) ? static_cast<std::uint8_t>((b & 0x0Fu) | ((value & 15u) << 4)) : static_cast<std::uint8_t>((b & 0xF0u) | (value & 15u));
        put<std::uint8_t>(a, b);
        break;
    }
    case PSMT8H: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0x00FFFFFFu) | (value << 24));
        break;
    }
    case PSMT4HL: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0xF0FFFFFFu) | ((value & 15u) << 24));
        break;
    }
    case PSMT4HH: {
        const std::uint32_t a = page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63];
        put<std::uint32_t>(a, (get<std::uint32_t>(a) & 0x0FFFFFFFu) | ((value & 15u) << 28));
        break;
    }
    default: put<std::uint32_t>(page_address(bp, bw, x, y, 64, 32) + g_off32[y & 31][x & 63], value); break;
    }
}

void init() {
    static bool built = false;
    if (built) return;
    build_tables();
    built = true;
#ifdef PS2_GPU
    const char *backend = std::getenv("PS2_GS");
    const gpu::Mode wanted = !backend || std::strcmp(backend, "gpu") == 0 ? gpu::Mode::primary : std::strcmp(backend, "both") == 0 ? gpu::Mode::mirror : gpu::Mode::off;
    if (wanted != gpu::Mode::off && !gpu::init(wanted)) std::fprintf(stderr, "[gs] WebGPU unavailable, using the software renderer\n");
#endif
}

void render_reset() {
#ifdef PS2_GPU
    g_seen_ranges.clear();
    g_transfer_stale = false;
#endif
    init();
    std::memset(&g_state, 0, sizeof g_state);
    std::memset(g_memory, 0, sizeof g_memory);
    ++g_setup_generation;
    g_transfer = Transfer{};
    g_primitives = 0;
    raster::reset();
}

// A reset through CSR clears the drawing environment, not just the vertex queue,
// as PCSX2 does: Downhill Domination's movie player leaves SCANMSK set for it.
void soft_reset() {
    std::uint32_t clut[512];
    std::memcpy(clut, g_state.clut, sizeof clut);
    std::memset(&g_state, 0, sizeof g_state);
    std::memcpy(g_state.clut, clut, sizeof clut);
    ++g_setup_generation;
}

void reset() {
    g_shadow = DownloadKey{};
    g_shadow_download = ShadowDownload{};
    {
        std::lock_guard lock(g_cache_mutex);
        g_download_cache.clear();
    }
    g_csr = 0x551B4000ull;
    g_imr = 0x7F00ull;
    g_finish_pending = 0;
    g_finish_queued = 0;
    if (queue::active()) queue::post(queue::kReset, 0, 0, nullptr, 0);
    else render_reset();
}

// Draw trace, to find which draws make a part of the picture (docs/gow2-shadows.md, "The draw trace"):
// PS2_TRACE_DRAWS=<frame>[,<count>] prints the GS draws of <count> frames (default 1) from <frame> on, to stderr. A frame
// is the time from one vertical blank to the next, numbered like the --frames-dir pictures and --press (the numbers go on
// after --load-state); the draws of frame N first show in the picture of frame N+1 or later. Primitives in a row that draw
// with the same registers share one line: their numbers within the frame, how many, the box they cover, the first one's
// vertices, then the registers. Image transfers into GS memory and copies inside it get a [gs-xfer] line.
// PS2_DRAW_RANGE=<first>,<last> draws only the primitives with those numbers in the traced frames and skips the others,
// to see what the frame looks like part way through; PS2_DRAW_SKIP=<first>,<last> skips just those, to see what they add.
// PS2_TRACE_PIXEL=<x>,<y> adds a [gs-pixel] line for every primitive of the traced frames that reaches that pixel (of any
// buffer): what became of it (drawn, or which test stopped it), the pixel and depth before and after (software renderer).
// Exact frame borders need one thread (--frames-dir or PS2_ONE_THREAD=1); with threads they can be off by a few draws.
namespace trace {

const char *spec() {
    static const char *value = std::getenv("PS2_TRACE_DRAWS");
    return value;
}

extern const bool g_any = std::getenv("PS2_TRACE_DRAWS") != nullptr;

std::uint64_t g_frame = 0;  // frame of the draws the render side is doing now
std::uint64_t g_number = 0; // primitives so far in this frame
std::string g_state;        // registers of the line being collected
std::uint64_t g_first = 0, g_count = 0, g_line_frame = 0;
int g_x0, g_y0, g_x1, g_y1;
std::string g_vertices;

bool traced(std::uint64_t frame) {
    if (!spec()) [[likely]] return false;
    static const std::uint64_t from = std::strtoull(spec(), nullptr, 10);
    static const std::uint64_t count = std::strchr(spec(), ',') ? std::strtoull(std::strchr(spec(), ',') + 1, nullptr, 10) : 1;
    return frame >= from && frame < from + count;
}

void flush() {
    if (!g_count) return;
    std::fprintf(stderr, "[gs-draw] f%llu #%llu-%llu n%llu box %d,%d-%d,%d | %s| %s\n", static_cast<unsigned long long>(g_line_frame),
                 static_cast<unsigned long long>(g_first), static_cast<unsigned long long>(g_first + g_count - 1), static_cast<unsigned long long>(g_count), g_x0, g_y0,
                 g_x1, g_y1, g_vertices.c_str(), g_state.c_str());
    g_count = 0;
}

void frame_start(std::uint64_t frame) {
    if (spec()) flush();
    g_frame = frame;
    g_number = 0;
    raster::g_probe.on = false;
}

std::string registers(const State &s, std::uint64_t attr) {
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    char line[1024];
    std::snprintf(line, sizeof line,
                  "prim %llu%s%s%s%s%s%s ctx%llu | FRAME fbp %llX fbw %llu psm %02llX fbmsk %08llX | ZBUF zbp %llX psm %02llX zmsk %llu | TEST ate %llu atst %llu aref %02llX"
                  " afail %llu date %llu datm %llu zte %llu ztst %llu | ALPHA a%llu b%llu c%llu d%llu fix %02llX pabe %llu fba %llu colclamp %llu | TEX0 tbp %llX tbw %llu"
                  " psm %02llX %llux%llu tcc %llu tfx %llu cbp %llX cpsm %02llX csm %llu csa %llu | TEX1 lcm %llu mxl %llu mmag %llu mmin %llu l %llu k %llu | CLAMP wms %llu"
                  " wmt %llu u %llu-%llu v %llu-%llu | TEXA ta0 %02llX aem %llu ta1 %02llX | dthe %llu dimx %016llX | scissor %llu,%llu-%llu,%llu scanmsk %llu ",
                  u(s.prim & 7u), (attr & 0x8u) ? " IIP" : "", (attr & 0x10u) ? " TME" : "", (attr & 0x20u) ? " FGE" : "", (attr & 0x40u) ? " ABE" : "",
                  (attr & 0x80u) ? " AA1" : "", (attr & 0x100u) ? " FST" : "", u((attr >> 9) & 1u), u(c.frame & 0x1FFu) * 32, u((c.frame >> 16) & 0x3Fu),
                  u((c.frame >> 24) & 0x3Fu), u(c.frame >> 32), u(c.zbuf & 0x1FFu) * 32, u(0x30u | ((c.zbuf >> 24) & 0xFu)), u((c.zbuf >> 32) & 1u), u(c.test & 1u),
                  u((c.test >> 1) & 7u), u((c.test >> 4) & 0xFFu), u((c.test >> 12) & 3u), u((c.test >> 14) & 1u), u((c.test >> 15) & 1u), u((c.test >> 16) & 1u),
                  u((c.test >> 17) & 3u), u(c.alpha & 3u), u((c.alpha >> 2) & 3u), u((c.alpha >> 4) & 3u), u((c.alpha >> 6) & 3u), u((c.alpha >> 32) & 0xFFu),
                  u(s.pabe & 1u), u(c.fba & 1u), u(s.colclamp & 1u), u(c.tex0 & 0x3FFFu), u((c.tex0 >> 14) & 0x3Fu), u((c.tex0 >> 20) & 0x3Fu),
                  1ull << ((c.tex0 >> 26) & 0xFu), 1ull << ((c.tex0 >> 30) & 0xFu), u((c.tex0 >> 34) & 1u), u((c.tex0 >> 35) & 3u), u((c.tex0 >> 37) & 0x3FFFu),
                  u((c.tex0 >> 51) & 0xFu), u((c.tex0 >> 55) & 1u), u((c.tex0 >> 56) & 0x1Fu), u(c.tex1 & 1u), u((c.tex1 >> 2) & 7u), u((c.tex1 >> 5) & 1u),
                  u((c.tex1 >> 6) & 7u), u((c.tex1 >> 19) & 3u), u((c.tex1 >> 32) & 0xFFFu), u(c.clamp & 3u), u((c.clamp >> 2) & 3u), u((c.clamp >> 4) & 0x3FFu),
                  u((c.clamp >> 14) & 0x3FFu), u((c.clamp >> 24) & 0x3FFu), u((c.clamp >> 34) & 0x3FFu), u(s.texa & 0xFFu), u((s.texa >> 15) & 1u),
                  u((s.texa >> 32) & 0xFFu), u(s.dthe & 1u), u(s.dimx), u(c.scissor & 0x7FFu), u((c.scissor >> 32) & 0x7FFu), u((c.scissor >> 16) & 0x7FFu),
                  u((c.scissor >> 48) & 0x7FFu), u(s.scanmsk & 3u));
    return line;
}

// PS2_DUMP_TEXAT=<n>,<path prefix>: at primitive <n> of the traced frame, writes the texture it uses (raw indices or colours,
// <prefix>_tex.pgm / .ppm) and the 256 palette entries the software renderer holds (<prefix>_clut.txt).
void dump_texture(const State &s, std::uint64_t attr, const char *spec) {
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const char *comma = std::strchr(spec, ',');
    if (!comma) return;
    const std::string prefix = comma + 1;
    const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0 & 0x3FFFu), tbw = static_cast<std::uint32_t>((c.tex0 >> 14) & 0x3Fu), psm = static_cast<std::uint32_t>((c.tex0 >> 20) & 0x3Fu);
    const std::uint32_t w = 1u << ((c.tex0 >> 26) & 0xFu), h = 1u << ((c.tex0 >> 30) & 0xFu);
    const bool indexed = psm == PSMT8 || psm == PSMT4;
    std::FILE *f = os::open((prefix + (indexed ? "_tex.pgm" : "_tex.ppm")).c_str(), "wb");
    if (f) {
        std::fprintf(f, indexed ? "P5\n%u %u\n255\n" : "P6\n%u %u\n255\n", w, h);
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint32_t v = read_pixel(psm, tbp, tbw, x, y);
                const std::uint8_t px[3] = {static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v >> 16)};
                std::fwrite(px, 1, indexed ? 1 : 3, f);
            }
        std::fclose(f);
    }
    f = os::open((prefix + "_clut.txt").c_str(), "wb");
    if (f) {
        for (int i = 0; i < 256; ++i) std::fprintf(f, "%02X %08X\n", i, s.clut[i]);
        std::fclose(f);
    }
}

// Called for every primitive; false: skip drawing it (PS2_DRAW_RANGE).
bool draw(const State &s, int needed) {
    if (!traced(g_frame)) [[likely]] return true;
    static const char *range = std::getenv("PS2_DRAW_RANGE");
    static const std::uint64_t first = range ? std::strtoull(range, nullptr, 10) : 0;
    static const std::uint64_t last = range && std::strchr(range, ',') ? std::strtoull(std::strchr(range, ',') + 1, nullptr, 10) : ~0ull;
    static const char *skip = std::getenv("PS2_DRAW_SKIP");
    static const std::uint64_t skip_first = skip ? std::strtoull(skip, nullptr, 10) : 1;
    static const std::uint64_t skip_last = skip && std::strchr(skip, ',') ? std::strtoull(std::strchr(skip, ',') + 1, nullptr, 10) : skip_first;
    const std::uint64_t n = g_number++;
    if (static const char *vd = std::getenv("PS2_DUMP_VU1AT"); vd && std::strchr(vd, ',') && n == std::strtoull(vd, nullptr, 10)) ps2::vu::trace_dump(std::strchr(vd, ',') + 1);
    static const char *dump_at = std::getenv("PS2_DUMP_TEXAT");
    if (dump_at && n == std::strtoull(dump_at, nullptr, 10)) dump_texture(s, s.prmodecont & 1u ? s.prim : (s.prim & 7u) | (s.prmode & ~7ull), dump_at);
    raster::g_probe = raster::Probe{std::getenv("PS2_TRACE_PIXEL") != nullptr, g_frame, n};
    std::uint64_t attr = s.prim;
    if (!(s.prmodecont & 1u)) attr = (s.prim & 7u) | (s.prmode & ~7ull);
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i = 0; i < needed; ++i) {
        const int x = (static_cast<int>(s.queue[i].x) - ofx) >> 4, y = (static_cast<int>(s.queue[i].y) - ofy) >> 4;
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
    }
    if (static const char *tv = std::getenv("PS2_TRACE_VERTS"); tv && n >= std::strtoull(tv, nullptr, 10) && n <= (std::strchr(tv, ',') ? std::strtoull(std::strchr(tv, ',') + 1, nullptr, 10) : ~0ull)) {
        std::fprintf(stderr, "[gs-vert] f%llu #%llu", static_cast<unsigned long long>(g_frame), static_cast<unsigned long long>(n));
        for (int i = 0; i < needed; ++i) {
            const Vertex &v = s.queue[i];
            std::fprintf(stderr, " | %.3f %.3f %u %.5f %.5f %.5f", (static_cast<int>(v.x) - ofx) / 16.0, (static_cast<int>(v.y) - ofy) / 16.0, v.z, v.s, v.t, v.q);
        }
        std::fprintf(stderr, "\n");
    }
    std::string state = registers(s, attr);
    { char tail[32]; std::snprintf(tail, sizeof tail, "| vu1pc %X ", ps2::vu::g_trace_vu1_pc); state += tail; }
    if (g_count && state == g_state && n == g_first + g_count) {
        ++g_count;
        g_x0 = std::min(g_x0, x0), g_y0 = std::min(g_y0, y0), g_x1 = std::max(g_x1, x1), g_y1 = std::max(g_y1, y1);
    } else {
        flush();
        g_state.swap(state);
        g_first = n, g_count = 1, g_line_frame = g_frame;
        g_x0 = x0, g_y0 = y0, g_x1 = x1, g_y1 = y1;
        g_vertices.clear();
        for (int i = 0; i < needed; ++i) {
            const Vertex &v = s.queue[i];
            char text[192];
            std::snprintf(text, sizeof text, "v%d %.4g,%.4g z %X rgba %02X%02X%02X%02X stq %.4g,%.4g,%.4g uv %.4g,%.4g ", i, (static_cast<int>(v.x) - ofx) / 16.0,
                          (static_cast<int>(v.y) - ofy) / 16.0, v.z, v.r, v.g, v.b, v.a, v.s, v.t, v.q, v.u / 16.0, v.v / 16.0);
            g_vertices += text;
        }
    }
    return n >= first && n <= last && !(skip && n >= skip_first && n <= skip_last);
}

void transfer(const State &s, std::uint64_t dir) {
    if (!traced(g_frame)) [[likely]] return;
    flush();
    const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    const std::uint64_t b = s.bitbltbuf;
    std::fprintf(stderr, "[gs-xfer] f%llu after #%llu dir %llu | src bp %llX bw %llu psm %02llX at %llu,%llu | dst bp %llX bw %llu psm %02llX at %llu,%llu | %llux%llu\n",
                 u(g_frame), u(g_number), u(dir & 3u), u(b & 0x3FFFu), u((b >> 16) & 0x3Fu), u((b >> 24) & 0x3Fu), u(s.trxpos & 0x7FFu), u((s.trxpos >> 16) & 0x7FFu),
                 u((b >> 32) & 0x3FFFu), u((b >> 48) & 0x3Fu), u((b >> 56) & 0x3Fu), u((s.trxpos >> 32) & 0x7FFu), u((s.trxpos >> 48) & 0x7FFu), u(s.trxreg & 0xFFFu),
                 u((s.trxreg >> 32) & 0xFFFu));
}

}

int g_draw_path = 0;

// Widescreen HUD: with a game's 16:9 patch (the 3D camera made wider, framework.md 5) the 2D the game draws itself (menus, HUD, text)
// would be stretched like the rest of the picture. 2D shapes are drawn 3/4 as wide around the middle of the frame (and a narrow scissor
// with them): the HUD keeps its 4:3 shape in the middle of the 16:9 picture. In 16:10 (Options::wide_10) it is 5/6 wherever this file says 3/4. A menu's page is 21/26 wide (lowered; 35/39). 2D = from the EE (PATH2/3), or from VU1 with one depth and
// one Q on every vertex (FFX draws its windows there); textured only from the game's HUD textures (PS2_WIDE_HUD_TBP=lo-hi, hex block
// numbers; FFX 3200-3FFF, which its 3D also uses, with perspective); and narrower than 95 % of the frame (fades, copies of the picture
// and full-width backgrounds stay as they are). On while the picture is 16:9. PS2_WIDE_HUD_LOG=1 lists each kind of shape.
// Not HUD, though it is 2D (2026-12-26): the shadows, glows, smoke and flares of the scene. The game puts them where its camera says, so they are right as
// they are. They are tested against the scene's depth, or come textured on path 3; what a game draws over its picture is not tested, or always passes.
// In a menu there is no scene (set_wide_scene): all of it is the page. The sphere grid of Final Fantasy X is drawn with depth tests and textures of its own,
// stones larger than the screen included: squeezed whole, its spheres stay round, and what it draws beyond the 4:3 picture fills the sides.
namespace {
struct WideHud {
    bool on = false;
    std::uint32_t lo = 0, hi = 0;
    WideHud() {
        const char *tbp = std::getenv("PS2_WIDE_HUD_TBP");
        unsigned a = 0, b = 0;
        if (tbp && std::sscanf(tbp, "%x-%x", &a, &b) == 2 && a <= b) on = true, lo = a, hi = b;
    }
};
const WideHud g_wide_hud;
// What is squeezed for the wide picture (ten: 16:10, not 16:9), and what is let out again
constexpr std::int64_t squeezed(bool ten, std::int64_t v) { return ten ? v * 5 / 6 : v * 3 / 4; }
constexpr std::int64_t squeezed_up(bool ten, std::int64_t v) { return ten ? (v * 5 + 5) / 6 : (v * 3 + 3) / 4; }   // (rounded up)
// The same downwards, for a picture that is cut at the top and the bottom (gpu.cpp crop_film): the console's TV gave its 416 lines the height of 448, so what is as wide as the wide screen
// is 336 of them high in 16:9 (21/26), and 373 in 16:10 (35/39). With 3/4 and 5/6 the people were 7 % too thin (27/12)
constexpr std::int64_t lowered(bool ten, std::int64_t v) { return ten ? v * 35 / 39 : v * 21 / 26; }
constexpr std::int64_t lowered_up(bool ten, std::int64_t v) { return ten ? (v * 35 + 38) / 39 : (v * 21 + 25) / 26; }   // (rounded up)
constexpr std::int64_t let_out(bool ten, std::int64_t v) { return ten ? v * 39 / 35 : v * 26 / 21; }

// The shape's vertices squeezed into `out` (true), or false to draw them as they are.
// PS2_WIDE_HUD_LOG=1: each kind of shape (path, primitive, textured, texture block, width in tenths of the scissor) once, for finding
// a game's HUD.
void wide_hud_log(const State &s, int needed, std::uint64_t pm, const Context &c) {
    static const bool on = std::getenv("PS2_WIDE_HUD_LOG") != nullptr;
    if (!on) return;
    static std::mutex m;
    static std::vector<std::uint64_t> seen;
    const std::int64_t x0 = static_cast<std::int64_t>(c.scissor & 0x7FFu), x1 = static_cast<std::int64_t>((c.scissor >> 16) & 0x7FFu);
    std::int64_t lo = INT64_MAX, hi = INT64_MIN;
    for (int i = 0; i < needed; ++i) lo = std::min<std::int64_t>(lo, s.queue[i].x), hi = std::max<std::int64_t>(hi, s.queue[i].x);
    const std::uint64_t tenths = static_cast<std::uint64_t>(std::clamp<std::int64_t>((hi - lo) * 10 / std::max<std::int64_t>(16, (x1 - x0 + 1) * 16), 0, 10));
    const std::uint64_t tme = (pm >> 4) & 1u, tbp = tme ? (c.tex0 & 0x3FFFu) : 0;
    const std::uint64_t fst = (pm >> 8) & 1u | ((c.test >> 16) & 7u) << 1;  // fst, zte, ztst
    const std::uint64_t key = static_cast<std::uint64_t>(g_draw_path) | (s.prim & 7u) << 2 | tme << 5 | tbp << 6 | tenths << 20 | fst << 24;
    std::lock_guard lock(m);
    if (std::find(seen.begin(), seen.end(), key) != seen.end() || seen.size() > 4000) return;
    seen.push_back(key);
    std::fprintf(stderr, "[hud] path %d fst %u prim %u tex %u tbp %04X psm %02X width %u/10 at x %lld (ofx %u, scissor %lld-%lld)\n", g_draw_path, static_cast<unsigned>(fst),
                 static_cast<unsigned>(s.prim & 7u), static_cast<unsigned>(tme), static_cast<unsigned>(tbp), static_cast<unsigned>((c.tex0 >> 20) & 0x3Fu),
                 static_cast<unsigned>(tenths), static_cast<long long>(lo / 16), static_cast<unsigned>((c.xyoffset & 0xFFFFu) / 16), static_cast<long long>(x0),
                 static_cast<long long>(x1));
}

// 2D screens: frames in a row without a shape from VU1 (counted in kick, decided at each vblank, wide_frame_end)
// A 2D screen (sphere grid, map, full menus) draws nothing through path 1 (the 3D goes through VU1).
// Vblanks where nothing was drawn (a 25 fps game, loading) count for neither side; the screen turns
// 2D after 15 drawn vblanks without path 1 (fades and short gaps stay 16:9) and back after 2 with it.
int g_path1_shapes = 0, g_frames_2d = 0, g_frames_3d = 0;
bool g_is_2d = false;
int g_path_shapes[4] = {};  // shapes per path since the last vblank
std::atomic<bool> g_screen_2d{false};
void wide_frame_end() {
    if (!g_wide_hud.on) return;
    static const bool log = std::getenv("PS2_WIDE_HUD_LOG") != nullptr;
    static int changes = 0;
    const bool was = g_is_2d;
    if (g_path1_shapes) g_frames_2d = 0, g_frames_3d = std::min(g_frames_3d + 1, 1000);
    else if (g_path_shapes[0] + g_path_shapes[2] + g_path_shapes[3]) g_frames_3d = 0, g_frames_2d = std::min(g_frames_2d + 1, 1000);
    if (!g_is_2d && g_frames_2d >= 15) g_is_2d = true;
    else if (g_is_2d && g_frames_3d >= 2) g_is_2d = false;
    const bool now = g_is_2d;
    if (log && was != now && changes++ < 60)
        std::fprintf(stderr, "[hud] f%llu 2D screen %s (shapes since the last vblank by path 0:%d 1:%d 2:%d 3:%d)\n", static_cast<unsigned long long>(trace::g_frame),
                     now ? "on" : "off", g_path_shapes[0], g_path_shapes[1], g_path_shapes[2], g_path_shapes[3]);
    for (int &n : g_path_shapes) n = 0;
    g_path1_shapes = 0;
    g_screen_2d.store(now, std::memory_order_relaxed);
}

// The middle of what the TV shows, in pixels of the frame buffer: the displayed rectangle (DISPLAY2 DW / MAGH from DISPFB2 DBX), or the
// middle of the frame buffer's width when the display says nothing usable. (The load screen draws into a 640-wide buffer and shows its
// left 512: squeezed around 320, its windows sat left of the middle, 2026-12-17.)
std::int64_t shown_middle(std::int64_t fbw) {
    const std::uint64_t disp = g_display[1], fb = g_dispfb[1];
    const std::int64_t magh = static_cast<std::int64_t>((disp >> 23) & 0xFu) + 1;
    const std::int64_t w = (static_cast<std::int64_t>((disp >> 32) & 0xFFFu) + 1) / magh, x = static_cast<std::int64_t>((fb >> 32) & 0x7FFu);
    if (w < 64 || x + w > fbw + 64) return fbw / 2;
    return x + w / 2;
}
// The width the TV shows (the same rectangle), else the frame buffer's
std::int64_t shown_width(std::int64_t fbw) {
    const std::uint64_t disp = g_display[1], fb = g_dispfb[1];
    const std::int64_t magh = static_cast<std::int64_t>((disp >> 23) & 0xFu) + 1;
    const std::int64_t w = (static_cast<std::int64_t>((disp >> 32) & 0xFFFu) + 1) / magh, x = static_cast<std::int64_t>((fb >> 32) & 0x7FFu);
    return w < 64 || x + w > fbw + 64 ? fbw : std::min(w, fbw);
}

// The middle of the lines the TV shows, in lines of the frame buffer (0: the display says nothing usable)
std::int64_t shown_middle_line() {
    const std::uint64_t disp = g_display[1], fb = g_dispfb[1];
    std::int64_t h = (static_cast<std::int64_t>((disp >> 44) & 0x7FFu) + 1) / (static_cast<std::int64_t>((disp >> 27) & 3u) + 1);
    if ((g_smode2 & 3u) == 3u) h /= 2;   // interlaced, each field with every line of the frame buffer
    return h < 64 ? 0 : static_cast<std::int64_t>((fb >> 43) & 0x7FFu) + h / 2;
}

extern std::uint64_t g_group_clock;
std::atomic<std::uint32_t> g_scene_next{0};   // as the game's thread sets it: bit 0 the picture is a painting, bit 1 a menu, bit 2 one that goes on beyond the 4:3 picture, bit 3 the room is a painting, bit 4 one picture seen whole (bits 8-15: the light left at the sides, percent; bits 16-19: its band)
std::uint32_t g_scene = 0;                    // the same for the pictures being drawn (drawing thread): it travels with the vblank
void scene_starts(std::uint32_t bits) { g_scene = bits, ++g_group_clock; }
// For each frame buffer, whether the picture in it was made for 4:3: a room that is a painting, or a film, which the processor uploads into the picture. It goes with
// the picture to the screen (gpu.hpp DisplaySource), which can be from before the room changed or the film ended. Drawing thread only.
std::array<bool, 512> g_flat_of{};
std::array<bool, 512> g_film_of{};            // the picture in it is a film that is shown whole, in 4:3 (Options::film_whole): not cut, and what is drawn on it stays as the game drew it
std::array<std::uint64_t, 512> g_film_at{};   // the vblank of the last piece of a film
std::uint32_t g_shown_fb[2] = {~0u, ~0u};     // the buffers that were on the screen last
[[maybe_unused]] void wide_upload(const State &s) {
    const std::uint32_t dbp = static_cast<std::uint32_t>(s.bitbltbuf >> 32) & 0x3FFFu, psm = static_cast<std::uint32_t>(s.bitbltbuf >> 56) & 0x3Fu;
    std::uint32_t fbp = dbp >> 5;
    if ((dbp & 31u) || (psm > 2u && psm != 0xAu) || (fbp != g_shown_fb[0] && fbp != g_shown_fb[1])) return;
    // The second of the two buffers, written as the lines below the first (Final Fantasy X puts every second picture of a film there, from line 416 of the first)
    const std::uint32_t at = fbp + (static_cast<std::uint32_t>(s.trxpos >> 48) & 0x7FFu) / (psm > 1u ? 64u : 32u) * (static_cast<std::uint32_t>(s.bitbltbuf >> 48) & 0x3Fu);
    for (const std::uint32_t shown : g_shown_fb) if (shown != ~0u && shown > fbp && shown <= at) fbp = shown;
    g_film_of[fbp] = ps2::g_options.film_whole, g_flat_of[fbp] = !g_film_of[fbp], g_film_at[fbp] = g_group_clock;
}
[[maybe_unused]] bool shown_flat(std::uint32_t fbp) {   // the picture in this buffer goes to the screen
    if (g_shown_fb[0] != fbp) g_shown_fb[1] = g_shown_fb[0], g_shown_fb[0] = fbp;
    return g_flat_of[fbp];
}
[[maybe_unused]] bool shown_film(std::uint32_t fbp) { return g_film_of[fbp]; }
std::atomic<std::uint32_t> g_as_is{0};                      // a bit for each path, primitive, and textured or not (wide_as_is)
// Groups of the HUD that belong to a side of the wide screen, found by how the game draws them (drawing thread only; wide_hud, wide_hud_scissor):
// - the small map, and the radar of a blitzball match: path 3, untextured, through a scissor of its own near a side of the picture. Its marks can stand out of it,
//   and are drawn after it through the whole picture: what lies on it, or beside it, goes with it. It keeps a margin (rules.txt, corner).
// - the bars of a blitzball match (a player's numbers, the time): sprites with a texture, on path 3, from the middle to the right side and past it. They reach the
//   side of the wide screen too, and the name written beside a bar goes with it.
struct Group {
    int side = 0;                      // 1 left, 2 right (0: in the middle, the big map)
    std::int64_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;   // pixels of the frame buffer
    std::uint64_t seen = 0;            // the vblank it was drawn in
};
Group g_corner, g_bars[8];
// - the windows of the left half of a page that goes on beyond the 4:3 picture (the sphere grid: whose turn it is, what to do, the list of spheres). The game makes
//   each darker first, a plain shape of an own way of mixing, then its frame, then what is in it. One that comes from outside of the 4:3 picture (its frame has no
//   left side) would hang in the middle of nothing. All that lies on one goes with it.
struct Pane { std::int64_t x0, x1, y0, y1; };
Pane g_panes[8];
int g_pane_count = 0;
std::uint32_t g_pane_fb = ~0u;         // the picture they are in
std::array<std::atomic<std::uint32_t>, 4> g_edge{};   // the bars of a page (wide_edge): the colour, bit 24 set, and the least height above it
std::uint64_t g_group_clock = 0;       // vblanks, scene_starts
int g_side = 0;                        // of the shape wide_hud looked at last, for its scissor
std::int64_t g_side_in = 0, g_side_down = 0;
std::atomic<int> g_corner_in{0}, g_corner_y{0};
// The sides of a picture as wide as a menu's page (wide_hud): its edges go on to the sides of the wide screen. Three vertices for each triangle, or two for a sprite
constexpr int kStrips = 64;
Vertex g_wing[kStrips * 6];
int g_wings = 0;
bool g_wing_smooth = false;            // they lose light towards the side
std::uint32_t g_wing_marks = 0;        // gpu::draw's marks for them: none, or the strips of a page that fills the screen
std::uint32_t g_hud_marks = 0;         // and for the shape itself
std::atomic<std::uint32_t> g_fill_depth{0};   // wide_fill: the depth such a page's picture is drawn at
std::uint32_t g_fill_fb = ~0u;         // the picture being drawn is such a page
Pane g_popups[4];                      // the windows over its middle: what lies on them stays with them
struct Band { int top = 0, end = 0, left = 0, right = 0, low = 0; };   // wide_band
Band g_band_of[15];
int g_bands = 0;
int g_popup_count = 0;
struct Gather { std::uint32_t picture = 0; int from[2] = {}, to[2] = {}; };
Gather g_gathers[4];                   // wide_gather
int g_gather_count = 0;
std::uint32_t g_gather_fb = ~0u;       // the picture being drawn is a page of those
bool g_page_wide = false;              // the shape wide_hud looked at last is a page's: 21/26 wide, not 3/4 (its scissor too)
bool g_smooth = false;                 // it is a copy of a picture, drawn larger: read between its samples, whatever the game's filter

// The strip a game writes the subtitles of a film on (wide_hud): its buffer, its lines, when it was made black, and how many lines its copy goes down (up: less than none)
std::uint32_t g_strip_fb = ~0u;
std::int64_t g_strip = 0, g_strip_up = 0;
std::uint64_t g_strip_at = 0;
// The shape's vertices squeezed into `out` (true), or false to draw them as they are.
[[gnu::noinline]] bool wide_hud(const State &s, int needed, Vertex *out) {
    // 16:9 only (stretch is the console's own picture, stretched); with bars on 2D screens those are shown in 4:3, as they are
    if (!ps2::g_options.widescreen || ps2::g_options.stretch) return false;
    if (ps2::g_options.wide_bars && (g_screen_2d.load(std::memory_order_relaxed) || (g_scene & 1u))) return false;
    const bool ten = ps2::g_options.wide_10;
    const std::uint64_t pm = (s.prmodecont & 1u) ? s.prim : s.prmode;
    const Context &c = s.ctx[(pm >> 9) & 1u];
    const std::uint32_t fbp = static_cast<std::uint32_t>(c.frame) & 0x1FFu;
    static std::uint64_t marked = 0;
    static std::uint32_t marked_fb = ~0u;
    if (marked != g_group_clock || marked_fb != fbp) {   // the picture in this buffer is drawn as this scene is (not a film with something on it)
        marked = g_group_clock, marked_fb = fbp;
        if (g_group_clock - g_film_at[fbp] > 8) g_flat_of[fbp] = g_scene & 1u, g_film_of[fbp] = false;
    }
    wide_hud_log(s, needed, pm, c);
    g_page_wide = g_smooth = false;
    if (g_draw_path == 1) return false;                                                // from VU1: put there by the game's camera
    const bool textured = (pm >> 4) & 1u, tested = (c.test >> 16) & 1u, spread = g_scene & 4u;
    const bool uv = (pm >> 8) & 1u, page = (g_scene & 2u) && (spread || g_draw_path != 3 || (textured && uv));   // (what else comes on path 3 is the room's, drawn again while a menu closes)
    const std::uint32_t depth = static_cast<std::uint32_t>(c.test >> 17) & 3u, prim = static_cast<std::uint32_t>(s.prim) & 7u;
    const std::uint32_t psm = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    const bool palette = textured && (psm & 7u) >= 3u;
    bool over = g_draw_path == 3 && palette && depth == 1u;   // drawn over the picture whatever is in it, at no depth: the bars of blitzball (sprites), the reels of an overdrive
    for (int i = 0; i < needed; ++i) over &= s.queue[i].z == 0;
    const bool sprite = over && prim == 6u;
    const bool one = (g_scene & 16u) && !page && g_draw_path == 3 && textured && uv && palette && prim == 4u;   // the picture of a room that is one picture
    bool level = true;
    for (int i = 1; i < needed; ++i) level &= s.queue[i].z == s.queue[0].z;
    const bool window = (g_scene & 32u) && g_draw_path == 3 && textured && uv && palette && prim == 4u && depth == 2u && level;   // of a menu over a map
    if (textured && !page && !ps2::g_options.wide_bars && g_strip_up && g_group_clock - g_strip_at <= 8 && fbp != g_strip_fb && (static_cast<std::uint32_t>(c.tex0) & 0x3FFFu) == g_strip_fb * 32u) {   // that strip onto the film
        for (int i = 0; i < needed; ++i) out[i] = s.queue[i], out[i].y = static_cast<std::uint32_t>(std::clamp<std::int64_t>(static_cast<std::int64_t>(s.queue[i].y) + g_strip_up * 16, 0, 0xFFFF));
#ifdef PS2_GPU
        g_hud_marks = 0;
#endif
        return g_side = 0, true;
    }
    if (!page && !one && !window) {
        if (tested && (depth >= 2u || (g_draw_path == 3 && textured && !over))) return false;   // the scene's own 2D
        if (g_as_is.load(std::memory_order_relaxed) >> ((static_cast<std::uint32_t>(g_draw_path) & 1u) << 4 | prim << 1 | (textured ? 1u : 0u)) & 1u) return false;
    }
    const bool copy = (g_scene & 10u) == 10u && textured && uv && !palette;   // the last picture of a room that is a painting, over a menu that comes or goes
    if (g_scene & 8u && page && !spread && g_draw_path == 3 && prim == 4u && palette && tested && depth >= 2u) return g_film_of[fbp] = false, g_flat_of[fbp] = true, false;   // the painting itself: this picture is cut, and the page with it
    if (textured && !(palette && (page || over || one || window)) && !copy) {  // only the HUD's textures (a menu: all that have a palette)
        const std::uint32_t tbp = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
        if (tbp < g_wide_hud.lo || tbp > g_wide_hud.hi) return false;
    }
    // the middle of the frame buffer's width (not of the scissor: FFX clips the turn order column with one)
    const std::int64_t fbw = std::max<std::int64_t>(1, static_cast<std::int64_t>((c.frame >> 16) & 0x3Fu)) * 64;
    const std::int64_t center = static_cast<std::int64_t>(c.xyoffset & 0xFFFFu) + shown_middle(fbw) * 16, width = shown_width(fbw) * 16;
    std::int64_t lo = INT64_MAX, hi = INT64_MIN;
    for (int i = 0; i < needed; ++i) lo = std::min<std::int64_t>(lo, s.queue[i].x), hi = std::max<std::int64_t>(hi, s.queue[i].x);
    // from side to side of the 4:3 picture: fades, copies of the picture, backgrounds (a menu's are plain; its pictures as wide as that are part of the page)
    const std::int64_t line = shown_middle_line(), top_y = static_cast<std::int64_t>((c.xyoffset >> 32) & 0xFFFFu), whole_middle = !ps2::g_options.wide_bars && line ? top_y + line * 16 : 0;
    std::int64_t top = INT64_MAX, low = INT64_MIN;
    for (int i = 0; i < needed; ++i) top = std::min<std::int64_t>(top, s.queue[i].y), low = std::max<std::int64_t>(low, s.queue[i].y);
    // The subtitles of a film: written on a strip of its own, the last lines of the picture, that the game then copies onto the film. The film is cut when it is shown, so they move up with what is left of it (28/12)
    const bool shown = fbp == g_shown_fb[0] || fbp == g_shown_fb[1];
    if (!textured && !page && !shown && prim == 6u && line && lo <= center - width / 2 + 32 && hi >= center + width / 2 - 32 && top <= top_y + 32) g_strip_fb = fbp, g_strip = (low - top_y + 8) / 16, g_strip_at = g_group_clock, g_strip_up = 0;
    // A film shown whole: its subtitles (on their strip, and the strip onto the film) and all else drawn on it stay where the game puts them
    const auto film_shown = [&](std::uint32_t fb) { return fb != ~0u && g_film_of[fb]; };
    const bool new_picture = !textured && lo <= center - width / 2 + 32 && hi >= center + width / 2 - 32 && !((pm >> 6) & 1u);   // (black over it all: below)
    if (!page && !new_picture && (g_film_of[fbp] || (!shown && fbp == g_strip_fb && g_group_clock - g_strip_at <= 8 && (film_shown(g_shown_fb[0]) || film_shown(g_shown_fb[1]))))) return false;
    const auto cut_when_shown = [&](std::uint32_t fb) { return fb != ~0u && g_flat_of[fb]; };
    const bool subtitle = whole_middle && !page && textured && palette && !shown && fbp == g_strip_fb && g_group_clock - g_strip_at <= 8 && g_strip >= 32 && g_strip <= line && (cut_when_shown(g_shown_fb[0]) || cut_when_shown(g_shown_fb[1]));
    if (subtitle) g_strip_up = static_cast<std::int64_t>(std::lround(static_cast<double>((g_strip - line) * 1600 - g_strip * 1300 - lowered(ten, (g_strip - line) * 1600 - g_strip * 1300)) / 1600.0));
    const std::int64_t middle = subtitle ? top_y + g_strip * 13 : whole_middle;   // (its line 104 of 128: among the letters)
    const bool whole = lo <= center - width / 2 + 32 && hi >= center + width / 2 - 32, all = top <= top_y + 32 && low >= top_y + line * 32 - 32;
    if (whole && all && !((pm >> 6) & 1u)) g_flat_of[fbp] = g_scene & 1u, g_film_of[fbp] = false, g_film_at[fbp] = 0;   // a picture starts
    const bool cut = middle && (subtitle || g_flat_of[fbp]);   // it will be cut at the top and the bottom
    if (copy) {   // that picture was cut, a menu's is not: as much larger here
        if (!whole || !middle || cut) return false;
        for (int i = 0; i < needed; ++i) out[i] = s.queue[i], out[i].y = static_cast<std::uint32_t>(std::clamp<std::int64_t>(middle + let_out(ten, static_cast<std::int64_t>(s.queue[i].y) - middle), 0, 0xFFFF));
#ifdef PS2_GPU
        g_hud_marks = 0;
        if (prim == 6u) {   // (in strips of 32 lines, read point by point: larger, that showed as blocks. Read between their samples: from the texels' middle, and an eighth of one inside the strip, or it reads past its end)
            const int first = s.queue[0].v <= s.queue[1].v ? 0 : 1;
            for (int i = 0; i < 2; ++i) out[i].u = static_cast<decltype(out[i].u)>(out[i].u + 8), out[i].v = static_cast<decltype(out[i].v)>(out[i].v + (i == first ? 10 : 6));
            g_hud_marks = gpu::kFine | gpu::kOpen | (ten ? gpu::kTen : 0u), g_smooth = true;
        }
#endif
        return g_side = 0, true;
    }
    const auto lower = [&](std::uint32_t y) { return static_cast<std::uint32_t>(std::clamp<std::int64_t>(middle + lowered(ten, static_cast<std::int64_t>(y) - middle), 0, 0xFFFF)); };
    if (one && !whole) return false;
    const Gather *gather = nullptr;
    if (page && whole && all) {   // a page's background starts it anew
        const std::uint32_t at = g_fill_depth.load(std::memory_order_relaxed);
        bool fill = at && textured && palette && tested && s.queue[0].z == at;
        if (fill) {
            const std::uint32_t mark = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
            for (int i = 0; i < g_gather_count; ++i) if (g_gathers[i].picture == mark) gather = &g_gathers[i];
            if (!gather && g_gather_fb == fbp) fill = false;   // (another one over it: the controller, in the help)
            static const bool log = std::getenv("PS2_WIDE_HUD_LOG") != nullptr;
            static std::uint32_t last = 0;
            if (log && last != mark) last = mark, std::fprintf(stderr, "[fill] f%llu a page's picture at 0x%04X%s\n", static_cast<unsigned long long>(frames_run()), mark, gather ? ": what lies on it stays in the middle" : "");
        }
        if (fill || !textured) g_fill_fb = fill && !gather ? fbp : ~0u, g_gather_fb = gather ? fbp : ~0u, g_popup_count = 0;
    }
    const bool fill = page && !spread && g_fill_fb == fbp, gathered = page && !spread && g_gather_fb == fbp;
    g_page_wide = page && !fill;
    const auto narrow = [&](std::int64_t v) { return g_page_wide ? lowered(ten, v) : squeezed(ten, v); };
#ifdef PS2_GPU
    g_hud_marks = gpu::kFine | (cut ? gpu::kLow : 0u) | (ten ? gpu::kTen : 0u) | (g_page_wide ? gpu::kPage : 0u);
#endif
    if (whole && !(page && textured) && !one && !window) {
        if (!page || !cut || all) return false;
        for (int i = 0; i < needed; ++i) out[i] = s.queue[i], out[i].y = lower(s.queue[i].y);
        return g_side = 0, true;
    }
    if (page && !spread && (hi <= center - width / 2 || lo >= center + width / 2)) {   // a window waiting outside the picture
        for (int i = 0; i < needed; ++i) out[i] = s.queue[i], out[i].x = 0;
        return g_side = 0, true;
    }
    g_side = 0, g_side_in = 0, g_side_down = 0;
    if (page && spread && g_draw_path != 1) {
        const std::int64_t ox = static_cast<std::int64_t>(c.xyoffset & 0xFFFFu), oy = static_cast<std::int64_t>((c.xyoffset >> 32) & 0xFFFFu), half = width / 32, mid = (center - ox) / 16, left = mid - half;
        const Pane box = {(lo - ox) / 16, (hi - ox) / 16, (top - oy) / 16, (low - oy) / 16};
        if (g_pane_fb != fbp) g_pane_fb = fbp, g_pane_count = 0;   // another picture
        if (g_draw_path == 3 && !textured && prim >= 3u && prim <= 5u && ((pm >> 6) & 1u) && (c.alpha & 0xFFu) == 0x42u) {   // makes what is there darker: a window
            if ((box.x0 + box.x1) / 2 < mid - half / 8) {
                Pane *to = nullptr;
                for (int i = 0; i < g_pane_count; ++i)   // the other half of the same one, or both come from outside: the name, the picture and the level
                    if (Pane &p = g_panes[i]; (p.x0 <= left + 1 && box.x0 <= left + 1) || (p.x0 == box.x0 && p.x1 == box.x1 && p.y0 == box.y0 && p.y1 == box.y1)) to = &p;
                if (to) *to = {std::min(to->x0, box.x0), std::max(to->x1, box.x1), std::min(to->y0, box.y0), std::max(to->y1, box.y1)};
                else if (g_pane_count < 8) g_panes[g_pane_count++] = box;
                g_side = 1;
            }
        } else {
            const std::int64_t x = (box.x0 + box.x1) / 2, y = (box.y0 + box.y1) / 2;
            for (int i = 0; i < g_pane_count && !g_side; ++i)
                if (const Pane &p = g_panes[i]; x > p.x0 - 16 && x < p.x1 + 16 && y > p.y0 - 16 && y < p.y1 + 16) g_side = 1;
        }
    } else if (fill && !whole) {   // a page that fills the screen: the left half's things to the left side, the right half's to the right side
        const std::int64_t half = width / 32, left = (lo - center) / 16 + half, right = (hi - center) / 16 + half, y0 = (top - top_y) / 16, y1 = (low - top_y) / 16, x = (left + right) / 2, y = (y0 + y1) / 2;
        bool popup = false;
        for (int i = 0; i < g_popup_count; ++i) if (const Pane &p = g_popups[i]; x >= p.x0 && x <= p.x1 && y >= p.y0 - 2 && y <= p.y1 + 2) popup = true;
        if (!popup && prim >= 3u && right - left >= 200 && y1 - y0 >= 50 && y0 > 36) {   // a window over the page (nothing else on it is as large: a name with its number is 44 lines high): in the middle, also while it comes in from the side
            popup = true;
            if (g_popup_count < 4) g_popups[g_popup_count++] = {left, right, y0, y1};
        }
        const std::int64_t to_right = y1 <= 44 ? half + half * 7 / 32 : y0 >= line * 2 - 40 ? width / 16 : half + 2;   // (the help's line and the keys' line begin at the left and can go beyond the middle)
        g_side = popup ? 0 : x < to_right ? 1 : 2;
    } else if (g_scene & 32u) {   // a menu over a map: its windows, the help's line, and the numbers beside them
        if (window || (low - top_y) / 16 <= 48 || (hi - center) / 16 + width / 32 <= width * 7 / 512) g_side = 1;
    } else if (!page && !one) {
        const std::int64_t ox = static_cast<std::int64_t>(c.xyoffset & 0xFFFFu), oy = static_cast<std::int64_t>((c.xyoffset >> 32) & 0xFFFFu), half = width / 32, mid = (center - ox) / 16;
        const std::int64_t x0 = static_cast<std::int64_t>(c.scissor & 0x7FFu), x1 = static_cast<std::int64_t>((c.scissor >> 16) & 0x7FFu);
        const std::int64_t y0 = static_cast<std::int64_t>((c.scissor >> 32) & 0x7FFu), y1 = static_cast<std::int64_t>((c.scissor >> 48) & 0x7FFu), lines = line;
        const bool own = x1 - x0 < half && y1 - y0 < lines && lines;   // a scissor of its own
        const std::int64_t left = (lo - ox) / 16, y = ((top + low) / 2 - oy) / 16;
        const auto fresh = [](const Group &g) { return g.side && g_group_clock - g.seen < 3; };
        if (g_draw_path == 3 && !textured && g_corner_in.load(std::memory_order_relaxed)) {
            if (own) {
                const std::int64_t at = (x0 + x1) / 2 - mid;
                g_corner = {at < -half / 4 ? 1 : at > half / 4 ? 2 : 0, x0, x1, y0, y1, g_group_clock};
                g_side = g_corner.side;
            } else if (const std::int64_t x = ((lo + hi) / 2 - ox) / 16; fresh(g_corner) && x > g_corner.x0 - 32 && x < g_corner.x1 + 32 && y > g_corner.y0 - 32 && y < g_corner.y1 + 32) g_side = g_corner.side;
            if (g_side) g_side_in = g_corner_in.load(std::memory_order_relaxed), g_side_down = (g_corner.y0 + g_corner.y1) / 2 < lines ? g_corner_y.load(std::memory_order_relaxed) : -g_corner_y.load(std::memory_order_relaxed);
        } else if (sprite && lo > center && hi >= center + width / 2) {
            Group *to = &g_bars[0];
            for (Group &g : g_bars) if (g.side && g.y0 == (top - oy) / 16) { to = &g; break; } else if (!fresh(g)) to = &g;
            *to = {2, left, (hi - ox) / 16, (top - oy) / 16, (low - oy) / 16, g_group_clock}, g_side = 2;
        } else if (sprite || (g_draw_path == 2 && own)) {
            for (const Group &g : g_bars)
                if (fresh(g) && (sprite ? left > g.x0 - 32 && y > g.y0 - 4 && y < g.y1 + 4 : x1 > g.x0 - 16 && x1 < g.x0 + 64 && y0 < g.y1 && y1 > g.y0)) g_side = 2;
        }
    }
    const std::int64_t to = g_side == 1 ? center - width / 2 : g_side == 2 ? center + width / 2 : center;   // the point that stays where it is
    const std::int64_t from = g_side == 1 ? to - g_side_in * 16 : g_side == 2 ? to + g_side_in * 16 : to;
    for (int i = 0; i < needed; ++i) {
        out[i] = s.queue[i];
        const std::int64_t x = to + narrow(static_cast<std::int64_t>(s.queue[i].x) - from);
        if (g_side_down) out[i].y = static_cast<std::uint32_t>(std::clamp<std::int64_t>(static_cast<std::int64_t>(s.queue[i].y) + g_side_down * 16, 0, 0xFFFF));
        out[i].x = static_cast<std::uint32_t>(std::clamp<std::int64_t>(x, 0, 0xFFFF));
        if (cut) out[i].y = lower(out[i].y);
    }
    if (page && !spread && !textured && !whole) {   // the bars that part a page
        const std::int64_t left = center - width / 2, right = center + width / 2;
        const auto colour = [&](int i) { return static_cast<std::uint32_t>(s.queue[i].r) << 16 | static_cast<std::uint32_t>(s.queue[i].g) << 8 | s.queue[i].b; };
        const std::uint32_t rgb = colour(0);
        bool plain = lo <= left + 16 || hi >= right - 16, bar = false;
        for (int i = 1; i < needed; ++i) plain &= colour(i) == rgb;
        if (plain) for (const auto &e : g_edge) if (const std::uint32_t v = e.load(std::memory_order_relaxed); (v & 0x1FFFFFFu) == (rgb | 1u << 24)) bar |= low - top >= static_cast<std::int64_t>(v >> 25) * 16;
        if (bar)
            for (int i = 0; i < needed; ++i)   // (they grow from side to side when a page opens: the last quarter of the way makes up for the margin)
                if (const std::int64_t x = s.queue[i].x; x <= left + 16) out[i].x = static_cast<std::uint32_t>(left);
                else if (x > right - width / 4) {
                    const std::int64_t past = x - (right - width / 4);
                    out[i].x = static_cast<std::uint32_t>(std::min(right, center + narrow(width / 4) + past * 2 - narrow(past)));
                }
        if (static const bool log = std::getenv("PS2_WIDE_HUD_LOG") != nullptr; log && plain && !bar) {
            static std::vector<std::uint64_t> seen;
            const std::uint64_t key = static_cast<std::uint64_t>(rgb) << 40 | static_cast<std::uint64_t>((lo - static_cast<std::int64_t>(c.xyoffset & 0xFFFFu)) / 16 & 0xFFF) << 24 | static_cast<std::uint64_t>((hi - static_cast<std::int64_t>(c.xyoffset & 0xFFFFu)) / 16 & 0xFFF) << 12 | static_cast<std::uint64_t>((top - top_y) / 16 & 0xFFF);
            if (std::find(seen.begin(), seen.end(), key) == seen.end() && seen.size() < 2000)
                seen.push_back(key), std::fprintf(stderr, "[bar] f%llu path %d prim %u colour %06X %02X, %lld,%lld-%lld,%lld\n", static_cast<unsigned long long>(frames_run()), g_draw_path, prim, rgb, s.queue[0].a,
                    static_cast<long long>((lo - static_cast<std::int64_t>(c.xyoffset & 0xFFFFu)) / 16), static_cast<long long>((top - top_y) / 16), static_cast<long long>((hi - static_cast<std::int64_t>(c.xyoffset & 0xFFFFu)) / 16), static_cast<long long>((low - top_y) / 16));
        }
    }
    if (gathered && !(whole && textured)) {   // what ends at a side of the console's picture, and is of one colour there, goes on to the side of the screen
        std::int64_t u0 = INT64_MAX, u1 = INT64_MIN;
        for (int i = 0; i < needed; ++i) u0 = std::min<std::int64_t>(u0, s.queue[i].u), u1 = std::max<std::int64_t>(u1, s.queue[i].u);
        if (!textured || (uv && (u1 - u0) * 4 <= hi - lo))
            for (int i = 0; i < needed; ++i)
                if (const std::int64_t x = s.queue[i].x; x <= center - width / 2 + 32) out[i].x = static_cast<std::uint32_t>(center - width / 2);
                else if (x >= center + width / 2 - 32) out[i].x = static_cast<std::uint32_t>(center + width / 2);
    }
    g_wing_smooth = false, g_wing_marks = 0;
    if (whole && (fill || gather) && textured && all && prim == 6u) {   // the picture of a page that fills the screen: in strips, 3/4 wide at the sides (as all else) and 5/4 in the middle (16:10: 5/6 and 7/6)
        const Vertex &a = s.queue[0], &b = s.queue[1];
        const double x0 = static_cast<double>(a.x), x1 = static_cast<double>(b.x), left = static_cast<double>(center - width / 2), w = static_cast<double>(width), more = ten ? 1.0 / 6 : 0.25;
        const double part = ten ? 35.0 / 39 : 21.0 / 26;
        const auto grown = [](double x) { x = std::clamp(x, 0.0, 1.0); return x - std::sin(2 * 3.14159265358979 * x) / (2 * 3.14159265358979); };   // from 0 to 1, slowly at both ends
        const auto wide = [&](double x) {
            const double t = (x - left) / w, at = (x - left) / 16;
            if (gather && gather->to[1] > gather->from[1])   // as wide as what lies on it, but for two bands
                return left + w * (part * t + (1 - part) / 2 * (grown((at - gather->from[0]) / (gather->to[0] - gather->from[0])) + grown((at - gather->from[1]) / (gather->to[1] - gather->from[1]))));
            return left + w * (t - more / (2 * 3.14159265358979) * std::sin(2 * 3.14159265358979 * t));
        };
        double u0 = a.u, u1 = b.u, before = wide(x0);
        for (int i = 0; i < kStrips; ++i) {
            Vertex *v = g_wing + i * 2;
            v[0] = a, v[1] = b;
            const double t0 = static_cast<double>(i) / kStrips, t1 = static_cast<double>(i + 1) / kStrips;
            double after = wide(x0 + (x1 - x0) * t1);
            if (i == 0 && std::fabs(x0 - left) <= 32) before = left;   // (the game leaves the last column empty)
            if (i == kStrips - 1 && std::fabs(x1 - left - w) <= 32) after = left + w;
            v[0].x = static_cast<std::uint32_t>(std::lround(before)), v[1].x = static_cast<std::uint32_t>(std::lround(after)), before = after;
            v[0].u = static_cast<decltype(v[0].u)>(std::lround(u0 + (u1 - u0) * t0)), v[1].u = static_cast<decltype(v[1].u)>(std::lround(u0 + (u1 - u0) * t1));
        }
        g_wings = kStrips * 2;
#ifdef PS2_GPU
        g_wing_marks = gpu::kFine | gpu::kOpen | (ten ? gpu::kTen : 0u);
#endif
        for (int i = 0; i < needed; ++i) out[i].x = out[0].x;   // (nothing: the strips draw it)
        return true;
    }
    if (whole && ((page && !spread) || one)) {   // a picture as wide as the page
        const std::uint32_t half_texel = 8u, left = static_cast<std::uint32_t>(center - width / 2), right = static_cast<std::uint32_t>(center + width / 2);
        const Band *band = one && (g_scene >> 16 & 15u) ? &g_band_of[(g_scene >> 16 & 15u) - 1] : nullptr;
        const std::uint32_t light = one ? (g_scene >> 8) & 0xFFu : 100u, deep = band ? 2u * 16u : light < 100u ? 4u * 16u : 0u, inside = band || light < 100u ? 3u * 16u : 0u;   // one that fades out, or has a band: what is just inside the edge, drawn out, not only the edge; and not the last texels, dark on the title
        g_wing_smooth = light < 100u;
#ifdef PS2_GPU
        g_wing_marks = g_hud_marks;   // (they start where the picture ends, between two pixels of the console: covered by the same measure, or a column between them stays empty)
#endif
        const float texel = 0.5f / static_cast<float>(1u << std::min<std::uint32_t>(10u, static_cast<std::uint32_t>(c.tex0 >> 26) & 15u));
        for (const bool second : {false, true}) {
            const std::uint32_t edge = static_cast<std::uint32_t>(second ? hi : lo), out_to = second ? right : left;
            Vertex e[3];   // the edge's ends, inside the picture by half a texel
            int n = 0;
            for (int i = 0; i < needed && n < 2; ++i) {
                if (prim != 6u && s.queue[i].x != edge) continue;
                e[n] = out[i];
                if (prim == 6u) {   // a sprite: both corners at this edge
                    const Vertex &at = s.queue[s.queue[0].x == edge ? 0 : 1];
                    e[n].u = at.u, e[n].s = at.s * (at.q ? out[i].q / at.q : 1.0f), e[n].x = out[s.queue[0].x == edge ? 0 : 1].x;
                }
                e[n].u = second ? e[n].u - std::min(e[n].u, half_texel) : e[n].u + half_texel, e[n].s += (second ? -texel : texel) * e[n].q;
                ++n;
            }
            if (n < 2) continue;
            Vertex *w = g_wing + g_wings;
            if (prim == 6u) w[0] = e[0], w[1] = e[1], w[second ? 1 : 0].x = out_to, g_wings += 2;
            else {
                const std::uint32_t in = static_cast<std::uint32_t>(squeezed(ten, inside));
                for (Vertex &v : e) v.x = second ? v.x - in : v.x + in, v.u = second ? v.u - std::min(v.u, inside) : v.u + inside;
                w[0] = e[0], w[1] = e[1], w[2] = e[0], w[5] = e[1];
                for (Vertex *v : {&w[2], &w[5]}) {
                    v->x = out_to, v->u = second ? v->u - std::min(v->u, deep) : v->u + deep;
                    v->r = static_cast<std::uint8_t>(v->r * light / 100u), v->g = static_cast<std::uint8_t>(v->g * light / 100u), v->b = static_cast<std::uint8_t>(v->b * light / 100u);
                }
                w[3] = e[1], w[4] = w[2], g_wings += 6;
            }
        }
        if (band && needed == 3) {   // over each half of the picture (a triangle): the second covers what the first was given
            double u0 = 0, u1 = 0, v0 = 0, v1 = 0;   // how the picture lies: upright, its corners at the corners
            bool upright = true;
            for (int i = 0; i < 3; ++i) {
                const Vertex &p = s.queue[i];
                (p.x == static_cast<std::uint32_t>(lo) ? u0 : u1) = p.u, (p.y == static_cast<std::uint32_t>(top) ? v0 : v1) = p.v;
                upright &= (p.x == static_cast<std::uint32_t>(lo) || p.x == static_cast<std::uint32_t>(hi)) && (p.y == static_cast<std::uint32_t>(top) || p.y == static_cast<std::uint32_t>(low));
            }
            if (upright && u1 > u0 && v0 <= band->top * 16 && v1 >= band->end * 16) {
                const double share = ten ? 5.0 / 6 : 0.75, mid = static_cast<double>(center);
                const auto across = [&](double column) { return mid + (static_cast<double>(lo) + static_cast<double>(hi - lo) * (column * 16 - u0) / (u1 - u0) - mid) * share; };
                const auto down = [&](double line) { return static_cast<double>(top) + static_cast<double>(low - top) * (line * 16 - v0) / (v1 - v0); };
                const auto piece = [&](double x0, double x1, double line0, double line1, double a0, double a1, double b0, double b1) {   // its place, and the columns and lines of the picture in it
                    for (int i = 0; i < 6; ++i) {
                        const bool r = i == 1 || i == 3 || i == 5, d = i == 2 || i >= 4;
                        Vertex &v = g_wing[g_wings++] = out[0];
                        v.x = static_cast<std::uint32_t>(std::lround(r ? x1 : x0)), v.y = static_cast<std::uint32_t>(std::lround(down(d ? line1 : line0)));
                        v.u = static_cast<decltype(v.u)>(std::lround((r ? a1 : a0) * 16)), v.v = static_cast<decltype(v.v)>(std::lround((d ? b1 : b0) * 16));
                    }
                };
                const double first = u0 / 16 + 1, last = u1 / 16 - 1, from = static_cast<double>(left), to_x = static_cast<double>(right);
                const int below = band->right > band->left ? band->low : band->top;
                if (below > band->top) piece(from, to_x, band->top, below, first, last, 2 * below - band->top, below);   // where something stands into it: the lines under that, the other way up
                piece(from, to_x, below, band->end, first, last, below, band->end);
                if (below > band->top) piece(across(band->left), across(band->right), band->top, below, band->left, band->right, band->top, below);
            }
        }
    }
    return true;
}

// A squeezed shape's scissor squeezed the same way (a scissor narrower than the frame: the shape would be cut where it used to be).
// Returns the context to put the old scissor back in, or nullptr.
[[gnu::noinline]] Context *wide_hud_scissor(State &s, std::uint64_t &saved) {
    const std::uint64_t pm = (s.prmodecont & 1u) ? s.prim : s.prmode;
    Context &c = s.ctx[(pm >> 9) & 1u];
    const std::int64_t fbw = std::max<std::int64_t>(1, static_cast<std::int64_t>((c.frame >> 16) & 0x3Fu)) * 64, mid = shown_middle(fbw);
    const std::int64_t x0 = static_cast<std::int64_t>(c.scissor & 0x7FFu), x1 = static_cast<std::int64_t>((c.scissor >> 16) & 0x7FFu);
    const std::int64_t line = !ps2::g_options.wide_bars && g_flat_of[static_cast<std::uint32_t>(c.frame) & 0x1FFu] ? shown_middle_line() : 0, half = shown_width(fbw) / 2;
    std::int64_t y0 = static_cast<std::int64_t>((c.scissor >> 32) & 0x7FFu), y1 = static_cast<std::int64_t>((c.scissor >> 48) & 0x7FFu);
    const bool ten = ps2::g_options.wide_10;
    const bool all_l = x0 <= std::max<std::int64_t>(0, mid - half), all_r = x1 >= std::min(fbw, mid + half) - 1, all_y = !line || (y0 <= 0 && y1 >= line * 2 - 1);
    if (all_l && all_r && all_y) return nullptr;
    const auto narrow = [&](std::int64_t v) { return g_page_wide ? lowered(ten, v) : squeezed(ten, v); };
    const auto narrow_up = [&](std::int64_t v) { return g_page_wide ? lowered_up(ten, v) : squeezed_up(ten, v); };
    std::int64_t n0 = all_l ? x0 : std::clamp<std::int64_t>(mid + narrow(x0 - mid), 0, 2047), n1 = all_r ? x1 : std::clamp<std::int64_t>(mid + narrow_up(x1 + 1 - mid) - 1, 0, 2047);
    if (g_side && !(all_l && all_r)) {   // of a side (wide_hud has just looked at the shape)
        const std::int64_t to = g_side == 1 ? mid - half : mid + half, from = g_side == 1 ? to - g_side_in : to + g_side_in;
        n0 = std::clamp<std::int64_t>(to + narrow(x0 - from), 0, 2047), n1 = std::clamp<std::int64_t>(to + narrow_up(x1 + 1 - from) - 1, 0, 2047);
        y0 = std::clamp<std::int64_t>(y0 + g_side_down, 0, 2047), y1 = std::clamp<std::int64_t>(y1 + g_side_down, 0, 2047);
    }
    if (!all_y) y0 = std::clamp<std::int64_t>(line + lowered(ten, y0 - line), 0, 2047), y1 = std::clamp<std::int64_t>(line + lowered_up(ten, y1 + 1 - line) - 1, 0, 2047);
    saved = c.scissor;
    c.scissor = (c.scissor & ~0x07FF07FF07FF07FFull) | static_cast<std::uint64_t>(n0) | static_cast<std::uint64_t>(n1) << 16 | static_cast<std::uint64_t>(y0) << 32 | static_cast<std::uint64_t>(y1) << 48;
    ++g_setup_generation;
    return &c;
}
}

// The sides of a picture as wide as a menu's page (wide_hud, g_wing)
[[gnu::noinline]] void wide_wings(State &s, int needed) {
    std::uint64_t &pm = (s.prmodecont & 1u) ? s.prim : s.prmode;
    const std::uint64_t was = pm;
    if (g_wing_smooth) pm |= 8u, ++g_setup_generation;   // a colour of its own at each corner
    for (int i = 0; i < g_wings; i += needed) {
        if (cpu_raster()) raster::draw(s, g_wing + i, needed);
#ifdef PS2_GPU
        if (gpu_on()) gpu::g_marks = g_wing_marks, gpu::draw(s, g_wing + i, needed), gpu::g_marks = 0;
#endif
    }
    g_wings = 0;
    if (g_wing_smooth) pm = was, ++g_setup_generation;
}

bool screen_2d() { return g_wide_hud.on && g_screen_2d.load(std::memory_order_relaxed); }
void wide_fill(std::uint32_t depth) { g_fill_depth.store(depth, std::memory_order_relaxed); }
void wide_gather(std::uint32_t picture, const int (&from)[2], const int (&to)[2]) {   // (before the first picture is drawn)
    if (g_gather_count < 4) g_gathers[g_gather_count++] = {picture, {from[0], from[1]}, {to[0], to[1]}};
}
void set_wide_scene(bool flat, bool page, bool spread, bool painting, int whole, bool map, int band) {
    g_scene_next.store((flat ? 1u : 0u) | (page ? 2u : 0u) | (spread ? 4u : 0u) | (painting ? 8u : 0u) | (map ? 32u : 0u) | (whole >= 0 ? 16u | static_cast<std::uint32_t>(whole) << 8 | static_cast<std::uint32_t>(band & 15) << 16 : 0u), std::memory_order_relaxed);
}
int wide_band(int top, int end, int left, int right, int low) {
    if (g_bands >= 15 || top < 0 || end <= top) return 0;
    g_band_of[g_bands] = {top, end, left, right, std::clamp(low, top, end)};
    return ++g_bands;
}
void wide_edge(std::uint32_t rgb, std::uint32_t lines) {
    for (auto &e : g_edge) if (!e.load(std::memory_order_relaxed)) { e.store((rgb & 0xFFFFFFu) | 1u << 24 | std::min(lines, 127u) << 25, std::memory_order_relaxed); break; }
}
bool wide_hud_on() { return g_wide_hud.on; }
void wide_as_is(std::uint32_t path, std::uint32_t prim, bool textured) { g_as_is.fetch_or(1u << ((path & 1u) << 4 | (prim & 7u) << 1 | (textured ? 1u : 0u))); }
void wide_corner(int in, int down) { g_corner_in.store(in, std::memory_order_relaxed), g_corner_y.store(down, std::memory_order_relaxed); }

// Inlined into the PACKED run (write_packed_run): as a call of its own it cost the ship about 0.15 ms of the drawing thread a frame.
[[gnu::always_inline]] static inline void kick(bool draw) {
    State &s = g_state;
    const std::uint32_t prim = static_cast<std::uint32_t>(s.prim) & 7u;
    const int needed = prim == 0 ? 1 : (prim == 1 || prim == 2 || prim == 6) ? 2 : prim == 7 ? 1 : 3;
    if (s.count < needed) return;
    if (draw) {
        if (!trace::g_any || trace::draw(s, needed)) {
            Vertex squeezed[3];
            if (g_wide_hud.on) g_path1_shapes += g_draw_path == 1, ++g_path_shapes[g_draw_path & 3];
            const bool squeeze = g_wide_hud.on && wide_hud(s, needed, squeezed);
            std::uint64_t saved = 0;
            Context *cut = squeeze ? wide_hud_scissor(s, saved) : nullptr;
            Context *smooth = squeeze && g_smooth ? &s.ctx[(((s.prmodecont & 1u) ? s.prim : s.prmode) >> 9) & 1u] : nullptr;
            const std::uint64_t filter = smooth ? smooth->tex1 : 0;
            if (smooth) smooth->tex1 = (filter & ~0x1C0ull) | 0x60u, ++g_setup_generation;
            const Vertex *v = squeeze ? squeezed : s.queue;
            if (cpu_raster()) raster::draw(s, v, needed);
#ifdef PS2_GPU
            if (gpu_on()) {
                if (squeeze) gpu::g_marks = g_hud_marks;
                gpu::draw(s, v, needed);
                if (squeeze) gpu::g_marks = 0;
            }
#endif
            if (cut) cut->scissor = saved, ++g_setup_generation;
            if (smooth) smooth->tex1 = filter, ++g_setup_generation;
            if (squeeze && g_wings) wide_wings(s, needed);
        }
        ++g_primitives;
    }
    switch (prim) {
    case 2:
        s.queue[0] = s.queue[1];
        s.count = 1;
        break;
    case 4:
        s.queue[0] = s.queue[1];
        s.queue[1] = s.queue[2];
        s.count = 2;
        break;
    case 5:
        s.queue[1] = s.queue[2];
        s.count = 2;
        break;
    default:
        s.count = 0;
        break;
    }
}

[[gnu::always_inline]] static inline void vertex(std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint8_t f, bool draw) {
    State &s = g_state;
    if (s.count >= 3) s.count = 2;
    Vertex &v = s.queue[s.count++];
    v.x = x;
    v.y = y;
    v.z = z;
    v.f = f;
    v.r = static_cast<std::uint8_t>(s.rgbaq);
    v.g = static_cast<std::uint8_t>(s.rgbaq >> 8);
    v.b = static_cast<std::uint8_t>(s.rgbaq >> 16);
    v.a = static_cast<std::uint8_t>(s.rgbaq >> 24);
    std::uint32_t qbits = static_cast<std::uint32_t>(s.rgbaq >> 32), sbits = static_cast<std::uint32_t>(s.st), tbits = static_cast<std::uint32_t>(s.st >> 32);
    std::memcpy(&v.q, &qbits, 4);
    std::memcpy(&v.s, &sbits, 4);
    std::memcpy(&v.t, &tbits, 4);
    v.u = static_cast<std::uint32_t>(s.uv) & 0x3FFFu;
    v.v = static_cast<std::uint32_t>(s.uv >> 16) & 0x3FFFu;
    kick(draw);
}

static const char *const g_gsseq = std::getenv("PS2_TRACE_GSSEQ");

void write(std::uint32_t reg, std::uint64_t value) {
    State &s = g_state;
    ++g_writes[reg & 127u];
    constexpr std::uint64_t kVertexRegs = (1ull << 0x01) | (1ull << 0x02) | (1ull << 0x03) | (1ull << 0x04) | (1ull << 0x05) | (1ull << 0x0A) | (1ull << 0x0C) | (1ull << 0x0D);
    if (reg >= 64 || !((kVertexRegs >> reg) & 1u)) ++g_setup_generation;
    if (g_gsseq) [[unlikely]] {
        static std::uint64_t n = 0, start = std::strtoull(g_gsseq, nullptr, 10);
        if (++n >= start && n < start + 100000) std::fprintf(stderr, "[gs] w %02X %016llX\n", reg, static_cast<unsigned long long>(value));
    }
    // With one thread the GIF does not scan its packets (gif.cpp, out()): the emulation thread's copy of the transfer registers
    // (download_left, the VIF1 FIFO count) is kept here, since this is the emulation thread then
    if (reg >= 0x50 && reg <= 0x53 && !queue::active()) note_transfer(reg, value);
    switch (reg) {
    case 0x00:
        s.prim = value;
        s.count = 0;
        break;
    case 0x01:
        s.rgbaq = value;
        break;
    case 0x02: s.st = value; break;
    case 0x03: s.uv = value; break;
    case 0x04: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32) & 0xFFFFFFu, static_cast<std::uint8_t>(value >> 56), true); break;
    case 0x05: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32), static_cast<std::uint8_t>(s.fog >> 56), true); break;
    case 0x06: case 0x07:
        s.ctx[reg - 6].tex0 = value;
        load_clut(value);
        break;
    case 0x08: case 0x09: s.ctx[reg - 8].clamp = value; break;
    case 0x0A: s.fog = value; break;
    case 0x0C: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32) & 0xFFFFFFu, static_cast<std::uint8_t>(value >> 56), false); break;
    case 0x0D: vertex(static_cast<std::uint32_t>(value) & 0xFFFFu, static_cast<std::uint32_t>(value >> 16) & 0xFFFFu,
                      static_cast<std::uint32_t>(value >> 32), static_cast<std::uint8_t>(s.fog >> 56), false); break;
    case 0x14: case 0x15: s.ctx[reg - 0x14].tex1 = value; break;
    case 0x16: case 0x17: {
        Context &c = s.ctx[reg - 0x16];
        const std::uint64_t mask = 0xFFFFFFE0'03F00000ull;
        c.tex0 = (c.tex0 & ~mask) | (value & mask);
        load_clut(c.tex0);
        break;
    }
    case 0x18: case 0x19: s.ctx[reg - 0x18].xyoffset = value; break;
    case 0x1A: s.prmodecont = value; break;
    case 0x1B: s.prmode = value; break;
    case 0x1C: s.texclut = value; break;
    case 0x22: s.scanmsk = value; break;
    case 0x34: case 0x35: s.ctx[reg - 0x34].miptbp1 = value; break;
    case 0x36: case 0x37: s.ctx[reg - 0x36].miptbp2 = value; break;
    case 0x3B: s.texa = value; break;
    case 0x3D: s.fogcol = value; break;
    case 0x3F:
#ifdef PS2_GPU
        if (gpu_on()) gpu::texflush();
#endif
        break;
    case 0x40: case 0x41: s.ctx[reg - 0x40].scissor = value; break;
    case 0x42: case 0x43: s.ctx[reg - 0x42].alpha = value; break;
    case 0x44: s.dimx = value; break;
    case 0x45: s.dthe = value; break;
    case 0x46: s.colclamp = value; break;
    case 0x47: case 0x48: s.ctx[reg - 0x47].test = value; break;
    case 0x49: s.pabe = value; break;
    case 0x4A: case 0x4B: s.ctx[reg - 0x4A].fba = value; break;
    case 0x4C: case 0x4D: s.ctx[reg - 0x4C].frame = value; break;
    case 0x4E: case 0x4F: s.ctx[reg - 0x4E].zbuf = value; break;
    case 0x50:
        s.bitbltbuf = value;
        g_zbase.rewritten = false;
        break;
    case 0x51: s.trxpos = value; break;
    case 0x52: s.trxreg = value; break;
    case 0x53:
        if (trace_display()) {
            std::fprintf(stderr, "[gs] trx dir %llu buf 0x%016llX pos 0x%016llX reg 0x%016llX\n", static_cast<unsigned long long>(value & 3u),
                         static_cast<unsigned long long>(s.bitbltbuf), static_cast<unsigned long long>(s.trxpos), static_cast<unsigned long long>(s.trxreg));
        }
        if (g_zbase.rewritten) {  // the game's own BITBLTBUF for a TRXDIR that follows without a new one
            s.bitbltbuf = g_zbase.original;
            g_zbase.rewritten = false;
        }
        if ((value & 3u) == 0) {
            const std::uint64_t effective = z_upload_base(s.bitbltbuf, s.trxpos, s.trxreg);
            if (effective != s.bitbltbuf) {
                g_zbase.original = s.bitbltbuf;
                g_zbase.rewritten = true;
                s.bitbltbuf = effective;
            }
        }
        trace::transfer(s, value);
        s.trxdir = value;
        g_transfer = Transfer{};
        g_carried = 0;
#ifdef PS2_GPU
        if (gpu_on()) {
            if ((value & 3u) == 0 && g_wide_hud.on) wide_upload(s);
            if ((value & 3u) == 0) gpu::image_begin(s);
            else if ((value & 3u) == 2) gpu::local_copy(s);
            else if ((value & 3u) == 1 && !cpu_raster()) download_source(s);
        }
#endif
        if ((value & 3u) == 0) g_transfer.active = true;
        else if ((value & 3u) == 2) { if (cpu_raster()) local_copy(); }
        else if ((value & 3u) == 1) g_transfer.active = true;
        break;
    case 0x54:
        feed_image(reinterpret_cast<const std::uint8_t *>(&value), 8);
        break;
    case 0x60: case 0x61: case 0x62:
#ifdef PS2_GPU
        if (gpu_on()) gpu::mid_mark(reg, value);
#endif
        if (!queue::active() && !g_path1_drawing) signal(reg, value);
        break;
    default:
        break;
    }
}

// A game that counts FINISH events (Metal Gear Solid 3) would lose those that land while CSR.FINISH is still set from the one
// before: they merge into one. So a FINISH that arrives with the bit set waits and is raised, one by one, as the game clears the
// bit (follows upstream 75ccb0b, where the FINISH is raised at the write itself).
static bool trace_finish() {
    static const bool on = !ps2::os::env("PS2_TRACE_FINISH").empty();   // debugging: one line for every FINISH event and every write to CSR
    return on;
}

void raise_finish() {
    if (trace_finish()) std::fprintf(stderr, "[gs] FINISH event f%llu csr %llX imr %llX pending %u\n", static_cast<unsigned long long>(frame_count()),
                                     static_cast<unsigned long long>(g_csr), static_cast<unsigned long long>(g_imr), g_finish_pending);
    if (g_csr & 2u) ++g_finish_pending;
    else raise(2);
    if (g_finish_queued) {
        --g_finish_queued;
        schedule(hw::kEventGsFinish, now() + kFinishDelay, raise_finish);
    }
}

void path1_drawing(bool on) { g_path1_drawing = on; }

bool path1_may_interrupt() { return (g_imr & 0x300u) != 0x300u; }

void signal(std::uint32_t reg, std::uint64_t value) {
    const std::uint32_t mask = static_cast<std::uint32_t>(value >> 32), id = static_cast<std::uint32_t>(value);
    switch (reg) {
    case 0x60:
        g_siglblid = (g_siglblid & ~static_cast<std::uint64_t>(mask)) | (id & mask);
        raise(1);
        break;
    case 0x61:
        // The GS only gets to FINISH after it has drawn what came before, so it must not be visible the
        // moment the DMA starts: ps2sdk's graph_wait_vsync writes CSR back right after starting the DMA,
        // and a FINISH that is already set would be wiped before draw_wait_finish ever sees it.
        // The scheduler keeps one event per id, so a second FINISH written before the first has fired would replace it and one event
        // would be lost; a game that counts them (Metal Gear Solid 3 sends three in a row and waits for all three) then waits for ever.
        // The later ones wait in g_finish_queued and follow one kFinishDelay apart.
        if (scheduled_at(hw::kEventGsFinish) != UINT64_MAX) {
            ++g_finish_queued;
            if (trace_finish()) std::fprintf(stderr, "[gs] FINISH write f%llu queued behind an earlier one (%u waiting)\n",
                                             static_cast<unsigned long long>(frame_count()), g_finish_queued);
        } else schedule(hw::kEventGsFinish, now() + kFinishDelay, raise_finish);
        break;
    case 0x62: {
        const std::uint64_t label = (g_siglblid >> 32 & ~static_cast<std::uint64_t>(mask)) | (id & mask);
        g_siglblid = (g_siglblid & 0xFFFFFFFFull) | (label << 32);
        break;
    }
    default: break;
    }
}

static void write_packed_generic(std::uint32_t reg, const Reg128 &q);

// The register writes of the PACKED mode that make up almost every shape (colour, texture coordinates, vertices) go straight to the code that
// stores them; write() would unpack the vertex words into one 64-bit value just for vertex() to take them apart again. It counts the register
// in g_writes (statistics) and does not change g_setup_generation for these registers, as write() does. The rest, and everything while
// PS2_TRACE_GSSEQ prints the writes, goes the old way.
[[gnu::always_inline]] static inline void packed_one(std::uint32_t reg, const Reg128 &q) {
    State &s = g_state;
    switch (reg) {
    case 0x1: {
        std::uint32_t qbits;
        std::memcpy(&qbits, &s.q, 4);
        s.rgbaq = (q.w[0] & 0xFFu) | ((q.w[1] & 0xFFu) << 8) | ((q.w[2] & 0xFFu) << 16) | ((q.w[3] & 0xFFu) << 24) |
                  (static_cast<std::uint64_t>(qbits) << 32);
        break;
    }
    case 0x2:
        s.st = q.d[0];
        std::memcpy(&s.q, &q.w[2], 4);
        break;
    case 0x3: s.uv = (q.w[0] & 0x3FFFu) | ((q.w[1] & 0x3FFFu) << 16); break;
    case 0x4: {
        const bool adc = (q.d[1] >> 47) & 1u;
        ++g_writes[adc ? 0x0C : 0x04];
        vertex(q.w[0] & 0xFFFFu, q.w[1] & 0xFFFFu, (q.w[2] >> 4) & 0xFFFFFFu, static_cast<std::uint8_t>((q.w[3] >> 4) & 0xFFu), !adc);
        break;
    }
    case 0x5: {
        const bool adc = (q.d[1] >> 47) & 1u;
        ++g_writes[adc ? 0x0D : 0x05];
        vertex(q.w[0] & 0xFFFFu, q.w[1] & 0xFFFFu, q.w[2], static_cast<std::uint8_t>(s.fog >> 56), !adc);
        break;
    }
    default: write_packed_generic(reg, q); break;
    }
}

void write_packed(std::uint32_t reg, const Reg128 &q) {
    if (g_gsseq) [[unlikely]] {
        write_packed_generic(reg, q);
        return;
    }
    packed_one(reg, q);
}

// `count` qwords of PACKED data in a row, the first for descriptor `reg` of `regs` (`nreg` of them): the same writes in the same order as
// write_packed for each one, but one call for the run instead of one per qword. On the God of War ship (about 53,000 small triangles a
// frame, nine qwords each) the calls, the trace check and the reloads around them took about 0.3 ms of the drawing thread a frame.
void write_packed_run(const std::uint8_t *data, std::uint32_t count, std::uint64_t regs, std::uint32_t nreg, std::uint32_t reg) {
    for (std::uint32_t k = 0; k < count; ++k) {
        Reg128 q;
        std::memcpy(&q, data + static_cast<std::size_t>(k) * 16, 16);
        const std::uint32_t r = static_cast<std::uint32_t>(regs >> (reg * 4)) & 0xFu;
        if (g_gsseq) [[unlikely]] write_packed_generic(r, q);
        else packed_one(r, q);
        if (++reg >= nreg) reg = 0;
    }
}

static void write_packed_generic(std::uint32_t reg, const Reg128 &q) {
    State &s = g_state;
    static const char *const seq = std::getenv("PS2_TRACE_GSSEQ");
    if (seq) [[unlikely]] {
        static std::uint64_t n = 0, start = std::strtoull(seq, nullptr, 10);
        if (++n >= start && n < start + 100000) std::fprintf(stderr, "[gs] w %02X %016llX\n", reg, static_cast<unsigned long long>(q.d[0]));
    }
    switch (reg) {
    case 0x0: write(0x00, q.d[0] & 0x7FFu); break;
    case 0x1: {
        std::uint32_t qbits;
        std::memcpy(&qbits, &s.q, 4);
        s.rgbaq = (q.w[0] & 0xFFu) | ((q.w[1] & 0xFFu) << 8) | ((q.w[2] & 0xFFu) << 16) | ((q.w[3] & 0xFFu) << 24) |
                  (static_cast<std::uint64_t>(qbits) << 32);
        break;
    }
    case 0x2:
        s.st = q.d[0];
        std::memcpy(&s.q, &q.w[2], 4);
        break;
    case 0x3: s.uv = (q.w[0] & 0x3FFFu) | ((q.w[1] & 0x3FFFu) << 16); break;
    case 0x4: {
        const std::uint64_t v = (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) |
                                (static_cast<std::uint64_t>((q.w[2] >> 4) & 0xFFFFFFu) << 32) |
                                (static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56);
        write(((q.d[1] >> 47) & 1u) ? 0x0C : 0x04, v);
        break;
    }
    case 0x5: {
        const std::uint64_t v = (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) | (static_cast<std::uint64_t>(q.w[2]) << 32);
        write(((q.d[1] >> 47) & 1u) ? 0x0D : 0x05, v);
        break;
    }
    case 0xA: s.fog = static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56; break;
    case 0xC: write(0x0C, (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) |
                              (static_cast<std::uint64_t>((q.w[2] >> 4) & 0xFFFFFFu) << 32) |
                              (static_cast<std::uint64_t>((q.w[3] >> 4) & 0xFFu) << 56)); break;
    case 0xD: write(0x0D, (q.w[0] & 0xFFFFu) | (static_cast<std::uint64_t>(q.w[1] & 0xFFFFu) << 16) | (static_cast<std::uint64_t>(q.w[2]) << 32)); break;
    case 0xE: write(static_cast<std::uint32_t>(q.d[1] & 0xFFu), q.d[0]); break;
    case 0xF: break;
    default: write(reg, q.d[0]); break;
    }
}

void write_image(const std::uint8_t *data, std::uint32_t qwords) { feed_image(data, static_cast<std::size_t>(qwords) * 16); }

std::atomic<std::uint32_t> g_downloads{0};

// The depth round trip (issue #122). Digital Devil Saga reads its whole depth buffer back every frame and later
// writes the same bytes back, never looking at them on the EE; waiting for the drawing thread for that was half of its emulation
// thread's time. Here such a download does not wait: the drawing thread copies the depth (every sample) where the download stands in
// the drawing order, and main memory is left as it was under a page guard. Exact for every game, because no one sees the missing bytes:
//  - any touch of the guarded pages (a load or store of the game, a DMA, the IOP, a save state; any thread, any code) stops in the
//    guard handler, which waits for the real bytes, writes them and drops the guard, before the access goes on;
//  - a GIF upload whose data are exactly those bytes (same address, same length, still guarded, so unchanged since the download) is
//    sent as a ticket; the drawing thread puts the saved depth back when that upload is the download's rectangle and format and has
//    had no data yet, and otherwise uploads the real bytes, read from the copy.
// Only rectangles that are whole pages of PSMZ32, PSMZ16 or PSMZ16S, downloaded in one piece into main memory, on the compute path,
// where page guards exist (Windows). Off by default until a game that does depth round trips confirms it: PS2_DEPTH_TRIP=1 turns it on (otherwise every depth download waits, as before); PS2_DEPTH_TRIP_LOG=1
// prints what it did once in a while.
namespace {
namespace trip {
#ifdef PS2_GPU
constexpr std::uint32_t kSlots = gpu::kTripSlots;

bool enabled() {
    static const bool on = [] {
        const char *v = std::getenv("PS2_DEPTH_TRIP");
        return v && std::atoi(v) != 0;
    }();
    return on;
}

bool log_on() {
    static const bool on = [] {
        const char *v = std::getenv("PS2_DEPTH_TRIP_LOG");
        return v && std::atoi(v) != 0;
    }();
    return on;
}

// The download's rectangle as whole pages: first byte and length in graphics memory (equal to the bytes the download gives).
bool shape(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg, std::uint32_t &first, std::uint32_t &bytes) {
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu, rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (spsm != PSMZ32 && spsm != PSMZ16 && spsm != PSMZ16S) return false;
    const std::uint32_t ph = spsm == PSMZ32 ? 32u : 64u;  // a page is 64 pixels wide in all three
    if (!sbw || sbp % 32u || ssax || rrw != sbw * 64u || rrw > 2048 || !rrh || ssay % ph || rrh % ph || ssay + rrh > 2048) return false;
    const std::uint64_t at = static_cast<std::uint64_t>(sbp) * 256 + static_cast<std::uint64_t>(ssay / ph) * sbw * 8192;
    const std::uint64_t size = static_cast<std::uint64_t>(rrh / ph) * sbw * 8192;
    if (at + size > kMemorySize) return false;
    first = static_cast<std::uint32_t>(at);
    bytes = static_cast<std::uint32_t>(size);
    return true;
}

// What a download of this rectangle gives, read from g_memory (16- and 32-bit formats: the pixels one after another).
void decode_rect(std::uint64_t buf, std::uint64_t pos, std::uint64_t reg, std::uint8_t *out, std::uint32_t bytes) {
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    const std::uint32_t step = bits_per_pixel(spsm) / 8;
    for (std::uint32_t i = 0; (i + 1) * step <= bytes; ++i) {
        const std::uint32_t v = read_pixel(spsm, sbp, sbw, (ssax + i % rrw) & 0x7FFu, (ssay + i / rrw) & 0x7FFu);
        std::memcpy(out + static_cast<std::size_t>(i) * step, &v, step);
    }
}

struct Payload {
    std::uint64_t buf, pos, reg;
    std::uint32_t slot, id;
};

// The drawing thread's side, one per slot.
struct Slot {
    std::uint32_t id = 0;
    bool saved = false, have_real = false;
    std::uint64_t buf = 0, pos = 0, reg = 0;
    std::uint32_t first = 0, bytes = 0;
    std::vector<std::uint8_t> real;
    std::atomic<std::uint32_t> wanted{0}, ready{0};
};
Slot g_slots[kSlots];
std::atomic<std::uint32_t> g_wants{0};
std::uint32_t g_served = 0;

// The emulation side: downloads whose bytes are not in main memory yet.
struct Armed {
    bool on = false;
    std::uint32_t id = 0;
    std::uint8_t *lo = nullptr, *hi = nullptr;            // the bytes the download wrote
    std::uint8_t *page_lo = nullptr, *page_hi = nullptr;  // the guarded pages around them
};
std::recursive_mutex g_mutex;
Armed g_armed[kSlots];
std::atomic<std::uint32_t> g_armed_count{0};
std::uint32_t g_next_id = 0;

struct Counts {
    std::atomic<std::uint32_t> kept{0}, restored{0}, uploaded{0}, resolved{0}, touches{0};
} g_counts;

bool log_every() {  // PS2_DEPTH_TRIP_LOG=2: after every event (tests/depth_trip.py)
    static const bool on = [] {
        const char *v = std::getenv("PS2_DEPTH_TRIP_LOG");
        return v && std::atoi(v) >= 2;
    }();
    return on;
}

void report() {
    if (!log_on()) return;
    static std::atomic<std::uint32_t> last{0};
    const std::uint32_t kept = g_counts.kept.load();
    if (kept - last.load() < 300 && kept != 1 && !log_every()) return;
    last = kept;
    std::fprintf(stderr, "[depth-trip] frame %llu: %u depth downloads not waited for, %u uploads put back from the copy, %u uploads from its bytes, %u times the game touched them first (%u guard stops)\n",
                 static_cast<unsigned long long>(frame_count()), kept, g_counts.restored.load(), g_counts.uploaded.load(), g_counts.resolved.load(), g_counts.touches.load());
}

// Drawing thread: the real bytes of slot k, from its copy.
void decode(std::uint32_t k) {
    Slot &s = g_slots[k];
    std::vector<std::uint8_t> pages(s.bytes), keep(g_memory + s.first, g_memory + s.first + s.bytes);
    gpu::trip_read(k, s.bytes, pages.data());
    std::memcpy(g_memory + s.first, pages.data(), s.bytes);
    s.real.assign(s.bytes, 0);
    decode_rect(s.buf, s.pos, s.reg, s.real.data(), s.bytes);
    std::memcpy(g_memory + s.first, keep.data(), s.bytes);
    s.have_real = true;
}

void serve(std::uint32_t k) {
    Slot &s = g_slots[k];
    const std::uint32_t want = s.wanted.load(std::memory_order_acquire);
    if (!want || want != s.id || s.ready.load(std::memory_order_acquire) == want || !(s.saved || s.have_real)) return;
    if (!s.have_real) decode(k);
    s.ready.store(want, std::memory_order_release);
    queue::notify(s.ready);
}

void serve_all() {
    const std::uint32_t w = g_wants.load(std::memory_order_acquire);
    if (w == g_served) return;
    g_served = w;
    for (std::uint32_t k = 0; k < kSlots; ++k) serve(k);
}

// Drawing thread, at the download's place in the drawing order.
void on_download(const Payload &p, std::uint32_t qwords) {
    Slot &s = g_slots[p.slot % kSlots];
    s.id = p.id;
    s.saved = s.have_real = false;
    s.buf = p.buf, s.pos = p.pos, s.reg = p.reg;
    if (!shape(p.buf, p.pos, p.reg, s.first, s.bytes)) s.bytes = qwords * 16;
    const bool same = g_transfer.active && (g_state.trxdir & 3u) == 1 && g_state.bitbltbuf == p.buf && g_state.trxpos == p.pos && g_state.trxreg == p.reg &&
                      g_transfer.x == 0 && g_transfer.y == 0 && s.bytes == qwords * 16;
    if (same && gpu_on() && !cpu_raster() && gpu::trip_supported()) {
        g_transfer_stale = false;  // the download started by download_source is not needed
        gpu::trip_save(p.slot % kSlots, s.first, s.bytes);
        s.saved = true;
        g_transfer.active = false;
    } else {  // not the transfer the emulation side saw (never expected): read it as kDownload does, and keep that
        exact_download();
        s.real.assign(static_cast<std::size_t>(qwords) * 16, 0);
        render_read_image(s.real.data(), qwords);
        s.have_real = true;
    }
    serve(p.slot % kSlots);
}

// Any thread but the drawing one: the real bytes of the trip in slot k, id; waits for the drawing thread to reach the download.
std::vector<std::uint8_t> fetch(std::uint32_t k, std::uint32_t id) {
    Slot &s = g_slots[k];
    if (queue::role() == queue::Role::Render) {  // the drawing thread touched the memory itself: it cannot wait for itself
        if (s.id == id && (s.saved || s.have_real)) {
            if (!s.have_real) decode(k);
            return s.real;
        }
        std::fprintf(stderr, "[depth-trip] the drawing thread touched a download it has not reached yet\n");
        return {};
    }
    if (queue::role() == queue::Role::Vu) queue::outbox().flush();  // its held batch may hold the download
    s.wanted.store(id, std::memory_order_release);
    g_wants.fetch_add(1, std::memory_order_acq_rel);
    queue::render().wake();
    for (std::uint32_t r = s.ready.load(std::memory_order_acquire); r != id; r = s.ready.load(std::memory_order_acquire)) queue::wait(s.ready, r);
    return s.real;
}

// Puts the real bytes of every armed trip into main memory and drops the guards. g_mutex held.
void resolve_all() {
    for (std::uint32_t k = 0; k < kSlots; ++k) {
        Armed &a = g_armed[k];
        if (!a.on) continue;
        const std::vector<std::uint8_t> real = fetch(k, a.id);
        queue::guard(a.page_lo, static_cast<std::size_t>(a.page_hi - a.page_lo), false);
        if (real.size() == static_cast<std::size_t>(a.hi - a.lo)) std::memcpy(a.lo, real.data(), real.size());
        a.on = false;
        g_armed_count.fetch_sub(1);
        g_counts.resolved.fetch_add(1);
    }
    report();
}

std::uint8_t *page_down(std::uint8_t *p) { return reinterpret_cast<std::uint8_t *>(reinterpret_cast<std::uintptr_t>(p) & ~(queue::guard_page() - 1)); }
std::uint8_t *page_up(std::uint8_t *p) { return page_down(p + queue::guard_page() - 1); }

bool on_fault(std::uintptr_t address) {
    const std::uintptr_t ram = reinterpret_cast<std::uintptr_t>(g_ram);
    if (address < ram || address >= ram + kRamSize) return false;
    std::lock_guard lock(g_mutex);
    g_counts.touches.fetch_add(1);
    for (const Armed &a : g_armed)
        if (a.on && address >= reinterpret_cast<std::uintptr_t>(a.page_lo) && address < reinterpret_cast<std::uintptr_t>(a.page_hi)) {
            resolve_all();
            return true;
        }
    // Nothing armed there (any more): another thread made it right meanwhile. Nothing else guards main memory, so open the page.
    queue::guard(page_down(reinterpret_cast<std::uint8_t *>(address)), queue::guard_page(), false);
    return true;
}

// Emulation side: any armed trip whose pages meet these bytes is made right first (a download into that memory).
void touch(const std::uint8_t *data, std::size_t bytes) {
    if (!g_armed_count.load(std::memory_order_acquire)) return;
    std::lock_guard lock(g_mutex);
    for (const Armed &a : g_armed)
        if (a.on && a.page_lo < data + bytes && data < a.page_hi) {
            resolve_all();
            return;
        }
}

// Emulation side, for a depth download: true when it was left to the drawing thread.
bool arm(const DownloadKey &key, std::uint8_t *data, std::uint32_t qwords) {
    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    std::uint32_t first = 0, size = 0;
    if (!enabled() || key.offset || !shape(key.buf, key.pos, key.reg, first, size) || size != bytes || !gpu::trip_supported()) return false;
    std::uint8_t *lo = data, *hi = data + bytes, *page_lo = page_down(lo), *page_hi = page_up(hi);
    if (page_lo < g_ram || page_hi > g_ram + kRamSize) return false;
    static const bool handler = (queue::on_guard_fault(on_fault), true);
    (void)handler;
    std::lock_guard lock(g_mutex);
    for (Armed &a : g_armed) {
        if (!a.on || a.page_hi <= page_lo || page_hi <= a.page_lo) continue;
        if (a.lo == lo && a.hi == hi) {  // the same bytes again: the new download overwrites all of them, so the old ones are never seen
            a.on = false;
            g_armed_count.fetch_sub(1);
            continue;
        }
        resolve_all();
        break;
    }
    std::uint32_t slot = kSlots;
    for (std::uint32_t k = 0; k < kSlots && slot == kSlots; ++k)
        if (!g_armed[k].on) slot = k;
    if (slot == kSlots) {
        resolve_all();
        slot = 0;
    }
    if (!queue::guard(page_lo, static_cast<std::size_t>(page_hi - page_lo), true)) return false;
    if (!++g_next_id) ++g_next_id;
    g_armed[slot] = Armed{true, g_next_id, lo, hi, page_lo, page_hi};
    g_armed_count.fetch_add(1);
    const Payload p{key.buf, key.pos, key.reg, slot, g_next_id};
    queue::post(queue::kDownloadTrip, qwords, 0, &p, sizeof p);
    g_counts.kept.fetch_add(1);
    report();
    return true;
}
#else
void serve_all() {}
void touch(const std::uint8_t *, std::size_t) {}
bool arm(const DownloadKey &, std::uint8_t *, std::uint32_t) { return false; }
#endif
}  // namespace trip
}  // namespace

bool trip_match(const std::uint8_t *data, std::uint32_t qwc, TripTicket &ticket) {
#ifdef PS2_GPU
    if (!trip::g_armed_count.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(trip::g_mutex);
    for (std::uint32_t k = 0; k < trip::kSlots; ++k) {
        const trip::Armed &a = trip::g_armed[k];
        if (a.on && a.lo == data && a.hi == data + static_cast<std::size_t>(qwc) * 16) {
            ticket = TripTicket{k, a.id};
            return true;
        }
    }
#else
    (void)data, (void)qwc, (void)ticket;
#endif
    return false;
}

std::vector<std::uint8_t> trip_fetch(const TripTicket &ticket) {
#ifdef PS2_GPU
    return trip::fetch(ticket.slot % trip::kSlots, ticket.id);
#else
    (void)ticket;
    return {};
#endif
}

bool trip_restore(const TripTicket &ticket, std::uint32_t qwc) {
#ifdef PS2_GPU
    trip::Slot &s = trip::g_slots[ticket.slot % trip::kSlots];
    if (s.id != ticket.id || !s.saved || static_cast<std::size_t>(qwc) * 16 != s.bytes) return false;
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const bool same = g_transfer.active && (g_state.trxdir & 3u) == 0 && ((buf >> 32) & 0x3FFFu) == (s.buf & 0x3FFFu) && ((buf >> 48) & 0x3Fu) == ((s.buf >> 16) & 0x3Fu) &&
                      ((buf >> 56) & 0x3Fu) == ((s.buf >> 24) & 0x3Fu) && ((pos >> 32) & 0x7FFu) == (s.pos & 0x7FFu) && ((pos >> 48) & 0x7FFu) == ((s.pos >> 16) & 0x7FFu) &&
                      (reg & 0xFFFu) == (s.reg & 0xFFFu) && ((reg >> 32) & 0xFFFu) == ((s.reg >> 32) & 0xFFFu);
    if (!same || !gpu::trip_restore(ticket.slot % trip::kSlots, s.first, s.bytes)) return false;
    g_transfer.active = false;
    trip::g_counts.restored.fetch_add(1);
    trip::report();
    return true;
#else
    (void)ticket, (void)qwc;
    return false;
#endif
}

const std::vector<std::uint8_t> &trip_bytes(const TripTicket &ticket) {
    static const std::vector<std::uint8_t> none;
#ifdef PS2_GPU
    trip::Slot &s = trip::g_slots[ticket.slot % trip::kSlots];
    if (s.id != ticket.id || !(s.saved || s.have_real)) {
        std::fprintf(stderr, "[depth-trip] an upload ticket for a download the drawing thread does not have\n");
        return none;
    }
    if (!s.have_real) trip::decode(ticket.slot % trip::kSlots);
    trip::g_counts.uploaded.fetch_add(1);
    trip::report();
    return s.real;
#else
    (void)ticket;
    return none;
#endif
}

void read_image(std::uint8_t *data, std::uint32_t qwords) {
    DownloadKey key = g_shadow;
    key.qwords = qwords;
    g_shadow.offset += qwords * 16;  // with one thread too: download_left follows it
    ++g_shadow_download.reads;
    if (!queue::active()) {
        render_read_image(data, qwords);
        return;
    }
    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    const std::uint32_t kind = static_cast<std::uint32_t>(key.buf >> 24) & 0x3Fu;
    if ((kind == PSMZ32 || kind == PSMZ16 || kind == PSMZ16S) && trip::arm(key, data, qwords)) return;
    trip::touch(data, bytes);  // a download into memory a depth trip still holds: that one is made right first
    // A depth buffer is always read as it is now: a game that reads its depth and writes it back (Digital Devil Saga does it in
    // every frame) would otherwise put the depth of the frame before back and draw against it (lights that are tested against
    // the ceiling go missing while the camera moves).
    const std::uint32_t spsm = static_cast<std::uint32_t>(key.buf >> 24) & 0x3Fu;
    const bool depth = spsm == PSMZ32 || spsm == PSMZ24 || spsm == PSMZ16 || spsm == PSMZ16S;
    if (!depth) {
        std::lock_guard lock(g_cache_mutex);
        const auto it = std::find_if(g_download_cache.begin(), g_download_cache.end(), [&](const CachedDownload &c) { return c.key == key; });
        if (it != g_download_cache.end() && it->data.size() == bytes && frames_run() - it->frame <= kCacheFrames) {
            std::memcpy(data, it->data.data(), bytes);
            it->used = ++g_cache_clock;
            it->frame = frames_run();
            queue::post(queue::kDownloadAsync, qwords, 0, &key, sizeof key);
            return;
        }
    }
    const std::uint32_t seen = g_downloads.load();
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(data);
    queue::post(queue::kDownload, qwords, 0, &target, sizeof target);
    while (g_downloads.load() == seen) queue::wait(g_downloads, seen);
    remember(key, data, bytes);
}

void note_transfer(std::uint32_t reg, std::uint64_t value) {
    switch (reg) {
    case 0x50: g_shadow.buf = value; break;
    case 0x51: g_shadow.pos = value; break;
    case 0x52: g_shadow.reg = value; break;
    default: {
        ShadowDownload &d = g_shadow_download;
        if (static const bool trace = std::getenv("PS2_TRACE_DOWNLOADS") != nullptr; trace && d.active)
            // One line per download, written when the next transfer starts: the rectangle and how much of it the game read
            std::fprintf(stderr, "[gs] download %ux%u psm %02X: %llu qwords, read %u in %u reads (frame %llu)\n", d.w, d.h, d.psm,
                         static_cast<unsigned long long>(d.qwords), g_shadow.offset / 16, d.reads,
                         static_cast<unsigned long long>(frames_run()));
        g_shadow.offset = 0;
        d = ShadowDownload{};
        if ((value & 3u) == 1u && g_shadow.reg) {
            d.active = true;
            d.w = g_shadow.reg & 0xFFFu;
            d.h = (g_shadow.reg >> 32) & 0xFFFu;
            d.psm = (g_shadow.buf >> 24) & 0x3Fu;
            d.qwords = (std::uint64_t{d.w} * d.h * bits_per_pixel(d.psm) + 127) / 128;
        }
        break;
    }
    }
}

int download_left() {
    const ShadowDownload &d = g_shadow_download;
    if (!d.active) return -1;
    // A last part-filled quadword counts as waiting: a game that polls FQC before each quadword it reads from the FIFO gets it. (Before
    // this count the FIFO read as full all the time, so a game that reads fewer quadwords than this and then waits for an empty FIFO
    // would have waited before too. ATV Offroad Fury 3 reads whole rectangles: 512x256 PSMCT32 in one DMA transfer.)
    const std::uint64_t read = g_shadow.offset / 16;
    return read >= d.qwords ? 0 : static_cast<int>(std::min<std::uint64_t>(d.qwords - read, 0x7FFFFFFF));
}

void render_read_image(std::uint8_t *data, std::uint32_t qwords) {
    const std::size_t bytes = static_cast<std::size_t>(qwords) * 16;
    std::memset(data, 0, bytes);
    if (!g_transfer.active || (g_state.trxdir & 3u) != 1) return;
    const std::uint64_t buf = g_state.bitbltbuf, pos = g_state.trxpos, reg = g_state.trxreg;
    const std::uint32_t sbp = static_cast<std::uint32_t>(buf) & 0x3FFFu, sbw = static_cast<std::uint32_t>(buf >> 16) & 0x3Fu;
    const std::uint32_t spsm = static_cast<std::uint32_t>(buf >> 24) & 0x3Fu;
    const std::uint32_t ssax = static_cast<std::uint32_t>(pos) & 0x7FFu, ssay = static_cast<std::uint32_t>(pos >> 16) & 0x7FFu;
    const std::uint32_t rrw = static_cast<std::uint32_t>(reg) & 0xFFFu, rrh = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    const std::uint32_t bits = bits_per_pixel(spsm);
    auto next = [&]() {
        const std::uint32_t v = read_pixel(spsm, sbp, sbw, (ssax + g_transfer.x) & 0x7FFu, (ssay + g_transfer.y) & 0x7FFu);
        if (++g_transfer.x >= rrw) {
            g_transfer.x = 0;
            if (++g_transfer.y >= rrh) g_transfer.active = false;
        }
        return v;
    };
    if (bits == 24) {
        for (std::size_t i = 0; i < bytes && (g_transfer.active || g_carried); ++i) {
            if (!g_carried) {
                const std::uint32_t v = next();
                g_carry[0] = static_cast<std::uint8_t>(v);
                g_carry[1] = static_cast<std::uint8_t>(v >> 8);
                g_carry[2] = static_cast<std::uint8_t>(v >> 16);
                g_carried = 3;
            }
            data[i] = g_carry[3 - g_carried--];
        }
        return;
    }
    for (std::size_t bit = 0; bit + bits <= bytes * 8 && g_transfer.active; bit += bits) {
        const std::uint32_t v = next();
        if (bits == 4) data[bit / 8] |= static_cast<std::uint8_t>((v & 15u) << (bit & 4));
        else std::memcpy(data + bit / 8, &v, bits / 8);
    }
}

std::uint64_t read_privileged(std::uint32_t address) {
    // CSR and SIGLBLID show PATH1's SIGNAL, FINISH and LABEL: in a run that uses them, what VU1 kicked before this read is in them (gif.hpp)
    if (gif::path1_live() && ((address & 0x1FFFu) == 0x1000 || (address & 0x1FFFu) == 0x1080)) gif::deliver_path1_live();
    switch (address & 0x1FFFu) {
    case 0x1000: return g_csr | (g_odd_field ? 0x2000u : 0u);
    case 0x1010: return g_imr;
    case 0x1040: return g_busdir;
    case 0x1080: return g_siglblid;
    default: return 0;
    }
}

void write_privileged(std::uint32_t address, std::uint64_t value) {
    // in a run that uses PATH1's SIGNAL, FINISH and LABEL, a write to CSR, IMR or SIGLBLID acts on what was sent before it (gif.hpp)
    if (const std::uint32_t a = address & 0x1FF0u; gif::path1_live() && (a == 0x1000 || a == 0x1010 || a == 0x1080)) gif::deliver_path1_live();
    switch (address & 0x1FF0u) {
    case 0x0000:
        if (trace_display() && value != g_pmode) std::fprintf(stderr, "[gs] pmode 0x%llX\n", static_cast<unsigned long long>(value));
        g_pmode = value;
        break;
    case 0x0010: g_smode1 = value; break;
    case 0x0020:
        if (trace_display() && value != g_smode2) std::fprintf(stderr, "[gs] smode2 0x%llX\n", static_cast<unsigned long long>(value));
        g_smode2 = value;
        break;
    case 0x0030: g_srfsh = value; break;
    case 0x0040: g_synch1 = value; break;
    case 0x0050: g_synch2 = value; break;
    case 0x0060: g_syncv = value; break;
    case 0x0070:
        if (value != g_dispfb[0]) {
            if (trace_display()) std::fprintf(stderr, "[gs] dispfb1 0x%llX f%llu\n", static_cast<unsigned long long>(value), static_cast<unsigned long long>(frame_count()));
            kernel::pace_picture();  // a new picture shown (the end-of-run count; the hold of a game with a picture pace)
        }
        g_dispfb[0] = value;
        break;
    case 0x0080:
        if (trace_display() && value != g_display[0]) std::fprintf(stderr, "[gs] display1 0x%llX\n", static_cast<unsigned long long>(value));
        g_display[0] = value;
        break;
    case 0x0090:
        if (value != g_dispfb[1]) {
            if (trace_display()) std::fprintf(stderr, "[gs] dispfb2 0x%llX f%llu\n", static_cast<unsigned long long>(value), static_cast<unsigned long long>(frame_count()));
            kernel::pace_picture();  // a new picture shown (the end-of-run count; the hold of a game with a picture pace)
        }
        g_dispfb[1] = value;
        break;
    case 0x00A0:
        if (trace_display() && value != g_display[1]) std::fprintf(stderr, "[gs] display2 0x%llX\n", static_cast<unsigned long long>(value));
        g_display[1] = value;
        break;
    case 0x00B0: g_extbuf = value; break;
    case 0x00C0: g_extdata = value; break;
    case 0x00D0: g_extwrite = value; break;
    case 0x00E0: g_bgcolor = value; break;
    case 0x1000:
        if (trace_finish()) std::fprintf(stderr, "[gs] CSR write %llX f%llu csr %llX pending %u\n", static_cast<unsigned long long>(value),
                                         static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(g_csr), g_finish_pending);
        g_csr &= ~(value & 0x1Fu);
        if ((value & 2u) && g_finish_pending) {
            --g_finish_pending;
            raise(2);
        }
        if (value & 0x200u) {
            g_finish_pending = 0;
            g_finish_queued = 0;
            g_csr = 0x551B4000ull;
            if (queue::active()) queue::post(queue::kSoftReset, 0, 0, nullptr, 0);
            else soft_reset();
        }
        break;
    case 0x1010:
        g_imr = value;
        if (g_csr & ~(g_imr >> 8) & 0x1Fu) hw::intc_raise(0);
        break;
    case 0x1040: g_busdir = value; break;
    case 0x1080: g_siglblid = value; break;
    default: break;
    }
}

void vblank(bool start) {
    if (start) {
        g_odd_field = !g_odd_field;
        raise(8);
        if (queue::active()) queue::post(queue::kVblank, static_cast<std::uint32_t>(frame_count()), g_scene_next.load(std::memory_order_relaxed), nullptr, 0);
        else {
            scene_starts(g_scene_next.load(std::memory_order_relaxed));
            trace::frame_start(frame_count());
            wide_frame_end();
#ifdef PS2_GPU
            if (gpu_on()) gpu::vblank_seen(frame_count()), gpu::flush();
#endif
        }
    }
}

bool interlaced_odd_field() { return g_odd_field; }

bool attach_window(int kind, void *display, std::uint64_t window, void *surface, const char *selector, std::uint32_t width, std::uint32_t height) {
#ifdef PS2_GPU
    if (gpu::mode() != gpu::Mode::primary) return false;
    const gpu::SurfaceTarget target{static_cast<gpu::SurfaceTarget::Kind>(kind), display, window, surface, selector, width, height};
    return gpu::attach_surface(target);
#else
    (void)kind, (void)display, (void)window, (void)surface, (void)selector, (void)width, (void)height;
    return false;
#endif
}

void resize_window(std::uint32_t width, std::uint32_t height) {
#ifdef PS2_GPU
    gpu::resize_surface(width, height);
#else
    (void)width, (void)height;
#endif
}

double gpu_busy_ms() {
#ifdef PS2_GPU
    return gpu::busy_ms();
#else
    return 0.0;
#endif
}

DisplayRegs display_regs() { return DisplayRegs{g_pmode, g_smode2, {g_dispfb[0], g_dispfb[1]}, {g_display[0], g_display[1]}}; }

bool present() { return present(display_regs()); }

bool present(const DisplayRegs &r) {
#ifdef PS2_GPU
    if (!gpu::has_surface()) return false;
    const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
    if (circuit < 0) return true;
    const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
    const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
    const std::uint32_t width = ((static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1) / magh, height = display_height(disp, r.smode2);
    if (!width || !height || width > 2048 || height > 2048) return true;
    const gpu::DisplaySource src{(static_cast<std::uint32_t>(fb) & 0x1FFu) * 32, static_cast<std::uint32_t>(fb >> 9) & 0x3Fu, static_cast<std::uint32_t>(fb >> 15) & 0x1Fu,
                                 static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, width, height, (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1]),
                                 shown_flat(static_cast<std::uint32_t>(fb) & 0x1FFu), shown_film(static_cast<std::uint32_t>(fb) & 0x1FFu)};
    return gpu::present(src);
#else
    return false;
#endif
}

bool display(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return display(display_regs(), rgba, width, height); }

bool display(const DisplayRegs &r, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
    if (circuit < 0) return false;
    const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
    const std::uint32_t fbp = static_cast<std::uint32_t>(fb) & 0x1FFu, fbw = static_cast<std::uint32_t>(fb >> 9) & 0x3Fu;
    const std::uint32_t psm = static_cast<std::uint32_t>(fb >> 15) & 0x1Fu;
    const std::uint32_t dbx = static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, dby = static_cast<std::uint32_t>(fb >> 43) & 0x7FFu;
    const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
    const std::uint32_t dw = (static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1;
    width = dw / magh;
    height = display_height(disp, r.smode2);
    if (!width || !height || width > 2048 || height > 2048) return false;
    const bool halved = (r.smode2 & 3u) == 3u;
#ifdef PS2_GPU
    if (gpu_on()) {
        const gpu::DisplaySource src{fbp * 32, fbw, psm, dbx, dby, width, height, halved, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
        if (!cpu_raster()) return gpu::display(src, rgba, width, height);
        static const bool compare = std::getenv("PS2_GS_COMPARE") != nullptr;
        std::uint32_t gw = 0, gh = 0;
        if (compare) g_gpu_frame.clear(), gpu::display(src, g_gpu_frame, gw, gh);
    }
#endif
    rgba.resize(static_cast<std::size_t>(width) * height);
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint32_t c = read_pixel(psm, fbp * 32, fbw, dbx + x, dby + (halved ? y / 2 : y));
            if (psm == PSMCT16 || psm == PSMCT16S)
                c = ((c & 0x1Fu) << 3) | ((c & 0x3E0u) << 6) | ((c & 0x7C00u) << 9) | 0xFF000000u;
            rgba[static_cast<std::size_t>(y) * width + x] = c | 0xFF000000u;
        }
    if (const DisplayOverlay o = display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1]); o.active) {
        const std::uint32_t ofbp = o.fbp, ofbw = o.fbw, opsm = o.psm;
        for (std::uint32_t y = 0; y < o.height; ++y) {
            const std::int32_t py = o.y + static_cast<std::int32_t>(y);
            if (py < 0 || py >= static_cast<std::int32_t>(height)) continue;
            for (std::uint32_t x = 0; x < o.width; ++x) {
                const std::int32_t px = o.x + static_cast<std::int32_t>(x);
                if (px < 0 || px >= static_cast<std::int32_t>(width)) continue;
                std::uint32_t c = read_pixel(opsm, ofbp, ofbw, o.dbx + x, o.dby + (halved ? y / 2 : y));
                if (opsm == PSMCT16 || opsm == PSMCT16S) c = ((c & 0x1Fu) << 3) | ((c & 0x3E0u) << 6) | ((c & 0x7C00u) << 9);
                rgba[static_cast<std::size_t>(py) * width + static_cast<std::uint32_t>(px)] = c | 0xFF000000u;
            }
        }
    }
#ifdef PS2_GPU
    if (!g_gpu_frame.empty() && g_gpu_frame.size() == rgba.size()) {
        std::size_t differ = 0;
        int worst = 0;
        for (std::size_t i = 0; i < rgba.size(); ++i) {
            int delta = 0;
            for (int ch = 0; ch < 24; ch += 8)
                delta = std::max(delta, std::abs(static_cast<int>((rgba[i] >> ch) & 0xFFu) - static_cast<int>((g_gpu_frame[i] >> ch) & 0xFFu)));
            if (delta > 2) ++differ;
            worst = std::max(worst, delta);
        }
        std::fprintf(stderr, "[gs] gpu differs in %zu of %zu pixels (max %d)\n", differ, rgba.size(), worst);
        if (std::strcmp(std::getenv("PS2_GS_COMPARE"), "show") == 0) rgba.swap(g_gpu_frame);
    }
#endif
    return true;
}

bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return copy_frame(display_regs(), rgba, width, height); }

bool copy_frame(const DisplayRegs &r, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    static std::vector<std::uint32_t> previous;
    bool got = false;
#ifdef PS2_GPU
    if (gpu_on() && !cpu_raster()) {
        const int circuit = (r.pmode & 2u) ? 1 : (r.pmode & 1u) ? 0 : -1;
        if (circuit < 0) return false;
        const std::uint64_t fb = r.dispfb[circuit], disp = r.display[circuit];
        const std::uint32_t magh = (static_cast<std::uint32_t>(disp >> 23) & 0xFu) + 1;
        const std::uint32_t w = ((static_cast<std::uint32_t>(disp >> 32) & 0xFFFu) + 1) / magh, h = display_height(disp, r.smode2);
        if (!w || !h || w > 2048 || h > 2048) return false;
        const gpu::DisplaySource src{(static_cast<std::uint32_t>(fb) & 0x1FFu) * 32, static_cast<std::uint32_t>(fb >> 9) & 0x3Fu, static_cast<std::uint32_t>(fb >> 15) & 0x1Fu,
                                     static_cast<std::uint32_t>(fb >> 32) & 0x7FFu, static_cast<std::uint32_t>(fb >> 43) & 0x7FFu, w, h, (r.smode2 & 3u) == 3u, display_overlay(r.pmode, r.smode2, r.dispfb[0], r.display[0], r.display[1])};
        got = gpu::display_async(src, rgba, width, height);
    } else
#endif
        got = display(r, rgba, width, height);
    if (!got) return false;
    if (previous.size() != rgba.size()) {
        previous = rgba;
        return true;
    }
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    const bool blend = (r.smode2 & 3u) == 3u && !weave_off;
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        const std::uint32_t c = rgba[i];
        if (blend) rgba[i] = (c & previous[i]) + (((c ^ previous[i]) & 0xFEFEFEFEu) >> 1);
        previous[i] = c;
    }
    return true;
}

std::atomic<std::uint32_t> g_presented{0};
std::uint32_t g_posted_presents = 0;

void flush_and_wait() {
#ifdef PS2_GPU
    if (gpu_on()) gpu::wait_idle();
#endif
}

// The drawing thread's ring, 8 MiB: the largest message seen in nine games is 256 KiB, anything over
// 2 MiB goes through a heap copy (queue.cpp), and a smaller ring keeps the copy in the cache (Silent Hill 2 6 % faster than with 32 MiB).
// PS2_GS_RING_MB=<n> sets another size (a power of two is taken).
void start_thread() {
    const char *mb = std::getenv("PS2_GS_RING_MB");
    queue::render().start((mb && std::atoi(mb) > 0 ? static_cast<std::size_t>(std::atoi(mb)) : 8u) << 20);
}

std::uint32_t g_present_frame = 0;

std::uint32_t present_frame() { return g_present_frame; }

void post_present() {
    const DisplayRegs regs = display_regs();
    queue::post(queue::kPresent, static_cast<std::uint32_t>(frame_count()), 0, &regs, sizeof regs);
    ++g_posted_presents;
    for (std::uint32_t done = g_presented.load(); g_posted_presents - done > 2; done = g_presented.load()) queue::wait(g_presented, done);
}

void note_idle(std::uint64_t ns) {   // the drawing thread had nothing to do for that long
#ifdef PS2_GPU
    if (gpu_on()) gpu::note_idle(ns);
#endif
}

int mid_wait(int timeout_ms) {
#ifdef PS2_GPU
    if (gpu_on()) return gpu::mid_wait(timeout_ms);
#endif
    return timeout_ms;
}
Rendered render_pending(const std::function<void(const DisplayRegs &)> &on_present, double budget_ms) {
#ifdef PS2_GPU
    if (gpu_on()) gpu::mid_tick();
#endif
    queue::role() = queue::Role::Render;
    queue::Header h;
    const std::uint8_t *payload = nullptr;
    const auto start = std::chrono::steady_clock::now();
    // PS2_HITCH_LOG=<ms>: per picture, how long the window thread worked on each kind of message (wall clock and its own CPU time), and any
    // single message that took longer than the limit (docs/hitches.md). The picture's lines are printed when it is handed to the screen.
    static double busy[16] = {};
    static std::uint32_t messages[16] = {}, last_frame = 0;
    static double cpu_at_start = 0;
    const bool hitch_on = hitch::on();
    if (hitch_on) hitch::stacks_watch(0);
    trip::serve_all();
#ifdef PS2_GPU
    if (gpu_on()) gpu::state_copy_poll();
#endif
    for (std::uint32_t n = 1; queue::render().peek(h, payload); ++n) {
        trip::serve_all();  // a thread that touched a depth download's memory waits for its bytes
#ifdef PS2_GPU
        if (gpu_on()) gpu::mid_tick();
#endif
        if (!(n & 7u) && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > budget_ms) return Rendered::busy;
        bool presented = false;
        hitch::Clock::time_point step_start{};
        double step_cpu = 0;
        if (hitch_on) {
            step_start = hitch::Clock::now();
            step_cpu = hitch::thread_cpu_ms();
            if (!cpu_at_start) cpu_at_start = step_cpu;
        }
        switch (h.type) {
        case queue::kGif: gif::render(static_cast<int>(h.arg0), payload, h.arg1); break;
        case queue::kGifReset: gif::render_reset(); break;
        case queue::kReset: render_reset(); break;
        case queue::kSoftReset: soft_reset(); break;
        case queue::kVblank:
            scene_starts(static_cast<std::uint32_t>(h.arg1));
            trace::frame_start(h.arg0);
            wide_frame_end();
#ifdef PS2_GPU
            if (gpu_on()) gpu::vblank_seen(h.arg0), gpu::flush();
#endif
            break;
        case queue::kPresent: {
            DisplayRegs regs;
            std::memcpy(&regs, payload, sizeof regs);
            g_present_frame = h.arg0;
            on_present(regs);
            presented = true;
            break;
        }
        case queue::kState: serve_state(payload); break;
        case queue::kDownload: {
            std::uintptr_t target;
            std::memcpy(&target, payload, sizeof target);
            exact_download();
            render_read_image(reinterpret_cast<std::uint8_t *>(target), h.arg0);
            g_downloads.fetch_add(1);
            queue::notify(g_downloads);
            break;
        }
        case queue::kDownloadTrip: {
#ifdef PS2_GPU
            trip::Payload p;
            std::memcpy(&p, payload, sizeof p);
            trip::on_download(p, h.arg0);
#endif
            break;
        }
        case queue::kDownloadAsync: {
            DownloadKey key;
            std::memcpy(&key, payload, sizeof key);
            std::vector<std::uint8_t> fresh(static_cast<std::size_t>(h.arg0) * 16);
            render_read_image(fresh.data(), h.arg0);
            if (key.buf == g_state.bitbltbuf && key.pos == g_state.trxpos && key.reg == g_state.trxreg) remember(key, fresh.data(), fresh.size());
            else forget(key);
            break;
        }
        default: break;
        }
        if (hitch_on) {
            const double ms = hitch::ms_since(step_start);
            const unsigned kind = h.type < 16 ? h.type : 15;
            busy[kind] += ms;
            ++messages[kind];
            if (h.type == queue::kVblank) last_frame = h.arg0;
            if (ms > hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] window thread: one message of kind %u (arg %u, %u bytes) took %.1f ms (its CPU time %.1f ms), around frame %u\n", h.type, h.arg0, h.arg1, ms,
                             hitch::thread_cpu_ms() - step_cpu, last_frame);
            if (presented) {
                double total = 0;
                for (const double b : busy) total += b;
                static std::FILE *const table = [] {  // PS2_HITCH_PICTURES=<file>: one line per picture
                    const std::string path = os::env("PS2_HITCH_PICTURES");
                    std::FILE *f = path.empty() ? nullptr : os::open(path.c_str(), "w");
                    if (f) std::fprintf(f, "frame gap_ms gif_msgs gif_ms other_ms flush_ms acquire_ms submit_ms present_ms\n");
                    return f;
                }();
                if (table) {
                    static hitch::Clock::time_point last_picture = hitch::Clock::now();
                    const auto now = hitch::Clock::now();
                    const hitch::PictureTimes &pt = hitch::picture_times();
                    std::fprintf(table, "%u %.2f %u %.2f %.2f %.2f %.2f %.2f %.2f\n", last_frame, std::chrono::duration<double, std::milli>(now - last_picture).count(), messages[queue::kGif],
                                 busy[queue::kGif], total - busy[queue::kGif] - busy[queue::kPresent], pt.flush, pt.acquire, pt.submit, pt.present);
                    last_picture = now;
                }
                if (total > hitch::threshold_ms()) {
                    std::fprintf(stderr, "[hitch] window thread, picture after frame %u: %.1f ms busy (CPU %.1f ms):", last_frame, total, hitch::thread_cpu_ms() - cpu_at_start);
                    static const char *const names[] = {"wrap", "gif", "gif-reset", "reset", "soft-reset", "vblank", "present", "download", "vif1", "vif1-write", "vu-reset", "state", "vu-fence", "download-async", "path3-idle"};
                    for (unsigned k = 0; k < 16; ++k)
                        if (messages[k]) std::fprintf(stderr, " %s %u msgs %.1f ms;", k < sizeof names / sizeof *names ? names[k] : "other", messages[k], busy[k]);
                    std::fprintf(stderr, "\n");
                    hitch::stacks_tell(0, total + 5);
                }
                for (unsigned k = 0; k < 16; ++k) busy[k] = 0, messages[k] = 0;
                cpu_at_start = 0;
            }
        }
        queue::render().pop(h);
        if (presented) {
            g_presented.fetch_add(1);
            queue::notify(g_presented);
            return Rendered::presented;
        }
    }
    return Rendered::idle;
}

std::uint64_t primitives_drawn() { return g_primitives; }

void dump_region(const char *spec) {
#ifdef PS2_GPU
    if (gpu_on() && !cpu_raster()) gpu::download(g_memory);
#endif
    unsigned bp = 0, bw = 0, psm = 0, w = 0, h = 0;
    char path[256] = {};
    if (std::sscanf(spec, "%x,%u,%u,%u,%u,%255s", &bp, &bw, &psm, &w, &h, path) != 6) return;
    std::FILE *f = os::open(path, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            const std::uint32_t c = read_pixel(psm, bp, bw, x, y);
            const std::uint8_t px[3] = {static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c >> 16)};
            std::fwrite(px, 1, 3, f);
        }
    std::fclose(f);
}

// PS2_DUMP_VRAM_RAW=<path>: the 4 MB of graphics memory as the program ends, and its hash on the log.
void dump_raw(const char *path) {
#ifdef PS2_GPU
    if (gpu_on() && !cpu_raster()) gpu::download(g_memory);
#endif
    std::uint64_t h = 1469598103934665603ull;
    for (std::uint32_t i = 0; i < kMemorySize; ++i) h = (h ^ g_memory[i]) * 1099511628211ull;
    std::fprintf(stderr, "[gs] graphics memory hash %016llx\n", static_cast<unsigned long long>(h));
    if (std::FILE *f = os::open(path, "wb")) {
        std::fwrite(g_memory, 1, kMemorySize, f);
        std::fclose(f);
    }
}

void stats() {
    if (const std::string spec = os::env("PS2_DUMP_VRAM"); !spec.empty()) dump_region(spec.c_str());
    if (const std::string raw = os::env("PS2_DUMP_VRAM_RAW"); !raw.empty()) dump_raw(raw.c_str());
#ifdef PS2_GPU
    gpu::stats();
#endif
    std::fprintf(stderr, "[gs] %llu primitives drawn, register writes:", static_cast<unsigned long long>(g_primitives));
    for (int r = 0; r < 128; ++r)
        if (g_writes[r]) std::fprintf(stderr, " %02X:%llu", r, static_cast<unsigned long long>(g_writes[r]));
    std::fprintf(stderr, "\n");
}

}

namespace ps2::gs {

namespace {

std::atomic<std::uint32_t> g_state_done{0};
std::string g_state_error;

void render_state(ps2::state::Stream &s) {
    flush_and_wait();
    if (s.loading()) {
        // What was read back from the picture memory of the program that has run on is not the picture memory that is loaded now: the
        // copies kept to answer the next read (and the ranges that are read a frame late) start again, as in a program that was
        // started to load the state.
        {
            std::lock_guard lock(g_cache_mutex);
            g_download_cache.clear();
        }
#ifdef PS2_GPU
        g_seen_ranges.clear();
        g_transfer_stale = false;
#endif
    }
    s.pod(g_state);
    ++g_setup_generation;
    s.pod(g_pmode);
    s.pod(g_smode1);
    s.pod(g_smode2);
    s.pod(g_srfsh);
    s.pod(g_synch1);
    s.pod(g_synch2);
    s.pod(g_syncv);
    s.pod(g_dispfb);
    s.pod(g_display);
    s.pod(g_extbuf);
    s.pod(g_extdata);
    s.pod(g_extwrite);
    s.pod(g_bgcolor);
    s.pod(g_csr);
    s.pod(g_imr);
    s.pod(g_busdir);
    s.pod(g_siglblid);
    if (s.version() >= 9) s.pod(g_finish_pending);
    else g_finish_pending = 0;
    if (s.loading()) g_finish_queued = 0;   // a state keeps the event that is on its way, not the ones queued behind it
    s.pod(g_primitives);
    s.pod(g_odd_field);
    s.pod(g_transfer);
    s.pod(g_carry);
    s.size(g_carried);
    std::vector<std::uint32_t> vram, clut;
    std::uint32_t scale = 1;
#ifdef PS2_GPU
    if (s.saving() && gpu_on()) {
        if (ps2::state::Writer *w = s.writer(); w && w->can_wait) {
            auto later = std::make_shared<ps2::state::Later>();
            if (gpu::copy_state(later)) {  // the pieces left out here go in on the writing thread
                later->memory_at = w->out.size();
                scale = later->scale;
                s.pod(scale);
                s.count(later->vram_words);
                later->vram_at = w->out.size();
                s.count(later->clut_words);
                later->clut_at = w->out.size();
                w->later = later;
                return;
            }
        }
        gpu::download(g_memory);
        gpu::read_state(vram, scale, clut);
    }
#endif
    s.bytes(g_memory, kMemorySize);
    s.pod(scale);
    s.vec(vram);
    s.vec(clut);
#ifdef PS2_GPU
    if (s.loading() && gpu_on()) {
        if (vram.empty()) {
            vram.resize(kMemorySize / 4);
            std::memcpy(vram.data(), g_memory, kMemorySize);
            clut.assign(g_state.clut, g_state.clut + 512);
            scale = 1;
        }
        gpu::write_state(vram, scale, clut);
    }
#endif
}

}

void serve_state(const void *payload) {
    std::uintptr_t target;
    std::memcpy(&target, payload, sizeof target);
    try {
        render_state(*reinterpret_cast<ps2::state::Stream *>(target));
    } catch (const std::exception &e) {
        g_state_error = e.what();
    }
    g_state_done.fetch_add(1);
    queue::notify(g_state_done);
}

void state(ps2::state::Stream &s) {
    s.tag("gs");
    if (!queue::active()) {
        render_state(s);
        return;
    }
    g_state_error.clear();
    const std::uint32_t seen = g_state_done.load();
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(&s);
    queue::post(queue::kState, 0, 0, &target, sizeof target);
    while (g_state_done.load() == seen) queue::wait(g_state_done, seen);
    if (!g_state_error.empty()) throw std::runtime_error(g_state_error);
}

}
